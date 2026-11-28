# Roadmap

## 0.1.0: released

## Verification gaps (do these first)

- Run the Windows build on real hardware (it was cross-compiled and never run).
- Only level 1 (Cotton Island beach) was checked for widescreen: terrain margins, actors, HUD. Other levels, bosses and the later map areas are unverified: BG2 may scroll with parallax there, and some levels may use different BG layouts or screen shake.
- Right/left level ends were only checked by playing; no exhaustive pass.
- Pause and the level title card use the plain centred 4:3 picture (no widescreen).
- Audio during transitions, 16:9 vs 21:9 on real displays.

## Ideas

- Widescreen pause screen and map.
- Auto-resume, screenshot hotkey.
- Per-level widescreen checks and fixes.
