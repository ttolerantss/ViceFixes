# No Flight Limits

Takes away two of GTA VI's limits:
- **Height**: planes and helicopters get an extra downward force as they climb towards 2700 m.
- **Map edge**: past the player world limits (X and Y from -10000 to 10000 by default), a vehicle is pushed back towards
  the middle of the map, and a player swimming out there dies after a timer (60 s by default).

Two ini switches, both on by default: `NoHeightLimit=1` and `NoMapLimit=1`.

No native does either job. GTA V had `EXTEND_WORLD_BOUNDARY_FOR_PLAYER` / `RESET_WORLD_BOUNDARY_FOR_PLAYER`, but none of
the 1.0.2.1 native tables has a native that writes the world-limit box (see the search log), and the box has only two
writers in the whole executable (its static initialiser and a build-once step). So the fix uses one byte patch and some
data writes, all checked against exact bytes first and all put back by `stop()`.

## How it works

### Height (`NoHeightLimit`)
Both of the game's flight models call one small leaf function, `+02C9190`, once per physics step:

```
out = 0
if (k > 0 && climb > 0) {
    f = k / (2700 - z + k)         // k = height above ground (+018F650), z = height
    f = (f < 0) ? 0 : min(f, 1)
    out = f * (0, 0, -2, 0)
}
```

The caller multiplies `out` by the vehicle's mass (and a constant) and applies it as a force (`+02C9260`). The push gets
stronger as the aircraft nears 2700 m, which is `WORLD_Z_MAX` (the same 2700.0 constant, `+615DD3C`, that bounds the
world box). The two callers are the rotor model `+02C8C70` (call at `+02C8FAA`) and the wing model `+38E5300` (call at
`+38E5BDE`). `+56AF860` picks between them on the vehicle's rotor count.

The patch changes the `ja +1` at `+02C91A0` into `ja +0` (byte `+02C91A1`, 01 -> 00). Both paths then reach the `ret`
at `+02C91A2` straight after `out` has been zeroed, so the extra force is always zero. It's a 1-byte write, so another
thread can't run a half-written instruction. Before patching, the fix checks the 11 bytes at `+02C9198`:
`C5 F8 57 C0 C5 F8 2E D8 77 01 C3`.

### Map edge (`NoMapLimit`)
The player tunables (`CPlayerInfo__Tunables`, parser hash 0xE058EEDB, size 0xA50) are a static object at `+A9AD760`.
Its static initialiser at `+5C2296B` runs `lea rcx,[+A9AD760]; call +1E11890`. The fields used here:

| RVA | Offset | Field | Default |
|---|---|---|---|
| `+A9ADA88` | +0x328 | MaxWorldLimitsPlayerX | 10000 |
| `+A9ADA8C` | +0x32C | MaxWorldLimitsPlayerY | 10000 |
| `+A9ADA90` | +0x330 | MinWorldLimitsPlayerX | -10000 |
| `+A9ADA94` | +0x334 | MinWorldLimitsPlayerY | -10000 |
| `+A9ADA98` | +0x338 | MaxTimeToTrespassWhileSwimmingBeforeDeath | 60 |
| `+A9ADB08` | +0x3A8 | GuardWorldExtents (bool) | 1 |

The names and defaults come from the game's own parser data. The member records are in `.data` around `+6920C87`
(name hash, type 7 = float, default as a double). The structure descriptor at `+6CACDA0` lists the member offsets.
The descriptor lists one more offset than the member list has records, so each offset was confirmed against code that
uses it (below).

The first `CPlayerInfo` built (`+2838B37`, guarded by the byte at `+9E24F50`) turns these into one world-limit box:
- `+9E24F30` = (MinX, MinY, -1700, MinX)
- `+9E24F40` = (MaxX, MaxY, 2700, MaxX)

The box has two readers:
- `+097D0D0` "is this ped outside the limits": it returns false unless GuardWorldExtents is 1, and otherwise tests X/Y
  against the box. Its caller `+097CFF0` resets the per-player swim timer from `+A9ADA98` while you're inside, and starts
  the trespass handling `+2839A90` while you're outside.
- `+2839F54`, in the player-info update: for some states (`[info+0xFA]` 9..11) it measures how far X/Y is past the box
  and applies a force and a turn (`+084F010`, `+084F1F0`) back towards the middle of the box. This is the push-back.

What the fix does every script frame (it writes only when a value differs, so normally it writes nothing):
1. Sets the four tunables to +-32000 (so a rebuilt box would come out wide too).
2. Sets GuardWorldExtents to 0 (the swimming check is off).
3. Once the box is built (`+9E24F50` == 1), sets its X/Y lanes (0, 1, 3) to +-32000 and keeps the game's Z (lane 2).

32000 is just inside the engine's own world size: many engine checks use +-32768 on X/Y (`+615DD34`) and -1700..2700
on Z. The game's push-back still works at the 32000 edge, as a last guard before the point where the engine breaks.
The fix doesn't touch the engine bounds or the 2700 constant itself.

`stop()` writes back the saved tunables, GuardWorldExtents and box, and restores the patched byte.

### Checks before anything is written
- `vf::gameBase()` (build 1.0.2.1).
- Height: the 11 bytes at `+02C9198` (and `vf::Patch` checks that the byte is 01).
- Map: 7 code anchors, each containing the RIP-relative address of the data it reads:
  `+097D0D5` (cmp GuardWorldExtents,1), `+097D0FD` / `+097D10A` (box min/max in the outside test), `+2839F54` /
  `+2839F5C` (box min/max in the push-back), `+2838B40` / `+2838B48` (tunables read by the box builder).
- Runtime sanity: tunables finite, |v| <= 1e6, min < max; GuardWorldExtents is 0 or 1. The box must also be finite,
  with min < max, and lane 3 must equal lane 0. If the box doesn't pass, the fix puts the tunables back and leaves the
  map part off.

If one part fails its checks, the other still runs. If both fail, `start()` returns false.

## Natives and RVAs used

| What | Value | Source |
|---|---|---|
| `GET_ENTITY_COORDS` | 0x6C660BB25792A0F9 | openrage natives-gta6-merged.json ("listing"). Used only for the debug position line. Assumes the vector comes back as x,y in cell 0 and z in cell 1 |
| `PLAYER_PED_ID`, `GET_VEHICLE_PED_IS_USING` | via core | core\vf.cpp |
| Height push function | `+02C9190`, patch byte `+02C91A1` | own disassembly (dumpbin) of game_scarlett_master.exe 1.0.2.1 |
| Flight models | `+02C8C70`, `+38E5300`; dispatcher `+56AF860` | own disassembly |
| 2700 / -1700 / 32768 constants | `+615DD3C`, `+615DD38`, `+615DD34` | own disassembly (all 30 code references to 2700 were read) |
| Player tunables | `+A9AD760`; fields above | parser descriptor `+6CACDA0` and member records `+6920447..`; names from NotHGM hash db (community hashes: CPlayerInfo__Tunables, MaxWorldLimitsPlayerX, ...) |
| World-limit box | `+9E24F30`, `+9E24F40`, built flag `+9E24F50` | builder `+2838B37`; static init `+5C22921` |
| Outside test / push-back | `+097D0D0`, `+2839F54` | own disassembly |

## What's verified, assumed, unknown
Verified (static analysis of the 1.0.2.1 executable only, not in game):
- The member names, types and defaults of the tunables, and the offsets of the world-limit fields. The offsets were
  confirmed by the code that uses them: the box builder reads +0x328/+0x330, the swim timer reads +0x338, and the
  outside test checks the byte at +0x3A8.
- The box layout, and that it has only two writers and the three readers listed above. Z isn't used by any of its
  readers.
- The height function's maths and its two callers. The 2700 m term comes from the world-ceiling constant.

Assumed:
- That the push-back at `+2839F54` is the "turned back at the map edge" the player sees for vehicles (planes, boats).
  It's the only code found that pushes based on the box.
- That the downward force from `+02C9190` is the whole aircraft ceiling. No other altitude-based thrust or lift cut was
  found among the 2700 references, but the flight models are large. Engine power could still fall with height
  somewhere else, for example through an air-density curve that doesn't use the 2700 constant.
- That the tunables aren't reloaded from a tune file after start in a way that skips the box. The fix re-checks every
  frame anyway.

Unknown:
- What happens to aircraft and streaming far outside the map. The engine's +-32768 checks (physics, sectors) are left
  alone. Past the map, the game can run out of world data and crash, which shows up as a GPU error.
- Whether anything else (script missions, boundary areas inside the map) restricts the player. Those are separate
  systems and aren't touched.

## In-game test steps
Set `DebugLog=1` in the ini for this test. The log is NoFlightLimits.log (single build) or ViceFixes.log.

1. Start the game and load a save. Expect:
   - `[NoFlightLimits] aircraft height limit off (no extra downward push near 2700 m)`
   - `[NoFlightLimits] the game's map limits: X -10000..10000, Y -10000..10000 (swimming check on); widening to +-32000`
   - `[NoFlightLimits] map limits widened`
   - `[NoFlightLimits] world-limit box was X -10000..10000 Y -10000..10000 Z -1700..2700` (debug)
   - `[NoFlightLimits] 0.1.0 running`
   Any line saying "isn't what this fix expects" or "looks wrong" means that part stayed off. Send the log.
2. Height: take a plane or helicopter and climb straight up. Without the fix, climbing gets harder the higher you go, and
   it all but stops near 2700 m. With the fix it should keep climbing past 2700 m at the same rate, until the aircraft's
   own engine gives out. The debug line
   `vehicle at X, Y, height Z` shows the height every 5 s.
3. Map edge: save first. Fly or sail straight out to sea. Past 10000 m on X or Y, expect
   `past the game's old map limit (x, y): nothing should push you back now`. The vehicle shouldn't be turned or pushed
   back.
4. Swimming: get out of the vehicle past the old limit and swim for more than 60 s. You shouldn't die from it.
5. Switch the fix off in the VISE menu (Extensions & Custom Menus). Expect `stopped`. The old limits should be back:
   flying out again should push you back at 10000. Switch it on again: the same start lines as in step 1.
6. Set `NoHeightLimit=0` or `NoMapLimit=0` and restart to check each part on its own.

## Search log
| Query / source | Hits | Notes |
|---|---|---|
| vicehook native_table.inc (6830 natives): WORLD_BOUND, EXTEND, ALTITUDE, FLIGHT, CEILING, HEIGHT_LIMIT, BOUNDARY | 1 | SET_SPECIAL_FLIGHT_MODE_RATIO (not a limit) |
| OnlyMoisties gta6-native-db natives.tsv (6650): same keywords, GTA V hashes 0x5006D96C995A5827 / 0xDA1DF03D5A315F4E | 0 | VI hashes differ from V |
| openrage natives-gta6-merged.json + labels: WORLD, BOUND, HEIGHT, LIMIT, ALTITUDE, FLIGHT, EXTEND, CEIL, PLANE, HELI | 123 | none writes world limits. Nearest: _SET_FLIGHT_CONTROL_LIMIT/SCALE (control input), _SET_OFF_LIMITS_AREA_LEVEL (wanted areas), SET_VEHICLE_DISABLE_HEIGHT_MAP_AVOIDANCE (traffic pilots) |
| openrage names-fields/methods/types/text64: ceil, altitude, maxheight, worldlimit, worldbound | 4 | props only |
| NotHGM hash db community hashes: worldlimit, worldbound, altitude, heightlimit, ceiling, GuardWorld, HeightRestriction | ~55 | MaxWorldLimitsPlayerX/Y, MinWorldLimitsPlayerX/Y, GuardWorldExtents, WorldBoundsMin/Max*, Min/MaxHeightRestriction, IgnoreHeightRestrictions, EXTEND/RESET_WORLD_BOUNDARY_FOR_PLAYER (as names only) |
| exe: case-sensitive joaat of those names as u32 | 1 each in .data | parser member records; MinHeightRestriction also hit 4 times in .text, all chance byte matches |
| exe: pointers into the record blob | 9 | `+6CACDA0` descriptor -> CPlayerInfo__Tunables (0xE058EEDB) |
| exe: descriptor accessor `+5818F10` -> vtable `+65A8200` -> static init / dtor | 6 xrefs | instance `+A9AD760` |
| exe: RIP-relative xrefs to tunables +0x328..+0x338, +0x3A8 | 9 | box builder `+2838B40`, swim timer `+097D008` / `+28388DA`, outside test `+097D0D5` |
| exe: xrefs to box `+9E24F30` / `+9E24F40` | 7 | 2 writers, 3 readers |
| exe: float 10000 / -10000 patterns | 4 | `+63D2F50` is an unrelated ray/AABB initialiser |
| exe: .rdata floats 2700, 2600, 2500, 2800, 3000, 2000, 1500, -1700, 2650, 2750, 2200 with xrefs | 2700: 30 refs | all 30 read. One height-falloff function (`+02C9190`). The rest are world-bounds checks, grid setup and ground-height clamps |
| exe: callers of `+02C9190` | 2 | rotor and wing flight models |
| VISE source: world limit, bound, altitude, ceiling, flight, 2700 | 0 relevant | |
| PortWatch mods API (389 mods): altitude, ceiling, flight limit, world limit, map limit, boundary, out of bounds, height limit | 6 | none relevant. One listed project, which this fix must not use, was skipped |
| gta-6-decompile | not found locally | |

Tools: MSVC dumpbin `/disasm` over the 1.0.2.1 executable, and our own standard-library Python scripts (section map,
RIP-relative xref index, byte search). No third-party mod code was read.
