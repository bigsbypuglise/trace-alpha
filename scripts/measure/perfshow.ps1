# perfshow.ps1 -- print one perfmatrix.ps1 result file as tables a person can read.
#
#   .\scripts\measure\perfshow.ps1 -In C:\tw_perf\base.json
#   .\scripts\measure\perfshow.ps1 -In C:\tw_perf\base.json -Table transitions
#
# With several reps each cell is the MEDIAN, and `spread` columns are max-min
# across the reps -- the run-to-run variance, which is the thing the
# performance initiative was opened about. A value of -1 means "timed out".
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$In,
    [ValidateSet('all', 'play', 'transitions', 'seek', 'reverse', 'scrub', 'open', 'memory')]
    [string]$Table = 'all'
)
$ErrorActionPreference = 'Stop'
$doc = Get-Content -LiteralPath $In -Raw | ConvertFrom-Json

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
function Stat($result, [string]$path, [switch]$Spread) {
    $vals = @()
    foreach ($rep in @($result.reps)) {
        if (-not $rep.perf) { continue }
        $v = Get-Path $rep.perf.legs $path
        if ($null -ne $v -and "$v" -ne '') { $vals += [double]$v }
    }
    if ($vals.Count -eq 0) { return '' }
    if ($Spread) {
        return [math]::Round((($vals | Measure-Object -Maximum).Maximum - ($vals | Measure-Object -Minimum).Minimum), 1)
    }
    $s = $vals | Sort-Object
    $m = [int][math]::Floor($s.Count / 2)
    $med = if ($s.Count % 2 -eq 1) { $s[$m] } else { ($s[$m - 1] + $s[$m]) / 2.0 }
    return [math]::Round($med, 1)
}
function ScrubStat($result, [int]$leg, [string]$field) {
    $vals = @()
    foreach ($rep in @($result.reps)) {
        foreach ($sl in @($rep.scrub)) { if ($sl -and $sl.leg -eq $leg -and $null -ne $sl.$field) { $vals += [double]$sl.$field } }
    }
    if ($vals.Count -eq 0) { return '' }
    $s = $vals | Sort-Object
    return [math]::Round($s[[int][math]::Floor($s.Count / 2)], 1)
}
function Show($title, $rows) {
    Write-Host ''
    Write-Host "== $title =="
    $rows | Format-Table -AutoSize | Out-String -Width 260 | Write-Host
}

Write-Host ("{0}  created {1}  set {2}  reps {3}  cold={4}  git {5}{6}" -f `
    $In, $doc.created, $doc.set, $doc.reps, $doc.cold, $doc.git_head, $(if ($doc.git_dirty) { ' (dirty)' } else { '' }))
if ($doc.screen) { Write-Host ("display {0}x{1} @ {2}Hz dpr {3}" -f $doc.screen.w, $doc.screen.h, $doc.screen.hz, $doc.screen.dpr) }
$res = @($doc.results | Where-Object { -not $_.missing })

if ($Table -in 'all', 'play') {
    Show 'forward playback (play leg: open, press Play at frame 0)' ($res | ForEach-Object {
        [pscustomobject]@{
            file = $_.label; class = $_.class
            'rt%' = Stat $_ 'play.pct_realtime'; 'rt spread' = Stat $_ 'play.pct_realtime' -Spread
            'media%' = Stat $_ 'play.pct_media'
            drop = Stat $_ 'play.drop_frames'; skip = Stat $_ 'play.seq_skip_frames'
            arep = Stat $_ 'play.audio_rep'; askip = Stat $_ 'play.audio_skip'
            late = Stat $_ 'play.tick_late'
            'h p50' = Stat $_ 'play.handler_ms.p50'; 'h p95' = Stat $_ 'play.handler_ms.p95'
            'h p99' = Stat $_ 'play.handler_ms.p99'; 'h max' = Stat $_ 'play.handler_ms.max'
            'gap p99' = Stat $_ 'play.gap_ms.p99'; 'gap max' = Stat $_ 'play.gap_ms.max'
            'long' = Stat $_ 'play.gap_long'; budget = Stat $_ 'play.budget_ms'
        }
    })
}
if ($Table -in 'all', 'transitions') {
    Show 'play-start transitions: ms from the action to the first presented frame, and the first tick''s handler' ($res | ForEach-Object {
        [pscustomobject]@{
            file = $_.label
            'play first' = Stat $_ 'play.first_present_ms'; 'spread' = Stat $_ 'play.first_present_ms' -Spread
            'play call' = Stat $_ 'play.start_call_ms'; 'play g1s' = Stat $_ 'play.gap_first_second_max_ms'
            'seekplay first' = Stat $_ 'seekplay.first_present_ms'; 'sp h1' = Stat $_ 'seekplay.handler_first_ms'
            'sp drop' = Stat $_ 'seekplay.drop_frames'
            'stepback first' = Stat $_ 'stepbackplay.first_present_ms'; 'sb h1' = Stat $_ 'stepbackplay.handler_first_ms'
            'sb drop' = Stat $_ 'stepbackplay.drop_frames'; 'sb g1s' = Stat $_ 'stepbackplay.gap_first_second_max_ms'
            'scrubplay first' = Stat $_ 'scrubplay.first_present_ms'; 'sc drop' = Stat $_ 'scrubplay.drop_frames'
            'sc g1s' = Stat $_ 'scrubplay.gap_first_second_max_ms'
        }
    })
}
if ($Table -in 'all', 'seek') {
    Show 'seek (12 timeline clicks) and step (12 forward, 12 back): ms from the action to the frame on screen' ($res | ForEach-Object {
        [pscustomobject]@{
            file = $_.label
            'seek p50' = Stat $_ 'seek.latency_ms.p50'; 'seek p95' = Stat $_ 'seek.latency_ms.p95'
            'seek max' = Stat $_ 'seek.latency_ms.max'; 'seek ui max' = Stat $_ 'seek.ui_block_ms.max'
            'mism' = Stat $_ 'seek.mismatches'
            'step+ p50' = Stat $_ 'step.forward_latency_ms.p50'; 'step+ max' = Stat $_ 'step.forward_latency_ms.max'
            'step- p50' = Stat $_ 'step.backward_latency_ms.p50'; 'step- max' = Stat $_ 'step.backward_latency_ms.max'
            'step ui max' = Stat $_ 'step.backward_ui_block_ms.max'; 'step mism' = Stat $_ 'step.mismatches'
        }
    })
}
if ($Table -in 'all', 'reverse') {
    Show 'reverse 1x (J)' ($res | ForEach-Object {
        [pscustomobject]@{
            file = $_.label
            'rt%' = Stat $_ 'reverse.pct_realtime'; 'spread' = Stat $_ 'reverse.pct_realtime' -Spread
            first = Stat $_ 'reverse.first_present_ms'
            starve = Stat $_ 'reverse.shuttle_starve'; skip = Stat $_ 'reverse.seq_skip_frames'
            'h p99' = Stat $_ 'reverse.handler_ms.p99'; 'h max' = Stat $_ 'reverse.handler_ms.max'
            'gap p99' = Stat $_ 'reverse.gap_ms.p99'; 'gap max' = Stat $_ 'reverse.gap_ms.max'
        }
    })
}
if ($Table -in 'all', 'scrub') {
    Show 'scrub selftest (leg 1 forward sweep, 2 reversals, 3 slow drag, 4 rapid back-and-forth)' ($res | Where-Object { $_.reps.Count -gt 0 -and $_.reps[0].scrub } | ForEach-Object {
        $r = $_
        $o = [ordered]@{ file = $r.label }
        foreach ($leg in 1..4) {
            $o["L$leg behind"] = ScrubStat $r $leg 'behind_end'
            $o["L$leg p2p"] = ScrubStat $r $leg 'p2p_end_ms'
            $o["L$leg hitch"] = ScrubStat $r $leg 'hitch'
            $o["L$leg delta"] = ScrubStat $r $leg 'delta'
        }
        [pscustomobject]$o
    })
}
if ($Table -in 'all', 'open') {
    Show 'open: ms from openPath to the first paint (cold = first open of the process)' ($res | ForEach-Object {
        $r = $_; $cold = @(); $warm = @()
        foreach ($rep in @($r.reps)) {
            if (-not $rep.perf) { continue }
            $o = @($rep.perf.legs.open.opens)
            if ($o.Count -ge 1) { $cold += [double]$o[0].first_paint_ms }
            if ($o.Count -ge 2) { $warm += @($o | Select-Object -Skip 1 | ForEach-Object { [double]$_.first_paint_ms }) }
        }
        [pscustomobject]@{
            file = $r.label
            'first open' = $(if ($cold) { [math]::Round((($cold | Sort-Object)[[int][math]::Floor($cold.Count / 2)]), 1) } else { '' })
            'first spread' = $(if ($cold.Count -gt 1) { [math]::Round((($cold | Measure-Object -Maximum).Maximum - ($cold | Measure-Object -Minimum).Minimum), 1) } else { '' })
            'later opens' = $(if ($warm) { [math]::Round((($warm | Sort-Object)[[int][math]::Floor($warm.Count / 2)]), 1) } else { '' })
        }
    })
}
if ($Table -in 'all', 'memory') {
    Show 'process during the play leg' ($res | ForEach-Object {
        [pscustomobject]@{
            file = $_.label
            'cpu cores' = Stat $_ 'play.proc.cpu_cores'
            'working set MB' = Stat $_ 'play.proc.working_set_mb'
            'peak WS MB' = Stat $_ 'play.proc.peak_working_set_mb'
            'private MB' = Stat $_ 'play.proc.private_mb'
            'vram MB' = Stat $_ 'play.proc.vram_mb'
            'rev cpu' = Stat $_ 'reverse.proc.cpu_cores'
        }
    })
}
