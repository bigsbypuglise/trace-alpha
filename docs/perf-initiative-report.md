# Performance initiative — report (2026-12-17)

Branch `perf/playback-scrub-initiative`. Baseline tag `perf-baseline-261217`
(local, at `310233b`). The brief this answers is `docs/perf-initiative-brief.md`.

## 1. Validity — read this before any number below

**Display, and it changed part-way through.** Every figure in sections 3, 4 and
5 — the baseline and every before/after — was taken on the physical panel,
**5120x1440 @ 239.999 Hz**, RTX 4090, checked with `scripts/measure/refresh.ps1`
and `Win32_VideoController` before the first measurement. `parsecd` was running
as a daemon with no virtual display active. Those are valid as pacing figures.

**At about 20:30 the panel powered off and Windows fell back to a 1024x768 @
60 Hz desktop.** Nothing recorded before that is affected, and this is checked
rather than assumed: every result file stores the display it was taken on, and
all 25 of them (16:29 to 20:27) read `Odyssey G95SC 5120x1440 239.999`.
Everything after — the exactness matrix, the scrub bar, the transitions, the
long-session run, and the build that carries the review fixes — was taken on the
fallback desktop and is **frame identity, pass/fail, memory and stability only.
No pacing figure in this report comes from it.**

**The panel came back on 2026-12-18 and the timing matrix was re-run on it:
section 7.4.** Baseline and final builds, all 49 files, three reps each,
5120x1440 @ 239.999 Hz checked before, between and after. That run is the
merge gate this section used to say was owed. It found one real regression,
which is fixed, and one that is not; both are in 7.4.

**Hand-judged quantities are not in here.** Everything was driven by
`--perf-selftest` and `--scrub-selftest`, which call the shipping code paths
inside the real application with synthetic, timed input. A number says what the
decoder and the scheduler did; it does not say what a drag feels like. The hand
tests owed are listed in section 9.

**What each figure is.** Tables say `real` for owner test media, `synthetic`
for the generated corpus in `23_MP4_Review_Corpus` (ffmpeg `testsrc2` with a
burned frame number), and `estimate` where a number is arithmetic rather than a
measurement. No estimate is presented as a result.

**Controls.** Every change has an environment switch, so each A/B below is one
binary run twice. Where a comparison is against the baseline *binary* instead,
it says so. The baseline binary is kept at `C:\tw_perf\base` (commit `46920aa`,
which is `main` plus the instrument and nothing else).

**Warm versus cold.** All comparison figures are warm. Sequence figures discard
a first pass: the first pass over an EXR sequence is the OS file cache and reads
far below the warm rate — the baseline matrix caught this itself (see 3.4).
Cold-cache behaviour is section 7.

**One rep is not a distribution.** The full baseline is one rep per file. Where
a conclusion rests on a difference, it was re-run with three reps on each side;
those are the ones quoted with ranges.

**Instruments were made to fail first.** `perfcompare.ps1` exits 1 on a planted
regression, 2 on incomparable inputs, and fails when nothing was compared. The
OS-cache eviction used by `-Cold` self-checks that a re-read got slower (a first
version passed a negative `Int32` to `CreateFileW` and evicted nothing). The
seek leg originally carried a 40 ms floor from its own key-hold; it times from
the press now.

## 2. What was built to measure with

| piece | what it is |
|---|---|
| `Trace.exe --perf-selftest=<media>` | open, play, reverse, seek, step and three play-start transitions on the shipping paths; one JSON per run |
| `scripts/measure/perfmatrix.ps1` | the one entry point: runs that and `--scrub-selftest` over `perf-manifest.json` (49 rows, 15 in the quick set), serialised, writes ONE result file |
| `scripts/measure/perfcompare.ps1` | compares two result files; exit 0 / 1 (regression) / 2 (not comparable) |
| `scripts/measure/perfshow.ps1` | reads one |
| `scripts/measure/exrprobe --parallel` | whether EXR decode scales across concurrent reads (it does not; section 5) |

Documented in `scripts/measure/README.md`. Existing harnesses were kept and
used for what they are for: `mp4matrix.ps1` (frame identity from the picture),
`scrubbar.ps1` (the scrub pass bar), `transitions.ps1`, `lifecycle.ps1`,
`seqstep.ps1`.

## 2a. The pipeline, as the code has it

Read from the source, not from the notes. Thread names are where the work
physically runs; that is what decided every change below.

**Open** (`MainWindow::openPath`, UI thread, synchronous). Storage class is
classified once per volume → `VideoDecoderFFmpeg::open`: `avformat_open_input`
through Trace's own `AVIOContext`, `find_stream_info`, codec open, the keyframe
index read from the container's index, metadata → the audio path opens its own
second demuxer → the first frame is decoded, converted and handed to the viewer
→ the window is shaped to the media (§4) → the first paint. Everything is
serial and on the UI thread; the file is on screen when `openPath` returns plus
one paint.

**Playback, video** (the `playTimer_` tick, UI thread). The tick picks the
target frame — from the audio clock when sound is driving, from the wall-clock
timeline otherwise — and calls `loadCurrentFrame` → `decodeFrameAt` in
`Playback` mode. The codec's frame-threading workers decode underneath, so the
tick pays the hand-off (~0.4 ms on 4K long-GOP), then conversion (three plane
copies on the default renderer; swscale to BGRA on the CPU path or with a
colour transform), then the upload. The paint and `Present(0,0)` run after the
tick returns. `armNextPresent` re-arms the timer against an absolute deadline
`epoch + slot × period` (GATE E). On intra-only codecs decode runs slice-threaded
inside the call, which is why ProRes cost is in the handler and H.264 cost is
not.

**Playback, image sequences** (same tick). `loadCurrentFrame` asks the
three-frame window cache, then — new — the read-ahead, then loads synchronously:
`StillImageLoader::load` → for EXR, OpenImageIO opens the file, groups channels
into passes, reads the active pass's channels as float, and returns an RGBA
float buffer → `ViewerWidget::setFrame` maps it for display (per-pass mapping or
OCIO) to BGRA8 → upload → paint.

**Scrub drag** (worker). The decoder is *leased* to `ScrubDecodeWorker`; the UI
thread posts one request at a time for the next frame toward the pointer
(batched up to four consecutive frames on cheap media) and paints deliveries
at most once per refresh, newest first. All-intra media may stride; long-GOP may
land on keyframes going backward.

**Exact landings** — click, release, frame step, Go To (worker). One `Step`
request, full resolution, accurate conversion; a cache hit returns at once, a
miss seeks to the keyframe at or before the target and walks forward. The
window stays alive; the latency is the walk.

**Reverse and shuttle** (worker + tick). The worker decodes ahead at the
commanded stride into a queue; the tick pops one per slot.

**The one rule that holds it together:** there is one decoder and exactly one
owner at any instant. `MainWindow::reclaimDecoder()` is the only way it comes
back to the UI thread, and every synchronous path goes through it.

**Where this pass found the cost was not where the pipeline suggests:** the
play tick's synchronous decode is cheap *unless the decoder is somewhere else*
(3.3); the audio and picture clocks start 100 ms apart (3.2); and an EXR read is
already as parallel as the machine allows, so the only thing left to move was
*which thread waits for it* (5).

## 3. Baseline — where the time and the inconsistency actually were

Full matrix, 49 files, warm, `C:\tw_perf\base_full_warm_r1.json`.

### 3.1 Steady-state MP4 playback was already clean

Handler p99 **0.5–7 ms** of a 41.7 ms budget on every H.264/H.265 file, 4K60
included; presented rate 99–100%. The inconsistency the owner reports is not in
steady state. It is at the edges of a run:

### 3.2 Every file with sound hiccupped at every start

One doubled frame — a gap of **~83–84 ms** — at presented frame 2 of every
play-start, on every file with an audio track and on no file without one.
Cause: the first frame is presented on the wall clock while the audio device is
still priming (~100 ms of device latency); when the audio clock becomes ready it
reads about a frame and a third behind the picture, and the tick holds a frame
to let the sound catch up.

### 3.3 Play after a step, a click or a scrub froze and dropped frames

A cache-served step or landing moves the playhead but not the decoder, so the
first tick of the next run paid a seek and a GOP walk inside the tick handler,
with the audio it had just started running on without it.

| file (real unless marked) | first-tick handler | frames dropped catching up |
|---|---|---|
| 4K H.264 24 (`Splash_1`) | 68 ms | 1 |
| iPhone 4K HEVC `IMG_0516` | 111 ms | 23 |
| iPhone 4K HEVC `IMG_0563` | 91 ms | 2 |
| AI export `mp4_ai_slow` | 63 ms | 25 |
| 4K HEVC GOP 250 (synthetic) | 178 ms | 3 |
| 1080p HEVC GOP 250 / 10-bit (synthetic) | 105 / 118 ms | 1 |

How bad it was depended on where in a GOP the playhead happened to sit and on
whether the frame had been served from cache — which is "does not behave the
same from run to run" stated as a mechanism.

### 3.4 The rest of the ranking

- **Seek latency is the GOP walk**, and HEVC is the slow class: click-to-exact
  frame averaged 304–459 ms (max 575–833) on the synthetic GOP-250 HEVC files
  and 344 ms on the real single-GOP 4K HEVC clip, against 67 ms on 4K H.264 and
  108–136 ms on iPhone footage. The window stays alive throughout (landings are
  already asynchronous); this is latency, not a freeze.
- **Forward drags trail on 4K HEVC**: iPhone `IMG_0516` ended a one-second sweep
  193 frames / 570 ms behind the hand.
- **One mislabelled-rate file is simply broken** (`h264_1080p_vfr_subframe`,
  synthetic): container base rate 120 on ~25 real frames a second; 46% of frames
  presented, landings time out, three of four scrub legs fail.
- **EXR**: the 27-channel DWAA sequence presented **64.5%** of real time, the
  Cryptomatte sequence 78% warm. Every step on any sequence blocked the window
  for 23–56 ms and every click for 50–150 ms, because a frame and both
  neighbours were loaded synchronously.
  *The baseline matrix's own figures for two sequences (Dining Room 64.5%,
  Cryptomatte 65.2%) were first-pass reads; warm they are 100% and 78%. The
  sequence comparisons below use a same-binary warm control, not that row.*
- **ProRes**: nothing new. 4K 422 HQ / 4444 hold real time; the 8K 4444 XQ plate
  reads 56.4%, the closed investigation's figure, and was not touched.
- **Open-to-first-picture** spans 50 ms (1080p) to 220–280 ms (4K H.264 with
  audio; a long 1080p file). About 60% is `find_stream_info` plus the first
  frame; the audio path opening a second demuxer on the UI thread is another
  50–120 ms. Not changed in this pass; see section 8.

## 4. What changed for MP4, and by how much

### 4.1 Play-start pre-roll — `TRACE_ASYNC_PLAYSTART=0` restores the old start

When Play is pressed and the decoder is not on the playhead, the decoder is
landed there **on the worker** and the clock starts when it arrives, instead of
starting the clock and paying the seek inside the first tick. Same exact `Step`
landing the slider release already uses; the request is flagged to decode for
real rather than be served from cache, because moving the decoder is the point.

`stepbackplay` leg (click, step back three, Play), baseline binary → new, real
media unless marked:

| file | first-tick handler | drops | time to first new frame |
|---|---|---|---|
| 4K H.264 24 | 68 → 3 ms | 1 → 0 | 126 → 127 ms |
| iPhone 4K HEVC 0516 | 111 → 3 ms | 23 → 0 | 177 → 171 ms |
| 1080p H.264 | 41 → 1 ms | 0 → 0 | 94 → 97 ms |
| 4K HEVC GOP 250 (synthetic) | 178 → 3 ms | 3 → 0 | 218 → 215 ms |

**What it does not do:** it does not make the wait shorter. The seek and walk
still happen (64 ms on 4K H.264, ~110 ms on iPhone 4K, ~360 ms on the
single-GOP clip); they happen off the UI thread, before sound starts, instead of
on it after. "Time to first new frame" is unchanged, and that is the honest
reading of the last column.

### 4.2 A/V lock — `TRACE_AV_LOCK=0` restores hold/skip on rounding

With sound driving, the tick grid now follows the audio clock: one frame per
tick, and the grid's epoch moves by a bounded 8% of a frame per tick toward zero
error. A frame is held or skipped only when the error is gross (two frames
early, a frame and a half late), which is what those two mechanisms were for.

`play` leg, baseline binary → new, real media:

| file | worst gap in the run | held frames | first frame after Play |
|---|---|---|---|
| 4K H.264 24 | 83.6 → 46.4 ms | 1 → 0 | 62 → 71 ms |
| 1080p H.264 | 83.6 → 45.6 ms | 1 → 0 | 55 → 58 ms |
| iPhone 4K HEVC | 82.9 → 45.7 ms | 1 → 0 | 69 → 69 ms |

The picture still starts ~45 ms ahead of its sound, as it always did; the lock
closes that lead over the first ~0.6 s by spacing frames at 44–46 ms instead of
41.7, where before it closed it with one repeated frame. The alternative —
waiting for the device and starting picture and sound together — is built and
is one variable away (`TRACE_AV_PRIME_HOLD_MS=250`): it measured a worst gap of
43.6 ms and a first frame at ~107 ms instead of ~60. The default keeps Play
immediate. **This is a feel judgement and is on the hand-test list.**

### 4.3 Non-reference frames are not decoded on the way to a seek target — `TRACE_WALK_SKIP_NONREF=0`

An exact seek decodes from the keyframe to the target and throws the frames in
between away. A frame no other frame references changes no pixel of any later
frame, so the codec is told to skip those (`AVDISCARD_NONREF`, per packet, only
for packets further from the target than the cache-fill window). Exact by
construction; checked against the burn-in (section 6).

Same binary, switch on vs off, three reps each (spread within 1%):

| file | seek latency avg | reverse 1x |
|---|---|---|
| single-GOP 4K HEVC (real) | 346 → 326 ms (−5.8%) | 76.4 → 80.9% |
| 4K HEVC GOP 250 (synthetic) | 464 → 435 ms (−6.3%) | 90.9 → 92.3% |
| 4K H.264 GOP 48 B3 (synthetic) | 72.0 → 65.7 ms (−8.7%) | 100 → 100% |
| iPhone 4K HEVC (real) | 136.4 → 136.5 ms (0) | — |
| 1080p HEVC GOP 250 (synthetic) | 268.6 → 267.1 ms (−0.6%) | — |

**Small, and it is recorded as small.** 60% of the walked packets are skipped on
the 4K HEVC file and the latency moves 6%, because under frame threading the
wall time of a walk is set by the reference chain, not by the frames hanging
off it. It stays on because it is free, exact and never negative; it is not the
answer to HEVC seek latency.

### 4.4 A stream whose base rate is not its frame rate plays at its real rate — `TRACE_FPS_AVG_FALLBACK=0`

Trace indexes frames as `round(pts × rate)` with the rate from
`av_guess_frame_rate()`, which prefers `r_frame_rate` — on irregular durations
with a small common divisor, a number no frame is spaced at. When the base rate
is more than **twice** the stream's average rate, the average is used. FFmpeg's
own guess already does this above 210; this closes the 70–210 band. Ordinary
files, real VFR phone footage and genuine high-frame-rate files are untouched
(their two rates agree).

`h264_1080p_vfr_subframe` (synthetic), same binary, switch off → on:

| | off | on |
|---|---|---|
| rate Trace uses | 120 | 25.057 |
| frames presented | 47.7% (243 dropped) | 99.8% (0 dropped) |
| seek leg | 2 wrong, 2 timed out | 0 / 0 |
| step returns to origin | no | yes |
| scrub legs | FAIL, PASS, FAIL, FAIL | PASS ×4, `delta 0` |

**What it does not do:** it does not make frame identity exact on such a file.
The index is still `round(pts × rate)`; a stream whose timestamps wander more
than half a frame from a uniform grid still has frames that share an index.
That needs the container's own frame table (the review's F2) and is open. The
burn-in result for this file is in section 6 and is the honest measure.

### 4.5 Forward keyframe hops on long-GOP drags — BUILT, MEASURED, LEFT OFF (`TRACE_SCRUB_GOP_SAMPLE_FWD=1`)

The mirror of August's backward keyframe landing, for the 4K HEVC class that
trails on a forward drag. It works when it engages — iPhone `IMG_0516`: sweep
ends **83–85 frames / ~250 ms** behind instead of **193 / 570**; a reversal
gesture's end lag 258 → 37–134 ms.

It is off because it does not engage **consistently**:

- Two identical runs: one hopped 17 times, one not at all. The stride
  controller's capacity estimate is frames *presented* per second, and a hop
  presents far fewer frames than a walk, so hopping lowers the estimate and asks
  for more hopping. That is the feedback loop the August work (plan §15)
  documented; the intra path escapes it only because there one presented frame
  costs one decode whatever the stride.
- Where it engages on a file that was keeping up (1080p H.264 under a hard
  reversal) it triples the seeks (13 → 41) and doubles the hitches (11 → 22) for
  ~20 ms of end lag.

A drag that behaves differently run to run is the complaint this work exists to
answer, so it does not ship on. The first cut was worse and is recorded: when no
keyframe lay ahead it strided without hopping, i.e. decoded twenty frames and
showed one (`hitch 0 → 14` on the 4K HEVC GOP-250 file). What it needs before it
can ship is a capacity estimate taken from consecutive stretches only, and a
hand to judge keyframe-granular motion against smooth-but-late.

The pieces it needed are in the tree and inert while it is off: a keyframe index
read from the container at open, one function (`planScrubStep`) that decides a
drag step for both call sites, and a drain-after-keyframe so a hop costs one
frame rather than a pipeline refill.

## 5. EXR sequences

### 5.1 Decomposition before prediction

The recorded stage decomposition stands (`docs/exr-dwaa-stage-decomposition.md`):
per frame of the 27-channel DWAA file, read ~41 ms, alpha prefill ~4.5 ms,
display mapping ~10.4 ms, upload ~0.7 ms, all on the UI thread, ~59 ms against a
41.67 ms budget.

The new measurement is what a read *is* (`exrprobe --parallel`, real media):

| arrangement | frames/s |
|---|---|
| 1 reader | 24.4 (40.9 ms per read) |
| 2 readers | 28.8 |
| 3 / 4 / 8 readers | 29.3 / 29.0 / 27.5 |
| 4 separate **processes**, 1 reader each | 7.2 each — 28.8 in total |
| 1 reader, OpenImageIO limited to 1 thread | 5.4 (**186 ms** per read) |
| 16 readers × 1 thread each | 30.4 |

**One read is 186 ms of single-core work that OpenImageIO already spreads over
every core.** Readers do not multiply throughput the way decoder threads do; the
machine tops out at ~25–30 frames a second on this file however the reads are
arranged, and OpenEXR's own `exr_threads` setting changes nothing. (Raw file I/O
is not the limit: the 35.7 MB frames read at 4.4 GB/s.) A DWAA chunk is decoded
whole — all 27 channels — to deliver three.

So the prediction, stated before the build was measured: moving reads off the UI
thread cannot buy more than the gap between ~59 ms serial and the ~35–41 ms the
machine needs per read; **85–100% of real time, probably low 90s**, because the
display mapping also uses every core and the two would contend. It measured
better than that.

### 5.2 Off-thread reads — `TRACE_SEQ_READAHEAD=0` restores synchronous loads

`SequenceReadAhead`: two workers, each with its own loader, read the frames the
playhead will want next and hold them. It is a lookahead cache, never a
schedule — the tick still decides which frame is shown. Results are keyed by
frame index and an epoch that changes with the media and the active EXR pass;
bounded by bytes (512 MB, `TRACE_SEQ_READAHEAD_MB`); two workers because of the
table above (`TRACE_SEQ_READAHEAD_WORKERS`; three and four measured no better).
While paused it holds the frame either side; mid-drag it reads nothing
speculative.

Same binary, switch off → on, three warm reps each (a first pass discarded),
real media:

| sequence | presented, forward | frames skipped / run | reverse 1x | click → frame | step blocks UI |
|---|---|---|---|---|---|
| DWAA 27-channel | 64.4–65.5 → **97.5–98.6%** | 30–31 → 1–2 | 64–66 → 97.5–98.6% | 140 → 55 ms | 53–58 → 15–17 ms |
| Cryptomatte | 77.9–78.8 → **99.9–100%** | 18–19 → 0 | 78–80 → 100% | 104 → 41 ms | 37 → 10–15 ms |
| PIZ 3-channel | 100 → 100% | 0 → 0 | 100 → 100% | 52 → 25 ms | 24–28 → 13 ms |
| Beauty | 100 → 100% | 0 | 100 → 100% | 47 → 24 ms | 23–25 → 12–13 ms |
| Dining Room | 100 → 100% | 0 | 100 → 100% | 59 → 28 ms | 25–33 → 13–18 ms |
| PNG | 100 → 100% | 0 | 100 → 100% | 83 → 30 ms | 28 → 1 ms |

Tick handler p50 on the sequences that already held real time: 23–28 ms → 7–10
ms (PNG 27.6 → 0.7 ms), which is headroom a colour transform can now spend.

**Costs, measured:** peak working set +170 MB at 1080p float (351 → 521 MB), and
the DWAA sequence now uses the whole machine while it plays (6.8 → 15.5 cores).

**What it does not do:** it does not give the DWAA class margin. It runs at the
machine's capacity for that decode; a worker-count sweep with the play-start
change in place read 99.8–99.9% on two reps and **85.4% on a third** with thirty
frames waited on. Read "97–100%, and it can dip", not "holds real time". A 4K
or 8K EXR sequence was not measured (none exists in the asset set) and the
display-mapping stage stays on the UI thread, where at 4K it would be the next
limit.

## 6. Exactness and regression

**Read this section's own validity note.** The panel powered off part-way
through the session (about 20:30) and Windows fell back to a **1024x768 @ 60 Hz**
desktop. Every pacing figure in sections 3–5 was recorded before that — each
result file stores the display it was taken on, and all 25 read `Odyssey G95SC
5120x1440 239.999`. **Everything in this section was taken on the fallback
desktop, on the final build (after the review fixes of 6a), and none of it is a
pacing figure**: it is frame identity read out of the picture, pass/fail
landings, and pixel comparisons between configurations, which do not depend on
the panel. The full timing matrix on the final build, at the panel, is owed (9).

| check | what it reads | result |
|---|---|---|
| `mp4matrix.ps1`, 19-file corpus + 2 iPhone clips | the frame number burned into the picture, 17 legs per file (open, 8 Go-To, 6 steps, Home, End) | **19 of 21 exact, 323 legs with 0 mismatches.** The two failures are the two recorded ones: `h264_1080p_rot90` (a rotated plate the reader cannot read, by design) and `h264_1080p_vfr_subframe` (below) |
| `scrubbar.ps1`, full pool | the scrub pass bar: 22 files, 88 legs | **PASS, `delta 0` throughout** |
| `transitions.ps1 -All` | 25 run-boundary cases, by picture motion | **25 of 25** |
| `seqstep.ps1`, read-ahead on vs off | +7 / −7 steps, pixel-compared across configurations | **0% differing** at frame 7 and back at 0 on DWAA, PIZ and PNG; negative controls 11.3% / 54.2% / 33.3% |
| `seqreverse.ps1`, read-ahead on vs off | reverse run, stop, +3 / −3 | **0% / 0% / 0%** on all three; negative controls 9.6% / 66.6% / 25.0% |
| `seqstep.ps1 -PassAdvance 5 -Steps 1` | an EXR pass change, then the very next frame — the one the reader was holding for the OLD pass | **0.00% differing, max channel delta 0**, read-ahead on vs off; the pass really changed (98.4% differing from pass 1) |
| selftests | renderer d3d11 and cpu, window shape, EXR channel grouper, OCIO | all pass (`d3d11 fellback=0 planar=1`, `cpu fellback=0`, 14 channel layouts, 11 shapes x 4 scale factors) |

**The mislabelled-rate fixture, honestly.** `h264_1080p_vfr_subframe` goes from
**13 of 17 legs wrong, worst error 395 frames** (recorded, October) to **11 of 17
wrong, worst error 1 frame**. It plays, lands and scrubs; it is still not
frame-exact, and every wrong leg is off by exactly one in the second half of the
file — the accumulated difference between a uniform grid at the average rate and
where the file's irregular timestamps actually put its frames. That is what
`round(pts x rate)` can do. Exact identity there needs the container's frame
table.

**Three harness faults were found and fixed on the way, each of which failed a
correct build on the small desktop:** the burn-in capture assumed the dev HUD
left the picture at the capture's left edge and trimmed a guessed border
(`mp4matrix.ps1 -HudOff -Maximize`, client-rect capture); `transitions.ps1` could
not find a 300 px timeline groove in a window that narrow (`-Maximize`); and
`seqreverse.ps1`'s self-comparison guard did not know the read-ahead switch. In
each case the harness refused or reported a harness-shaped failure (25 identical
"controls not located") rather than a wrong number.

## 6a. Independent review of the finished diff

A second reader was given the code and not the conclusions, with instructions to
look for races, deadlocks, leaks, unbounded queues, stale frames, off-by-ones,
timing drift and other-hardware behaviour. It executed nothing; what it reported
was then checked here. **It found two real defects that every measurement in
this report had missed**, and both are fixed.

| # | finding | status |
|---|---|---|
| 1 | **J then L played silent, on the reverse run's timeline.** L out of a reverse run started the play-start pre-roll while the shuttle's timer was still ticking; the next tick superseded the pre-roll and decoded on the UI thread, and the run never got its sound or its own clock. Long-GOP only. | **Fixed** — no tick runs while a pre-roll is out. Confirmed by measurement first: the long-session leg's J→L check failed **8 of 8** on a build without the fix ("playing with no sound" on 1080p, "no run" on 4K) and **0 of 8** with it. |
| 2 | **Skipping non-reference frames under-counted the walk**, and the reverse shuttle reads that count as an exact keyframe position — at 10x on 4K B-frame media it would have learned a keyframe grid that does not exist (August's "gop 41 on a GOP of 48", by a new route). | **Fixed** — the walk length is the distance from the keyframe the seek landed on, whenever a discard was in force. With the switch off it is the old expression exactly. |
| 3 | The average-rate fallback also fired on a constant-rate file with one long held frame (base 24, average 4). | **Fixed** — it now also requires the *typical* sample spacing (the median, read from the container's index) to disagree with the base rate. No index, no change. The choice is shown on the HUD (`fps 25.057 (avg; base 120.000)`). |
| 4 | A pre-roll superseded while a storage read was pumping events could strand the run (remote storage only). | **Fixed** — it asks again instead of waiting for a callback nobody makes. Reasoned, not measured: no remote storage this session. |
| 5 | The A/V lock could walk the timeline's epoch below zero, which is the "no timeline" sentinel everywhere else — a device clock a few ppm fast would do it in minutes. | **Fixed** — re-based by whole periods, which changes neither a deadline nor the due frame. |
| 6 | `TRACE_AV_PRIME_HOLD_MS` (opt-in): held ticks advanced the grid and not the frame, so the run read as behind for its whole length and dropped picture. | **Fixed** — the timeline is established by the first tick that presents. |
| 7 | Forward hops (opt-in): the early drain's promised fallback did not exist; an undelivered keyframe returned "no decodable frame". | **Fixed** — one ordinary seek-and-walk retry, counted separately from `recov`. |
| 8 | Space was swallowed after K during a pre-roll. | **Fixed.** |
| 9 | Stepping an image sequence re-read the frame just shown, beside the read that mattered. | **Fixed** — the window cache is asked first. |
| — | A queued read-ahead frame can cost the UI thread more than a load from scratch (it waits for a worker). | **Accepted and the comment corrected**: starting a third read beside two running ones is slower still. Bounded at 4 s. |
| — | Closing blocks on reads in flight (the worker threads are joined). | **Accepted**: one read, tens of ms locally. |
| — | The non-reference discard trusts FFmpeg's classification of HEVC sub-layer pictures. | **Recorded**: common encoders do not emit the case; the burn-in matrix covers the HEVC files here. |
| — | Forward hops (opt-in): the planner can aim past an index entry without slack and pay an overshoot re-seek. | **Recorded**, cost only, behind the off switch. |

It also checked, and found correct: the lifetime of `skip_frame` (never set on
ordinary playback or on a frame that is shown or cached), the drain flags, the
cross-thread read of the keyframe index (written only in `open()`), the
read-ahead's locking, epoch and byte accounting, the pre-roll's state machine
across Space / K / step / drag / file open, and that exact landings, steps and
scrub releases are unchanged in shape.

**One more thing the long-session leg found that predates this work:** with no
media open after Close Media the process held **756 MB** of private memory. The
conversion-buffer pool (sized to cover a full frame cache) was only emptied
part-way through the *next* open. It is released at close now: **756 → 233 MB**,
same binary before and after that one line, and with every switch of this
initiative off the figure was the same 751 MB, so it was not introduced here.

## 7. The long run, and cold cache

### 7.1 Thirty-five minutes in one process

`--perf-legs=soak`, final build, fallback desktop (nothing here is a pacing
figure). Ten files cycled 22 times: 4K H.264, iPhone 4K HEVC, 1080p H.264, 4K
HEVC GOP 250, 4K ProRes 4444, the 27-channel DWAA sequence, the PIZ sequence, the
PNG sequence, the mislabelled-rate fixture and the single-GOP 4K HEVC clip. Each
visit: open, play, a click during playback, six seeks, twelve steps, a drag with
two reversals under one press, J, **J then L**, 2x, and on alternate cycles the
next file is opened while this one is still playing.

| | count | failed |
|---|---|---|
| opens | 214 | 0 |
| play starts presenting a frame | 214 | 0 |
| click during playback resumes | 150 | 0 |
| seeks landing on their frame | 1,284 | 0 timed out, 0 wrong |
| steps | 2,568 | 0 timed out, 0 wrong |
| drag releases landing on their frame | 214 | 0 |
| J then L becoming ordinary playback | 172 | 0 |
| requests left unsettled | — | 0 |

**Threads** are bounded: 58 with an image sequence open and 90–107 with video
at the first cycle and the last (the difference from the opening samples is
OpenImageIO's own pool, created once on the first EXR read).

**Memory and handles are NOT flat, and the control says the slope is not this
work's.** Per file opened, private bytes rise by about **0.5 MB** and the handle
count by about **1.9**, linearly, for the whole run: the mislabelled-rate file
reads 699 → 796 MB and 2,185 → 2,557 handles across 21 visits. A 12-minute
control on the same binary with **every switch of this initiative off** climbs
at the same rate, cycle for cycle (handles 2,082 / 2,103 / 2,119 / 2,144 against
2,086 / 2,103 / 2,119 / 2,148; private 702 / 718 / 712 / 725 against 699 / 709 /
717 / 729). So it is a leak the product already had, of roughly two handles and
half a megabyte per open, and it is recorded here rather than inherited
silently. It was not hunted in this pass. At that rate a session has to open
about two thousand files to lose a gigabyte.

That control also failed 20 landings — 8 seeks, 8 steps and 4 drag releases
timed out, **every one on the mislabelled-rate fixture with its fix switched
off**, none anywhere else. With the fix on (the 35-minute run) the same file
landed 126 seeks and 252 steps without a miss.

One thing the leg's last sample found that is fixed: Close Media left 756 MB
behind (6a).

### 7.2 Cold cache

Quick set, final build, each file evicted from the OS cache before its run
(`perfmatrix.ps1 -Cold`, which checks that a re-read actually got slower before
trusting the eviction), against the same build warm. Fallback desktop, so these
are latencies and throughput, not cadence.

| file | first open → picture, warm / cold | seek p50, warm / cold | frames presented, warm / cold |
|---|---|---|---|
| 4K H.264 24 | 226 / 220 ms | 65 / 62 ms | 99 / 99% |
| iPhone 4K HEVC | 149 / 151 ms | 126 / 131 ms | 99 / 99% |
| single-GOP 4K HEVC | 180 / 185 ms | 345 / 341 ms | 100 / 100% |
| 4K HEVC GOP 250 (synthetic) | 104 / 98 ms | 379 / 386 ms | 100 / 100% |
| 4K ProRes 4444 | 69 / 69 ms | 21 / 20 ms | 100 / 100% |
| PIZ EXR sequence | 63 / 71 ms | 28 / 28 ms | 100 / 100% |
| **DWAA 27-channel EXR sequence** | 104 / 113 ms | 51 / 54 ms | **100 / 72%** |

**On this machine's local NVMe, cold does not move video at all** — every
difference is inside run-to-run noise. The one thing cold costs is the first
pass over a multi-gigabyte image sequence: the DWAA sequence (3.3 GB of frames)
presents 72% on a cold pass and 100% once the files are cached, which is the
recorded "discard the first pass" rule seen through the new reader. Storage that
is not a local NVMe — LucidLink especially — was not measured this session
(the `V:\` mount is read-only client storage and was not touched).

**"Does not behave the same from run to run" is therefore not a cold-cache
effect here.** What the baseline found instead is in section 3: the two
start-of-run faults, both fixed, and one that is recorded and not fixed —
whether a drag's *release* costs nothing or a full GOP walk depends on whether
the last frame shown happened to be exact. On the 1080p GOP-250 file the first
leg's release reads 0.6 ms or ~150 ms on the same binary, one run in five on the
baseline build and two in five on the final one.

### 7.3 The final build against the baseline build, same conditions

Because the final build could not be re-timed at the panel, both builds were run
through the quick matrix on the fallback desktop, back to back, warm.
`perfcompare.ps1` over 976 metric values: **132 improved, 13 flagged, 0 hard
failures.** Each of the 13 was looked at rather than waved through:

- **6 are the mislabelled-rate fixture, where the baseline was fast because it
  was wrong** — "first frame in 8 ms" at a rate of 120 that the file does not
  have, seek latencies averaged over only the seeks that did not time out.
- **3 are the read-ahead's stated costs**: peak working set +166–195 MB on the
  two EXR sequences and the DWAA sequence using 14.9 cores instead of 6.8.
- **4 are bimodal on both builds**, shown by repeating them: the release cost
  above (0 or ~140–150 ms, on either build); a first-tick handler the baseline
  happened to read as 0.016 ms because that tick decoded nothing; and ProRes
  CPU, which reads 1.2, 3.2 and 3.6 cores on the baseline alone across three
  runs.

No metric is worse on the final build for a reason that is the final build's.
The improvements reproduce the panel's: play-after-step first handler 181 → 3 ms
on 4K HEVC and 37 → 0.8 ms on 1080p GOP 250; EXR and PNG handler, seek and step
figures halved or better.

### 7.4 The timing matrix at the panel, final build against baseline (2026-12-18)

`perfmatrix.ps1 -Set full -Reps 3` on each build, the OS file cache warmed for
every file first so neither build got the cold pass. 114.6 and 106.8 minutes.
Both result files record `Odyssey G95SC 5120x1440 239.999`.

`perfcompare.ps1` over 3,231 metric values on 49 files: **275 improved, 22
flagged, 0 hard failures, 0 files missing.** The hard checks on their own: the
baseline has 6 seeks that showed another frame, 6 that timed out and 9 scrub
legs that failed, every one on the wrong-rate fixture; **the final build has
none of any of them.**

The headline figures, medians of three, `real` unless marked:

| | baseline | final |
|---|---|---|
| Play after stepping back, first tick: 4K H.264 | 67.9 ms, 1 frame dropped | 3.0 ms, 0 |
| the same on iPhone 4K HEVC | 112.0 ms, 16 dropped | 3.3 ms, 0 |
| the same on 4K HEVC GOP 250 (synthetic) | 175.5 ms, 3 dropped | 3.2 ms, 0 |
| Worst gap in the first second, files with sound | 83.3 - 83.7 ms | 45.7 - 46.1 ms |
| 27-channel DWAA EXR, forward | 64.3 - 65.5% of real time, 30 skipped | 99.8 - 100.0%, 0 |
| the same in reverse | 64.0 - 65.3% | 98.8 - 100.0% |
| click to frame on that sequence | 140 ms | 54 ms |
| Cryptomatte EXR | 79.1%, 18 skipped | 100.1%, 0 |
| PIZ EXR / PNG handler p50 | 23.8 / 27.5 ms | 9.6 / 0.7 ms |
| 4K 60 fps H.264 | 97.8%, 6 late ticks | 100.1%, 0 |
| wrong-rate fixture (synthetic) | 46.2%, 250 dropped | 99.8%, 0 |
| click to frame, single-keyframe 4K HEVC | 456 ms (p95 675) | 338 ms (p95 469) |
| 8K ProRes 4444 XQ | 60.2% | 60.2% |

Files with sound present 0.15 - 0.3 points less of real time over a six-second
run (99.31 -> 99.15 on 1080p H.264). That is the A/V lock's glide at the start,
measured as designed: the picture runs at 44 - 46 ms spacing for about 0.6 s
instead of holding one frame for 83 ms.

**The 22 flags, each accounted for.**

- **13 are stated costs or the wrong-rate fixture.** Seven are the read-ahead's
  memory and CPU on the image sequences (+165 to +170 MB peak working set on all
  five; DWAA 7.2 -> 16.0 cores, Cryptomatte 4.0 -> 5.4). Six are the fixture,
  where the baseline's "first frame in 9 ms" was a rate of 120 the file does
  not have.
- **7 are noise, and that was measured rather than argued.** The two builds
  had been timed one after the other, so they were run again ALTERNATING, four
  rounds each, on the flagged files. Interleaved, the two builds overlap on
  every one: iPhone forward-sweep lag (baseline 10 - 23 frames, final 14 - 36;
  184 - 185 against 182 - 191 on the second clip) and decode rate; the release
  that costs either nothing or one GOP walk depending on whether the picture
  had already caught up (0.6 or 150 ms on the GOP 250 file: 2 of 4 on the
  baseline, 1 of 4 on the final); ProRes 4444 CPU and release; a median over
  six seeks that sits on either a cache hit or a decode; and a Play call that
  takes 12 - 30 ms on both builds depending on how long the audio device took
  to prime. Across those eight runs no scrub leg ended off its frame.
- **2 were real, and both are rapid direction changes on files with
  B-frames.**

**Real, and fixed: the non-reference skip was applied during a drag.** On 4K
H.264 with three B-frames (synthetic) the reversal leg read 14 seeks and a
picture ~190 ms behind the pointer at the end on four runs of six, against 13
and ~60 ms on fourteen baseline runs of fourteen. With
`TRACE_WALK_SKIP_NONREF=0` the same build read the baseline's figures on five
of six. The pixels were never wrong; a walk that finishes sooner changes which
of a reversal's requests complete and which are superseded. **The skip now
applies to exact landings only** (a click, a release, a step, a play-start,
all `RequestMode::Step`) and never to a drag. After the rebuild that file reads
53 - 90 ms on six runs of six (13 seeks on five, 14 on one), seeks still skip
(48 packets on that file, 266 on the single-keyframe clip) and the seek leg has
no mismatch.

**Real, and NOT fixed: the single-keyframe 4K HEVC clip, rapid back-and-forth.**
Ten 16% throws at 150 ms each, on a file where any miss is a walk from frame 0.
The baseline ends that gesture on a cache hit (7 seeks, 6 - 18 ms to the
pointer, six of six; one run in three this morning read 8 seeks and 289 ms).
The final build ends it on a miss on every run: **9 seeks and 302 - 329 ms**,
fifteen of fifteen, before and after the change above. With the skip switched off
it is three of six; with every switch off, one of six. Nothing else about the
leg is worse - hitches read 0 - 1 against 1 - 2, the landing is exact - and the
cause is the improvement in the row above it: each landing on this clip is 25%
shorter, which moves where a scripted gesture's requests fall. **A timed script
cannot say whether a hand sees this.** It is a hand test in section 9, and the
switch to compare with is `TRACE_WALK_SKIP_NONREF=0`.

**The build after that one-line change, re-checked the same afternoon at the
panel.** It is not the binary the full matrix above timed, so: `scrubbar.ps1`
over the whole pool, **PASS, 22 files, 88 legs, `delta 0` throughout**; and the
quick matrix, two reps, against this morning's baseline, 973 values on 15
files: **132 improved, 11 flagged, 0 hard failures**, the 11 being six on the
wrong-rate fixture, three read-ahead costs and ProRes 4444's CPU and release,
all classes already accounted for above. The full 49-file matrix was not run a
third time.


## 8. What did not move, and what was not attempted

- **HEVC seek latency** is still a GOP walk: −6% from 4.3 and no more. The
  window is alive during it.
- **Forward drags on 4K HEVC** still trail (4.5).
- **Open-to-first-picture** is unchanged. Two measured levers were not built:
  opening the audio demuxer after the first paint (50–120 ms of the open on
  files with sound), and returning the first frame after one packet instead of
  after the frame-threading pipeline fills (50–140 ms on 4K long-GOP).
- **Exact frame identity on genuinely irregular VFR** needs a container frame
  table (F2).
- **Scrubbing an image sequence** still loads the pointer frame synchronously;
  the read-ahead only stops speculative loads competing with it.
- **The EXR display mapping** runs on the UI thread and re-measures the float
  range every frame for a HUD readout.
- **8K ProRes 4444 XQ**, 10-bit output, HDR, Cryptomatte, the shuttle buttons,
  mixed-monitor DPI, D3D11VA: untouched, per the brief.

## 9. What is owed

**To the panel: done on 2026-12-18, section 7.4.** The commands, for the next
time a build needs the same gate:

```powershell
.\scripts\measure\refresh.ps1                      # must read 5120x1440 @ 239.999
.\scripts\measure\perfmatrix.ps1 -Set full -Reps 3 -Exe C:\tw_perf\base\Trace.exe -Out C:\tw_perf\base_r3.json
.\scripts\measure\perfmatrix.ps1 -Set full -Reps 3 -Out C:\tw_perf\final_r3.json
.\scripts\measure\perfcompare.ps1 -Base C:\tw_perf\base_r3.json -New C:\tw_perf\final_r3.json
```

About two hours each. **Run the builds alternately on anything it flags before
believing the flag**: seven of nine uncertain flags in 7.4 were a two-hour
session's drift, and two were real.

**To the owner's hand (judgement, at the machine, not over Parsec).**

1. **Press Play on a clip with sound, several times, from a pause and after
   stepping back a few frames.** Was: a visible hitch a moment after starting,
   worse after stepping on phone footage. Now: should start clean. Then set
   `TRACE_AV_PRIME_HOLD_MS=250` and do it again — picture waits ~50 ms longer and
   starts exactly with its sound. Which do you prefer? (The default is the
   immediate one.)
2. **J, then L, on an H.264 or iPhone clip with sound.** Should turn round into
   ordinary playback with sound. This is the path the review caught.
3. **Play the 27-channel multilayer EXR sequence**, forward and J. Was ~15 fps;
   should now read as real time, with the occasional dip. Scrub it and step it:
   stepping should feel immediate.
4. **Scrub the phone footage forward, fast**, default and then with
   `TRACE_SCRUB_GOP_SAMPLE_FWD=1`. Default trails the hand; the switch keeps up
   by jumping keyframe to keyframe, but not on every drag. This is the one that
   needs an eye before anything more is built on it.
5. **Scrub the single-keyframe 4K clip (`16_4kSeedance_9x16_Comfyui_MP4`) back
   and forth, fast, with hard reversals**, default and then with
   `TRACE_WALK_SKIP_NONREF=0`. Clicking to a frame on it is about a quarter
   faster by default. The scripted version of this gesture ends with the
   picture ~310 ms behind the pointer by default and ~12 ms with the switch
   (7.4). Does the default feel worse at the end of a real one?
6. **Close Media, then look at Task Manager** — memory should fall back to a
   couple of hundred MB rather than staying near a gigabyte.

**Decisions.**

- Whether to merge. The panel comparison is done (7.4): one regression found
  and fixed, one open and owed to the hand (item 5 above).
- Which audio start (1) ships.
- Whether forward keyframe hops are worth a second pass (4).
- The release notes' two known-gap entries — "a 27-channel DWAA sequence plays at
  about two-thirds of real time" and "a container stating a wildly wrong nominal
  rate" — are both out of date on this branch and need rewording when it ships:
  to the new figures with their caveats, not to "fixed".
- Part A (the v2 app icon) was skipped: `trace-app-icon-v2.zip` was not in the
  repo root, `assets/` or `assets/source/`, and the brief says not to improvise
  artwork.
