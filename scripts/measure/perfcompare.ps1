# perfcompare.ps1 -- diff two perfmatrix.ps1 result files; exit 1 on regression.
#
#   .\scripts\measure\perfcompare.ps1 -Base C:\tw_perf\base.json -New C:\tw_perf\run.json
#   .\scripts\measure\perfcompare.ps1 -Base a.json -New b.json -Show all -Csv diff.csv
#
# Exit 0: no metric regressed beyond its tolerance and no hard check failed.
# Exit 1: at least one did, or a file in the base is missing from the new run.
# Exit 2: the two files cannot be compared at all (unreadable, or one is cold
#         and the other warm, or taken on different displays) -- that is a
#         statement about the inputs, not a verdict on the build, so it is a
#         different code. -Force compares them anyway and says so.
#
# HOW A VERDICT IS REACHED, because a bar on a noisy metric produces flaky
# failures and this project has recorded that mistake (docs/scrub-pass-bar.md):
#
#  - Each metric has a DIRECTION (lower or higher is better), an ABSOLUTE
#    tolerance and a RELATIVE one. A change is a regression only when it is
#    worse than the base by more than max(abs, rel x base, base spread).
#  - `base spread` is max-min across the base file's own reps. A base taken
#    with -Reps 3 therefore carries its own noise floor, and a metric that
#    moves less than the base moved against itself is never called. Take the
#    base with at least 3 reps for that reason; with 1 rep only the fixed
#    tolerances protect you, and the script says so.
#  - With several reps the MEDIAN is compared, not the best or the mean.
#  - HARD checks are not relative to anything: a seek that showed the wrong
#    frame, a step that did not return to its origin, a scrub release with
#    delta != 0 and a run that did not resume are failures whatever the base
#    did. Exactness is the contract, not a tuned value.
#  - -TolScale widens every relative and absolute tolerance by a factor, for a
#    comparison across machines or displays where the fixed ones are too tight.
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$Base,
    [Parameter(Mandatory = $true)][string]$New,
    [ValidateSet('changes', 'regressions', 'all')][string]$Show = 'changes',
    [double]$TolScale = 1.0,
    [string]$Csv = '',
    [switch]$Force,
    # Compare only the files BOTH results contain. Without it a file in the base
    # that the new run lacks is a failure, which is right for a regression gate
    # and wrong for an A/B taken on a handful of files against a full baseline.
    # The verdict line says how many base files were left out, so a subset
    # cannot pass for the whole matrix.
    [switch]$Subset
)

$ErrorActionPreference = 'Stop'

function Read-Result([string]$path) {
    try { return Get-Content -LiteralPath $path -Raw | ConvertFrom-Json }
    catch { Write-Host "cannot read $path : $_"; exit 2 }
}
$b = Read-Result $Base
$n = Read-Result $New

# name, direction, abs tolerance, rel tolerance.  direction: lower | higher
$specs = @(
    # The first open of a process pays the app's own cold start (shader
    # creation, font load) on top of the file. Two runs of ONE binary on the 4K
    # H.264 clip read 241 and 471ms, so the bar is wide on purpose: it catches a
    # cold open that doubled and stays quiet about the noise.
    @('open.first_paint_cold_ms',        'lower', 250.0, 1.00),
    @('open.first_paint_warm_ms',        'lower',  20.0, 0.20),
    @('play.pct_realtime',               'higher',  1.0, 0.0),
    @('play.pct_media',                  'higher',  1.5, 0.0),
    @('play.drop_frames',                'lower',   1.0, 0.25),
    @('play.seq_skip_frames',            'lower',   2.0, 0.10),
    @('play.audio_skip',                 'lower',   1.0, 0.0),
    @('play.tick_late',                  'lower',   1.0, 0.25),
    @('play.tick_stall',                 'lower',   0.0, 0.0),
    @('play.gap_long',                   'lower',   1.0, 0.25),
    @('play.first_present_ms',           'lower',  10.0, 0.25),
    # Dominated by the audio device's own priming wait, which spans 12-30ms run
    # to run on one binary.
    @('play.start_call_ms',              'lower',  20.0, 0.50),
    @('play.handler_first_ms',           'lower',   3.0, 0.30),
    @('play.handler_ms.p50',             'lower',   0.5, 0.20),
    @('play.handler_ms.p95',             'lower',   0.7, 0.20),
    @('play.handler_ms.p99',             'lower',   1.0, 0.25),
    @('play.handler_ms.max',             'lower',   3.0, 0.35),
    @('play.gap_ms.p95',                 'lower',   1.5, 0.10),
    @('play.gap_ms.p99',                 'lower',   2.0, 0.15),
    @('play.gap_ms.max',                 'lower',   4.0, 0.25),
    @('play.gap_first_second_max_ms',    'lower',   4.0, 0.25),
    @('play.proc.cpu_cores',             'lower',  0.15, 0.20),
    @('play.proc.peak_working_set_mb',   'lower',  64.0, 0.10),
    @('play.proc.vram_mb',               'lower',  32.0, 0.15),
    @('reverse.pct_realtime',            'higher',  1.5, 0.0),
    @('reverse.first_present_ms',        'lower',  10.0, 0.25),
    @('reverse.shuttle_starve',          'lower',   1.0, 0.25),
    @('reverse.seq_skip_frames',         'lower',   2.0, 0.10),
    @('reverse.handler_ms.p99',          'lower',   1.0, 0.25),
    @('reverse.gap_ms.p99',              'lower',   2.0, 0.15),
    @('reverse.gap_ms.max',              'lower',   4.0, 0.25),
    @('seek.latency_ms.p50',             'lower',   8.0, 0.25),
    @('seek.latency_ms.p95',             'lower',  12.0, 0.25),
    @('seek.latency_ms.max',             'lower',  15.0, 0.30),
    @('seek.ui_block_ms.max',            'lower',   2.0, 0.50),
    @('step.forward_latency_ms.p50',     'lower',   2.0, 0.30),
    @('step.forward_latency_ms.max',     'lower',   6.0, 0.40),
    @('step.backward_latency_ms.p50',    'lower',   2.0, 0.30),
    @('step.backward_latency_ms.max',    'lower',  10.0, 0.40),
    @('step.forward_ui_block_ms.max',    'lower',   2.0, 0.50),
    @('step.backward_ui_block_ms.max',   'lower',   2.0, 0.50),
    @('seekplay.first_present_ms',       'lower',  10.0, 0.25),
    @('seekplay.handler_first_ms',       'lower',   3.0, 0.30),
    @('seekplay.drop_frames',            'lower',   1.0, 0.25),
    @('seekplay.audio_skip',             'lower',   1.0, 0.0),
    @('seekplay.gap_first_second_max_ms','lower',   4.0, 0.25),
    @('stepbackplay.first_present_ms',   'lower',  10.0, 0.25),
    @('stepbackplay.handler_first_ms',   'lower',   3.0, 0.30),
    @('stepbackplay.drop_frames',        'lower',   1.0, 0.25),
    @('stepbackplay.audio_skip',         'lower',   1.0, 0.0),
    @('stepbackplay.gap_first_second_max_ms','lower', 4.0, 0.25),
    @('scrubplay.first_present_ms',      'lower',  10.0, 0.25),
    @('scrubplay.drop_frames',           'lower',   1.0, 0.25),
    @('scrubplay.audio_skip',            'lower',   1.0, 0.0),
    @('scrubplay.gap_first_second_max_ms','lower',  4.0, 0.25)
)
foreach ($leg in 1..4) {
    $specs += ,@("scrub$leg.behind_end",  'lower',  2.0, 0.25)
    $specs += ,@("scrub$leg.p2p_end_ms",  'lower', 15.0, 0.25)
    $specs += ,@("scrub$leg.hitch",       'lower',  1.0, 0.50)
    $specs += ,@("scrub$leg.release_ms",  'lower', 10.0, 0.30)
    $specs += ,@("scrub$leg.ui_gap_max_ms",'lower', 8.0, 0.50)
}

function Get-Path($obj, [string]$path) {
    $cur = $obj
    foreach ($part in $path.Split('.')) {
        if ($null -eq $cur) { return $null }
        $prop = $cur.PSObject.Properties[$part]
        if ($null -eq $prop) { return $null }
        $cur = $prop.Value
    }
    return $cur
}

function Median([double[]]$v) {
    if ($v.Count -eq 0) { return $null }
    $s = $v | Sort-Object
    $m = [int][math]::Floor($s.Count / 2)
    if ($s.Count % 2 -eq 1) { return [double]$s[$m] }
    return ([double]$s[$m - 1] + [double]$s[$m]) / 2.0
}

# One rep -> { metric name -> number }, plus a list of hard-check failures.
function Flatten-Rep($rep) {
    $m = @{}
    $hard = @()
    $legs = $null
    if ($rep.perf) { $legs = $rep.perf.legs }
    if ($null -eq $legs) {
        $hard += "perf selftest produced no result (exit $($rep.perf_exit))"
    } else {
        $opens = @($legs.open.opens)
        if ($opens.Count -ge 1 -and $null -ne $opens[0].first_paint_ms) {
            $m['open.first_paint_cold_ms'] = [double]$opens[0].first_paint_ms
        }
        if ($opens.Count -ge 2) {
            $warm = Median ([double[]]@($opens | Select-Object -Skip 1 | ForEach-Object { $_.first_paint_ms }))
            if ($null -ne $warm) { $m['open.first_paint_warm_ms'] = $warm }
        }
        foreach ($spec in $specs) {
            $name = $spec[0]
            if ($name.StartsWith('open.') -or $name.StartsWith('scrub')) { continue }
            $v = Get-Path $legs $name
            if ($null -ne $v -and "$v" -ne '') { $m[$name] = [double]$v }
        }
        foreach ($leg in 'play', 'reverse', 'seekplay', 'stepbackplay', 'scrubplay') {
            $l = Get-Path $legs $leg
            if ($null -eq $l -or $l.skipped) { continue }
            if ($null -ne $l.first_present_ms -and [double]$l.first_present_ms -lt 0) {
                $hard += "$leg never presented a frame"
            }
        }
        if ($legs.seek -and -not $legs.seek.skipped) {
            if ([int]$legs.seek.mismatches -ne 0) { $hard += "seek showed the wrong frame x$($legs.seek.mismatches)" }
            if ([int]$legs.seek.timeouts -ne 0)   { $hard += "seek timed out x$($legs.seek.timeouts)" }
        }
        if ($legs.step -and -not $legs.step.skipped) {
            if ([int]$legs.step.mismatches -ne 0) { $hard += "step showed the wrong frame x$($legs.step.mismatches)" }
            if ([int]$legs.step.timeouts -ne 0)   { $hard += "step timed out x$($legs.step.timeouts)" }
            if (-not $legs.step.returned_to_origin) { $hard += 'step +12/-12 did not return to its origin' }
        }
        if ($legs.scrubplay -and -not $legs.scrubplay.skipped -and $legs.scrubplay.resumed -eq $false) {
            $hard += 'scrubplay: playback did not resume after the release'
        }
    }
    if ($rep.scrub) {
        foreach ($sl in @($rep.scrub)) {
            $k = "scrub$($sl.leg)"
            # A LEG THE DECODER CANNOT FOLLOW AT ALL HAS NO STABLE END STATE.
            # Leg 4 throws the pointer every 150ms; on a file whose every
            # backward step is a 300ms walk from the head of a single GOP the
            # decoder presents four frames in the whole leg (supply ~3%), and
            # how late the last one lands is decided by which walk happened to
            # be in flight when the hand stopped. Measured on ONE binary: five
            # runs read 9-16ms; the same binary with 12 decode threads read 0
            # five times; a build whose walks were 7% faster read ~320 four
            # times in five. That is a phase, not a property, and a bar on it
            # fails correct builds. The end-lag and hitch figures of a leg are
            # therefore compared only when that leg's supply was at least 25%.
            $starved = ($null -ne $sl.supply_pct) -and ([double]$sl.supply_pct -lt 25.0)
            foreach ($f in 'behind_end', 'p2p_end_ms', 'hitch', 'release_ms', 'ui_gap_max_ms') {
                $v = $sl.$f
                if ($null -eq $v) { continue }
                if ($starved -and $f -in 'p2p_end_ms', 'hitch', 'behind_end') { continue }
                $m["$k.$f"] = [double]$v
            }
            if ($sl.result -ne 'PASS') { $hard += "$k leg $($sl.result)" }
            if ($null -ne $sl.delta -and [double]$sl.delta -ne 0) { $hard += "$k release delta $($sl.delta)" }
        }
    }
    return @{ metrics = $m; hard = $hard }
}

function Summarise($result) {
    $per = @{}
    $hard = @()
    foreach ($rep in @($result.reps)) {
        $f = Flatten-Rep $rep
        $hard += $f.hard
        foreach ($k in $f.metrics.Keys) {
            if (-not $per.ContainsKey($k)) { $per[$k] = New-Object System.Collections.Generic.List[double] }
            $per[$k].Add($f.metrics[$k])
        }
    }
    $out = @{}
    foreach ($k in $per.Keys) {
        $vals = [double[]]$per[$k].ToArray()
        $out[$k] = @{ median = (Median $vals); spread = (($vals | Measure-Object -Maximum).Maximum - ($vals | Measure-Object -Minimum).Minimum); n = $vals.Count }
    }
    return @{ metrics = $out; hard = @($hard | Select-Object -Unique) }
}

# ---- are the two files comparable at all? -------------------------------
$incomparable = @()
if ([bool]$b.cold -ne [bool]$n.cold) { $incomparable += "base cold=$($b.cold) but new cold=$($n.cold)" }
if ($b.screen -and $n.screen) {
    if ($b.screen.w -ne $n.screen.w -or $b.screen.h -ne $n.screen.h -or
        [math]::Abs([double]$b.screen.hz - [double]$n.screen.hz) -gt 1.0) {
        $incomparable += ("display differs: base {0}x{1}@{2} vs new {3}x{4}@{5}" -f `
            $b.screen.w, $b.screen.h, $b.screen.hz, $n.screen.w, $n.screen.h, $n.screen.hz)
    }
}
if ([double]$b.seconds -ne [double]$n.seconds) { $incomparable += "play window differs: $($b.seconds)s vs $($n.seconds)s" }

Write-Host ("base: {0}  ({1}, {2} reps, cold={3}, git {4})" -f $Base, $b.created, $b.reps, $b.cold, $b.git_head)
Write-Host ("new : {0}  ({1}, {2} reps, cold={3}, git {4})" -f $New, $n.created, $n.reps, $n.cold, $n.git_head)
if ($incomparable.Count -gt 0) {
    foreach ($w in $incomparable) { Write-Host "NOT COMPARABLE: $w" }
    if (-not $Force) { Write-Host 'refusing to compare (use -Force to compare anyway).'; exit 2 }
    Write-Host '-Force: comparing anyway. The verdict below is about the inputs as much as the build.'
}
if ([int]$b.reps -lt 3) {
    Write-Host ("note: the base has {0} rep(s), so it carries no noise floor of its own; only the fixed tolerances apply." -f $b.reps)
}

$newByLabel = @{}
foreach ($r in @($n.results)) { $newByLabel[$r.label] = $r }

$rowsOut = New-Object System.Collections.Generic.List[object]
$regressions = 0; $improvements = 0; $hardFails = 0; $missing = 0; $compared = 0
$skippedBase = 0

foreach ($br in @($b.results)) {
    if ($br.missing) { continue }
    if (-not $newByLabel.ContainsKey($br.label)) {
        if ($Subset) { $skippedBase++; continue }
        $missing++
        $rowsOut.Add([pscustomobject]@{ label = $br.label; metric = '(file)'; base = ''; new = ''; change = ''; verdict = 'MISSING' })
        continue
    }
    $bs = Summarise $br
    $ns = Summarise $newByLabel[$br.label]
    foreach ($h in $ns.hard) {
        $hardFails++
        $rowsOut.Add([pscustomobject]@{ label = $br.label; metric = '(hard)'; base = $(if ($bs.hard -contains $h) { 'also in base' } else { 'clean' }); new = $h; change = ''; verdict = 'HARD FAIL' })
    }
    foreach ($spec in $specs) {
        $name = $spec[0]; $dir = $spec[1]
        if (-not $bs.metrics.ContainsKey($name) -or -not $ns.metrics.ContainsKey($name)) { continue }
        $bv = [double]$bs.metrics[$name].median
        $nv = [double]$ns.metrics[$name].median
        $tol = [math]::Max([math]::Max([double]$spec[2] * $TolScale, [double]$spec[3] * $TolScale * [math]::Abs($bv)),
                           [double]$bs.metrics[$name].spread)
        $worse = if ($dir -eq 'lower') { $nv - $bv } else { $bv - $nv }
        $verdict = 'same'
        if ($worse -gt $tol) { $verdict = 'REGRESSION'; $regressions++ }
        elseif (-$worse -gt $tol) { $verdict = 'improved'; $improvements++ }
        $compared++
        $pct = if ([math]::Abs($bv) -gt 1e-9) { '{0:+0.0;-0.0}%' -f (100.0 * ($nv - $bv) / [math]::Abs($bv)) } else { '' }
        $rowsOut.Add([pscustomobject]@{
            label = $br.label; metric = $name
            base = [math]::Round($bv, 3); new = [math]::Round($nv, 3)
            change = $pct; tol = [math]::Round($tol, 3); verdict = $verdict
        })
    }
}

$shown = switch ($Show) {
    'all'         { $rowsOut }
    'regressions' { $rowsOut | Where-Object { $_.verdict -in 'REGRESSION', 'HARD FAIL', 'MISSING' } }
    default       { $rowsOut | Where-Object { $_.verdict -ne 'same' } }
}
if ($shown) {
    $shown | Sort-Object @{ Expression = { switch ($_.verdict) { 'HARD FAIL' { 0 } 'MISSING' { 1 } 'REGRESSION' { 2 } 'improved' { 3 } default { 4 } } } }, label, metric |
        Format-Table label, metric, base, new, change, tol, verdict -AutoSize | Out-String -Width 220 | Write-Host
}
if ($Csv) { $rowsOut | Export-Csv -LiteralPath $Csv -NoTypeInformation }

Write-Host ("compared {0} metric values over {1} files: {2} regressed, {3} improved, {4} hard failures, {5} files missing" -f `
    $compared, @($b.results).Count, $regressions, $improvements, $hardFails, $missing)
if ($Subset) {
    Write-Host ("SUBSET comparison: {0} of the base's {1} files are not in the new result and were NOT compared." -f `
        $skippedBase, @($b.results).Count)
}
if ($compared -eq 0) {
    # A comparison that compared nothing finds no regressions. That is this
    # project's "0 of 0" failure, and it must not read as a pass.
    Write-Host 'VERDICT: FAIL -- nothing was compared (no metric present in both files).'
    exit 1
}
if ($regressions -gt 0 -or $hardFails -gt 0 -or $missing -gt 0) {
    Write-Host 'VERDICT: FAIL'
    exit 1
}
Write-Host 'VERDICT: PASS'
exit 0
