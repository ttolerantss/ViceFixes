# No Screen Filter

Takes GTA VI's screen filters off by holding the game's post-effect timecycle values at neutral numbers every frame.

## How it works

Every frame the game fills one array of floats, one per timecycle value (1,407 of them in 1.0.2.1), from the weather.
Then it applies its timecycle modifiers on top. VISE 0.4.0 and newer hooks the function that applies the modifiers. Once
that function returns, VISE writes any value a mod has asked it to hold into the array. It offers three natives for this:

| Native | Id | Signature |
|---|---|---|
| `VISE::_SET_TIMECYCLE_VAR_OVERRIDE` | `0x5649534554435631` | (u32 name hash, f32 value) -> bool; false if the name is unknown or all 64 slots are taken |
| `VISE::_CLEAR_TIMECYCLE_VAR_OVERRIDE` | `0x5649534554435630` | (u32 name hash) -> bool |
| `VISE::_GET_TIMECYCLE_VAR` | `0x5649534554435647` | (u32 name hash) -> f32; the game's own value last frame, before any override; NaN if the name is unknown |

The fix only calls these through `vf::Native` on the script thread. It has no patches, hooks or RVAs of its own.

On each tick, for each value of each effect the ini removes:
1. It reads the game's value with `_GET_TIMECYCLE_VAR`.
2. It works out `target = neutral + keep * (game - neutral)`. `keep` is 0 when the effect is removed, or the ini's fraction.
3. If the game's value isn't neutral, it holds `target` with `_SET_TIMECYCLE_VAR_OVERRIDE` (only when the target changes).
4. If a held value has been neutral for 3 s, it gives it back with `_CLEAR_...`.

VISE has only 64 slots, shared by every mod, so the fix holds a value only while it's needed. It also holds at most 48
values (33 when only the defaults are on). One frame can show a newly started game effect before the fix holds it.

The compare key (`CompareKey`, default U, read with `GetAsyncKeyState` only while a window of the game's process is in the
foreground) gives back every held value and stops holding. Pressing it again starts holding again.

`stop()` gives back every value it holds.

### The values and their neutral numbers

Names are hashed with joaat (lower-cased), the same hash VISE and the game's name table use.

| Effect (ini key) | Values | Neutral |
|---|---|---|
| Vignette (`Vignette`, default 1) | `postfx_vignette_intensity`, `postfx_vignette_bloom_intensity` | 0 |
| | screen gradient `postfx_grad_{top,middle,bottom,left,right,center}_col_{r,g,b,mult}` (24) | 1 |
| | `postfx_grad_{top,middle,bot,left,right,center}_dynamic_mult` (6), `postfx_grad_color_min` | 0 |
| Colour filter (`ColourFilter`, default 1) | `color_temperature_target`, `color_temperature_tint` | 0 |
| Film grain (`FilmGrain`, default 0) | `postfx_noise` | 0 |
| Lens (`LensEffects`, default 0) | `chrom_aberration_coeff`, `chrom_aberration_coeff2`, `lens_dist_coeff`, `lens_dist_cube_coeff` | 0 |
| Heat haze (`HeatHaze`, default 0) | `hh_ly{1..4}_minIntensity`, `hh_ly{1..4}_maxIntensity` | 0 |

Ini values: `1`/`true`/`yes`/`on` removes the effect, `0`/`false`/`no`/`off` leaves it to the game, and a number strictly
between 0 and 1 keeps that share of the game's effect (0.25 keeps a quarter). A number of 1 or more counts as 1.

## Sources

- **VISE** (MIT, https://github.com/letilav0/VISE, commit 31b8a8a): `core/include/vise/timecycle_vars.hpp` and
  `core/src/timecycle_vars.cpp` give the native ids, signatures, the 64-slot limit and the semantics of GET.
  `profiles/1.0.2.1.json` has `hooks.timecycle_vars`. `docs/luau-cookbook.md` ("Holding a Timecycle Variable") says that on
  1.0.2.1 the darker top and sides come mostly from the `postfx_grad_*` gradient (`*_col_mult`, `*_dynamic_mult`), not
  `postfx_vignette_intensity`, and the warm tint from `color_temperature_target`/`_tint`.
  `docs/re-deep/common-xml-schemas-1.0.2.1.md` gives the variable names and the value ranges in the weather and modifier
  files. No VISE code was copied; the joaat function is the standard algorithm.
- **The game executable** (`game_scarlett_master.exe` 1.0.2.1, read only): each name's hash appears once in the static
  timecycle name table (file offsets 0x65DC000..0x65DF800). Each entry is 0x18 bytes: `{u32 index, u32 hash, f32 default, ...}`.
  Every value above was found there. Defaults: the gradient's `col_r/g/b/mult` = 1, `dynamic_mult` = 0,
  `postfx_vignette_intensity` = 1, `postfx_vignette_bloom_intensity` = 0, `color_temperature_target/_tint` = 0,
  `postfx_noise` = 0, the lens coefficients = 0, `hh_ly*_minIntensity` = 0 and `hh_ly*_maxIntensity` = 1. Weather-file
  ranges (VISE schema doc): the gradient's left/right/center colours and multipliers are always 1, `color_temperature_*`
  is always 0 in the weather files, and `postfx_white_balance_*_color_temp` is 6500.
- **ViceHook** (MIT, 0x000NULL/vicehook): its `docs/lua-api.md` has the same idea (`vh.timecycle_var_set`). It was only
  used to confirm the approach; no code was read beyond the API table.

## Verified, assumed, unknown

Verified (offline):
- All 48 names hash to entries in the game's own name table (one hit each, inside the table). The code has
  static_asserts on two of the hashes.
- The VISE natives' ids, argument layout (arg 0 = u32 in the low bits, arg 1 = float bits in the low 32 bits) and return
  layout match `vf::Native::arg(float)` / `retFloat` / `retBool`.
- It compiles clean with `build.bat NoScreenFilter` (/W4 /WX).

Assumed:
- **Neutral numbers.** The screen gradient multiplies the picture by `col_rgb * col_mult` per zone, so 1 is neutral (it's
  the game's default, and the left/right/center zones are always 1 in the weather files). Strengths and offsets are
  neutral at 0. `_fade`, midpoints and the heuristic's own parameters are left alone, because they don't matter once
  colour and multiplier are neutral.
- `color_temperature_target`/`_tint` are offsets from the white balance (0 in every weather file, raised by modifiers),
  so 0 removes the warm filter.
- `hh_ly*_{min,max}Intensity` at 0 turns the heat haze layers off.
- The user's VISE build registers the timecycle natives (VISE 0.4.0 or newer, with its 1.0.2.1 profile).

Unknown until tested in game:
- Whether removing the gradient changes anything else (for example the HUD backdrop or cutscene looks). Cutscene and
  mission looks that use these values are removed too.
- Whether a colour tint remains from values outside this list (white balance, colour grading).
- Overrides only end when a mod clears them. If VISE unloads the plugin off the script thread, `stop()`'s clears can be
  refused and the values stay held until the game restarts (logged as "couldn't give ... back").

## In-game test

1. Install `NoScreenFilter.asi` (or ViceFixes.asi) in VISE's plugins folder with the game closed. Set `DebugLog=1` for the
   first run.
2. Start the game and load into story mode. The log (`NoScreenFilter.log` or `ViceFixes.log`) should show:
   - `vignette removed, colour filter removed, film grain kept, lens effects kept, heat haze kept; compare key U`
   - `0.1.0 running`
   - after 5 s: `after 5 s: holding N value(s). postfx_grad_top_col_mult 0.650->1.000 ...` (the game's value -> ours)
   - with DebugLog: `holding <name> at <value> (the game's: <value>)` lines, and a `now:` line every 10 s.
3. Look at the top and edges of the screen and at the colour of daylight. Press U: the log says
   `compare: showing the game's own filters (gave back N value(s))` and the game's look comes back. Press U again:
   `compare: our settings again`.
4. Set `FilmGrain=1`, `LensEffects=1`, `HeatHaze=1` and try `Vignette=0.5`, then restart and check each one.
5. Switch the fix off in the VISE menu: `gave every held value back to the game (N)` then `stopped`. The game's look should
   come back.

Failure lines:
- `this VISE doesn't offer VISE::_GET_TIMECYCLE_VAR ...`: VISE is too old or has no timecycle hook. The fix stays off.
- `the game has no timecycle value <name>`: that value is skipped.
- `VISE has no free slot to hold <name>`: other mods hold too many values.
- `VISE refused ...`: VISE turned its timecycle natives off after a fault.

## Search log

| Source | Query | Hits |
|---|---|---|
| openrage `natives-gta6-merged.json` (1.0.2.1) | native names matching TIMECYCLE/POSTFX/SCREEN_EFFECT/TCMOD/VIGNET | 21 names; none sets a single var |
| same | full-text timecyc/postfx/vignet/tonemap/exposure/grain/chromatic/lens/haze/tint/screen effect | 67 entries; only modifier and animpostfx natives (SET_TIMECYCLE_MODIFIER 0xDF6B189FEBC2F881 etc.); no per-var setter |
| VISE source | vignet/timecycle/tcvar/chromatic/grain/postfx/tonemap | ~30 files; `timecycle_vars.hpp/.cpp`, `profiles/1.0.2.1.json`, `docs/luau-cookbook.md`, `docs/re-deep/common-xml-schemas-1.0.2.1.md` used |
| VISE `common-xml-schemas-1.0.2.1.md` | `postfx_*`, vignette/grain/chrom/lens/haze/grad/tint/temperature | ~330 names; 48 used |
| `game_scarlett_master.exe` | joaat of each of 49 candidate names as LE u32 | 48 found (1 hit each in the name table; `postfx_grad_bottom_col_b` has 1 more hit elsewhere); `postfx_grad_bottom_dynamic_mult` 0 (the game spells it `bot`) |
| same, name table entries | index/default of the 48 + `_fade` + `postfx_noise_size` | defaults as listed above |
| Older clones (ext/, dl/), excluding the projects this fix must not use | vignet/timecycle/tcvar/chromatic/film grain/postfx | ViceHook only (MIT; `vh.timecycle_var_set` in `docs/lua-api.md`) |
| PortWatch `api/lab/mods` | vignet/screen filter/timecycle/colour filter/film grain/chromatic | 4 listings: Vice Patch, WorldSmith Trainer VI, menyoo-dx12, and one listing this fix must not use (not opened) |
| OnlyMoisties / NotHGM hash DBs | not needed once VISE's natives were found; the names were checked against the game itself | - |
| gta-6-decompile | not opened (the per-var path goes through VISE, so the game's own code wasn't needed) | - |
