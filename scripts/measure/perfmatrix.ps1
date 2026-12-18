# perfmatrix.ps1 -- the one command that runs the whole performance matrix and
# writes ONE machine-readable result file.
#
#   .\scripts\measure\perfmatrix.ps1 -Set quick -Out C:\tw_perf\run.json
#   .\scripts\measure\perfmatrix.ps1 -Set full  -Reps 3 -Cold -Out C:\tw_perf\base.json
#   .\scripts\measure\perfcompare.ps1 -Base base.json -New run.json     # exit 1 on regression
#
# For every row of perf-manifest.json it runs `Trace.exe --perf-selftest`
# (open, play, reverse, seek, step, and the three play-start transitions) and,
# for video rows, `Trace.exe --scrub-selftest` (the four drag legs). Both drive
# the SHIPPING paths inside the real application; this script only launches
# them, waits, and merges what they wrote. It reads no pixels and resolves no
# window, so it cannot be voided by the tooltip or foreground traps.
#
# WHAT IT DOES NOT COVER, and which script does:
#   frame identity from the picture itself ... mp4matrix.ps1 (burn-in reader)
#   the scrub pass/fail bar ................... scrubbar.ps1
#   anything judged by a hand ................. nothing; that is owed to the owner
#
# READ BEFORE QUOTING A NUMBER FROM A RESULT FILE:
#
#  - The display is recorded in the file (`screen`). Cadence figures -- gap_ms,
#    pct_realtime, tick_late -- are only valid on the physical panel. Run
#    refresh.ps1 first; this script refuses to guess.
#  - -Cold evicts each file from the OS cache before EVERY run of it (see
#    Clear-FileCache below, and its self-check). Without it the first run of a
#    file after a reboot is cold and every later one is warm, which is the
#    "first pass reads half the warm rate" trap the EXR work recorded.
#    `cold` is stamped on the result so the two are never compared by accident.
#  - Runs are SERIALISED and nothing else may launch Trace meanwhile. A second
#    Trace process voided a full-pool sweep once already.
#  - HUD hidden is the shipping configuration and the default here. Pass
#    -Env @{TRACE_HUD='1'} to measure the harness-comparable configuration; the
#    two are different transports (the HUD costs ~2.5ms of delivery per request).
[CmdletBinding()]
param(
    [string]$Exe = '',
    [string]$Root = 'C:\Users\andre\Documents\Claude_Cowork\Trace_Testing_Assets',
    [string]$Manifest = '',
    [string]$Set = 'quick',
    [string[]]$Only = @(),          # labels; overrides -Set
    [Parameter(Mandatory = $true)][string]$Out,
    [int]$Reps = 1,
    [double]$Seconds = 6,
    [string]$Legs = '',             # passed to --perf-legs; empty = all
    [switch]$Cold,
    [switch]$NoScrub,
    [hashtable]$Env = @{},
    [string]$Note = ''
)

$ErrorActionPreference = 'Stop'
# Resolved here rather than in the param block: the script root is empty inside
# a param default when the script is started with `powershell -File` (the trap
# scrubsweep.ps1 already records).
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
# `powershell -File perfmatrix.ps1 -Only a,b` delivers ONE string "a,b", not two
# (the array-flattening trap restart.ps1 and tickstall.ps1 already record), and
# a single unmatched label would then read as "no rows". Split here so both
# invocation styles mean the same thing.
$Only = @($Only | ForEach-Object { $_ -split ',' } | ForEach-Object { $_.Trim() } | Where-Object { $_ })
if (-not $Exe) { $Exe = Join-Path $here '..\..\build\app\Release\Trace.exe' }
if (-not $Manifest) { $Manifest = Join-Path $here 'perf-manifest.json' }
$Exe = (Resolve-Path $Exe).Path

Add-Type -Namespace TracePerf -Name Native -MemberDefinition @'
[DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
public static extern IntPtr CreateFileW(string name, uint access, uint share, IntPtr sec,
                                        uint disposition, uint flags, IntPtr template);
[DllImport("kernel32.dll")] public static extern bool CloseHandle(IntPtr h);
'@

# Evict one file from the OS standby cache. Opening a file with
# FILE_FLAG_NO_BUFFERING makes the cache manager purge that file's cached pages
# when no other handle holds it; nothing is read and nothing is written. READ
# access only -- the asset pool is never modified.
function Clear-FileCache([string]$path) {
    # [uint32] casts, not hex literals: 0x80000000 is a NEGATIVE Int32 in PowerShell
    # 5.1 and the call then fails to bind, which would make -Cold a silent no-op.
    $GENERIC_READ = [uint32]2147483648; $SHARE_ALL = [uint32]7; $OPEN_EXISTING = [uint32]3
    $NO_BUFFERING = [uint32]536870912
    $h = [TracePerf.Native]::CreateFileW($path, $GENERIC_READ, $SHARE_ALL, [IntPtr]::Zero,
                                         $OPEN_EXISTING, $NO_BUFFERING, [IntPtr]::Zero)
    if ($h -ne [IntPtr]::Zero -and $h -ne [IntPtr](-1)) { [void][TracePerf.Native]::CloseHandle($h) }
}

# The files a manifest row reads: the file itself, or every sibling with the
# same extension for a sequence (its path is the first frame).
function Get-RowFiles($row, [string]$full) {
    if ($row.label -like 'seq_*') {
        $dir = Split-Path $full -Parent
        $ext = [IO.Path]::GetExtension($full)
        return @(Get-ChildItem -LiteralPath $dir -File | Where-Object { $_.Extension -eq $ext } |
                 ForEach-Object { $_.FullName })
    }
    return @($full)
}

function Get-Num([string]$text, [string]$rx) {
    if ($text -match $rx) { return [double]$Matches[1] } else { return $null }
}

# The subset of the scrub selftest's report the comparison uses. scrubsweep.ps1
# parses the whole block; these are the fields with a stable meaning across
# runs (see docs/scrub-pass-bar.md for why p2p_max and stalls are not barred).
function Read-ScrubReport([string]$text) {
    $legs = @()
    $blocks = [regex]::Split($text, '(?=-- leg \d+:)') | Where-Object { $_ -match '^-- leg \d+:' }
    foreach ($blk in $blocks) {
        $legs += [ordered]@{
            leg         = [int](Get-Num $blk '-- leg (\d+):')
            result      = $(if ($blk -match 'leg (PASS|FAIL)') { $Matches[1] } else { '?' })
            delta       = Get-Num $blk 'delta (-?\d+)'
            behind_end  = Get-Num $blk 'behind (-?\d+)/'
            behind_max  = Get-Num $blk 'behind -?\d+/(-?\d+)f'
            p2p_end_ms  = Get-Num $blk 'p2p ([\d.]+)/'
            hitch       = Get-Num $blk 'hitch (\d+)'
            release_ms  = Get-Num $blk 'release ([\d.]+)ms'
            dec_fps     = Get-Num $blk 'dec ([\d.]+) f/s'
            supply_pct  = Get-Num $blk 'supply ([\d.]+)%'
            rev_hit_pct = Get-Num $blk 'rev-hit ([\d.]+)%'
            seeks       = Get-Num $blk 'seeks (\d+)'
            ui_gap_max_ms = Get-Num $blk 'ui gap [\d.]+/([\d.]+)ms'
            kf_land     = Get-Num $blk 'kf-land (\d+)'
        }
    }
    return ,$legs
}

function Invoke-Trace([string[]]$argList, [int]$timeoutSec, [string]$stdoutFile) {
    $errFile = "$stdoutFile.err"
    $p = Start-Process -FilePath $Exe -ArgumentList $argList -PassThru `
        -RedirectStandardOutput $stdoutFile -RedirectStandardError $errFile
    $null = $p.Handle   # cache the handle or ExitCode reads empty under PS 5.1
    if (-not $p.WaitForExit($timeoutSec * 1000)) {
        try { $p.Kill() } catch {}
        return 'TIMEOUT'
    }
    return $p.ExitCode
}

if (Get-Process -Name Trace -ErrorAction SilentlyContinue) {
    throw 'A Trace process is already running. The matrix needs the machine to itself: close it and re-run.'
}

$man = Get-Content -LiteralPath $Manifest -Raw | ConvertFrom-Json
$rows = @($man.media | Where-Object {
    if ($Only.Count -gt 0) { $Only -contains $_.label } else { $_.sets -contains $Set }
})
if ($rows.Count -eq 0) { throw "No manifest rows for set '$Set' / labels '$($Only -join ',')'." }

$work = Join-Path ([IO.Path]::GetTempPath()) ("trace-perfmatrix-" + [Guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Force $work | Out-Null

# A scratch settings file, so the run neither inherits the machine (a persisted
# Loop zeroes every cadence counter on each wrap) nor edits it.
$saved = @{}
$applied = @{ TRACE_SETTINGS_FILE = (Join-Path $work 'settings.ini') }
foreach ($k in $Env.Keys) { $applied[$k] = [string]$Env[$k] }
foreach ($k in $applied.Keys) {
    $saved[$k] = [Environment]::GetEnvironmentVariable($k, 'Process')
    [Environment]::SetEnvironmentVariable($k, $applied[$k], 'Process')
}

$gitHead = ''; $gitDirty = $false
try {
    $repo = (Resolve-Path (Join-Path $here '..\..')).Path
    $gitHead = (& git -C $repo rev-parse --short HEAD 2>$null)
    $gitDirty = [bool](& git -C $repo status --porcelain --untracked-files=no 2>$null)
} catch {}

$results = New-Object System.Collections.Generic.List[object]
$started = Get-Date
try {
    $i = 0
    foreach ($row in $rows) {
        $i++
        $full = Join-Path $Root $row.path
        if (-not (Test-Path -LiteralPath $full)) {
            Write-Host ("[{0}/{1}] {2}  MISSING {3}" -f $i, $rows.Count, $row.label, $full)
            $results.Add([ordered]@{ label = $row.label; class = $row.class; path = $row.path; missing = $true; reps = @() })
            continue
        }
        $files = Get-RowFiles $row $full
        $repList = @()
        for ($r = 1; $r -le $Reps; $r++) {
            if (Test-Path $applied.TRACE_SETTINGS_FILE) { Remove-Item $applied.TRACE_SETTINGS_FILE -Force }
            if ($Cold) { foreach ($f in $files) { Clear-FileCache $f } }

            $json = Join-Path $work ("{0}_{1}.json" -f $row.label, $r)
            $argList = @("`"--perf-selftest=$full`"", "`"--perf-out=$json`"", "--perf-seconds=$Seconds")
            if ($Legs) { $argList += "--perf-legs=$Legs" }
            $sw = [Diagnostics.Stopwatch]::StartNew()
            $code = Invoke-Trace $argList 600 (Join-Path $work ("{0}_{1}.perf.txt" -f $row.label, $r))
            $rep = [ordered]@{ perf_exit = $code; perf = $null; scrub_exit = $null; scrub = $null }
            if ((Test-Path $json) -and $code -ne 'TIMEOUT') {
                $rep.perf = Get-Content -LiteralPath $json -Raw | ConvertFrom-Json
            }

            if ($row.scrub -and -not $NoScrub) {
                if ($Cold) { foreach ($f in $files) { Clear-FileCache $f } }
                $txt = Join-Path $work ("{0}_{1}.scrub.txt" -f $row.label, $r)
                $scode = Invoke-Trace @("`"--scrub-selftest=$full`"") 300 $txt
                $rep.scrub_exit = $scode
                if (Test-Path $txt) { $rep.scrub = Read-ScrubReport (Get-Content -LiteralPath $txt -Raw) }
            }
            $repList += $rep

            $play = $null; if ($rep.perf) { $play = $rep.perf.legs.play }
            Write-Host ("[{0}/{1}] {2} rep {3}  exit {4}  {5}s  play {6}% rt, handler p99 {7}ms, first present {8}ms" -f `
                $i, $rows.Count, $row.label, $r, $code, [int]$sw.Elapsed.TotalSeconds, `
                $(if ($play) { $play.pct_realtime } else { '-' }), `
                $(if ($play -and $play.handler_ms) { $play.handler_ms.p99 } else { '-' }), `
                $(if ($play) { $play.first_present_ms } else { '-' }))
        }
        $results.Add([ordered]@{ label = $row.label; class = $row.class; path = $row.path; reps = $repList })
    }
} finally {
    foreach ($k in $saved.Keys) { [Environment]::SetEnvironmentVariable($k, $saved[$k], 'Process') }
}

$first = $results | Where-Object { $_.reps.Count -gt 0 -and $_.reps[0].perf } | Select-Object -First 1
$doc = [ordered]@{
    schema     = 1
    tool       = 'trace-perfmatrix'
    created    = $started.ToString('s')
    minutes    = [math]::Round(((Get-Date) - $started).TotalMinutes, 1)
    exe        = $Exe
    exe_sha256 = (Get-FileHash -LiteralPath $Exe -Algorithm SHA256).Hash
    git_head   = "$gitHead"
    git_dirty  = $gitDirty
    set        = $(if ($Only.Count -gt 0) { 'only:' + ($Only -join ',') } else { $Set })
    reps       = $Reps
    seconds    = $Seconds
    cold       = [bool]$Cold
    env        = $Env
    note       = $Note
    screen     = $(if ($first) { $first.reps[0].perf.screen } else { $null })
    results    = $results
}
$outDir = Split-Path -Parent $Out
if ($outDir -and -not (Test-Path $outDir)) { New-Item -ItemType Directory -Force $outDir | Out-Null }
$doc | ConvertTo-Json -Depth 24 | Set-Content -LiteralPath $Out -Encoding utf8
Write-Host ("wrote {0}  ({1} rows x {2} reps, {3} min; raw reports in {4})" -f $Out, $results.Count, $Reps, $doc.minutes, $work)
if ($doc.screen) {
    Write-Host ("display: {0}x{1} @ {2}Hz -- cadence figures are valid only on the physical panel" -f `
        $doc.screen.w, $doc.screen.h, $doc.screen.hz)
}
