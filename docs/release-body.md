## Trace v0.4.0-beta.3

**A new volume control and a new app icon, plus a hardware-decode switch for testers who want to
try it.**

Nothing about playback, scrubbing, stepping or frame accuracy changes in this build. It is an
interface release: the volume slider now opens upwards from the speaker instead of pushing the
transport sideways, and Trace has its new icon.

Windows, portable ZIP, x64. Unzip anywhere and run `Trace.exe`. There is no installer by design.

### The volume control

- **Hover the speaker and a slim vertical slider opens above it**, showing the level as a number,
  a track and a thumb. Drag the thumb or click anywhere on the track.
- **Nothing on the transport moves when it opens.** The previous slider slid out sideways and
  pushed Loop and the timeline 76 pixels to the right; this one floats over the picture instead.
- **The speaker icon shows the level at a glance**: full above 50%, a smaller wave from 1 to 50%,
  and crossed out when muted or at zero.
- **The mouse wheel over the speaker changes the level in 5% steps without opening the panel.**
- **It closes on Escape, on a click anywhere else, or 1.5 seconds after the pointer leaves.**
- Clicking the speaker while the panel is open mutes and unmutes. Dragging to zero and then
  clicking the speaker brings back the level you had before the drag. `M` still mutes from the
  keyboard, and the level is remembered between sessions, as before.
- **One part of the design is not built: the blur behind the panel.** Windows cannot blur the
  video underneath it, so the panel is translucent and the picture shows through unblurred. If
  Windows' transparency effects are turned off, the panel is drawn almost solid.
- Checked on both renderers, over a picture and over the empty window. **Not checked**: touch
  screens, and display scaling other than 100% — if the panel looks misplaced or the wrong size
  on a scaled display, that is worth a report with a screenshot.

### The app icon

- **Trace's icon is now the play triangle on its own, with no tile behind it.** Title bar,
  taskbar, Alt-Tab and File Explorer all use it.
- **If Explorer or the taskbar still shows the old icon, that is Windows' icon cache**, not the
  build. It usually clears after signing out and back in.

### Hardware decode, for testers only

- **`TRACE_HWDEC=d3d11va` decodes H.264 and HEVC on the GPU. It is off by default and is expected
  to stay off.** On the development machine it measured *slower*, not faster: about 19 ms added
  to every 4K frame, which took a 4K 60fps clip from full real time to about 64% with dropped
  frames. Copying each frame back from the GPU costs more than the decode it saves, and that
  machine's CPU decode was already cheap.
- **It could still win on a machine with a slow CPU and a capable GPU**, which is exactly what
  cannot be measured from here. If 4K H.264 or HEVC playback struggles on your machine, try it
  and report both runs.
- **The diagnostics say which path a file is actually on.** The HUD reads `dec-path software` or
  `dec-path d3d11va`, with the number of frames that really came off the GPU beside it. ProRes
  has no GPU path at all and always reads `software`, with the reason printed.
- With it on, the picture uses a softer downscale than the default path. That is a known cost of
  the switch, not a fault to report.

### For testers

- **Your Windows version, your GPU, and every monitor's resolution, refresh rate and scale
  factor.** All of them, not just the main display.
- **A screenshot of the diagnostics HUD.** Press `H` to show it. Nearly every question about
  playback, scrubbing or audio is answered by that one block of text, and it is the only window
  anyone here has into a machine they cannot sit in front of.
- **Mixed-DPI setups especially.** If you run two or more monitors at *different* scale factors —
  100% on one and 125%, 150% or 175% on another — drag the Trace window between them, resize it
  on each, go fullscreen on the secondary one and press Escape, and open the volume panel on
  each. Worth reporting: the picture no longer filling the window, the window coming back the
  wrong shape, or the volume panel sitting in the wrong place.
- **Open a clip straight off your phone and step through it**, as in beta.2. Use the arrow keys
  and Go to Frame (`Ctrl+G`), and say if any frame looks like it is not the one you asked for.

Help ▸ Report an Issue opens a pre-filled mail with the build identity, the GPU and the decode
path already in it.

### Known and unchanged

- **A file whose container reports a wildly wrong nominal frame rate can be partly unreachable.**
  Trace maps "frame N" to a timestamp using the rate the container states; if that rate is a large
  multiple of the real one — which happens when frame durations are irregular, as some screen
  capture and AI export pipelines produce — then Go to Frame and the End key can only reach the
  first part of the clip. Measured on a deliberately pathological test file whose stated rate is
  five times its real one. Known, understood, not fixed in this release.
- **Heavy multilayer EXR sequences do not play at full real time.** A 27-channel multilayer DWAA
  sequence at 1920×1080 plays at roughly **15 frames per second — about two-thirds of real time**.
  **This is considered acceptable for review on this difficult file class, and it is not full
  real-time playback.**
- **Single-layer EXR and PNG sequences are unaffected and hold real time** — 99.9% and 100.0%,
  with no frames skipped.
- **The first play of any EXR sequence is roughly half speed** while Windows fills its file cache.
  Press Home and play it again; the second pass is the real figure. This is the operating system,
  not Trace.
- **Play can stutter for one frame at the very start on a file with sound, and after stepping or
  scrubbing on long-GOP files.** Known and measured; the fix is in review and is not in this
  build.
- **8K ProRes 4444 XQ does not reach real-time playback**, and this is understood rather than an
  open bug: best measured is **13.64 fps (56.9% of real time)** at full quality with every frame
  shown, decode-bound at the CPU's own ceiling for that codec. No further work is planned here.
- **Very high-bitrate media will not stream cold from LucidLink.** Cold remote delivery measured
  around 600–800 Mbps, so a multi-gigabit-per-second plate cannot play at real time from a cold
  cache. Once warm it plays at whatever the local CPU can do.
- **A small window-position drift on multi-monitor setups with different display scaling**: going
  fullscreen and back on a secondary monitor at 150% can land the window about 7 pixels higher
  than it started. Size is unaffected. Known, not yet patched.
- **The title-bar freeze is unchanged and closed as understood, not fixed.** Pressing and holding
  the real Windows title bar freezes the app for about half a second before the window starts
  moving. It is Windows itself, and fixing it would mean reimplementing the title bar by hand,
  taking Snap, Aero Shake and multi-monitor drag with it.
- There is no keyboard control for the volume level; `M` mutes and the wheel adjusts.
- 10-bit output is still deliberately not in this build.
- HDR/PQ material gets the right colour matrix but no tonemap.
- Audio during scrubbing, reverse playback and off-speed (J/L) playback is deliberately silent.

### Rollback knobs for this release

| knob | effect |
|---|---|
| `TRACE_VOLUME_FLYOUT=0` | the previous volume slider, sliding out sideways beside the speaker — the A/B for anything about the new panel |
| `TRACE_VOLUME_SLIDER=0` | mute-only button, no slider of either kind |
| `TRACE_RENDERER=cpu` | the software renderer — first thing to try if the picture looks wrong |
| `TRACE_SEEK_OVERSHOOT_RESEEK=0` | the beta.2 seek fix off — the A/B for anything that feels different about stepping or Go to Frame |
| `TRACE_SEQ_PREFETCH_STRIDE=0` | image-sequence prefetch back to the fixed one-frame-either-side window |
| `TRACE_FS_MAG_FILTER=0` | fullscreen magnification back to the sharp sampler |
| `TRACE_MARK_ANIM=0` | empty-state mark held still |
| `TRACE_SCRUB_PAINT_GATE=0` | the scrub paint gate off |

There is no knob for the icon; it is the same build with different artwork.

### Other knobs, if you are testing something specific

| knob | effect |
|---|---|
| `TRACE_HWDEC=d3d11va` | GPU decode for H.264 and HEVC, described above. Off by default. |
| `TRACE_COLOR_LUT=<path>` | load a LUT at startup without going through the dialog |
| `TRACE_COLOR_VIEW=<config>` | configure a display/view transform at startup; optionally `<config>\|<input>\|<display>\|<view>` |
| `TRACE_SEEK_LOG=1` | one line per seek to `%TEMP%\trace_seeklog.txt`, including any overshoot re-seek |
| `TRACE_IO_READAHEAD=1` | read-ahead buffering for remote storage. Correctness-verified, but **not validated against a real remote mount**. |
| `TRACE_PLAYBACK_QUEUE=2` | decode up to N frames ahead on a background worker. Worth roughly +10% on very heavy material; depth 1 is measured *worse* than off. |

### If something is wrong

Help ▸ Report an Issue opens a pre-filled mail with the build identity in it. Press `H` to show
the diagnostics HUD and include a screenshot — nearly every question about playback, scrubbing or
audio is answered by that one line of text.
