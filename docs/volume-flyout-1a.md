# The vertical volume flyout — record (2026-12-18)

Owner decision, 2026-12-18: build the designer's **option 1a**, a slim vertical
slider that opens above the speaker button. It **supersedes the inline slider
(option 1b, 2026-08-20, `docs/volume-slider.md`) as the default volume control.**
The inline slider is not removed: `TRACE_VOLUME_FLYOUT=0` selects it on the same
binary, and `TRACE_VOLUME_SLIDER=0` still removes the volume control altogether
and restores the mute-only button.

The delivery is committed untouched at
`assets/source/windows11-redesign/volume-1a/`. Its README is the spec. One line
in it is out of date and is recorded here so nobody acts on it: it says *"volume
isn't shipped yet"*. Volume has shipped since August; what was not built was
this layout of it.

## What ships

- **Hovering the speaker opens a 38 × 118 panel above it**, centred on the
  button, its bottom edge 10 px above the transport strip. It shows the level as
  a number over a vertical track with a 12 px thumb. **Nothing on the strip
  moves** — the inline slider pushed Loop and the timeline 76 px to the right
  every time it opened, and that is the practical difference between the two
  designs.
- **The speaker shows the level**: `volume` above 50, `volume-low` for 1–50,
  `volume-muted` for muted or 0. Taken on the same whole percent the readout
  prints, so the glyph and the number cannot disagree at a boundary. While the
  flyout is open the button carries the design's active background (white at
  0.08) in place of the hover plate.
- **The scroll wheel over the speaker changes the level without opening the
  flyout** (5% a notch, as before). Over an open flyout it adjusts and keeps it
  open.
- **Clicking the speaker while the flyout is open mutes**, which is what a mouse
  always does, because hovering has already opened it. A press that arrives with
  no hover before it (touch, or the flyout just closed with Escape under a
  parked pointer) opens it instead.
- **It closes** 1.5 s after the pointer leaves both the button and the panel,
  on Escape, or on a click anywhere else. A click elsewhere still does what it
  would have done: the flyout is not modal, so pressing Play with it open plays
  and closes it.
- Everything about what the level *means* is unchanged and is the host's:
  volume is a sink gain and never the clock, a drag to zero reads as muted and
  the next speaker click restores the level the drag started from, raising the
  level while muted unmutes, and the level persists between sessions. See
  `docs/volume-slider.md`; none of that code moved.

## What is drawn, and from what

**The slider is drawn in code. Nothing is loaded from the package's PNGs except
the three speaker glyphs.** The two files under `reference/` are the designer's
render of the panel at 65% and are for matching only; they are not embedded.

Every piece is an atlas cell, rasterised once and blitted, like the rest of the
transport:

| piece | how |
|---|---|
| panel | one small rounded-rect raster, drawn as a top slice, a bottom slice and the band between them. Only the band is stretched, vertically, and every row of it is the same |
| readout | ten digit cells with tabular figures; a level is at most three of them, so dragging re-rasterises nothing and uploads nothing |
| track | the timeline's own track cells turned on end — the white-0.22 patch, the accent patch, and the 4 px cap circle sliced top and bottom instead of left and right |
| thumb | a 12 px white disc with its shadow baked into the cell, so it travels as one blit |

The numbers are the README's where it gives them. Where it leaves a term
implicit they were **measured off its own reference render**
(`flyout-65pct@1x.png`): the readout's line box is rows 13–25, the track runs
rows 34–105, the thumb's centre sits on the level and so overhangs each end of
the track by its radius, and the shadow's falloff below the thumb reads 0.28,
0.19, 0.11, 0.05, 0.02 at 0–4 px.

**The level is quantised to whole percent while dragging.** The flyout prints an
integer; an unquantised drag could leave 0.4% playing under a readout of `0` and
a muted glyph.

## The one thing in the spec that is not built: the 20 px acrylic blur

The README asks for *"acrylic blur 20 px"* behind the panel. This project has
already measured both routes to that and neither exists:

- No Windows backdrop (Mica, Acrylic, `DwmEnableBlurBehindWindow`) reaches the
  client area — the D3D11 surface covers all of it — and a DWM backdrop blurs
  the *desktop behind the window*, not the video behind the panel
  (roadmap step 10, 2026-08-18).
- A painted blur of the video stood in for it on the top strip and was removed
  on 2026-08-19, because under a translucent fill it measured as the worst
  combination for legibility.

So the panel is the README's fill at its own 0.88 alpha with the picture
showing through **unblurred**, and the README's own fallback — solid `#14161A`
at about 96% — when Windows' transparency effects are off. That setting is read
by the same code that reads it for the top strip and follows a change live.

A real blur of the video under the panel would be a second render pass in each
renderer. It is possible, it is not small, and it was not started.

## The switches

| | |
|---|---|
| default | the vertical flyout (1a) |
| `TRACE_VOLUME_FLYOUT=0` | the inline slider (1b), exactly as it shipped: layout, glyphs, wheel behaviour, timing |
| `TRACE_VOLUME_SLIDER=0` | no volume control; the mute-only button |

The dev HUD's audio line reads `vol N% (flyout)` or `vol N% (inline)`, so which
control a build is running can be read off the build rather than off the
command line.

## Accessibility

Still nine proxies, in the same reading order. The Volume proxy (role Slider)
has an empty rectangle while the flyout is closed and the panel's rectangle
while it is open; its description says where the slider is and that Escape
closes it. Opening the flyout bumps the layout revision without re-laying the
strip, which is what re-syncs that one proxy.

## Files

`src/render/OverlayModel.{h,cpp}` (all of the control), `src/ui/ViewerWidget.h`
and `src/ui/TopChrome.{h,cpp}` (Escape and the transparency setting, passed
through), `src/app/MainWindow.cpp` (Escape in both window states, the HUD
token), `src/app/OverlayAccessibility.cpp` (the description),
`app/resources.qrc` and `assets/interface/common/` (the `volume-low` glyph, and
`volume` / `volume-muted` re-copied from this package),
`scripts/measure/volumeflyout.ps1` (the check).

## Measured (2026-12-18, physical panel 5120x1440 @ 239.999 Hz, dpr 1)

`scripts/measure/volumeflyout.ps1`. It reads pixels, never a formula: the level
is read from where the thumb is, a state from how much of the panel's rectangle
differs from the closed capture. It runs over the **empty state** by default, so
the panel composites over a known black and a cross-renderer diff sees the
flyout rather than the video's own renderer difference.

| check | d3d11 | cpu |
|---|---|---|
| hover opens the panel where the spec puts it | 4,436 of 4,484 px change | same |
| the strip does not re-lay (Loop's cell) | 0 px change | 0 |
| seven wheel notches down from 100 | thumb reads 65 | 65 |
| the panel at 65% against the designer's render | mean channel delta **1.31** | 1.31 |
| Escape closes it, pointer still on the button | 0 px left | 0 |
| the wheel with it closed does not open it | 0 px, and the level moved to 70 | same |
| a drag off the bottom | thumb reads 0, speaker reads muted | same |
| the speaker click then restores | 70 | 70 |
| 40% shows the low glyph | yes | yes |
| still open 0.7 s after the pointer leaves, closed by 2.4 s | yes / yes | yes / yes |
| a click on the picture closes it | yes | yes |

All fifteen pass on both renderers, and again on d3d11 over a real clip, where
the HUD reads `vol 40% (flyout)` at the end.

**The rollback**: `-Mode inline` (`TRACE_VOLUME_FLYOUT=0`) draws **0 px** above
the speaker on hover and slides the inline slider out beside it (583 px). That
leg is also the negative control for the first row of the table: the same
measurement, on a build state with no flyout, reads zero.

**Against the reference.** The maximum single-channel difference is 179, in the
digits: a browser's text rasteriser and Qt's do not put the same pixels on a
"65". The panel, track, fill and thumb are what bring the mean to 1.31. The
readout sits one pixel above the padding line because that is where the
reference's digits measure.

**Across the two renderers**, every capture of the run compared whole-window:

- closed, and open with the pointer away: **0 px differ, max channel delta 0.**
  The flyout itself is byte-identical on the two.
- open with the pointer on the speaker: 38 - 44 px at max delta 1, all inside
  the speaker glyph. That is the hover brighten on glyph ink and predates this
  work: the build without the flyout reads 12 px at delta 1 hovering the same
  button (a smaller glyph).

**The first cut was not identical, and the reason is one this project has
recorded twice.** The panel's middle was a two-row sample stretched down the
panel, on the argument that identical rows leave two samplers nothing to
disagree about. Measured: 98 px at delta 1, exactly the right-hand border column
for the height of the stretch. It is tiled 1:1 now. Same lesson as the strip
background (12,511 px, then 3,594): the argument is true of the source and says
nothing about the samplers.

**What the thumb can show.** It is snapped to whole pixels along a 71 px track,
so 40% draws where 39.4% would. The readout and the HUD carry the exact number.

## Regression (same day, same panel, the flyout build)

Against a control built from the same base without the flyout:

- `scrubbar.ps1`, whole pool: **PASS, 22 files, 88 legs, `delta 0` throughout.**
- 4K H.264 cadence, two runs each, no audio, scratch settings: flyout build
  **100.0% / 100.0%** of real time, `drop 0`, `rephase 0`, `handler>budget 0 of
  119` (max 4.5 / 3.9 ms), all 119 gaps in the ~1x bucket; control 100.0% /
  100.0%, `0 of 119` (max 4.0 / 4.0). The flyout costs nothing while closed: it
  adds no quad and no timer until it opens.
- `overlay.ps1`, both renderers: every leg PASS (End/Home, mute, loop; loop
  accent 0 / 65 / 0 on d3d11 and 0 / 51 / 0 on cpu, the recorded figures).
- `emptystate.ps1`: launch reads mark 59x68, offset +0.5, hint 169x14, gap 44,
  the recorded figures; transport PASS on both renderers.
- **The inline slider, selected with `TRACE_VOLUME_FLYOUT=0`**
  (`volumeslider.ps1`, which sets the switch itself now): on 18 -> 325 px and
  PASS, off 18 / 18 and PASS, persist stores 0.75 and PASS. The August figures
  to the digit, so the rollback is the control it claims to be.
- `transitions.ps1 -All`: **25 of 25.**
- UI Automation: nine named controls in the same order; Volume is parked while
  the flyout is closed and reads the panel's rectangle exactly (38x118 at the
  panel's screen position) while it is open.
- Renderer, window-shape and EXR-channel selftests green;
  `verify_trace_assets.py --strict` passes at 35 embedded files (33 + the two
  `volume-low` renditions), with no edit to the script.

## Not done

- **The acrylic blur** (above).
- **Keyboard control of the level.** There was none with the inline slider
  either; `M` mutes and the wheel adjusts.
- **Touch.** The open-on-press path exists for it and was only reasoned about;
  this machine has no touch screen.
- **Any scale factor but 100%.** Every rect is snapped and derived from the
  scale, like the rest of the strip, and the harness refuses to run at another
  DPI rather than aim wrong. Unmeasured.
## Owner sign-off (2026-12-18)

The feel test is done and passed: *"new volume control feel good ... lets lock in
both"*. Open on hover, the 1.5 s collapse and the wheel not opening the panel are
therefore settled behaviour. The sign-off covers the build as tested, so it does
not cover the four items above, none of which were in it.

