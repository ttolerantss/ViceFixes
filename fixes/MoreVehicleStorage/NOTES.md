# More Vehicle Storage (v0.3.0)

Two kinds of extra storage, under one switch in Settings → ViceFixes (the game's Settings screen takes at most 8
switches, so back seats are part of this fix, not a fix of their own):

1. **Roof box → bigger trunk.** A fitted roof box enlarges the trunk (2→4, 3→4, 4→6, 6→10, 10→16 bags by default).
   Take the box off and the trunk goes back to its normal size. Nothing in it is lost.
2. **Bags on the back seats** (`BackSeatBags=1`, on by default). Carry a bag to a back door of a parked car with four or
   more seats and the game's own walk-up prompt says **Put Bag on Back Seat**. The door opens, the bag goes on the seat
   and the door shuts. One bag per back seat, so walk to the other back door for a second one. At the same door the
   prompt says **Take Bag** and puts it back in your hands.

The two work side by side: a car with a roof box has the bigger trunk and two back seats for bags.

## Credits

- Roof box trunk method: ported, with changes, from
  [Realistic Trunks](https://github.com/Tokochev23/realistic-trunks) by Tokochev23 (MIT, commit d7aa453). See
  roofbox.cpp.
- Reading a vehicle's fitted parts: ported from [Kerosene](https://github.com/ACDevkit/Kerosene) (MIT, commit c5e0897).
  See parts.cpp.
- Back seats: ported, with changes, from [Back Seat Bags](https://github.com/ZBGC/Back-Seat-Bags) by ZBGC (MIT,
  v1.0.0, commit 36d3d29), a VISE Luau script. See backseat.cpp. Licence in THIRD_PARTY_NOTICES.txt.

## Back seats: how it works

Everything runs from the fix's tick (the script thread). Natives are looked up once at start by name through VISE
(`resolve_native_name`, the same name table the Luau runtime uses), so no game native hash is hard-coded. If VISE
doesn't know one of them, back seats stay off (logged) and the roof box part still runs.

### Luau call → what we call

| Back Seat Bags (Luau) | Here | Cells |
|---|---|---|
| `vise.native.call(name, sig, ...)` | `vf::Native` with the hash from `resolve_native_name(name)` | handle = 2 cells, v3 = 2 cells (x\|y<<32, z), `buf` = pointer to our own aligned buffer |
| `vise.native.handle_valid` + `DOES_ENTITY_EXIST` | `Entity::valid()` + `vf::exists` | |
| `vise.joaat(bone)` | constexpr `joaat` (lowercased, standard one-at-a-time) | |
| `GameUI.prompt{at, text, on_press}` → `prompt_helpers` `Prompt.at` | `PLAYER::_REGISTER_STANDALONE_INTERACTION(0x86466347, pos, no entity, 0-vector, false, false, 0, false)`, then `VISE::_SET_INTERACTION_PROMPT_TEXT(id, text)` (fallback id `VISEIPT1`), then `PLAYER::_GRANT_INTERACTION(id)`; unregistered again if the grant fails | |
| `GameUI.update` / `Prompt.pressed` | `PLAYER::_GET_HAS_INTERACTION_BEEN_COMPLETED(id)` every tick, rising edge only | |
| `handle:remove()` / `Prompt.exists` | `PLAYER::IS_PLAYER_CONTROL_ON(id)` (on an interaction id: "still live"), then `PLAYER::_UNREGISTER_STANDALONE_INTERACTION(id)` | |
| `vise.on_unload` (not "shutdown") | `stop()`: shut a door left open, put every bag beside its car, release kept cars/bags | |
| `vise.ui` menu window | not mapped (see below) | |

### Natives and the facts used

- **Which cars:** `GET_ENTITY_MODEL` → `IS_THIS_MODEL_A_CAR`, `GET_VEHICLE_MODEL_NUMBER_OF_SEATS` ≥ 4. Half width from
  `GET_MODEL_DIMENSIONS` (x size / 2 if over 1 m, else 1 m).
- **Back seats:** bones `seat_dside_r` / `seat_pside_r` (doors 1 and 3, seats 1 and 2) and `door_dside_r` /
  `door_pside_r` via `GET_ENTITY_BONE_INDEX_BY_NAME`, `GET_WORLD_POSITION_OF_ENTITY_BONE`,
  `GET_OFFSET_FROM_ENTITY_GIVEN_WORLD_COORDS`. A seat counts if its local x is 0.1–2.0 m off center. The back door's
  front edge is the door bone's forward offset when it's within −0.1…+1.3 m of the seat, else seat + 0.55 m. Worked out
  once per car; the cache forgets cars past 150 but keeps those with bags.
- **Where the prompt shows:** you're on foot (`IS_PED_IN_ANY_VEHICLE(ped, true, false, true)` false), carrying a bag or
  with bags stored. Candidate cars: those with bags, `_GET_LAST_VEHICLE_PED_WAS_USING`, and
  `GET_CLOSEST_VEHICLE(pos, 5 m, 0, 70)`. A car qualifies if it exists, isn't wrecked, is within 6 m, moves under
  0.6 m/s, and is yours (has bags or was your last) or is unlocked (`GET_VEHICLE_DOOR_LOCK_STATUS` ≤ 1) with nobody at
  the wheel (`IS_VEHICLE_SEAT_FREE(-1)`). You stand beside it (half width − 0.35 m to half width + `SideReach`) and
  between `FrontGap` and `FrontGap + Reach` behind the back door's front edge, so the front door stays free. The prompt
  sits at the car's side, 0.25 m ahead of and above the seat (`GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS`). Scanned every
  0.15 s.
- **What a bag is:** `_GET_IS_CARRYING_SOMETHING`, `_GET_FIRST_ENTITY_PED_IS_CARRYING`, `IS_ENTITY_AN_OBJECT` (a person
  over the shoulder isn't a bag), longest model side between `MinBagSize` and `MaxBagSize`. Which hand slot holds it:
  `_GET_ENTITY_ATTACHED_AT_SLOT` over slots −2095170587, −914080701, −458109080, −1040871746, −2010847512.
- **Someone on the seat:** `GET_PED_IN_VEHICLE_SEAT` 1 and 2, on the same side by local x.
- **Putting a bag in** (steps and timings as the source): open the door unless it's broken (`_IS_VEHICLE_DOOR_BROKEN`)
  or already open past 0.4 (`GET_VEHICLE_DOOR_ANGLE_RATIO`) with `SET_VEHICLE_DOOR_OPEN(door, false, false)`; after
  0.55 s, if you're still within 7 m, still carry it and the seat is free: keep car and bag
  (`SET_ENTITY_AS_MISSION_ENTITY(true, true)` when `IS_ENTITY_A_MISSION_ENTITY` is false, `KeepCar=1`), set carry flag
  `0x0001000000000000` (`_SET_ENTITY_CARRYING_FLAG`), `DETACH_ENTITY(true, true)`, `ATTACH_ENTITY_TO_ENTITY(bag, car,
  seat bone, offset, rotation (0, 0, SeatTurn), false, false, false, false, 2)`. After 0.75 s shut the door
  (`SET_VEHICLE_DOOR_SHUT(door, false)`), after 1 s check `IS_ENTITY_ATTACHED_TO_ENTITY`; if not, it goes beside the car.
- **Taking a bag out:** clear the carry flag, `SET_ENTITY_VISIBLE(true)`, detach, place 0.45 m beside the door, then
  `TASK_CARRIABLE(bag, 0, ped, slot, 512)` (512: straight into the hands). If it didn't reach your hands, it's on the
  ground and the game's own pick-up works.
- **Beside the car:** car position + heading, side × (half width + gap) out and the seat's forward offset along,
  0.35 m up (`SET_ENTITY_COORDS_NO_OFFSET`), then `SET_ENTITY_VELOCITY(0, 0, −0.2)`.
- **Watching stored bags** (every 0.25 s while no job runs): bag gone → forgotten; car gone → beside the car (0.6 m);
  car wrecked → beside it (1.6 m); bag no longer attached (taken with the game's own button) → let go. Somebody needs
  the seat → the bag moves to the other back seat if it's free, else (car under 1 m/s) goes beside the car.
- **By hand** (`DoorAnimation=1`, off by default as in the source): `TASK_OPEN_VEHICLE_DOOR(ped, car, −1, seat, 1.0)`
  and `_TASK_VEHICLE_DOOR_INTERACT(ped, buffer, door, 0)` with the car's handle at +16 and 2 at +52 of a 96-byte
  buffer; 2.6 s each, then the door works by itself for the rest of the session (`CLEAR_PED_TASKS` only with empty
  hands).

### Settings ([MoreVehicleStorage])

| Key | Default | Source setting |
|---|---|---|
| `BackSeatBags` | 1 | `enabled` / the menu's "Back seat button" checkbox |
| `PutText`, `TakeText` | Put Bag on Back Seat / Take Bag | `text_put`, `text_take` |
| `SeatOffsetX/Y/Z`, `SeatTurn` | 0.0 / 0.08 / −0.135, 1.5708 | `seat_offset`, `seat_turn` |
| `MinBagSize`, `MaxBagSize` | 0.18, 1.30 | `min_size`, `max_size` |
| `FrontGap`, `Reach`, `SideReach` | 0.25, 0.85, 0.90 | `front_gap`, `reach`, `side_reach` |
| `DoorAnimation` | 0 | `animation` |
| `KeepCar` | 1 | `keep_car` |

Settings are read when the fix starts (switch it off and on in Settings to reload them).

### Not matched

- The VISE menu window ("bags on seats" count, the checkbox, "Put every bag beside the car" button): ViceFixes' menu page
  has no per-fix buttons. Switching the fix off in Settings puts every bag beside its car, which covers the button;
  the count is in the log.
- The source's cash logging (`VISE::_ADD_CASH` with 0, only to log whether money changed): left out, it changes nothing.
- The source never re-made a prompt the game had dropped (a script ending, a save loading); this one does.
- Bags on seats aren't part of a saved game (same as the source). Take them out before you save and quit.

## Roof box: how it works

See the header of roofbox.cpp: five trunk sizes are enlarged to the largest the settings ask for, and five hooks give
each trunk its normal size or, with a roof box fitted, the bigger one. A trunk never shows fewer slots than the items in
it. `ExtraBoxItems=` adds items that count as a roof box; `Trunk2/3/4/6/10=` set the sizes. With every `TrunkN` equal
to its normal size the roof box part stays off and back seats still run.

## In-game test list

Roof box:
1. Car without a roof box: open the trunk, note the bag count (normal size).
2. Fit a roof box at a mod shop: the trunk takes more bags (e.g. 4 → 6).
3. Fill the extra slots, take the box off: items stay, no more can be added until there's room.

Back seats:
4. Carry a bag to the back left door of your parked 4-door car: **Put Bag on Back Seat** shows at the back door, not
   at the front door. Press it: the door opens, the bag sits on the seat, the door shuts.
5. Walk to the back right door: put a second bag there. Third bag: no prompt (both seats taken).
6. At either door with empty hands: **Take Bag**, the bag goes back into your hands (or onto the ground by the door;
   pick it up with the game's own button).
7. With a bag on a seat, drive the car around and stop: the bag stays on the seat.
8. A car with a roof box and two bags on the back seats: the trunk is still the bigger size.
9. Have someone get in the back where a bag is: it moves to the other back seat; with both taken it goes beside the
   car.
10. Wreck or blow up a car with a bag on the seat: the bag lands beside it, not deleted.
11. Switch MoreVehicleStorage off in Settings with bags on seats: they're put beside the car. Switch on again: prompts
    work.
12. `BackSeatBags=0`: no prompts; the roof box still enlarges the trunk.
13. Someone else's locked car, or one with a driver: no prompt. A 2-seat car or a motorbike: no prompt.
14. Check MoreVehicleStorage.log / ViceFixes.log for "back seats ready" and no "VISE doesn't know" lines.
