# More Vehicle Storage (v0.4.0)

Three storage helpers under one switch in Settings → ViceFixes (the game's Settings screen takes at most 8
switches, so back seats and trunk tidying are part of this fix, not fixes of their own):

1. **Roof box → bigger trunk.** A fitted roof box enlarges the trunk (2→4, 3→4, 4→6, 6→10, 10→16 bags by default).
   Take the box off and the trunk goes back to its normal size. Nothing in it is lost.
2. **Bags on the back seats** (`BackSeatBags=1`, on by default). Carry a bag to a back door of a parked car with four or
   more seats and the game's own walk-up prompt says **Put Bag on Back Seat**. The door opens, the bag goes on the seat
   and the door shuts. One bag per back seat, so walk to the other back door for a second one. At the same door the
   prompt says **Take Bag** and puts it back in your hands.
3. **Tidy bags** (`TidyBags=1`, on by default). Stand behind your car, trunk open or closed, and the game's A prompt says
   **Tidy bags**: the loot in that trunk is packed into as few bags as possible. While no bag can be freed the prompt is
   dark and says **Nothing to tidy**. With `TidyAuto=1` it happens by itself (hold RB and tap D-pad down twice to turn
   that on and off).

All three work side by side: a car with a roof box has the bigger trunk, two back seats for bags, and a tidy trunk.

## Credits

- Roof box trunk method: ported, with changes, from
  [Realistic Trunks](https://github.com/Tokochev23/realistic-trunks) by Tokochev23 (MIT, commit d7aa453). See
  roofbox.cpp.
- Reading a vehicle's fitted parts: ported from [Kerosene](https://github.com/ACDevkit/Kerosene) (MIT, commit c5e0897).
  See parts.cpp.
- Back seats: ported, with changes, from [Back Seat Bags](https://github.com/ZBGC/Back-Seat-Bags) by ZBGC (MIT,
  v1.0.0, commit 36d3d29), a VISE Luau script. See backseat.cpp. Licence in THIRD_PARTY_NOTICES.txt.
- Tidy bags: ported from [Smart Trunk](https://github.com/jnsdias/smart-trunk) 1.1.0 by jnsdias (MIT), its VISE Luau
  script (`scripts/smart_trunk.luau`, `scripts/lib/smart_trunk_core.luau`) with the C++ shapes of its Kerosene build
  (`kerosene/src/core.h`, `smart_trunk.cpp`). Smart Trunk's inventory code and loot sizes are adapted from
  Merge Da Bags by NaveeleaL (MIT). See tidytrunk.cpp.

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

## Tidy bags: how it works (tidytrunk.cpp)

Runs from the fix's tick (script thread), like back seats. Natives are looked up by name through VISE
(`resolve_native_name`); a name VISE doesn't know is called by its 1.0.2.1 hash instead (logged).

### What it does, step by step

1. **Reading the bags.** `_INVENTORY_GET_INVENTORY_ID_FROM_PED(player)`, then the character record
   (`INVENTORY_GET_GUID_FROM_ITEMID(inv, empty, 0x4F31C2D3, slot)` for slots 0xD07C7F8D Jason / 0xDEA71BFA Lucia) and its
   parents up to the root (`INVENTORY_GET_INVENTORY_ITEM(inv, guid, buf, false)`). A depth-first walk with
   `_INVENTORY_GET_INVENTORY_ITEM_CHILD(inv, guid, index, buf)`: 40 records a tick for a look, 150 while tidying, at most
   40000 records, depth 10, never into the wardrobe (0x350BCC77). Records under a cars item (0x87C367A9) are cars, a
   child in slot 0x23C538BE is a trunk, a record with a child in the loot slot 0xE2F17C38 is a bag (in a car, or in the
   carried container 0xADD53A2D). The cars items are remembered, so later looks start there.
   Record layout (256-byte buffer): +0x00 GUID, +0x10 item, +0x14 parent GUID, +0x24 slot, +0x30 quantity (64-bit),
   +0x38 child count (capped 8192). Up to 64 stacks per bag; more and the bag is "partial" (fill unknown).
2. **Planning** (the source's core, ported closely): sizes per unit from Merge Da Bags (e.g. Cocaine 0.125, Pills 0.08,
   Marked Bills 0.05, Jewelry 0.019; unmeasured drugs 0.125; Gems, Gold, Cash Stacks unknown and never moved). Only bags
   in the same place (one trunk) are merged. Bags sorted fullest first; every order for up to 4 bags, else each bag once
   in front; sources forward and backward, stacks as they are or biggest first, mixing never / only to empty a bag /
   always (only "never" with `TidyMixKinds=0`). Best = most bags freed, then fewest mixed kinds, then fullest bags
   (sum of fill²), then fewest moves. Nothing moves unless a bag is freed. A filled bag is never a source again, so each
   move is safe on its own.
3. **Moving:** one `_INVENTORY_TRANSFER_ITEM(inv, inv, loot guid, n, target bag guid, 0xE2F17C38, 16-byte out)` every
   0.4 s. Right before each, both records are read again (same inventory, same item, still in the loot slot, enough
   units, same parent bag; target bag still in the same place); any difference stops the rest. 1.5 s after the last
   move a new search compares the loot totals with those before (checked twice, 1.5 s apart, as the game queues
   transfers). The result goes in a game notice (card, toast or tip): bags freed, loot left alone, stopped early, or
   "Loot amount changed!".
4. **Which car you stand behind:** on foot (`IS_PED_ON_FOOT`), 1.5–4.5 m behind the car's center along its back
   axis, under 1.3 m to the side, under 2 m up or down (`GET_ENTITY_COORDS`, `GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS`
   (0,0,0) and (0,−1,0)), for 0.5 s; checked every 0.2 s. `VEHICLE::GET_CLOSEST_VEHICLE` is never used (the source
   found it crashes while a car loads). Cars without doors (`GET_NUMBER_OF_VEHICLE_DOORS` = 0) get no prompt.
5. **Which trunk is that car's:** the game's cards of the current cars (the Scooter Bros ones), read with
   `vf::readMem` from `vf::gameBase()` (which checks the PE timestamp 0x6AF783D4 and image size 0xB06D000): base +
   0x98C17E0 → +0x28 → +0x60 → +0x8 → a list of 0x100 pointers; each card has the car's inventory id at +0xB8 (first
   dword 0x80000000, second 0) and its entity handle at +0xF8 (16 bytes, must exist). Read once a second, 16 cards a
   tick. The trunk is the one whose car record equals the card's id. If the cards can't be read 60 times in a row, it
   goes by the last 8 cars you used (`GET_PLAYERS_LAST_VEHICLE`) and **learns** a car model's trunk when a bag goes in
   or out while you stand there; the map is kept in `MoreVehicleStorage.trunks.txt` next to the plugin
   (`<model hash>=<trunk GUID>`, or `=two` when there are two cars of that model). The cards are tried again all the
   same and win as soon as they read.
6. **The prompt:** VISE's Game UI prompt (`prompt_show` on A, `prompt_pressed`, `prompt_hide`); bright or dark with
   `HUD::_UI_PROMPT_SET_ENABLED`. Bright **Tidy bags** when a bag can be freed in that trunk; dark **Nothing to tidy**
   otherwise (hidden with `TidyShowNothing=0`); hidden when the trunk isn't certain. A press on a bright prompt starts a
   tidy of that trunk only. The prompt is hidden while the back seat prompt is up, so only one shows: tidy behind the
   car, back seats at the back doors. Remade if the game drops it; after 50 refusals the prompt stays off.
7. **The automatic** (`TidyAuto=1`): looks into the trunks every 2 s (every 30 s while no cars are found). A trunk with
   2+ bags where a bag is new is tidied once it looked the same on two looks in a row. Turning it on tidies every trunk
   once; at game start every trunk counts as new. The shortcut (hold RB, tap D-pad down twice within 0.5 s;
   `TidyShortcut=1`) toggles it, shows a notice, and stores `TidyAuto` in the ini. Pads: VODKA's SDL3 (RB = button 10,
   D-pad down = 12), XInput when SDL3 has none (an empty XInput slot is asked again only once a second).
8. **The movement** (`TidyMovement=1`): when you press at an open trunk (`GET_VEHICLE_DOOR_ANGLE_RATIO(car, 5)` ≥ 0.3)
   and face the car (within about 50°), the clip 0x4297EC12 of
   `gameplay@interaction_prop@veh_storage@car_sedan@outfit_swap@default@stand@2h@mid` plays in a loop
   (`REQUEST_ANIM_DICT`/`HAS_ANIM_DICT_LOADED` by hash, asked when the prompt turns bright; `PLAY_ENTITY_SCRIPTED_ANIM`
   with the 0x90-byte block: dict +0x08, clip +0x0C, speed 1 +0x14, weight 1 +0x18, blend 0.25/0.3 +0x20/+0x24, −1
   +0x28, repeat +0x38, −1.0 +0x50). It ends with the work at the end of a 1.9 s loop, at once when you walk away,
   12 s at most (`STOP_ANIM_TASK(ped, dict, clip, 0.3)`).

### Safety (as the source)

- A failed inventory native turns tidying off until the game restarts (nothing is called after that; a notice says so).
  A failed prompt native turns only the prompt off; a failed movement native only the movement.
- A crash inside its own tick (the tick that never finished) turns it off.
- Loot whose record doesn't name its bag as parent means the inventory isn't laid out as in 1.0.2.1: off.
- Bags you carry are never planned (only trunk places are), loot never moves between cars.
- Another character, save or loading screen (the inventory id changes) resets everything.

### Settings ([MoreVehicleStorage])

| Key | Default | Source option |
|---|---|---|
| `TidyBags` | 1 | (this part on/off) |
| `TidyAuto` | 0 | "Tidy trunk automatically" (the shortcut writes it) |
| `TidyShowNothing` | 1 | "Show \"Nothing to tidy\"" |
| `TidyMixKinds` | 1 | "Mix kinds of loot to free a bag" |
| `TidyMovement` | 1 | "Movement" |
| `TidyShortcut` | 1 | "Controller shortcut" |

### Not matched

- The Portuguese texts: ViceFixes is English only.
- The source's own HUD text ("Moving loot..." and a fallback when no notice shows): no HUD drawing here; it's in the
  log.
- The source's menu page with live toggles: these are ini keys, read when the fix starts. `TidyAuto` changes live with
  the shortcut.
- Where the source stores the found game image base and the learned map in `vise.storage`: here the base comes from
  `vf::gameBase()` and the map is a text file.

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

Tidy bags (save first, as the source advises):
15. Two trunk bags at 30 % and 40 % (e.g. 6 and 8 Marked Bills) in your current car. Stand behind it: after about half a
    second **Tidy bags** shows, bright. Press A: one bag is left, a notice says "bags freed: 1", the totals match.
16. Bags at 60 % + 75 %: dark **Nothing to tidy**; pressing does nothing. `TidyShowNothing=0`: no prompt at all.
17. 25 % money + 75 % cocaine: tidies into one bag. `TidyMixKinds=0`: **Nothing to tidy**.
18. Trunk open, facing the car, press: the character goes through the bags while loot moves, then stops. Trunk shut:
    loot moves, no movement. `TidyMovement=0`: never a movement.
19. Walk to a back door of the same 4-door car with a bag in your hands: only **Put Bag on Back Seat** shows, never both.
    Step behind the car: only **Tidy bags**.
20. Hold RB, tap D-pad down twice: notice "Automatic trunk tidying: ON" and `TidyAuto=1` in the ini. Put a second bag
    into a trunk: a few seconds later it's tidied without a press. Do it again: OFF. `TidyShortcut=0`: nothing.
21. Carry a bag behind the car and tidy: the carried bag is untouched. A Gold stack in a trunk bag stays where it is
    and the notice names it.
22. Switch characters / load a save while behind the car: no errors, the prompt comes back.
23. Motorbike: no prompt. Someone else's car: no prompt.
24. Log: "tidy: ready", "current cars: ..." with your car, "prompt: shown bright, trunk ...", and no "off until the game
    restarts" lines.
