# Trace app icon v2 — triangle on alpha (Windows)

Replaces the tiled icon in `assets/branding/app-icon/` for the Windows build.
Design: "Trace Icon v2" page, option B — the play triangle alone on a transparent
background, filling ~90% of the frame (graphite body, violet-magenta core, spectral edge).

- `trace.ico` — compiled multi-resolution icon: 16, 20, 24, 32, 40, 48, 64, 96, 128, 256 (32-bit RGBA, PNG-compressed)
- `png/windows/trace-{16,20,24,32,40,48,64,96,128,256,512,1024}.png` — transparent PNGs
- `svg/trace-windows-alpha.svg` — vector master (uses mix-blend-mode: screen; render with a browser engine, not QtSvg)

Swap: replace the app's `.ico` referenced by the Windows `.rc` file (and any window-icon
PNGs/`.qrc` entries for the app icon) with these. Same file names as the v1 set where they overlap.
