# Scrub / playback measurement harness

Drives a built `Trace.exe` with realistic gestures and captures the HUD, so
"does this feel different" can be answered with the same numbers each time.
Windows only; PowerShell 5.1.

## Where the test media is

`C:\Users\andre\Documents\Claude_Cowork\Trace_Testing_Assets\` on the Windows box.
Written down because it is named in every measurement in this project and was
recorded in none of them, so each session rediscovered it by searching the disk.

```powershell
$TA = "C:\Users\andre\Documents\Claude_Cowork\Trace_Testing_Assets"
$p4444 = "$TA\1_4K_ProRes_4444\TheraTears_Vial_VFX_v002.mov"          # least headroom
$p422  = "$TA\2_4K_ProRes_422HQ\Barritas_16x9_Shot_040-080_v005_ALT_1.mov"  # the quality bar
$h264  = "$TA\4_4K_H264_MP4\Splash_1.mp4"                             # long-GOP reference
$hd    = "$TA\3_1080p_H264_MP4\Universe_rc07_I_9x16_Online.mp4"       # 412 frames; the only
                                                                      # clip long enough to
                                                                      # measure 30x honestly
$fps60 = "$TA\7_4k_H264_60FPS_MP4\Jeep_Snowboard_Drone_60FPS.mp4"
```

`V:\` is live client production storage and is strictly read-only — never stage
test media there.

```powershell
$clip = $h264
.\scripts\measure\restart.ps1 -Clip $clip          # always start here
.\scripts\measure\play.ps1 -Seconds 9              # playback run
.\scripts\measure\capture.ps1 -Out playback.png

.\scripts\measure\restart.ps1 -Clip $clip
.\scripts\measure\scrub.ps1 -Seconds 1.5           # forward sweep
.\scripts\measure\capture.ps1 -Out fwd.png

.\scripts\measure\restart.ps1 -Clip $clip
.\scripts\measure\scrub.ps1 -Backward -Seconds 1.5
.\scripts\measure\capture.ps1 -Out back.png

.\scripts\measure\restart.ps1 -Clip $clip
.\scripts\measure\scrub.ps1 -Reversals             # the correctness gesture
.\scripts\measure\capture.ps1 -Out rev.png
```

`restart.ps1` finds the exe at `build\app\Release\Trace.exe` relative to the
repo; pass `-Exe` to point elsewhere.

## The performance matrix: one command, one result file, one verdict

Added 2026-12 for the performance initiative (`docs/perf-initiative-report.md`).
Three scripts and one selftest:

```powershell
# 1. run the matrix (every row of perf-manifest.json), write ONE json
.\scripts\measure\perfmatrix.ps1 -Set quick -Out C:\tw_perf\run.json            # 15 files, ~20 min
.\scripts\measure\perfmatrix.ps1 -Set full -Reps 3 -Out C:\tw_perf\base.json    # 49 files
.\scripts\measure\perfmatrix.ps1 -Set full -Cold -Out C:\tw_perf\cold.json      # evicts each file first

# 2. read it
.\scripts\measure\perfshow.ps1 -In C:\tw_perf\run.json

# 3. compare two of them -- exit 0 pass, 1 regression, 2 not comparable
.\scripts\measure\perfcompare.ps1 -Base C:\tw_perf\base.json -New C:\tw_perf\run.json
```

`perfmatrix.ps1` launches `Trace.exe --perf-selftest=<media>` and, for video,
`Trace.exe --scrub-selftest=<media>` once per row and rep, serialised, against a
scratch settings file, and merges what they wrote. Nothing in it reads pixels or
resolves a window, so the tooltip and foreground traps below cannot void it. It
refuses to start while another Trace is running.

**What `--perf-selftest` measures**, each as a leg of the JSON (`--perf-legs=a,b`
picks a subset, `--perf-seconds=N` sets the play window, default 6):

| leg | what it does | read first |
|---|---|---|
| `open` | three opens of the file | `first_paint_ms` (open call to first frame on screen) |
| `play` | Play from frame 0 for N seconds | `pct_realtime`, `gap_ms` p95/p99/max, `gap_long_at`, `handler_ms`, `drop_frames` |
| `reverse` | click to 80%, reverse 1x | `pct_realtime`, `shuttle_starve` |
| `seek` | 12 timeline clicks at fixed fractions | `latency_ms` (press to exact frame on screen), `mismatches`, `timeouts` |
| `step` | +12 / -12 from the middle | `fwd_ms`, `back_ms`, `returned_to_origin` |
| `seekplay` | click far away, then Play | `handler_first_ms`, `drop_frames`, `gap_first_second_max_ms` |
| `stepbackplay` | click, step back 3, then Play | the same -- this is the "Play after stepping" case |
| `scrubplay` | Play, drag, release | `resumed`, the same start figures |

`gap_ms` is present-to-present, so it is the cadence the picture actually had;
`period_ms` is handler entry to handler entry (delivery) and `handler_ms` is the
work. A long `period` beside a short `handler` means the tick was not called.

**Controls are part of the method, not an extra.** Every behaviour switch added
by the initiative is an environment variable, so an A/B is one binary run twice:

```powershell
.\scripts\measure\perfmatrix.ps1 -Only h264_4k_24,iphone_hevc_4k_0516 -Out on.json
.\scripts\measure\perfmatrix.ps1 -Only h264_4k_24,iphone_hevc_4k_0516 -Out off.json `
    -Env @{ TRACE_ASYNC_PLAYSTART = '0' }
.\scripts\measure\perfcompare.ps1 -Base off.json -New on.json -Show all
```

The env is stamped into the result file, and `perfcompare.ps1` prints both
sides' env so a comparison of a configuration with itself is visible as one.

**Four things about reading the numbers.**

- **Cadence figures are only valid on the physical panel.** The display is
  recorded in the file; `perfcompare.ps1` exits 2 when the two files were taken
  on different displays or one is cold and the other warm.
- **Take the base with `-Reps 3`.** The comparison's noise floor is the base
  file's own spread across reps; with one rep only the fixed tolerances stand
  between a noisy metric and a false regression, and the script says so.
- **`-Cold` evicts each file from the OS cache** (it opens the file unbuffered,
  which drops its cached pages; the script self-checks that a re-read got slower
  before trusting it). Without it the first pass after a reboot is cold and
  every later one warm, and a cold first pass reads roughly half the warm rate
  on the EXR sequences.
- **It is not the exactness check.** The seek and step legs assert that the
  frame the decoder says it delivered is the frame asked for, which is the
  decoder's own accounting. `mp4matrix.ps1` reads the frame number out of the
  picture and is the check that can catch the decoder being wrong about itself;
  `scrubbar.ps1` is the scrub pass/fail bar. Run all three before calling a
  change regression-free.

**The switches the initiative added.** Each one is the control for its own
change; "default" is what ships.

| variable | default | set it to get |
|---|---|---|
| `TRACE_ASYNC_PLAYSTART=0` | on | Play starts the clock at once and pays any seek inside the first tick |
| `TRACE_AV_LOCK=0` | on | hold / skip a frame on audio-clock rounding instead of steering the tick grid |
| `TRACE_AV_PRIME_HOLD_MS=250` | 0 | wait (up to N ms) for the audio device before the first frame, so picture and sound start together |
| `TRACE_WALK_SKIP_NONREF=0` | on | decode every frame on the way to a seek target |
| `TRACE_FPS_AVG_FALLBACK=0` | on | always trust the container's base rate, even when it is 2x the real rate |
| `TRACE_SCRUB_GOP_SAMPLE_FWD=1` | **off** | forward keyframe hops on long-GOP drags (measured bistable; see the report) |
| `TRACE_KF_LAND_DRAIN=0` | on | no drain after a hopped keyframe (only matters with the switch above) |
| `TRACE_SEQ_READAHEAD=0` | on | image-sequence frames load synchronously on the UI thread |
| `TRACE_SEQ_READAHEAD_WORKERS=N` | 2 | reader threads (1..8) |
| `TRACE_SEQ_READAHEAD_MB=N` | 512 | byte budget for frames held ahead |
| `TRACE_SEQ_READAHEAD_DEPTH=N` | 6 | how many frames ahead playback asks for |

### The long-session leg

```powershell
$m = 'C:\media\a.mp4'; $more = 'C:\media\b.mov|C:\media\seq\frame_0000.exr'
Start-Process -Wait build\app\Release\Trace.exe -ArgumentList `
    "--perf-selftest=`"$m`"", '--perf-legs=soak', '--perf-soak-minutes=35', `
    "--perf-soak-media=`"$more`"", '--perf-out=C:\tw_perf\soak.json'
```

One process, N minutes, cycling open / play / click-during-play / six seeks /
twelve steps / a drag with two reversals under one press / a shuttle each way /
**opening the next file while the current one is still playing**, over every
file named (`|` separates paths). It samples private bytes, working set, video
memory, handles and threads once per file per cycle and counts every landing
that timed out or showed a different frame from the one asked for. Read
`private_mb_quartile_medians` (the first quartile is caches filling; a leak is
the later ones climbing), `handles` and `threads` first-to-last, and `faults`.
It is never part of a default run, and nothing in it is a pacing figure, so it
is valid on any display.

### `mp4matrix.ps1` on a small desktop

`-HudOff -Maximize` (2026-12). The burn-in reader derives the plate's width from
its measured height, so it needs the plate large; and the plate must start at
the capture's left edge. With the dev HUD shown on a 1024x768 desktop the viewer
pillarboxes and every leg reads "no plate row found" on a correct build; at the
default window size the cells are ~40px and a two-pixel error in the plate's
height refuses 13 legs of 17. `-HudOff -Maximize` reads all 17. The capture is
the exact client rectangle now rather than the window rectangle less a guessed
border. None of this changes what is compared: the number still comes out of the
picture.

`transitions.ps1 -Maximize` exists for the same desktop: the section-4 window is
too narrow there for the docked bar's groove to reach the 300px the control scan
needs, and all 25 cases report "groove or controls not located" -- which is a
statement about the display, never about the build.

### Image sequences: the reader on vs off, and across a pass change

```powershell
.\scripts\measure\seqstep.ps1 -Clip $exr -EnvA @() -EnvB @('TRACE_SEQ_READAHEAD=0') `
    -LabelA 'readahead ON' -LabelB 'readahead OFF'
.\scripts\measure\seqstep.ps1 -Clip $exr -Steps 1 -PassAdvance 5 -EnvA @() `
    -EnvB @('TRACE_SEQ_READAHEAD=0') -LabelA 'readahead ON' -LabelB 'readahead OFF'
```

The second is the one that can catch a STALE frame: it changes the EXR pass and
then looks at the very next frame, which the reader was holding for the old pass
while paused. `-Steps 1` is what makes it sensitive -- by frame 7 everything on
screen was read after the change. `seqreverse.ps1`'s self-comparison guard now
resolves the read-ahead switch as well as the stride switch (absent means ON for
both, and `TRACE_SEQ_PROFILE=1` switches the reader off).

## Run the reversal set, not just a sweep

A single smooth drag scores perfectly on every throughput number and still
misses correctness bugs. `2523d77` — a decode error that put "No decodable frame
at target position" on screen — only appeared under **hard direction reversals
held under one continuous press, running into both ends of the clip**. That is
what `-Reversals` does. It is also the useful stress of buffer recycling: a run
turns over several hundred cache evictions.

## Lifecycle gestures

`lifecycle.ps1` covers the transitions where the decoder changes hands, and
where a bug shows up as a hang, a stale frame or a wrong landing rather than as
a bad number: `-StepCycle`, `-PlayAfter`, `-SwitchMedia`, `-KillMidDrag`.

`-PlayThroughDrag` and `-PausedThroughDrag` cover playback surviving a scrub
(step 5.6). They decide by comparing the picture across a second of wall time,
because "is it still playing" is a question about motion — the frame counter
would need OCR. Modifiers: `-KeyAtRelease` (Space with no settle, so it lands
while the release is still resolving), `-WheelFirst`, `-ToEnd`.

```powershell
.\scripts\measure\restart.ps1 -Clip $clip
.\scripts\measure\lifecycle.ps1 -PlayThroughDrag -Out run.png   # expect moving
.\scripts\measure\restart.ps1 -Clip $clip
.\scripts\measure\lifecycle.ps1 -PausedThroughDrag              # expect still
```

**Restart before EACH through-drag gesture.** They are not composable on one
instance: each either toggles play or does not, so inheriting a playing app
inverts the expected outcome of both, which reads exactly like a product
regression. `lifecycle.ps1` now checks the precondition and fails with
`PRECONDITION FAIL` rather than reporting a confident wrong answer.

**Always run the control.** A check that can only ever report "moving" proves
nothing; the two gestures differ in exactly one thing, whether Play was pressed.
And when a gesture is written for a specific bug, run it against a build that
still has the bug before trusting a pass — `-PlayThroughDrag` reads 0% on
`044b2ea` and 13.3% after the fix, which is what makes the pass mean something.

## Reverse playback

`revplay.ps1` drives continuous reverse (J) and is the only harness that does.
Every reverse figure taken before 2026-08-10 was measuring the J-K-L scheduler
fault instead of reverse playback (plan section 29.2), so treat older reverse
numbers as void rather than as history.

```powershell
.\scripts\measure\restart.ps1 -Clip $clip
.\scripts\measure\revplay.ps1 -Presses 1 -HoldSeconds 9 -Out rev1x.png
```

`-Presses` is how many times J is pressed: 1/2/3 give -1x/-2x/-4x, which is the
whole ladder the engine has today. `-StepCheck` presses Right then Left after
stopping and reports how far the picture moved -- **read both legs**: the `-1`
leg is the landing-exactness result and the `+1` leg is the control that proves
the comparison can see a moved picture at all.

The capture is taken **before** K. The cadence and handler counters survive the
stop but `speed` does not, and a run whose speed cannot be confirmed from its own
capture cannot be quoted.

It clicks to position the playhead rather than dragging: a click is a jump and
lands exactly, while a drag would shuttle every frame on the way and leave the
cache full of the frames the run is about to ask for.

Reverse is silent by design, so unlike the cadence runs this needs no
`TRACE_NO_AUDIO` control -- every file is on the same scheduler already.

`revtransitions.ps1 -All -Clip $clip` covers every way OUT of a reverse run --
K, Space, L, stepping, slider press, media switch, quit -- each on its own app
instance. A reverse run holds the decoder LEASE, and a path that leaves one
without returning it does not misbehave visibly; it strands the decoder on the
worker. That is plan section 29.2's lesson applied in advance: enumerate the
entry points rather than testing the one the harness happens to drive.

Two things it teaches, both learned the hard way:

- **Do not name a PowerShell helper `Diff`.** `diff` is a built-in alias for
  `Compare-Object` and aliases outrank functions, so the helper is never called
  and every verdict in the run is decided by something unrelated to the app.
  `lifecycle.ps1` calls its version `SigDiff` for exactly this reason.
- **The expectation is part of the test.** The first version asserted that
  Space during a reverse run leaves the picture MOVING, and failed the app for
  pausing -- which is what Space has always done to any active playback.

`-Traverse` waits for the picture to stop changing instead of holding a fixed
time. Its sampling resolution is ~200ms, which is too coarse for a fast traverse;
the HUD's own `frames` and `elapsed` are exact and answer the same question.

## Things that will waste an hour if you rediscover them

- **The 1080p validation clip opens on a black frame.** `Universe_rc07_I_9x16_Online.mp4`
  frame 0 is solid black, and it is the default clip for most runs here. "The
  video area is black at frame 0" is therefore **not** evidence of a rendering
  fault — it cost a wrong diagnosis during GATE B (plan §17.2), where a working
  D3D11 path was rebuilt on the theory that Qt was painting over it. Check
  against `4_4K_H264_MP4\Splash_1.mp4`, whose first frame has content, before
  concluding anything from a black picture.
- **To tell "not presenting" from "presenting black", clear to a colour.** The
  red clear is what located the fault in one run: the red appeared with a black
  strip exactly where the video viewport was, which proved present, compositing
  and letterboxing were already correct and moved the search to the pixels.

- **Capture the window at native resolution.** The HUD is unreadable in a normal
  screenshot on a 5120x1440 panel — it downsamples too far. `capture.ps1` uses
  `GetWindowRect` + `CopyFromScreen` for this reason.
- **Restart before locating the groove.** `scrub.ps1` finds the timeline by
  scanning for the track colour RGB(55,55,55), which is the **unfilled** part of
  the track. At the end of a clip the track is fully filled and the scan finds
  nothing.
- **Take the longest run, not the first match.** Window chrome contains runs of
  similar greys; a first-match scan latches onto the title bar and then "drags"
  there. The scan is restricted to the transport band and keeps the longest run.
- **Do not assume a y offset for the transport.** It sits above a HUD whose
  height depends on the media.
- **Spin, don't sleep, between pointer moves.** A synthetic drag that teleports
  the pointer and pauses overstates how well the shuttle keeps up.

## What to read off the HUD

| field | meaning | expected |
|---|---|---|
| `presented X / Y fps (N% real time)` | playback rate | ~99% on the 1080p clip |
| `rep` / `skip` | frames held / dropped | skip **0**; rep a few per 10s |
| `scrub exact target/shown/delta` | frame identity during a drag | `delta 0` |
| `shuttle Nms/f lag Nf` | drag throughput, frames behind pointer | `lag 0f` when settled |
| `smooth gap ... stalls N of M` | paint interval; stalls are the stutter | fewer is better |
| `rev-hit` | frame cache hit rate | 91–94% backward at 1080p |
| `detach` | conversion deep-copies | **0.00**, structurally |
| `stale-blocked` / `recov` | stale-frame and recovery-seek backstops | **0** |
| `renderer` | which backend is presenting | `cpu` today |

`delta`, `detach`, `stale-blocked` and `recov` are correctness figures — if any
of them moves off its expected value, stop and investigate rather than tuning.
Throughput and `lag` say how many frames were produced and how far behind the
pointer the picture is; they say nothing about *when* frames landed, which is
what smoothness is. That is what `smooth`/`stalls` is for.
