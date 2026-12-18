# Volume control — option 1a (vertical flyout)

Behaviour: click (or hover) the speaker button to open a slim acrylic slider above it, with a numeric readout.
The scroll wheel over the button also adjusts the volume without opening the slider. Clicking the speaker while it is open mutes.
The transport strip stays one row and nothing in it moves.

## Artwork (white, transparent, 24-grid, same contract as the other glyphs)
- volume.svg / -24 / -48: level above 50% (speaker + two waves)
- volume-low.svg / -24 / -48: level 1–50% (speaker + one wave)
- volume-muted.svg / -24 / -48: muted or 0 (speaker + x)
While the flyout is open, the button gets the active background: rgba(255,255,255,0.08), radius 6.
No hover/pressed variants: those are the draw-time brightness multiplier (x1.35 / x0.72).

## Flyout (code-drawn, not artwork)
- Panel: 38 x 118 logical px, radius 8, fill rgba(24,24,28,0.88), 1 px border rgba(255,255,255,0.10), acrylic blur 20 px
  (solid #14161A ~96% when Windows transparency effects are off)
- Position: centred horizontally on the speaker button, bottom edge 10 px above the transport strip
- Padding 12 px top/bottom; readout above the track, gap 8 px
- Readout: 0–100, 10.5 px Segoe UI Variable, tabular numerals, rgba(255,255,255,0.85)
- Track: 4 px wide, radius 2, rgba(255,255,255,0.22); fill #5AC8E8 from the bottom
- Thumb: 12 px white circle, shadow 0 1px 4px rgba(0,0,0,0.55)
- Closes about 1.5 s after the pointer leaves the button and flyout, or on Esc / click outside
- reference/flyout-65pct@1x.png and @2x.png show the panel at 65%, for matching only, not for loading

## Do not swap these in yet
Volume isn't shipped yet, so these go in assets/source/windows11-redesign/common/ (or a volume-1a package folder),
not assets/interface/, until the control exists.
