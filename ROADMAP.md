# Roadmap

## 0.1.0: released

## Next: widescreen for the other levels

- Only level 1 (map in WRAM at $7E:5400, ring column = $6E + col, row = $70 - 18 + row) is widescreen. Other levels leave the BG1 ring built from compressed ROM data, with no full map in RAM; at 4:3 fallback now. Needs the ring-column builder found and driven for the margin columns (or the level data decoded once at level start).

## Verification gaps

- Run the Windows build on real hardware (it was cross-compiled and never run).
- Only level 1 (Cotton Island beach) was checked for widescreen: terrain margins, actors, HUD. Other levels, bosses and the later map areas are unverified: BG2 may scroll with parallax there, and some levels may use different BG layouts or screen shake.
- Right/left level ends were only checked by playing; no exhaustive pass.
- Pause and the level title card use the plain centred 4:3 picture (no widescreen).
- Audio during transitions, 16:9 vs 21:9 on real displays.

## Ideas

- Widescreen pause screen and map.
- Auto-resume, screenshot hotkey.
- Per-level widescreen checks and fixes.
