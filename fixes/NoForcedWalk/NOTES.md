# No Forced Walk

Lets the player run and sprint in shops, hotels, apartments, clubs, restricted areas and walk-only areas (a hotel's
pool deck), with the same controls and the same speed as outside. It works for both playable characters and keeps
working after a character switch. Single player only. It changes no game files and doesn't touch the save.

Method learned from Kerosene's "Sprint Indoors" (https://github.com/ACDevkit/Kerosene, MIT, `src/indoor_sprint.inl`
and `src/indoor_gait.inl`, PR #296); no code copied. Every fact below was checked again against the 1.0.2.1 exe.

## Why 0.1.x didn't work

0.1.1's in-game report (sprint held, moving, `IS_PED_SPRINTING` false) showed PCF 535 on, PCF 507 off, no script cap,
desired move blend ratio 2.0 and about 4.4 to 5.7 m/s, both in interiors and with `interior 0`. So the flags and script
caps weren't the limit. The limit is the **speed table** the game builds for the ped's area profile: in a shop or a
walk-only zone the "sprint" gait itself is slow. Some walk-only zones (hotel pool decks) are outdoors, so
`GET_INTERIOR_FROM_ENTITY` is 0 there.

## How it works (0.2.0)

**Area profile.** Each ped has an area profile hash, read by the game function at +0x00575A20 `(u32* out, id)` (key
0xEACEA4DE in the entity's data; `Default` when there is none). Names checked by joaat: `Default` E4DF46D5, `Shop`
DBE4BF79, `Apartment` E2906FC5, `Interior` 216993EA, `Indoors` E9091537, `RestrictedArea` 7748019A, `Robbery`
C44A908A. 823AAD82 has no known name; Kerosene saw it at a hotel pool deck (walk-only zone).

**Speed table.** The builder at +0x00030310 makes the ped's gait speeds:
- the record: motion+0x2A80, else resolve(motion+0x6300, id), else resolve(motion+0x2150, id). The resolver
  (+0x00575910) maps the area profile to a record of the set through the set's index table (set+0x158) and a registry
  (qword at +0x08010BB0); with no match it uses the Default index (byte at +0x08010BC9);
- four gaits (2..5) at record + 0xD0 * n (+0x044E2F4F0 is a plain 0xD0 copy);
- low band = gait+0x54, high band = gait+0x84 + (gait+0x94 - gait+0x84) * fitness (scale 1.0 for the standard human
  rig, model class 0 or F6A70676 at [ped+0x20]+0x264);
- fitness = 1.0 if the flag component (id -> +0x04EF6280) has bit 1 at +0x4F (PCF 505) or +0xDB, else motion+0x6EA0.

The table lands in the motion component (id -> +0x04D9F7C0): low band at +0x1424 (count +0x1434 = 4), high band at
+0x1438 (count +0x1448 = 4), +0x1474 = 1 (human), +0x1476 = 0, +0x148C = 1 asks for a rebuild (+0x0002FC40 copies
it in). motion+0x14B0 is the ped object. The movement readers pick the sprint threshold from these bands.

**What the fix does**, every 60 ms, while the player is on foot, alive, not in a scenario, not switching character,
the screen isn't faded out and Prone isn't holding the player, and the player is in an interior (`interior != 0`) or
in one of the walk areas above, but **never in `Robbery`**:
1. sets PCF 535 (`PCF_CanSprintInInterior`, byte 0x52 bit 7 of the flag component) so the game reads sprint input
   through the Default profile (`SprintIndoors`). If the flag was already on, it isn't the fix's and is never cleared.
2. computes the table the game builds for the current area (local) and for the Default record (outdoor) with the same
   fitness. If the current table is exactly the local one (within 0.002) and the outdoor sprint is faster, it writes
   the outdoor table over it (`OutdoorSpeed`). If the game rebuilds the table (rebuild flag, area change, or values
   that are no longer ours), the fix lets go and checks again. A table it doesn't recognise (another mod, a script, a
   different rig) is left alone.
3. clears PCF 507 (`PCF_EnableShopSpeedRestrictions`) (`RunInShops`).

On leaving (or in a vehicle, Prone, a robbery, stop, a ped change) the game's own table goes back if ours is still in
place, PCF 535 is cleared if the fix set it, and PCF 507 is set again if the fix cleared it.

**Script caps** (unchanged from 0.1.x, off during robberies). Outside missions (or always with `InMissions=1`): each
tick `SET_PED_MAX_MOVE_BLEND_RATIO(player, 3.0)`, a hook on that native's handler drops script caps below 3.0 on the
player (`BlockScriptCaps`), `_CLEAR_PED_MOVE_RATE_OVERRIDE` (`ClearMoveRate`), and `ENABLE_CONTROL_ACTION(0,
INPUT_SPRINT)` while the player is in control and no VISE menu is open (`EnableSprintButton`). "In a mission" is the
byte `SET_MISSION_FLAG` writes (+0x09E40E38, from the setter at +0x03E95DE0 after its bytes are checked). The indoor
part above runs in missions too, like the source mod.

**Checked bytes at start** (any mismatch: indoor part off, logged): ped-from-handle +0x0526E340 (26 bytes), motion
component +0x04D9F7C0 (37), flag component +0x04EF6280 (37), area profile reader +0x00575A20 (66, the whole function),
resolver head +0x00575910 (24) and Default tail +0x005759C9 (31), builder fitness gate +0x000303E5 (31), rig test
+0x00030405 (10), record pick +0x00030433 (39), gait math +0x00030942 (26) and +0x000309B8 (14), table copy
+0x0002FCCE (7) and +0x0002FD13 (12). Game calls are behind exception guards; memory reads use `vf::readMem`.

## Natives used

| Native | Hash | Source |
|---|---|---|
| GET/SET_PED_CONFIG_FLAG | 0x376D4AEC811ACEE7 / 0x40BE3B9CE6EC01B3 | openrage merged; handlers disassembled |
| GET_INTERIOR_FROM_ENTITY | 0xA89B909E4BE89767 | openrage merged |
| IS_PED_DEAD_OR_DYING | 0x7736AFC7CCE82124 | openrage merged |
| IS_PED_USING_ANY_SCENARIO | 0x7F07AEBCA854B5CF | openrage merged |
| IS_PLAYER_SWITCH_IN_PROGRESS | 0xAD6886E212DF34E0 | openrage merged |
| IS_SCREEN_FADED_OUT | 0x20D007B80AB8D37F | openrage merged |
| SET_PED_MAX_MOVE_BLEND_RATIO (handler 0x04BD9930), _CLEAR_PED_MAX_MOVE_BLEND_RATIO, _CLEAR_PED_MOVE_RATE_OVERRIDE, ENABLE_CONTROL_ACTION, PLAYER_ID, IS_PLAYER_CONTROL_ON | as in 0.1.x | openrage merged, disassembled |
| Report: IS_CONTROL_PRESSED, IS_PED_SPRINTING, IS_PED_RUNNING, GET_PED_DESIRED_MOVE_BLEND_RATIO, GET_ENTITY_SPEED, _GET_PED_STAMINA | as in 0.1.1 | openrage merged |

## Facts from the source mod, and what differs

Used: PCF 535 as the profile switch; the area profile reader and the list of walk areas, with Robbery left alone; the
outdoor record = the resolver's Default fallback; the band fields, counts and guards in the motion component; the
0xD0 gait stride and the +0x54/+0x84/+0x94 fields; fitness from motion+0x6EA0 or 1.0; only replacing a table that is
exactly the game's local one, and only putting it back while it is still ours; the release conditions; a 60 ms rate.

Different: the fitness gate reads the game's own two bits (the source uses `GET_PED_CONFIG_FLAG(505)`, which covers one
of them); every builder field is byte-checked; PCF 507 and the script-cap handling are ViceFixes' own.

Not mapped: the source runs under ViceHook and releases in its unload handler; here core's `stop()` does that.

## Confidence

- High: the table fields, the builder math, the resolver and the area reader (all disassembled here) and that the
  source mod is reported working in game on VODKA 1.0.2.1 (a hotel pool deck at about 7 m/s instead of 2).
- Medium: that every forced-walk place uses one of the listed profiles or is an interior. A place with another
  profile hash and `interior 0` won't be freed; the report line shows its hash.
- Guess: the name of 823AAD82; whether clearing PCF 507 matters at all (kept from 0.1.x).

## In-game test

Install with the game closed; set `DebugLog=1` under `[ViceFixes]` for the extra lines.
1. Start story mode. Expect `[NoForcedWalk] ready: sprint indoors on, outdoor speed indoors on, run in shops on`
   (`unavailable` means a byte check failed: the line before says which), then `0.2.0 running`, `active`.
2. Walk into a shop (clothing store, barber). Expect `in a walk area: profile Shop (DBE4BF79), interior N`, then
   `outdoor speed table in: run a -> b, sprint c -> d m/s` with d clearly bigger than c. Hold sprint: you should
   sprint at outdoor speed. No `sprint held ... but not sprinting` line should appear.
3. Repeat in a hotel lobby, your apartment, a club, and on a hotel pool deck (outdoors, `interior 0`, profile
   `walk-only zone` or another walk area). Note each profile line.
4. Walk out. Expect (debug) `speed table given back` and `left the walk area`. Sprint outside: normal.
5. Lie down with Prone inside a shop, crawl, get up: Prone should behave as before; sprint works again after getting
   up.
6. Get in a car inside a garage/interior and drive out: no change to driving; on foot again inside, sprint works.
7. Switch character inside an interior: `player ped changed ...`, then the walk area line again and sprint works.
8. Rob a shop (aim at the clerk): the robbery's own movement must be unchanged; the log says `script caps paused
   (robbery)`.
9. Start a story mission that has a walk-only scene: note whether you can sprint (the indoor part runs in missions).
   Set `SprintIndoors=0` if a mission breaks, and report which.
10. Switch the fix off in Settings → ViceFixes inside a shop: forced walking comes back at once.
11. If a place still forces walking: send the `sprint held ... but not sprinting` line. It has the area hash, the
    interior, both flags and the table's run/sprint speeds and whether the table is ours.

## Search log

| Query / source | Hits |
|---|---|
| openrage labels: `MOVE_BLEND\|SPRINT\|LOCOMOTION\|BEHAVIOUR\|SCRIPT_AREA\|GAIT\|SPEED` | ~90; `_RESET_SCRIPTED_PLAYER_MOVE_BLEND_RATIO_SCALE/_RANGE` (low confidence) disassembled: player info +0x1464 pair and +0xC0C, not the indoor limit |
| openrage merged: every name with MOVE_BLEND/SPRINT/WALK/LOCOMOTION | 17; no player-level sprint disable native in 1.0.2.1 |
| local mod mirror (37 repos) `sprint` outside the decompile and data dumps | Kerosene `indoor_sprint.inl` (MIT), vicehook natives/docs (no indoor logic), VISE vise-menu Sprint Indoors (MBR 3 only) |
| Kerosene fresh clone 2026-12-25 vs 2026-12-20 copy | indoor files unchanged |
| exe: disassembly of 0x00575910, 0x00575A20, 0x0002FC40, 0x00030310 (pick, fitness, math), 0x044E2F4F0, 0x044EAD9E0, 0x04EF6280, 0x04D9F7C0 | all match the facts above |
| exe: callers of 0x00575910 (3), 0x00575A20 (2), 0x00030310 (15), 0x0002FC40 (54) | builder and copy paths |
| exe: band readers (0x003CDAFA: +0x148C/+0x1476/+0x1474 then +0x1430 per gait) | the sprint threshold comes from these bands |
| joaat of 60+ candidate names for 823AAD82 and EACEA4DE | no match |
| 0.1.x searches (natives, enum table, mission flag, PortWatch, Derksniff MIT mod) | see git history of this file |
