# No Forced Walk

Lets the player run and sprint in hotels, shops, apartments, clubs, restricted areas and other interiors, using the
same controls as outside. It works for both playable characters and keeps working after a character switch.
Single player only. It changes no game files and doesn't touch the save.

## How it works

The game slows the player in two ways, and the fix handles each one.

**1. Two ped config flags (the interior and shop rules).** The game's own `ePedScriptConfigFlags` enum table lists
`PCF_CanSprintInInterior` (535) and `PCF_EnableShopSpeedRestrictions` (507). Each tick the fix reads both on the
player with `GET_PED_CONFIG_FLAG`. If they aren't at sprint-allowed / shop-restriction-off, it sets them with
`SET_PED_CONFIG_FLAG`. It saves the values the ped had the first time it saw them, and puts them back on stop or when
the player ped changes (a character switch or a respawn). These flags are applied in missions too, because they are
the game's general rules for interiors and shops, not a mission's scene (`SprintIndoors`, `RunInShops`).

**2. Script move-speed caps.** Scripts call `SET_PED_MAX_MOVE_BLEND_RATIO(ped, cap)`, where 1 is walk, 2 is run and
3 is sprint. In 1.0.2.1 the setter writes a float and a flag byte into a ped component (+0x14E0 / +0x14E8). The cap
stays until `_CLEAR_PED_MAX_MOVE_BLEND_RATIO` clears the flag byte. While the fix is active (outside missions, or
always with `InMissions=1`) and the player is on foot, it does four things:
- Each tick it sets the player's cap to 3.0, which means no cap.
- It hooks the native's handler (RVA 0x04BD9930), so a script call that would cap the player below 3.0 is dropped.
  This works no matter which order the scripts run in (`BlockScriptCaps=1`). Calls for other peds, and calls of 3.0
  or more, go through untouched.
- Each tick it calls `_CLEAR_PED_MOVE_RATE_OVERRIDE` on the player, which removes a script move-rate slowdown
  (`ClearMoveRate=1`).
- Each tick it calls `ENABLE_CONTROL_ACTION(0, INPUT_SPRINT, false)` (`EnableSprintButton=1`). This only happens while
  `IS_PLAYER_CONTROL_ON(PLAYER_ID())` is true and no VISE menu is open, because VISE's menu disables sprint itself
  while it's open.

**Missions.** 1.0.2.1 has no getter native for the mission flag. The fix reads the byte that `MISC::SET_MISSION_FLAG`
writes, at the address encoded in the setter's own code (RVA 0x03E95DE0). Before reading it, the fix checks the
setter's bytes and confirms that both of its displacements point at +0x09E40E38. While the byte is set and
`InMissions=0`, the fix leaves caps and move rate alone and the hook passes every call through. The cap the fix left at
the moment a mission starts is 3.0 (no cap), so the mission sets its own cap whenever it wants one.

**Stop / off.** On stop the fix removes the hook, calls `_CLEAR_PED_MAX_MOVE_BLEND_RATIO` on the player if it set the
cap, and restores both config flags. After that, scripts cap the player again the next time they ask.

## Natives and RVAs used

| Item | Value | Where it came from |
|---|---|---|
| PLAYER_PED_ID | 0x6471F11FF69D8A77 | core (vf::playerPed) |
| GET_VEHICLE_PED_IS_USING / DOES_ENTITY_EXIST | core | core |
| PLAYER_ID | 0xBE0F39BFDF49C015 | openrage natives-gta6-merged.json (model-verified-medium); VISE natives.hpp |
| IS_PLAYER_CONTROL_ON | 0xBF3072E0CFFAE89E | openrage merged (model-verified-medium, 1919 script calls) |
| SET_PED_MAX_MOVE_BLEND_RATIO | 0xBD882D146BFE0D2D, handler 0x04BD9930 | openrage merged; VISE natives.hpp; handler disassembled (ped cells at args+0/+8, float at args+0x10, calls setter 0x04BE0BD0 which writes comp+0x14E0 and comp+0x14E8=1) |
| _CLEAR_PED_MAX_MOVE_BLEND_RATIO | 0x213B0A1D34B279B2, handler 0x04BC7EE0 | openrage merged; VISE; disassembled 0x04BEE6F0: comp+0x14E8 = 0 |
| _CLEAR_PED_MOVE_RATE_OVERRIDE | 0xA61F8F084BE6748A, handler 0x04BC8270 | openrage merged; disassembled 0x04BEE4A0: comp+0x1D20 = 0, the flag SET_PED_MOVE_RATE_OVERRIDE (0x04BE35C0) sets to 1 |
| ENABLE_CONTROL_ACTION | 0xA29B3EAACAEDDFDA | openrage merged (arg 2 is a Hash) |
| INPUT_SPRINT | 0x8FFC75D6 | joaat("INPUT_SPRINT"), found once in the exe; VISE ui_kit_game.luau uses the same value for sprint on pad 0 |
| GET_PED_CONFIG_FLAG | 0x376D4AEC811ACEE7, handler 0x04BCC150 | openrage merged; handler reads the flag id at args+0x10 |
| SET_PED_CONFIG_FLAG | 0x40BE3B9CE6EC01B3, handler 0x04BD8670 | openrage merged (22,824 script calls); handler reads id at args+0x10, bool at args+0x18 |
| PCF_CanSprintInInterior | 535 | The game exe's parser enum record {0x3651C2F2, 535, 0} at file offset 0x61F0BB4. The flag name came from the Sprint Indoors & Hotel Fast Travel mod (MIT); the value was checked here against the exe |
| PCF_EnableShopSpeedRestrictions | 507 | exe enum record {0x711A97FB, 507, 0} at file offset 0x61F0A64; same name source |
| Mission flag | byte at +0x09E40E38 | decoded from the SET_MISSION_FLAG setter at 0x03E95DE0 (`cmp [rip+d],cl / je / mov [rip+d],cl / ret`). Readers in the exe (audio, camera, scene) treat it as "mission active". VISE CHANGELOG describes `vise.gameui.mission_flag()` reading the same setter displacement |

No code was copied from anywhere. The ideas taken from other projects: VISE's "Sprint Indoors" (MIT) sets the
move-blend cap to 3. The Sprint Indoors & Hotel Fast Travel mod (MIT, GitLab Derksniff) uses the two config flags.

## Verified, assumed, unknown

Verified (static, against the 1.0.2.1 exe):
- The handler and setter bytes, and the fields the cap and clear natives write.
- The enum values 535 and 507.
- The mission flag setter and its address.
- The argument layouts of the config flag natives.

Assumed:
- The interior and shop walking comes from those two flags plus script MBR caps. Nothing was tested in game.
- The ped handle cells that scripts pass equal the ones PLAYER_PED_ID returns to us, so the hook recognises the
  player. The debug log shows this; see the test steps.
- SET_MISSION_FLAG covers story missions. Only 2 script files call it, so side activities or stranger missions may not
  set it. Those then count as free roam, and their walking caps get lifted.
- INPUT_SPRINT on control 0 is the right pair for ENABLE_CONTROL_ACTION.

Unknown:
- Whether the game resets the MBR cap each frame anywhere (the per-tick set covers that case anyway).
- Whether other gameplay code sets PCF_CanSprintInInterior back on its own. The fix re-applies it every tick.
- Whether any mission turns PCF_CanSprintInInterior off on purpose for a scene. The fix overrides that even in
  missions; set `SprintIndoors=0` if a mission breaks.

## In-game test steps

1. Set `DebugLog=1` in the ini. Start story mode with the game closed before installing.
2. In the log, expect:
   - `[NoForcedWalk] ready: sprint indoors on, run in shops on`
   - `[NoForcedWalk] ready: in missions left alone, script caps ignored (hook), ...` (if it says
     `overridden each frame`, the hook failed; the line before it says why)
   - `[NoForcedWalk] 0.1.0 running`, `active`
   - debug: `player flags before: CanSprintInInterior=0 EnableShopSpeedRestrictions=1` (or similar), then
     `set PCF_CanSprintInInterior on the player` / `cleared PCF_EnableShopSpeedRestrictions on the player`
3. Walk into a shop, a hotel lobby, your apartment and a club, then hold sprint. You should run and sprint.
   - Every 5 s the debug log prints `last 5 s: N SET_PED_MAX_MOVE_BLEND_RATIO call(s), M of them slowing the player
     (ignored)`. M > 0 inside a place that forced walking shows the hook matched the player. If N > 0 but M is always
     0 while you're still forced to walk, report it: the handle match is wrong.
4. Switch character. Expect `player ped changed (character switch or respawn); following the new one`, then sprint
   indoors again.
5. Start a story mission. Expect `paused for the mission` (debug: `mission flag on: ...`). Scripted walking scenes
   should walk. When it ends, expect `active` again.
6. Switch the fix off in the VISE menu (Extensions & Custom Menus → ViceFixes). Expect `stopped`. Walk into a shop:
   normal forced walking comes back (for script caps, once the area's script sets its cap again, for example on
   re-entering).
7. If something misbehaves, try in turn `BlockScriptCaps=0`, `EnableSprintButton=0`, `ClearMoveRate=0`,
   `SprintIndoors=0`, `RunInShops=0`, and say which one fixed it.

## Search log

| Query / source | Hits |
|---|---|
| openrage natives-gta6-merged.json, regex `MOVE_BLEND\|SPRINT\|MOVE_RATE\|MISSION_FLAG\|WALK\|MOVE_SPEED\|STEALTH\|_RUN\|JOG` | 40 |
| same file, `MISSION_FLAG\|ON_MISSION\|PLAYER_CONTROL\|PED_CONFIG_FLAG\|RESET_FLAG\|DISABLE_CONTROL\|ENABLE_CONTROL\|INTERIOR_FROM_ENTITY\|ACTION_MODE\|PLAYER_SPRINT` | 29 |
| same file, `MISSION\|FLOW\|STORY` (looked for a GET_MISSION_FLAG equivalent: none) | 115 |
| OnlyMoisties gta6-native-db natives.tsv, the same keywords (all entries unnamed) | 0 |
| openrage handlers.tsv, per-native script file/call counts for the natives above | 10 |
| openrage names-native-hash-slots.tsv (control actions are Hash args) | 3 |
| DurtyFree gta-vi-data-dumps enums.json: ePed*Flags, Loco__Gait, AiSpeedGait, rage__InputType (partial lists; no 535/507) | 11 flag-name matches |
| gta-6-decompile src: handler files for 0x04BD9930, 0x04BC7EE0, 0x03E90DF0, 0x044C3BE0, 0x044C2610 and their callees | 9 files |
| gta-6-decompile src, grep `g_149e40e38\|g_146d31440` (readers of the mission flag / the misnamed "scripted move speed multiplier", which turns out to be a radar zoom value) | 16 files |
| exe: rip-relative scan of all native handlers and their direct callees for the mission flag / multiplier globals | 0 direct; only setter paths |
| exe: E8/E9 call scan for callers of setters 0x04510840, 0x04BE0BD0, 0x04BEE6F0, 0x03E95DE0, 0x01903370 | 4 (one handler each) |
| exe: disp32 scans for +0x14E8 (15) and +0x14E0 (12) | 27 |
| exe: joaat("INPUT_SPRINT"/JUMP/MOVE_LR/ATTACK/DUCK) present | 1/1/2/1/1 |
| exe: parser enum table lookup for 45 candidate PCF/CPED flag names | 5 found (535, 507, 356, 719, 540) |
| VISE source: `sprint\|MOVE_BLEND\|mission_flag` (vise-menu Sprint Indoors, natives.hpp, CHANGELOG mission_flag_get, ui_kit_game.luau) | ~20 |
| PortWatch /api/lab/mods, `walk\|sprint\|interior` (listed projects excluded) | 62; relevant: Sprint Indoors & Hotel Fast Travel (MIT), Open All Interiors (GPL-3.0, not opened) |
| Derksniff/gta6-sprint-indoors-hotel-fast-travel (MIT): README credits (ViceHook, VISE, GameplayFixesV, so not a copy of a listed project), sprint.inl, flags.inl | 2 files read |

## First in-game test (0.1.0)

The flags were set and stayed set (the game put `PCF_CanSprintInInterior` back to 0 about a dozen times in 45 minutes,
and the fix set it again each time), and scripts called `SET_PED_MAX_MOVE_BLEND_RATIO` only once. Sprinting indoors
still didn't work, so the indoor limit is something else. 0.1.1 adds a report: when sprint (the control or Shift) is held
for 1.5 s while moving and `IS_PED_SPRINTING` stays false, it logs speed, running, the desired move blend ratio, the
interior, both flags, stamina and the mission flag (at most once every 10 s, 40 times a session).
