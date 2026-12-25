# First Person: notes

The camera-view control goes on to the game's own first-person view after the farthest third-person view, and the next
press goes back to the nearest view. It works on foot and in vehicles (each can be switched off in the ini). It doesn't
add a camera of its own: the game's own first-person mode is used.

**Not done: the field-of-view setting.** I didn't find where the first-person camera gets its field of view, so the
fix has no FOV setting and the game's own value is always used. See "Unknown" below for what was found and what's left.

## How the game does it (build 1.0.2.1)

The player's point of view lives in one camera system, found through the game's type registry under hash `0x2B95EA5E`
(lookups at `+0x5073C40` and `+0x510C780`; both return the same object). Its fields:

| Field | Meaning (from the code that reads and writes it) |
|---|---|
| `+0x98` int | point of view: **0 third person, 2 first person** (1 is used by one other state). `+0x9C` keeps the previous value |
| `+0xAC` int | the third-person view the player picked: 0 nearest, 1, 2, and 3 (used in some vehicles; then `+0xD9` is set) |
| `+0xB4`, `+0xD0` | a script's override of the view (SET_FOLLOW_PED_CAM_VIEW_MODE) |
| `+0xD3`, `+0xDE` | first person not allowed now (scripts) |
| `+0xD6` with `+0xA8 == 0` | first person not allowed now (a camera request) |
| `+0x30`/`+0x38` | a camera hold: when both are set and `*(+0x38) != 0`, first person is taken away |
| `+0xD4` | first person was taken away and comes back when allowed again |

The per-frame update is `+0x42240E0` (slot 4 of the type's table at `.rdata +0x65B7D78`). It reads three input actions
from the game's action list (`[0x14A9B3E18]+0xE94/+0xE98`, entries hashed at `+0x24`):

- `0x5596A781`: **toggles first person** (`+0x98` 0 ↔ 2, through the setter `+0x5711080`). Entering is refused while
  `+0xD3`, `+0xDE` or (`+0xD6` and `+0xA8 == 0`) is set.
- `0xBD4A4D8D` and `0xB36375C2`: the view control. It calls the next-view function `+0x42245C0` (from `+0x42243D9`),
  **but only while `+0x98 == 0`**: the check at `+0x42243CD` skips it in first person. The next view is worked out at
  `+0x4224870` (views 0..3, skipping the ones the settings bytes `0x14A945100..102` turn off) and wraps from the last
  to the first.

Every frame `+0x4224620` takes first person away under the conditions above and brings it back (`+0xD4`) afterwards.
Much of the game reads `+0x98 == 2`: the follow cameras (`+0xA16710`, `+0xCA7280`), the HUD (`+0x20096xx`), weapons
(`+0x3D3C4xx`), `+0x4190xxx`, `+0x59CD3xx`, and the helper `+0x5047840`.

**Why the player can't reach it.** First person is only entered through action `0x5596A781`, and the view control never
leads there (it cycles third-person views only and is skipped in first person). The script command
SET_FOLLOW_PED_CAM_VIEW_MODE (`0x45F06CF45EEF51DA`) refuses values above 2 (`cmp ecx,2; jbe` at `+0x3CDDBD0`), so
scripts can't pick it that way either. That nothing presses `0x5596A781` in this build (no control is mapped to it) is
assumed: I didn't find the input binding tables. The rest of the first-person mode is complete in the code.

## What the fix does

1. Hooks the next-view function `+0x42245C0` through VISE (`register_hook`, first 32 bytes checked). The detour acts only
   when it's called from the view-control branch (return address `+0x42243DE`). The update also calls it from
   `+0x4224429` to replace a view that isn't available, and those calls pass straight through.
2. Removes the jump that skips the view control in first person: `75 0F` → `90 90` at `+0x42243D4` (22 bytes around it
   checked first).
3. In the detour:
   - in third person: it calls the original. If the view went up, nothing else happens. If it wrapped (new view ≤ old
     view: the farthest view came round to the nearest), first person goes on (`SetPov(view, 2)`, the game's setter
     `+0x5711080`), provided the game would allow it (same conditions as the game's own toggle and hold check). The
     nearest view stays set underneath.
   - in first person: `SetPov(view, 0)` and nothing else, so the press lands on the nearest view. The game clears
     `+0xD4` right after the call, so first person doesn't come back by itself.
   - in any other state it does nothing (as without the patch).
4. `stop()` removes the hook, restores the two bytes, and turns first person off if the fix had turned it on.

### When the host has its own first-person view

VODKA's README documents its own first-person view with F7 and a FOV slider on 1.0.2.1 (VODKA is GPL-3.0: I read only its
README and CHANGELOG, not its code). So the fix stands down in two ways:

- **Byte checks before starting.** FNV-1a 64 hashes of the original code of the camera view update
  (`+0x42240E0`, 0x420 bytes), the view broadcast (`+0x4224500`, 0xC0), the next-view function (`+0x42245C0`, 0x60),
  the first-person hold check (`+0x4224620`, 0xE0) and the setter (`+0x5711080`, 0x18). Hashed from the exe, with no
  relocations in those ranges. If any of them differs, something has patched the camera view code, and the fix logs
  which part and stays off.
- **Watching for first person turned on by something else.** Each script frame it calls `_IS_IN_FULL_FIRST_PERSON_MODE`.
  If first person comes on in a frame where the detour changed nothing and the fix doesn't own it, it was the host
  (or the game's own toggle). The fix then removes its hook and patch and stays idle until the game restarts or the fix
  is switched off and on. If first person is already on when the fix starts, it stays off.

A host that adds first person without patching these functions only shows up the second way: the first time its toggle
is used.

## Natives and addresses

| Item | Id / RVA | Source | Used for |
|---|---|---|---|
| `_IS_IN_FULL_FIRST_PERSON_MODE` | `0x6BA55EF6A2A154F5` (handler `+0x3CD4350` → `+0x3CE11C0`) | openrage natives-gta6-merged.json; read in the exe (`+0x98 == 2 \|\| byte +0xD4`) | finding first person switched on by others |
| `PLAYER_PED_ID`, `GET_VEHICLE_PED_IS_USING` | core | core | on foot or in a vehicle (OnFoot/InVehicles) |
| next-view function | `+0x42245C0` | exe | hook |
| view-control call return | `+0x42243DE` | exe | detour filter |
| skip jump | `+0x42243D4` (`75 0F`) | exe | patch |
| point-of-view setter | `+0x5711080` | exe | on/off |

Natives found on the way, not used (several are misnamed in the databases):

| Native | DB name | What the exe does |
|---|---|---|
| `0xF800DCFF50A3EC2B` (BOOL) | `_SET_VIEW_STREAMING_MODE` (estimate) | `SetPov(view, b*2)`: **switches first person on/off** (`+0x3CD8C10` → `+0x3DDC190` → `+0x1441F8D20`) |
| `0x9A7EE6A1D6661AD0` (int) | `SET_VEHICLE_POPULATION_BUDGET` | sets the player's third-person view `+0xAC` (0..2 only) |
| `0x1E41D470FA1C2965` (BOOL) | `_SET_REDUCE_VEHICLE_MODEL_BUDGET` | sets `+0xD9` (the view reads as 1) |
| `0x45F06CF45EEF51DA` | `SET_FOLLOW_PED_CAM_VIEW_MODE` | script override `+0xB4`/`+0xD0`, values 0..2 only |
| `0xBCEC04005EA61048` | `_IS_IN_GAMEPLAY_CAM_VIEW_MODE` | effective view == arg (0..2) |
| `0x3D071693B6654C41` | `_FORCE_FIRST_PERSON_CAM_IN_VEHICLE` (estimate) | bit 5 of camera manager `+0x3F7`; used next to the vehicle check in `+0x4224710` |
| `0xE391F2AC5DB3E2CB` | `IS_FIRST_PERSON_CAMERA_ACTIVE` | not followed |
| `0x311391AF095691A5` | `GET_GAMEPLAY_CAM_FOV` | gameplay director (`[0x1499FECE8]`) `+0x1D0` |
| `0xE1AF7095FB508868` | `GET_FINAL_RENDERED_CAM_FOV` | global float `0x14A02CF90` (a camera frame at `0x14A02CF40`, FOV at `+0x50`) |

GTA V's GET_FOLLOW_PED_CAM_VIEW_MODE, GET/SET_CAM_VIEW_MODE_FOR_CONTEXT have no match in the databases. In this build the
per-context views are the array `+0xBC..+0xCC` of the same system, filled by `+0x4224500`.

The natives `0xF800...` and `0x9A7E...` would let a script-only version switch first person. I chose the hook instead
because a script sees the view-control press only after the game has already wrapped to the nearest view (a one-frame
jump), and in first person the game ignores the press. Also, which PAD action matches `0xBD4A4D8D` isn't verified.

## Verified, assumed, unknown

Verified (by reading the exe, not in game):
- the fields and functions above, the branch, the hook site bytes, the setter, and that all five hashed ranges are free of
  relocations;
- that VISE's `register_hook` (`core/src/entry_hook.cpp`) puts a 5-byte jump and a stub that jumps to the detour
  without changing anything, so `_ReturnAddress()` in the detour is the game's call site. The first instructions
  (`push rsi; push rdi; sub rsp,28h`) can be moved, and the target is 8-byte aligned;
- it builds clean with `build.bat FirstPerson` (/W4 /WX).

Assumed:
- that nothing maps a control to action `0x5596A781` in this build (why the toggle isn't reachable);
- that the camera update and the script tick never see half of a change (the detour changes `+0x98` through the game's
  setter; the tick only acts in frames where the detour did nothing);
- that first person works in vehicles once `+0x98` is 2 (the vehicle cameras read it, and VODKA documents first person
  in general, not per vehicle type). If it misbehaves in vehicles, set `InVehicles=0`;
- that the game never steps the views backwards with this control. The view step comes from the action
  (`(byte [action+0x9A0] - 1) | 1`, so it could be -1). If it did, first person would come in at each backward step.

Unknown:
- **Field of view.** The gameplay director's frame is at `+0x180` (FOV at `+0x1D0`), the final frame at `0x14A02CF40`
  (FOV `+0x50`), the director's virtual table is at `.rdata +0x65B6018`, and the director is created from hashes
  `0x9C5250F4`/`0x3E9ED27F` (`+0x5715680`). I didn't find the first-person camera object or its metadata. The hashes
  `0xEE38E8E0` (first person), `0x9C002B5E` and the per-view table at `.rdata +0x65C2D30` turned out to be
  telemetry names (`+0x2632A20`), not camera metadata. Writing the director's FOV from the script thread would be
  overwritten by the camera update. A safe FOV needs the first-person camera's own FOV source, or a hook after the
  director update that scales the FOV in tan space (so zoom keeps working). That hook site isn't identified yet.
- what `+0x98 == 1` is for, and what `+0xE8` (from settings byte `0x14A945103`) changes beyond per-context views.

## Test in game

Use `DebugLog=1` in the `[ViceFixes]` (or `[FirstPerson]`) section for the detail lines.

1. Start the game with the fix on. Expect one of these:
   - `[FirstPerson] ready: the camera-view control goes on to first person after the farthest view (on foot on, in vehicles on)`
   - or a reason it stays off: `... isn't the game's original code (hash ..., expected ...)` (the host or a mod changed
     the camera code), `first person is already on, and not from this fix ...`, `couldn't hook the game function at
     +042245C0: ...`.
2. On foot, press the view control (Xbox View / VODKA `View = V`) repeatedly. The views should go near → medium → far →
   **first person** → near. Debug lines: `view 2 -> first person`, then `first person off, back to view 0`.
3. Look around, aim and fire in first person. Check that the HUD and the weapon look right.
4. Get into a car in first person, and also press the view control in a car. Vehicles may have a fourth view, then first
   person. Debug: `view 3 -> first person`. If the vehicle camera is wrong, note which vehicle and try `InVehicles=0`.
5. Start a mission or a cutscene while in first person. The game should take first person away and bring it back after.
   No log line is expected for that. If first person ends for good: `first person ended by the game` (debug).
6. Where a script forbids first person, the press should go on to the near view. Debug: `view 2 -> 0; first person isn't
   available now: a script has blocked first person`.
7. Turn the fix off in the VISE menu while in first person. Expect `first person off (the fix was switched off)` and
   `stopped`. The view control should be normal again.
8. With VODKA's own first-person option on, press F7. Expect: `first person was switched on by something else (the
   host's own first-person option?). This fix removes its hook and patch and stays off ...`. After that, F7 should work as
   VODKA intends.

## Search log

| Query / source | Hits |
|---|---|
| openrage `natives-gta6-merged.json` (build 1.0.2.1): name/estimate regex `VIEW_MODE\|FIRST_PERSON\|FOLLOW_PED\|FOLLOW_VEH\|_FOV\|CAM_CONTEXT\|first.person\|view mode` | 14 |
| same file: the whole CAMERA and CAM namespaces plus unnamed `CAMERA::` estimates | ~125 entries read |
| same file: `GET_FOLLOW_PED_CAM_VIEW_MODE`, `GET_CAM_VIEW_MODE_FOR_CONTEXT`, `SET_CAM_VIEW_MODE_FOR_CONTEXT` | 0 |
| same file: natives by handler RVA `0x03CD8xxx` (to name `+0x3CD8BC0`, `+0x3CD8C10`) | 3 |
| same file: PAD namespace (control natives take action hashes) | 21 |
| OnlyMoisties/gta6-native-db `natives.tsv` (6650 lines): `view_mode\|first_person\|FOLLOW_PED_CAM\|FOLLOW_VEHICLE_CAM` | 0 |
| NotHGM/gta6-hash-database `data/community`, `data/game`: `a954340e`, `05d06671`, `2b95ea5e`, `53691425`, `9be3c0bc` | 0 |
| DurtyFree/gta-vi-data-dumps: `firstperson\|first_person` | 4 files (anim dicts, enums, pickups, weapons; none about the camera) |
| DurtyFree dumps + OnlyMoisties natives.json + game `bindings.ini`: joaat names / literals of 12 camera and action hashes | 0 |
| q8j-dev/gta-6-decompile `tools/symbols`: camera RTTI names; function/place names around `0x14422xxxx` | 0 RTTI; places guessed as "weapons" (wrong) |
| exe disassembly (dumpbin, whole .text): callers of `+0x50A0BF0` (effective view) | 17 |
| exe: writes of `+0xAC` near the system lookups | 2 (`+0x41F8E20` native path, `+0x4213C94` unrelated) |
| exe: immediate `0x2B95EA5E` | 3 lookups + type id functions `+0x4224080/+0x42240A0` |
| exe: reads of `[system]+0x98` right after a system lookup | 10 |
| exe: callers of `+0x5047840` (is first person) | 0 direct |
| exe: immediates `0xEE38E8E0`, `0x9C002B5E`, `0xA954340E`, `0x05D06671` | 7, 1, 1, 1 |
| exe: references to the final frame `0x14A02CExx/CFxx` | ~80, frame writer not identified |
| exe: `.reloc` entries inside the five hashed ranges | 0 |
| VISE source: `core/src/entry_hook.cpp`, `jump_hook.cpp`, `offline_core.cpp` (`add_hook`), `examples/cpp-hook-mod` | hook mechanics confirmed |
| VODKA install docs (`README.md`, `CHANGELOG.md`; GPL-3.0, docs only): `first.person\|F7\|fov` | README 3, CHANGELOG 6 (own first-person view with F7 and FOV 70–120° on 1.0.2.1) |
| dliedke/gta6master-vodka (MIT): README only | no first-person feature |
| PortWatch `/api/lab/mods` (390 mods): `first.?person\|fov\|field of view\|camera view` | ~15. Two on the clean-room list skipped unread. No other first-person camera mod (a Tobii head-tracking mod, trainers, launchers) |
| Local clones not opened because they might be copies of a clean-room project: PEVsufferer_ViceCam, crxhvrd_simplecameraVI, reqlay_fp-drivecam, jokinclown1_gta6-vr-mod | not read |

Sources used for code: none copied. VISE (MIT) only as the hook API, through the core.
