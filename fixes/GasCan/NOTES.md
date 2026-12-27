# Gas Can

Lets you refuel a car by hand with the jerry can (`WEAPON_PETROLCAN`). Hold the can and walk to the fuel cap of the
car you last drove. The game's own walk-up prompt shows up there with the tank and can levels, for example
`Refuel  Tank 12.4/60.0 L  |  Can 15.0 L (100%)`. Press it to start pouring and press it again to stop. With
`HoldToRefuel=1`, you hold the button to start and let go to stop. While you pour, the character faces the cap and
can't switch weapons, fire or get into a car. The camera, map and pause menu still work. Pouring stops when the tank
is full, when the can runs dry (the empty can is dropped), or when you walk away, jump, fall or climb. Electric cars
get no prompt.

Method learned from VI-Gas-Can-Refuel by marksam95 (no license stated); no code copied. The facts below came from
reading its source. Everything here was written fresh for ViceFixes.

## How it works

Every script tick, unless the game is paused:

1. **Who and what.** You must be on foot, alive, and holding the jerry can (`GET_SELECTED_PED_WEAPON` ==
   `0xA2FB1CAE`). The weapon check is skipped while pouring. The car is `GET_PLAYERS_LAST_VEHICLE`. It needs a tank
   (`_GET_VEHICLE_PETROL_CAPACITY_AND_LEVEL` capacity > 0.1 L) and must not be electric.
2. **Electric.** `_GET_ALL_VEHICLE_TAGS(car, out)` writes a pointer to the game's tag array into `out[0]`. The array
   has its count at +0x08, capacity at +0x0C, stride at +0x10 (must be 4) and the u32 hashes from +0x28. A car with
   tag `0xFA032743` is electric. Each read goes through `vf::readMem`, and the count must be 1..256 and ≤ capacity.
   The answer is cached per car.
3. **The cap.** `GET_ENTITY_BONE_INDEX_BY_NAME(car, 0xFA2741C9)`. If that returns -1, bone `0x278DD8A3` is used
   instead. The position comes from `GET_WORLD_POSITION_OF_ENTITY_BONE`. A per-model override (`CapOverrides=`)
   moves the point in the car's own frame: first it is pushed outward along its horizontal direction from the car's
   origin, then the right/forward/up offsets are added. This uses `GET_OFFSET_FROM_ENTITY_GIVEN_WORLD_COORDS` and
   `GET_OFFSET_FROM_ENTITY_IN_WORLD_COORDS`. The source builds the frame from the right and forward vectors instead;
   the result is the same.
4. **Distance.** The distance from the character to the cap is measured flat, ignoring height. A cap higher than the
   character's feet adds a height bonus of `min(1.2, max(0, capZ − pedZ) × 0.5)` m to both radii. Beyond
   `PromptRadius + bonus`, there is no prompt and pouring ends. Within `InteractRadius + bonus`, the prompt can be
   used. Every tick `_SET_PLAYER_ACTION_PROMPT_INTERACT_DISTANCE` is set to 2.5 when usable and 0.01 when not.
5. **The prompt** is the same one More Vehicle Storage's back seats use:
   `_REGISTER_STANDALONE_INTERACTION(definition, cap, no entity, zero vector, false, false, 0, false)`, then
   `VISE::_SET_INTERACTION_PROMPT_TEXT` and `_GRANT_INTERACTION`. Liveness is checked with `IS_PLAYER_CONTROL_ON(id)`,
   and the prompt is removed with `_UNREGISTER_STANDALONE_INTERACTION`. With `AlternateKey=1` the definition is
   `0xC0B37A4C`, which uses the other interact button and doesn't clash with getting in. Otherwise it is `0x86466347`.
   In hold mode the prompt also gets `_SET_PLAYER_ACTION_PROMPT_HOLD_TIMING(id, HoldMs, 0)`. A new prompt is made when
   the car changes or the old one dies.
6. **Press mode.** A rising edge of `_GET_HAS_INTERACTION_BEEN_COMPLETED`, while usable, starts pouring or stops it.
7. **Hold mode.** The interact buttons are read with `IS_CONTROL_PRESSED(0, hash)`. Holding fills a 0..1 progress
   bar over `HoldMs`, and when it is full, pouring starts. On the usual button (`AlternateKey=0`) `CLEAR_PED_TASKS`
   runs first, which cancels the car entry the same button starts. While pouring, letting go stops it.
8. **Starting.** Pouring won't start if the tank is within 0.05 L of full (the prompt shows `Tank full` for 2 s) or
   if the can has 10 ammo or less (`Gas can empty`). Otherwise the can's liters are `ammo / 1000 × CanLiters`. Then
   `TASK_TURN_PED_TO_FACE_COORD(ped, cap, 250)` and `_SET_FORCED_FACING_COORDS(ped, cap)` run, and the player is
   locked.
9. **The lock** (`LockPlayer=1`, applied every tick while pouring): `SET_PLAYER_CONTROL(player, false, 256)`
   (256 keeps the camera), `_DISABLE_WEAPON_SELECTION_FOR_PED(ped, true, 0)` and `DISABLE_PLAYER_FIRING(player, true)`.
   On top of that, `DISABLE_CONTROL_ACTION(0, hash, true)` is called for every input action except the free ones.
   Unlocking calls `SET_PLAYER_CONTROL(player, true, 0)` and `_ENABLE_WEAPON_SELECTION_FOR_PED`. The fix only unlocks
   what it locked.
10. **Pouring.** Each tick it pours `min(PourRate × dt, capacity − level, can liters)` with
    `_SET_PETROL_LEVEL_FRACTION(car, newLevel / capacity)`. It stops within 0.05 L of full. After the first 0.35 s,
    any of `IS_PED_WALKING / RUNNING / SPRINTING / JUMPING / FALLING / RAGDOLL / CLIMBING / VAULTING` stops it. The
    readout `Stop  Tank x/y L  |  Can z L (p%)` refreshes every `TextRefresh` s. The idle prompt shows the same readout
    with `Refuel`.
11. **Ending.** `_CLEAR_FORCED_FACING(ped, false, false)` runs, the player is unlocked, and the can's contents are
    written back once. That happens on every way out: pressing again, letting go, walking off, a full tank, getting in
    a car, the fix being switched off.
12. **Empty can.** When the can's liters reach 0.01 or less, pouring ends with the can set to 1 ammo and the prompt
    says `Gas can empty`. 0.15 s later `MAKE_PED_DROP_WEAPON(ped, true, 0, false, false)` drops it.

### The can's ammo: which method and why

The fix uses the plain native `SET_PED_AMMO_BY_TYPE(ped, ammoType, newTotal, 0xE5191663)`. The ammo type is
`GET_PED_AMMO_TYPE_FROM_WEAPON(ped, 0xA2FB1CAE)`, or `0x7E2CAA45` if that returns 0. The can is read back with
`GET_PED_AMMO_BY_TYPE`. 1000 ammo is a full can.

- In 1.0.2.1 `SET_PED_AMMO_BY_TYPE` (handler `0x04A90910` → `0x05BEBE90` → `0x01DE4920`) takes the new total, not
  a change. It reads the current count (`0x00D15860`). For a positive difference it submits an add transaction
  (`0x011FC930`). For a negative one it calls the remove path (`0x011FC840`) with the absolute difference. This was
  checked by disassembling the 1.0.2.1 exe. So lowering the can is supported natively.
- `0xE5191663` is the add-reason hash VISE's own trainer passes to this native. The same reason goes to the remove
  path.
- There is one gate: `0x05BEBE90` only goes ahead if the ammo info (`0x01A1FCE0` on the manager at `0x0A922F80`) has
  byte +0x19 == 1. Nobody has checked yet whether the jerry can's ammo passes. **The in-game test below confirms it.**
- The source never sets ammo directly. It removes the can by GUID (`_GET_CURRENT_PED_WEAPON_GUID`,
  `_REMOVE_WEAPON_FROM_PED_BY_GUID`), then about 0.12 s later gives it back with the new ammo through a raw inventory
  transaction (`0x02EE4C60` on inventory+0x190, invalid-transaction value at `0x0AB3CD80`, ped resolver
  `0x0526E340`, inventory lookup `0x004DD470`, request reason `0xE5191663`, slot key `0xA1212100`). Before that it
  writes the ammo node's quantity to 1 directly (`0x02EDE700`). None of that is used here, because a native does the
  job and needs no raw memory writes. If the test shows the native doesn't change the can, that path is the fallback
  to build.

## Settings (`[GasCan]`)

| Key | Default | Meaning |
|---|---|---|
| `CanLiters` | 15 | Liters in a full can (1..200). |
| `PourRate` | 0.5 | Liters per second (0.05..25). |
| `PromptRadius` | 3.5 | The prompt shows this close to the cap, in m (1..15, never below `InteractRadius`). |
| `InteractRadius` | 1.0 | The prompt can be used this close, in m (0.5..5). |
| `TextRefresh` | 0.25 | Seconds between readout updates (0.05..2). This is the source's UI update interval. |
| `LockPlayer` | 1 | Lock weapon switching, firing and entering cars while pouring. |
| `HoldToRefuel` | 0 | 1 = hold to pour, let go to stop. 0 = press to start, press to stop. |
| `HoldMs` | 550 | Hold mode: how long to hold before pouring starts (100..10000). |
| `AlternateKey` | 1 | 1 = the other interact button (`0xC0B37A4C`). 0 = the usual one (`0x86466347`). |
| `CapOverrides` | (empty) | Per-model cap nudges: `<model name or 0x hash>:<out>[,<right>,<forward>,<up>]` in m, entries split by `\|`. |

`CapOverrides` names are hashed the way 1.0.2.1 hashes model names: MurmurHash3 x64-128, seed 0, over the lower-case
name with `\` turned into `/`, folded to 64 bits as the reference's first output word. With `DebugLog=1` the log shows
each car's model hash, which can be used as `0x...`. The source keeps these in a separate `[FuelCapOverrides]`
section. Here they are one key, because core reads known keys only. The ini line holds at most 511 characters, and
`;` starts a comment.

## Facts used (from the source, then mapped onto VISE natives by name)

- Weapon `0xA2FB1CAE`, ammo item `0x7E2CAA45`, full can = 1000 ammo, can = 15 L, pour rate 0.5 L/s.
- Cap bone `0xFA2741C9`, fallback `0x278DD8A3`. Electric tag `0xFA032743` and the tag array layout.
- The car is the player's last vehicle. Fuel is read and set with `_GET_VEHICLE_PETROL_CAPACITY_AND_LEVEL`
  (car, &capacity, &level) and `_SET_PETROL_LEVEL_FRACTION`.
- Radii 3.5 / 1.0 m, height bonus `min(1.2, rise × 0.5)`, prompt interact distance 2.5 / 0.01.
- Prompt definitions `0x86466347` / `0xC0B37A4C`, the register arguments, hold timing, completion polling,
  `IS_PLAYER_CONTROL_ON` as the liveness check.
- Margins: no start within 0.05 L of full, can ≤ 10 ammo is empty, can ≤ 0.01 L ends pouring, 0.35 s grace before
  movement stops it.
- Lock: `SET_PLAYER_CONTROL` flag 256, weapon selection off, firing off, and the input action table at RVA
  `0x06191240` (858 u32 hashes in `.rdata`; the bytes are there in the 1.0.2.1 exe). The interact actions are indexes
  19–22, 77, 101–102, 147–153, 425, 427–428, 528–548, 677–683 and 701–704, plus 50 (enter vehicle) for hold detection
  when `AlternateKey=0`. The actions left free are 0–12, 55, 112, 138, 140–145 and 675 (camera); 48 and 65–70 (walk,
  sprint); 394–395 (pause); 132–134, 362, 380–393, 396–406, 412–424, 429–436, 517, 519, 524, 526 and 563–581 (map and
  radar); and the interact actions. Every other action is disabled while pouring, and that includes 50.
- Facing: `TASK_TURN_PED_TO_FACE_COORD` 250 ms, `_SET_FORCED_FACING_COORDS`, `_CLEAR_FORCED_FACING`.
- Empty can: ammo 1, then `MAKE_PED_DROP_WEAPON(ped, true, 0, false, false)` after 0.15 s.
- Model-name hash for overrides (MurmurHash3 x64-128 as above).

Argument cell counts were checked against the 1.0.2.1 native catalogs (OpenRage merged list, VISE
`natives-verified-1.0.2.1.md`): `_CLEAR_FORCED_FACING` takes (ped, bool, bool), `_ENABLE_WEAPON_SELECTION_FOR_PED`
takes (ped, bool), `_REMOVE_WEAPON_FROM_PED_BY_GUID` takes (ped, guid*, reason), and `IS_PED_IN_ANY_VEHICLE` takes
(ped, bool, bool, bool). The fix resolves every native by name through VISE and falls back to its 1.0.2.1 hash.
`VISE::_SET_INTERACTION_PROMPT_TEXT` falls back to VISE's own id `0x5649534549505431`.

## Not matched / differences

- **Can contents:** native `SET_PED_AMMO_BY_TYPE` instead of the source's remove-and-give-back transaction (see
  above). The empty can is set to 1 ammo and dropped. It isn't removed and given back first.
- **Every way out writes the can back.** The source loses the poured amount if pouring ends because you got in a car
  or the context vanished. Here every exit writes it.
- **Unlocking** only undoes our own lock. The source calls `SET_PLAYER_CONTROL(…, true)` even when it never locked.
- **Idle readout:** the idle prompt also shows tank and can levels (the source shows them only while pouring).
- **Prompt words** are our own short American English. There are no language files and no in-game menu page (the
  on/off switch is core's).
- **No hot reload** of the ini. Settings are read when the fix starts.
- **Pour stop margin** is 0.05 L, as asked (the source stops at 0.01 L below capacity). The pour step is capped by the
  room left in the tank anyway.

## In-game test

1. Drive a gas car, get out, select the jerry can, and walk to the fuel cap side. Within about 3.5 m a prompt shows
   `Refuel  Tank x/y L  |  Can 15.0 L (100%)`. It can only be used within about 1 m.
2. Press it. The character turns to the cap, and the readout switches to `Stop …`, with the tank rising about
   0.5 L/s and the can falling.
3. While pouring: weapon wheel, firing and getting in (F / Y) do nothing. The camera turns, and the map and pause
   menu open.
4. Press again. Pouring stops, and the readout shows the new levels. Switch weapons and back: the can's percentage
   matches what was left. **This is the ammo test. If the can is back at 100%, `SET_PED_AMMO_BY_TYPE` is refused for
   this ammo type (see the log with `DebugLog=1`) and the transaction fallback is needed.**
5. Walk away while pouring. It stops and the can is written back.
6. Pour until the can is empty. The prompt says `Gas can empty`, and the can drops to the ground.
7. Pour into a nearly full tank. It stops at full and says `Tank full`. Pressing again says `Tank full`.
8. Try an electric car. There is no prompt.
9. `HoldToRefuel=1`: hold about 0.55 s to start, and let go to stop. `AlternateKey=0`: the usual button works and
   doesn't start getting into the car.
10. Switch the fix off in Settings while pouring. The character is let go and the can is written back.
11. `CapOverrides=<model>:0.3` on a car with an off cap. The prompt moves out by 0.3 m.
