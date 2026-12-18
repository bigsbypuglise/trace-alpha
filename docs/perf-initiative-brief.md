# Trace — playback and scrubbing performance initiative, plus app icon v2

**Charter for one long autonomous session. Owner: Anj. Repo: `bigsbypuglise/trace-alpha`,
working copy `C:\Users\andre\Documents\Claude_Cowork\Trace_Windows`.**

There are two jobs here. **Part A (the icon swap) is small and goes first, on its own branch.**
**Part B (the performance initiative) is the real work.** Part C says how both get to GitHub.

Act as a principal engineer for professional media playback: decoding, GPU presentation,
threading, memory, and review-tool behaviour. This is an engineering assignment, not a
recommendations document. Do the work, measure it, and report honestly.

---

## 0. Ground rules — these outrank everything below

This repo has months of measured history. The single biggest way to waste this session is to
rediscover, rebuild or re-argue something that is already recorded.

1. **Read before proposing.** `CLAUDE.md` is very large; read at minimum *What Trace is*,
   *Build and test*, *Architecture*, *Decisions already made — don't relitigate casually*,
   *Where scrub stands* and *Working conventions*. Then read the docs for whichever area you
   are about to touch — at minimum `docs/mp4-playback-review.md`, `docs/mp4-phase2.md`,
   `docs/mp4-hwdec-f1.md`, `docs/scrub-reliability-phase.md`, `docs/scrub-gop-sampling.md`,
   `docs/scrub-population-sweep.md`, `docs/reverse-shuttle-plan.md`,
   `docs/async-decode-queue-design.md`, `docs/async-decode-queue-stage-one.md`,
   `docs/exr-dwaa-stage-decomposition.md`, `docs/exr-prefetch-shipped.md`,
   `docs/gpu-initiative-plan.md`.
2. **Settled results stay settled unless you bring a new measurement.** A recorded decision
   may be reopened only with (a) a measurement that contradicts the recorded one, taken with a
   control, and (b) an explanation of why the earlier result came out the way it did. Known
   examples you must not re-derive from first principles:
   - D3D11VA hardware decode is built (`TRACE_HWDEC`, default off) and measured as a net loss
     on this machine. Do not turn it on by default or rebuild it. A *different* design
     (for example one with no copy-back) is in scope only as a measured proposal.
   - The warm-up fix for EXR prefetch is ruled out. Prefetch policy tuning cannot reach
     24 fps on the 27-channel DWAA sequence; the recorded lever is **off-thread EXR reads**.
   - Phases the owner has accepted (forward playback, real-time scheduling, bidirectional
     scrub, SDR D3D11 path, the shuttle engine) are accepted at their stated width. Improve
     them only with a before/after that shows no regression.
   - Deferred by the owner and out of scope here: 10-bit output, HDR tonemapping,
     Cryptomatte, grading controls, the 2x/5x/10x/30x interface, mixed-monitor DPI.
3. **Check the display before any pacing measurement.** Run `scripts/measure/refresh.ps1`.
   The physical panel is 5120x1440 @ 239.999 Hz; Parsec presents ~1920x1200 @ 60 Hz and
   `parsecd` runs as a daemon. **No cadence, smoothness, drop/repeat or pointer-to-picture
   figure taken over Parsec or at 59/60 Hz is valid.** If the display is wrong, take only
   display-independent measurements (decode cost, handler time, frame identity from burn-in,
   seek latency, memory) and say so at the top of every record.
4. **Every number needs a control run** at the same duration, window size and binary lineage.
   Prove each new instrument can fail before trusting it reading clean — `stalls 0 of 0` once
   hid a 512 ms freeze. Synthetic input has produced false negatives twice; anything
   input-timed is finally judged by the owner's hand, so list it as owed rather than claiming it.
5. **`V:\` (LucidLink) is live client storage and strictly read-only.** Never write, stage or
   browse there.
6. **Do not silently trade quality for speed.** No hidden reduction in resolution, bit depth,
   colour accuracy or frame accuracy. Any trade is explicit, measured, behind a `TRACE_*`
   switch, and off by default unless the owner's existing rule already covers it (fidelity
   is owed to the frame the user *stops* on, not the frames passing during a drag or shuttle).
7. **Trace is Windows-only.** Do not spend time on cross-platform abstractions. Do not add
   formats. Do not change the interface, layout or visual identity.
8. **Dependencies are pinned.** Qt 6.11.2, FFmpeg 9.0.1, OIIO 3.1.14.0, OCIO 2.5.2, vcpkg at
   `17f35ad2`. The vcpkg pin never moves backwards. No toolchain upgrades in this session.

Ask the owner only for real blockers or irreversible decisions. Otherwise use judgment, state
the reading you took, and keep going.

---

## Part A — App icon v2 (do this first)

The owner has chosen a new app icon: the larger play triangle on alpha, no tile.

**Input:** `trace-app-icon-v2.zip`. Look for it in the repo root, then `assets/`, then
`assets/source/`. If it is not there, skip Part A, say so in the final report, and continue
with Part B — do not improvise artwork.

1. Branch `branding/app-icon-v2` from `main`.
2. Keep the untouched delivery as a master: copy the zip to
   `assets/source/trace-app-icon-v2/` (the repo's rule is that `source/` is never edited).
3. Unzip into `assets/branding/` so the working copy is `assets/branding/app-icon-v2/`.
   **Leave the v1 `assets/branding/app-icon/` folder in place.**
4. Point the Windows build at v2:
   - `app/trace.rc` → `../assets/branding/app-icon-v2/trace.ico`
   - `app/resources.qrc` → the four `/icons` entries (`trace-16`, `-32`, `-48`, `-256`) read
     from `../assets/branding/app-icon-v2/png/windows/`. **Keep the aliases unchanged** so
     `src/main.cpp` (`appIcon.addFile(":/icons/trace-NN.png")`) needs no edit. Mind the
     comment rule in `.qrc` (no double hyphen inside an XML comment).
   - Grep for any other reference to `branding/app-icon/` (CMake, workflow, packaging
     scripts, `scripts/verify_trace_assets.py`) and update what the Windows build reads.
5. Verify, do not eyeball:
   - Confirm `trace.ico` actually contains 16, 24, 32, 48, 64 and 256 px images, and each PNG
     is the pixel size its name claims.
   - `python scripts/verify_trace_assets.py assets --strict` must pass. It derives the `.ico`
     path from `trace.rc`; if `--app-icon` hardcodes `branding/app-icon`, make it follow the
     path the `.rc` names rather than weakening the check.
   - `git ls-files assets/branding/app-icon-v2 assets/source/trace-app-icon-v2` after adding —
     `git add` succeeding is not evidence the files were added.
6. Rebuild and check the icon in the **taskbar, Alt-Tab, Explorer (small and large icons) and
   the window title bar**. Windows caches icons aggressively: if the old one shows, refresh the
   cache (`ie4uinit.exe -show`) or check a freshly copied exe before concluding the swap failed.
   Capture a screenshot of each surface into the record. Check the 16 px rendition against
   both a dark and a light taskbar, since the new icon has no tile behind it.
7. Update `assets/README.md` and the icon paragraph in `CLAUDE.md`. Commit as one revertable
   commit (`branding: app icon v2 …`).

No change to interface glyphs, the transport, or the macOS files' role. Art-only.

---

## Part B — Performance initiative

### B1. Objective and priority order

Make Trace measurably faster, smoother and more consistent, without giving up frame accuracy.
The owner's standing priority is that performance outranks every interface feature. Work in
this order, by owner pain:

1. **MP4 (H.264 / H.265) playback and scrubbing consistency.** This is the owner's main
   complaint: it does not behave the same from file to file and run to run. Variance matters as
   much as the median here — hunt P95/P99, first-seconds-after-open behaviour, scrub-to-play
   transitions, VFR and odd-GOP files, and anything that differs between a cold and warm run.
   Start from the open findings in `docs/mp4-playback-review.md` (software decode on the UI
   thread, the constant-frame-rate index assumption, and the rest of the F-list) and
   `docs/mp4-phase2.md`.
2. **EXR sequence playback.** A load is ~42 ms synchronous on the UI thread against a 41.67 ms
   budget; multilayer DWAA plays at roughly two-thirds of real time. Off-thread EXR reads is
   the recorded lever and has been waiting for its own phase. Measure, propose, then build —
   the async decode queue's stage one returned +10% against a predicted +22% because
   conversion rides with decode, so decompose the stages before predicting.
3. **Everything else in the pipeline**, ranked by what the baseline shows: ProRes
   (422 HQ / 4444), PNG and other sequences, reverse playback on long-GOP at high speeds
   (the open keyframe-snap question), cache policy, GPU upload and conversion, UI-thread work.

### B2. Map the pipeline as it is

Confirm from the code, not from this brief: every format, codec, bit depth, pixel format and
colour path Trace currently opens, and the thread each stage runs on from storage through
decode, conversion, cache, upload, OCIO/display transform and present. Much of this is already
written down in `docs/mp4-playback-review.md` §1 — verify it is still true and extend it to
the EXR/sequence path instead of rewriting it.

### B3. Baseline first

**Extend the harness that exists; do not build a second one.** `scripts/measure/` already
has the instruments (`play.ps1`, `cadence.ps1`, `scrub.ps1`, `scrubsweep.ps1`, `revplay.ps1`,
`mp4matrix.ps1`, `mp4accuracy.ps1`, `stepcost.ps1`, `seqcadence.ps1`, `seqreverse.ps1`,
`seqstep.ps1`, `shuttleland.ps1`, `decbench`, `gopprobe.ps1`, the burn-in readers, and the
corpus generators). Read `scripts/measure/README.md`. Add a single entry point that runs the
whole matrix and writes one machine-readable result file (CSV or JSON) plus a comparison
script that diffs two result files and fails on regression beyond a stated tolerance, so a
future session can detect regressions with one command.

Cover, per supported format and its meaningful variants (resolution, frame rate, bit depth,
GOP shape, channel count):

- open-to-first-frame latency
- sustained forward and reverse playback as % of real time, with dropped/repeated frames
- continuous scrub, random seek, exact-frame seek, single-step both directions
- rapid direction changes; scrub-to-play transition
- per-stage cost: read, decode, convert, upload, colour, present
- UI-thread handler time and stalls; CPU, GPU, RAM, VRAM; storage throughput
- median, P95, P99; cold cache and warm cache reported separately

Use real production media where the owner has nominated it; otherwise the repo's synthetic
corpus. **Label every figure as real media, synthetic, or estimate.** Keep the baseline
binary (rebuild the parent commit in the same build directory and verify by hash — a control
exe copied out of `build/app/Release` will not start).

Then rank bottlenecks by measured impact and write a short prioritised plan into the report
before building.

### B4. Where to look

Investigate all of these; build what the measurements justify.

- **Decode:** decoder threading and FFmpeg configuration per codec, decoder reuse across
  seeks, keyframe index and GOP-aware seeking, avoiding redundant decodes, moving decode and
  conversion off the UI thread where it still runs there, intraframe vs long-GOP strategies.
- **Scrub and seek:** newest-target-wins, cancellation of stale requests, no accumulation of
  obsolete jobs, direction-aware prefetch where measurement supports it, random-access
  latency. **The frame shown after release is always exactly the requested frame.**
- **Reverse:** GOP-aware reverse decode, reverse cache sizing and reuse, direction changes
  without a pipeline reset.
- **Memory and cache:** byte-bounded caches that account for the difference between 8-bit
  video, float EXR and multilayer frames; buffer and texture pools; eviction that does not
  thrash; flat memory over a long session (run one — at least 30 minutes of mixed use).
- **GPU and present:** copies between decode and texture, upload cost, GPU-side pixel
  conversion and colour transform, unnecessary sync points, frame pacing. Both renderers
  (`d3d11` and `TRACE_RENDERER=cpu`) must keep agreeing — re-run `overlay.ps1` and
  `banddiff.ps1` after any change that touches composition.
- **Sequences and EXR:** off-thread reads, per-format read strategy (PIZ and DWAA behave
  oppositely under prefetch — that is by design), channel subset reads for multilayer files,
  OCIO stage cost.
- **UI thread:** blocking calls, lock contention, timeline and HUD updates that compete
  with presentation, redundant repaints.

Architecture is open — dedicated decode workers, separate interactive and sustained paths,
priority scheduling, per-codec backends — but judge each option on measured gain, stability
and complexity, and prefer a targeted change when it gets the same result. Where useful,
check how Open RV, DJV and mpv solve the same problem, and the FFmpeg, Qt, OIIO and OCIO
documentation. Use only documented or open-source behaviour, and respect licences (Trace
ships a minimal LGPL FFmpeg build; do not pull in GPL code).

### B5. Targets

Where the media and hardware allow: real-time 4K-and-above forward playback; real-time 1x
reverse; scrubbing that tracks the hand; near-instant cached frame access; fast exact
seeking; consistent pacing with minimal drops; immediate direction changes; a responsive UI
under heavy decode. Derive timing budgets from the media frame rate and the panel's refresh
rate. Where a target cannot be met, say why and what the floor is.

### B6. Must not regress

Frame accuracy and frame order; exact scrub release and exact shuttle landing; stepping;
audio state and A/V sync; image quality; colour management, LUTs and the `C` bypass; alpha;
EXR pass cycling; every format that opens today; every existing control, shortcut and
`TRACE_*` escape hatch; stability; the interface as it looks and behaves now.

Each behaviour-changing optimisation ships with its own `TRACE_*` control switch so it can be
A/B'd and rolled back, as the existing ones do.

### B7. How to run the work

1. Branch `perf/playback-scrub-initiative` from `main`. Mark the baseline with a **local tag
   that does not start with `v`** (for example `perf-baseline-261208`) — tags matching `v*`
   publish a release.
2. Baseline → rank → plan → build in small stages → rebuild and re-measure after each stage →
   compare to baseline → look again. Do not stop at the first win; continue until the
   remaining opportunities are either addressed or written down with a reason.
3. One coherent, revertable commit per validated change, in the repo's commit style
   (`perf:`, `playback:`, `fix(windows):`, `docs:` …). A change that measures as a loss is
   reverted or left off behind its switch, and recorded — negative results are deliverables
   here.
4. Build locally with the commands in `CLAUDE.md` before every push; keep code inside the
   `TRACE_WITH_FFMPEG` / `TRACE_WITH_OIIO` guards.
5. Mind the recorded traps (PowerShell 5.1 stderr promotion, stride-aware pixel diffs,
   `dumpbin /dependents` over every DLL, the `.gitignore` anchoring).

### B8. Independent review before calling it done

Review the finished diff as if another engineer wrote it. Look specifically for: races,
deadlocks, leaks (CPU and GPU), unbounded queues, cache invalidation errors, thread
starvation, stale-frame presentation, off-by-one frame indexing, timing drift, colour
regressions, behaviour on hardware other than this box (no D3D11, integrated GPU, fewer
cores), per-format regressions, and optimisations that only moved a bottleneck. Fix what you
find. Then run the full regression matrix and a long-session stress run.

### B9. Deliverables

- `docs/perf-initiative-report.md`: validity section first (display state, build, what could
  not be measured); original architecture; ranked bottlenecks; what changed and why;
  before/after by format for playback, reverse, scrub, seek, step, CPU/GPU/RAM/VRAM;
  regression results; negative results; remaining limits; hardware notes; recommended next
  work.
- The benchmark entry point and comparison script from B3, documented in
  `scripts/measure/README.md`.
- `CLAUDE.md` Roadmap and Decisions sections updated so the next session starts current.
- **A short list of hand tests owed to the owner at the machine** — anything about feel,
  smoothness or input timing that an instrument cannot settle.

---

## Part C — Git and GitHub

- Remote is `origin` → `https://github.com/bigsbypuglise/trace-alpha.git`. Do not
  search-and-replace `trace-alpha` anywhere. Confirm push access with a read-only
  `git ls-remote` before relying on it.
- **Stage files by explicit path. Never `git add -A` at the repo root.** The working tree
  has untracked items that are not part of this work and must stay uncommitted:
  `AGENTS.md`, `260820_temprecordings/`, `_handtest_260825/`, `_spent_tests/`,
  `Run Trace (mark animation).bat`. Commit this brief as `docs/perf-initiative-brief.md`.
- **Part A:** push `branding/app-icon-v2` as soon as it is verified, and open a pull request
  to `main`.
- **Part B:** commit locally as you go; **push `perf/playback-scrub-initiative` once the work
  and the B8 review are complete**, and open a pull request to `main` with the report's
  summary as the description. A push cancels that ref's in-flight CI run, so push once, at a
  coherent point, not in bursts.
- After each push, wait for the `windows-release` workflow and confirm it is green and the
  `trace-windows-x64` artifact exists. A red run is your problem to fix before finishing.
- **Do not merge to `main`, do not push a `v*` tag, and do not publish a release.** Those are
  the owner's calls after his hand test. If `gh` is unavailable, give the compare URLs instead
  of opening the PRs.

## Final message to the owner

Keep it short: what got faster and by how much (real vs synthetic labelled), what did not
move, what was reverted, the two branch/PR links and CI status, the hand tests owed, and any
decision that needs him.

Success is not the amount of code changed. It is demonstrably faster, smoother, more
consistent, frame-accurate playback across what Trace opens today — proven against a control.
