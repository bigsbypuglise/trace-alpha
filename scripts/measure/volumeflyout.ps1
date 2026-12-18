# The vertical volume flyout (design option 1a, 2026-12-18).
#
#   .\scripts\measure\volumeflyout.ps1                       # the flyout, d3d11, empty state
#   .\scripts\measure\volumeflyout.ps1 -ExtraEnv TRACE_RENDERER=cpu
#   .\scripts\measure\volumeflyout.ps1 -Mode inline          # TRACE_VOLUME_FLYOUT=0, the rollback
#   .\scripts\measure\volumeflyout.ps1 -Clip <file>          # over a picture instead
#
# -Mode on      Every behaviour the package's README states, each read from
#               pixels rather than assumed:
#                 hover opens the panel above the speaker, where the spec puts it
#                 the panel at 65% matches the designer's own reference render
#                 Escape closes it with the pointer still on the button
#                 the wheel changes the level WITHOUT opening it
#                 a drag to the bottom reads as muted; the speaker click restores
#                 a click outside closes it
#                 it closes by itself ~1.5s after the pointer leaves, not before
#                 the speaker shows the low glyph at 50% and below
# -Mode inline  The rollback. Hovering the speaker must draw NO panel above it
#               and must slide the inline slider out beside it instead.
#
# THE EMPTY STATE IS THE DEFAULT ON PURPOSE. With no media the stage is black,
# so (a) the panel's translucent fill composites over a known colour and can be
# compared with the reference, and (b) a cross-backend diff of the captures
# sees the flyout rather than the video's own backend difference -- the rule
# step 5 recorded for the strip. TRACE_MARK_ANIM=0 holds the empty mark still.
#
# Geometry is the design's, in logical px from the client's bottom-left (this
# box runs dpr 1; the script refuses anything else rather than aim wrong):
#   strip 56 tall; speaker centre x = 14+36+2+40+2+36+2+18 = 150, y = bottom-28
#   panel 38 x 118, x 131..169, bottom edge 10 above the strip
#   track x 148..152, panel top +34 .. +105 (71 px); level L puts the thumb's
#   centre at track bottom - 0.71*L
#
# It starts its own Trace and stops only that process.
param(
    [ValidateSet("on", "inline")] [string]$Mode = "on",
    [string]$Clip = "",
    [string]$Exe = "",
    [string]$OutDir = (Join-Path $env:TEMP "trace_volumeflyout"),
    [string[]]$ExtraEnv = @()
)
$ErrorActionPreference = 'Continue'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
. (Join-Path $here "tracewindow.ps1")
if (-not $Exe) { $Exe = Join-Path $here "..\..\build\app\Release\Trace.exe" }
$Exe = (Resolve-Path $Exe).Path
$ExtraEnv = @($ExtraEnv | ForEach-Object { $_ -split ',' } | Where-Object { $_ })
New-Item -ItemType Directory -Force $OutDir | Out-Null
Add-Type -AssemblyName System.Drawing

if (-not ("FlyWin" -as [type])) {
Add-Type @"
using System;
using System.Runtime.InteropServices;
public class FlyWin {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [StructLayout(LayoutKind.Sequential)] public struct PT { public int X, Y; }
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref PT p);
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint flags, int dx, int dy, int data, UIntPtr extra);
  [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr h);
  public const uint WHEEL = 0x0800; public const uint LDOWN = 0x0002; public const uint LUP = 0x0004;
}
"@
}

# A scratch settings file: volume is persisted, so without one a run would
# write its last level into the machine's real settings and start from the
# previous run's.
$scratchIni = Join-Path $env:TEMP "volumeflyout-scratch.ini"
if (Test-Path $scratchIni) { Remove-Item $scratchIni -Force }
$envs = @("TRACE_HUD=0", "TRACE_MARK_ANIM=0", "TRACE_SETTINGS_FILE=$scratchIni")
if ($Mode -eq "inline") { $envs += "TRACE_VOLUME_FLYOUT=0" }
$envs += $ExtraEnv

$applied = @()
foreach ($pair in $envs) {
    $i = $pair.IndexOf('=')
    if ($i -lt 1) { continue }
    $n = $pair.Substring(0, $i); $v = $pair.Substring($i + 1)
    [Environment]::SetEnvironmentVariable($n, $v, 'Process'); $applied += $n
}
Move-CursorClear
$argList = @()
if ($Clip) { $argList = @('"' + $Clip + '"') }
$proc = if ($argList.Count) { Start-Process -FilePath $Exe -ArgumentList $argList -PassThru }
        else { Start-Process -FilePath $Exe -PassThru }
foreach ($n in $applied) { [Environment]::SetEnvironmentVariable($n, $null, 'Process') }
Start-Sleep -Seconds 4

function Stop-Mine { if ($proc -and -not $proc.HasExited) { Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue } }

$hwnd = Resolve-TraceWindow
if ($hwnd -eq [IntPtr]::Zero) { Write-Output "FLYOUT: no window"; Stop-Mine; exit 1 }
if (-not (Focus-TraceWindow -Handle $hwnd)) { Write-Output "FLYOUT: HARNESS - foreground denied"; Stop-Mine; exit 2 }
$dpi = [FlyWin]::GetDpiForWindow($hwnd)
if ($dpi -ne 96) { Write-Output "FLYOUT: HARNESS - window is at $dpi dpi; this script's geometry is for 96"; Stop-Mine; exit 2 }

$cr = New-Object FlyWin+RECT
[FlyWin]::GetClientRect($hwnd, [ref]$cr) | Out-Null
$o = New-Object FlyWin+PT; $o.X = 0; $o.Y = 0
[FlyWin]::ClientToScreen($hwnd, [ref]$o) | Out-Null
$w = $cr.R - $cr.L; $h = $cr.B - $cr.T
$L = $o.X; $T = $o.Y; $B = $o.Y + $h

# Everything below is in CLIENT pixels; +$L / +$T converts to screen.
$muteX = 150; $muteY = $h - 28
$panel = @{ X = 131; Y = $h - 56 - 10 - 118; W = 38; H = 118 }
$trackTop = $panel.Y + 34; $trackBottom = $panel.Y + 105
$trackX = 150

function Shot([string]$name) {
    $bmp = New-Object System.Drawing.Bitmap $w, $h
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($L, $T, 0, 0, $bmp.Size)
    $g.Dispose()
    $bmp.Save((Join-Path $OutDir "$name.png"))
    $bmp.Dispose()
}
function Load([string]$name) { return [System.Drawing.Bitmap]::FromFile((Join-Path $OutDir "$name.png")) }
function MoveTo([int]$x, [int]$y, [int]$ms = 250) {
    # Two points: a move that does not move is filtered as synthetic.
    [FlyWin]::SetCursorPos($L + $x - 3, $T + $y - 2) | Out-Null; Start-Sleep -Milliseconds 40
    [FlyWin]::SetCursorPos($L + $x, $T + $y) | Out-Null; Start-Sleep -Milliseconds $ms
}
function Click { [FlyWin]::mouse_event([FlyWin]::LDOWN, 0, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 60
                 [FlyWin]::mouse_event([FlyWin]::LUP, 0, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 300 }
function Wheel([int]$notches) {
    $d = if ($notches -lt 0) { -120 } else { 120 }
    for ($i = 0; $i -lt [Math]::Abs($notches); $i++) {
        [FlyWin]::mouse_event([FlyWin]::WHEEL, 0, 0, $d, [UIntPtr]::Zero); Start-Sleep -Milliseconds 110
    }
    Start-Sleep -Milliseconds 250
}

# Pixels in a rect that differ between two captures by more than `tol`.
function RectDelta([string]$a, [string]$b, [int]$x, [int]$y, [int]$rw, [int]$rh, [int]$tol = 10) {
    $ba = Load $a; $bb = Load $b; $n = 0
    for ($yy = $y; $yy -lt $y + $rh; $yy++) {
        for ($xx = $x; $xx -lt $x + $rw; $xx++) {
            $ca = $ba.GetPixel($xx, $yy); $cb = $bb.GetPixel($xx, $yy)
            $d = [Math]::Max([Math]::Max([Math]::Abs($ca.R - $cb.R), [Math]::Abs($ca.G - $cb.G)), [Math]::Abs($ca.B - $cb.B))
            if ($d -gt $tol) { $n++ }
        }
    }
    $ba.Dispose(); $bb.Dispose()
    return $n
}
function PanelDelta([string]$a, [string]$b) { return RectDelta $a $b $panel.X $panel.Y $panel.W $panel.H }
function SpeakerDelta([string]$a, [string]$b) { return RectDelta $a $b ($muteX - 12) ($muteY - 12) 25 25 24 }

# The level the flyout is SHOWING, read from where its thumb is: the centre of
# the white run down the track's own column. -1 when there is no thumb there.
function ThumbLevel([string]$name) {
    $b = Load $name; $rows = @()
    for ($y = $trackTop - 8; $y -le $trackBottom + 8; $y++) {
        $c = $b.GetPixel($trackX, $y)
        if ($c.R -gt 235 -and $c.G -gt 235 -and $c.B -gt 235) { $rows += $y }
    }
    $b.Dispose()
    if ($rows.Count -lt 6) { return -1 }
    $cy = (($rows | Measure-Object -Average).Average) + 0.5
    return [Math]::Round(100.0 * ($trackBottom - $cy) / ($trackBottom - $trackTop))
}

# THE THUMB CANNOT RESOLVE EVERY PERCENT: it is snapped to whole pixels along a
# 71px track, so 40% draws where 39.4% would and reads back as 39. Levels are
# therefore compared within one. The exact number is the readout's and the
# HUD's; the last capture carries the HUD line for that.
function Near([double]$got, [double]$want) { return [Math]::Abs($got - $want) -le 1 }

$fails = @()
function Check([string]$what, [bool]$ok, [string]$detail) {
    Write-Output ("  {0,-46} {1}  {2}" -f $what, $(if ($ok) { "ok  " } else { "FAIL" }), $detail)
    if (-not $ok) { $script:fails += $what }
}

# Reveal the strip with the pointer over the picture, well clear of the speaker.
MoveTo ([int]($w * 0.6)) ([int]($h * 0.4)) 500
Shot "01-closed"

MoveTo $muteX $muteY 500
Shot "02-hover"
$opened = PanelDelta "01-closed" "02-hover"

if ($Mode -eq "inline") {
    # The inline slider's track, between Mute and Loop on the strip's centre line.
    $inline = RectDelta "01-closed" "02-hover" 170 ($muteY - 6) 74 13
    Write-Output "FLYOUT inline (TRACE_VOLUME_FLYOUT=0):"
    Check "no panel above the speaker" ($opened -lt 20) "$opened px of $($panel.W * $panel.H) changed"
    Check "the inline slider slid out instead" ($inline -gt 60) "$inline px changed beside Mute"
    Stop-Mine
    if ($fails.Count) { Write-Output "FLYOUT inline: FAIL"; exit 1 }
    Write-Output "FLYOUT inline: PASS"; exit 0
}

Write-Output "FLYOUT on:"
Check "hover opens the panel" ($opened -gt 3000) "$opened px of $($panel.W * $panel.H) changed"
# Nothing on the strip moves: the Loop button's cell is the same pixels.
$loopMoved = RectDelta "01-closed" "02-hover" (188 - 12) ($muteY - 12) 25 25
Check "the strip did not re-lay" ($loopMoved -eq 0) "$loopMoved px changed in Loop's cell"
$lvl = ThumbLevel "02-hover"
Check "opens at the stored level (100)" (Near $lvl 100) "thumb reads $lvl"

# 65%, the designer's reference. Seven notches down from 100.
Wheel -7
Shot "03-at-65"
$lvl = ThumbLevel "03-at-65"
Check "seven wheel notches down reads 65" (Near $lvl 65) "thumb reads $lvl"

# Against the reference render, composited over the same background the
# capture has behind the panel -- the closed capture's own pixels, so this
# works over a picture as well as over the black stage. The reference is "for
# matching only": it was rendered with a 20px blur behind it and by a browser's
# text rasteriser, so the bar is a mean difference, not identity.
$ref = Join-Path $here "..\..\assets\source\windows11-redesign\volume-1a\reference\flyout-65pct@1x.png"
if (Test-Path $ref) {
    $rb = [System.Drawing.Bitmap]::FromFile((Resolve-Path $ref).Path)
    $cap = Load "03-at-65"; $bg = Load "01-closed"
    $sum = 0.0; $max = 0; $n = 0
    for ($y = 0; $y -lt $panel.H; $y++) {
        for ($x = 0; $x -lt $panel.W; $x++) {
            $r = $rb.GetPixel($x, $y); $c = $cap.GetPixel($panel.X + $x, $panel.Y + $y); $k = $bg.GetPixel($panel.X + $x, $panel.Y + $y)
            $a = $r.A / 255.0
            foreach ($ch in 'R', 'G', 'B') {
                $want = $r.$ch * $a + $k.$ch * (1.0 - $a)
                $d = [Math]::Abs($want - $c.$ch); $sum += $d; $n++
                if ($d -gt $max) { $max = [int]$d }
            }
        }
    }
    $rb.Dispose(); $cap.Dispose(); $bg.Dispose()
    $mae = [Math]::Round($sum / $n, 2)
    Check "matches the reference render at 65%" ($mae -lt 6.0) "mean abs channel delta $mae, max $max"
} else { Write-Output "  (reference render not found; match skipped)" }

# Escape, with the pointer still parked on the speaker.
$ws = New-Object -ComObject WScript.Shell
if (-not (Focus-TraceWindow -Handle $hwnd -Quiet)) { Write-Output "FLYOUT: HARNESS - foreground lost before Escape"; Stop-Mine; exit 2 }
$ws.SendKeys("{ESC}"); Start-Sleep -Milliseconds 400
Shot "04-after-escape"
$stillOpen = PanelDelta "01-closed" "04-after-escape"
Check "Escape closes it" ($stillOpen -lt 20) "$stillOpen px still differ from closed"

# The wheel with the flyout CLOSED: the level must change and the panel must
# not appear. The level is read by reopening it afterwards.
Wheel 1
Shot "05-wheel-while-closed"
$appeared = PanelDelta "01-closed" "05-wheel-while-closed"
Check "the wheel does not open it" ($appeared -lt 20) "$appeared px differ from closed"
MoveTo ([int]($w * 0.6)) ([int]($h * 0.4)) 300
MoveTo $muteX $muteY 500
Shot "06-reopened"
$lvl = ThumbLevel "06-reopened"
Check "and the level moved to 70" (Near $lvl 70) "thumb reads $lvl"

# Drag the thumb off the bottom of the track.
$thumbY = [int]($trackBottom - 0.71 * 70)
[FlyWin]::SetCursorPos($L + $trackX, $T + $thumbY) | Out-Null; Start-Sleep -Milliseconds 250
[FlyWin]::mouse_event([FlyWin]::LDOWN, 0, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 120
for ($y = $thumbY; $y -le $trackBottom + 8; $y += 6) { [FlyWin]::SetCursorPos($L + $trackX, $T + $y) | Out-Null; Start-Sleep -Milliseconds 30 }
[FlyWin]::mouse_event([FlyWin]::LUP, 0, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 300
MoveTo $muteX $muteY 400
Shot "07-dragged-to-zero"
$lvl = ThumbLevel "07-dragged-to-zero"
$glyph = SpeakerDelta "06-reopened" "07-dragged-to-zero"
Check "a drag to the bottom reads 0" ($lvl -eq 0) "thumb reads $lvl"
Check "and the speaker reads muted" ($glyph -ge 15) "$glyph px of 625 changed in the speaker cell"

# The speaker click, flyout open, level 0: restores the level the drag started from.
Click
Shot "08-after-speaker-click"
$lvl = ThumbLevel "08-after-speaker-click"
Check "the speaker click restores 70" (Near $lvl 70) "thumb reads $lvl"

# 50 and below shows the low glyph; hovered-vs-hovered, the overlay.ps1 lesson.
Wheel -6
Shot "09-at-40"
$lvl = ThumbLevel "09-at-40"
$glyph = SpeakerDelta "08-after-speaker-click" "09-at-40"
Check "the low glyph at 40" ((Near $lvl 40) -and ($glyph -ge 8)) "thumb reads $lvl, $glyph px changed in the speaker cell"

# It must outlive the pointer leaving by about a second and a half: still open
# at 0.7s, closed by 2.4s. The pointer stays over the picture, which holds the
# STRIP up -- so what closes is the flyout's own timer, not the auto-hide.
MoveTo ([int]($w * 0.6)) ([int]($h * 0.4)) 700
Shot "10-left-0p7s"
Start-Sleep -Milliseconds 1700
Shot "11-left-2p4s"
$early = PanelDelta "01-closed" "10-left-0p7s"
$late = PanelDelta "01-closed" "11-left-2p4s"
Check "still open 0.7s after the pointer left" ($early -gt 3000) "$early px differ from closed"
Check "closed by 2.4s" ($late -lt 20) "$late px differ from closed"

# A click outside closes it at once.
MoveTo $muteX $muteY 500
Shot "12-open-again"
MoveTo ([int]($w * 0.6)) ([int]($h * 0.4)) 200
Click
Shot "13-clicked-outside"
$was = PanelDelta "01-closed" "12-open-again"
$now = PanelDelta "01-closed" "13-clicked-outside"
Check "a click outside closes it" (($was -gt 3000) -and ($now -lt 20)) "$was px open, $now px after the click"

# The dev HUD, last -- H re-lays the window and would void every geometry
# above. Its audio line carries `vol N% (flyout)`: the level as a number, and
# which control this build believes it is running.
if (Focus-TraceWindow -Handle $hwnd -Quiet) {
    $ws.SendKeys("h"); Start-Sleep -Milliseconds 900
    $cr2 = New-Object FlyWin+RECT
    [FlyWin]::GetClientRect($hwnd, [ref]$cr2) | Out-Null
    $w = $cr2.R - $cr2.L; $h = $cr2.B - $cr2.T
    Shot "14-hud"
}
Stop-Mine
Write-Output "captures -> $OutDir (14-hud.png carries the HUD's vol token; expect 40% (flyout))"
if ($fails.Count) { Write-Output ("FLYOUT on: FAIL ({0})" -f ($fails -join '; ')); exit 1 }
Write-Output "FLYOUT on: PASS"
exit 0
