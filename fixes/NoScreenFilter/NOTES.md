# No Screen Filter (0.2.0)

Takes GTA VI's screen filters off: the vignette and screen gradient (dark edges, darker top of the screen) and the warm
color filter by default; film grain, lens effects and heat haze optionally. Each filter can also be partly removed.

Method learned from nofilter (GPL-3.0, a VISE Luau script); no code copied. The facts below were taken from it and
rewritten in C++ for the ViceFixes framework.

## What changed from 0.1.0

0.1.0 held 48 values, including the gradient's `col_r/g/b` per band, its left/right/center colors, `postfx_grad_color_min`
and `postfx_vignette_bloom_intensity`, and only held a value while the game's value was away from neutral (giving it back
after 3 s at neutral). It never touched `postfx_grad_dynamic_contrast_heuristic_enable`. In game it reported holding 12
values with no visible change. 0.2.0 holds exactly the value set the working mod holds, always (not only while
non-neutral), sets it again every 2 s, and switches the dynamic contrast heuristic off with the vignette.

## The facts used

- VISE's natives (VISE source, MIT): `VISE::_SET_TIMECYCLE_VAR_OVERRIDE` `0x5649534554435631` (u32 hash, f32) -> bool,
  `VISE::_CLEAR_TIMECYCLE_VAR_OVERRIDE` `0x5649534554435630` (u32) -> bool, `VISE::_GET_TIMECYCLE_VAR`
  `0x5649534554435647` (u32) -> f32. An override is written into the frame after the game's timecycle modifiers, every
  frame, until cleared. GET returns the game's own value even while the value is held, and NaN for an unknown name.
  64 override slots, shared by every mod.
- Values and the number that switches each off (from nofilter):

| Filter (ini key, default) | Values | Off at |
|---|---|---|
| Vignette (`Vignette`, 1) | `postfx_vignette_intensity` | 0 |
| | `postfx_grad_{top,middle,bottom}_col_mult` | 1 |
| | `postfx_grad_{top,middle,bot,left,center,right}_dynamic_mult` | 0 |
| | `postfx_grad_dynamic_contrast_heuristic_enable` | 0 |
| Color filter (`ColorFilter`, 1) | `color_temperature_target`, `color_temperature_tint` | 0 |
| Film grain (`FilmGrain`, 0) | `postfx_noise` | 0 |
| Lens effects (`LensEffects`, 0) | `chrom_aberration_coeff`, `chrom_aberration_coeff2`, `lens_dist_coeff`, `lens_dist_cube_coeff` | 0 |
| Heat haze (`HeatHaze`, 0) | `hh_ly{1..4}_minIntensity`, `hh_ly{1..4}_maxIntensity` | 0 |

- Hashes are joaat of the lower-cased name. All 26 are in the game's static timecycle name table in
  `game_scarlett_master.exe` 1.0.2.1 (file offsets 0x65DC000..0x65DF800); two are checked by static_assert.
- Timing (from nofilter): every value is set once at start (reading the game's value first, to report missing ones),
  then set again every 2 s; a part-strength value is recomputed every 0.1 s as `off + keep * (game - off)` from GET;
  2 s after start, the game's own values that differ from the held ones are logged; again every 5 minutes.
- Compare key (default U): toggles. First press clears every override (the game's look); the next sets them all again.
  Ignored while a VISE menu has input (`is_menu_open`), and only read while the game's window is in front.
- On stop (menu toggle off or unload) every held value is cleared.

## Options

All of nofilter's settings exist as ini keys in `[NoScreenFilter]`; the on/off switch is the core's Settings toggle.
`Vignette`, `ColorFilter`, `FilmGrain`, `LensEffects`, `HeatHaze`: `1`/`true` takes the filter off, `0`/`false` leaves the
game's, a number between takes that share away (0.25 removes a quarter, keeps three quarters). `CompareKey`: a key name,
empty for none. An ini from 0.1.0 with `ColourFilter=` is still read when `ColorFilter=` is missing.

## Not matched

- nofilter's numbers mean "share kept" (1 = the game's) with `true` = off. Here `1` must mean off to match the other
  fixes' 1/0 switches, so a fraction means "share removed". The same strengths are reachable.
- nofilter reloads when its file is saved (VISE hot reload); here the ini is read when the fix starts (toggle it off and
  on in Settings to apply changes).
- nofilter skips clearing on game shutdown; here stop() always clears (harmless if VISE refuses it then).

## In-game test

1. Install `NoScreenFilter.asi` (or ViceFixes.asi) with the game closed. Optional: `DebugLog=1`.
2. Load story mode. The log should show `compare key: U`, then `vignette off: 11 of 11 values held`,
   `color filter off: 2 of 2 values held`, `film grain: left to the game`, ..., `0.2.0 running`, and 2 s later
   `the game had: grad_top_col_mult 0.xx, ...` (or `the same as held`).
3. In daylight: the screen's top and edges should no longer be darker and the warm yellow-green tint gone.
4. Press U: `compare: the game's own filters ...` and the game's look returns. Press U again: `compare: these settings again`.
5. Set `FilmGrain=1`, `LensEffects=1`, `HeatHaze=1`, then `Vignette=0.5`; toggle the fix off and on, check each.
6. Switch the fix off in Settings: `gave the screen filters back to the game`; the game's look returns.

Failure lines: `this VISE has no timecycle overrides ...` (old VISE or no timecycle hook), `the game has no timecycle
value ...`, `... couldn't be held (no free VISE override slot)` (other mods use the slots), `VISE refused ...`.

## Sources

- nofilter (GPL-3.0): which values, their off numbers, timing, compare key, partial strength. No code copied.
- VISE (MIT): `core/include/vise/timecycle_vars.hpp`, `core/src/timecycle_vars.cpp` for ids, signatures and GET's
  behavior while held.
- The game executable (read only) for the name table check.
