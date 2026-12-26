# No Flight Limits

Version 0.2.0. Takes away GTA VI's altitude limit for aircraft and its map limit.

## Source and credit
The method is ported from **ViceUnbound** (https://github.com/paulohenriquekavasouza/viceunbound, commit 1563c12),
MIT licensed. Its licence is in `THIRD_PARTY_NOTICES.txt`. ViceUnbound is a ViceHook script. Its addresses, bytes and
values are used as-is. The code was rewritten in this framework's style.

### Why 0.1.0 didn't work
0.1.0 removed a downward push near 2700 m and widened the player world box (`+9E24F30`) to ±32000. In game the plane
still stopped climbing at about 840 m. The real limit is elsewhere: an **air density table** whose density reaches 0 at
2000 m, an **engine-power drain** above the ceiling, and the game's **ceiling override** object. 0.2.0 drops the 0.1.0
patches and does what ViceUnbound does, nothing more.

## What it does (build 1.0.2.1)

| Part | Where | Stock | Fix | ini |
|---|---|---|---|---|
| Air density table: heights 0/800/2000 m, densities 1/1/0. It scales every aerodynamic force | `+0651C2A0` (6 floats); last density at `+0651C2B4` | 0.0 | 1.0 | NoHeightLimit |
| "How far above the ceiling" getter, read by the engine-power drain. Its first `je` (to "return 0") becomes `jmp` | `+0018F650`, byte `+0018F653` | `74` | `EB` | NoHeightLimit |
| Ceiling override object, read by the engine cut and the minimap altimeter (red line, warning). Global pointer at `+074FC260`; flags byte `+0x452` (bit `0x02` = override on), float height `+0x45C` | heap | game's | flag set, height 100000. Checked every 0.5 s and set again if a script changes it. A new object (new session) is picked up | NoHeightLimit |
| Entity height cutoff: the entity update removes anything at or above 5400 m (the floor, -3400 m, is a separate value and isn't touched). Only one instruction reads it | `+06161B44` (read at `+0037523D`) | 5400.0 | 100000.0 | NoHeightLimit |
| The single write of the "out of bounds" state. Every far-from-the-map penalty depends on it, such as taking the aircraft away from its pilot. `mov edi,ecx` becomes `xor edi,edi` | `+05BB0566` | `89 CF` | `31 FF` | NoMapLimit |

Checks before anything is written. Bytes left patched by an earlier load are accepted:
- `vf::gameBase()` (build 1.0.2.1).
- The air table's first five floats are `0, 800, 2000, 1, 1`. The sixth is 0 or 1.
- The 15 bytes at `+0018F650`: `48 85 C9 74 0A 80 79 30 02 0F 84 11 00 00 00`. Byte 3 may be `EB`.
- The ceiling code: `4C 8B 35 27 79 97 06` at `+00B84932` (`mov r14,[+074FC260]`) and
  `41 F6 86 52 04 00 00 02` at `+00B84B38` (`test byte [r14+452h],2`).
- The cutoff read `C5 FA 10 15 FF C8 DE 05` at `+0037523D`. The cutoff value is 5400 or 100000.
- The 9 bytes before `+05BB0566`: `48 85 F6 74 2E 48 83 C6 08`. The two bytes there are `89 CF` or `31 FF`.

All of these were checked against the 1.0.2.1 executable on disk (PE timestamp `0x6AF783D4`), and all match.

If a part fails its checks, that part stays off and the other still runs. `stop()` (the menu toggle, or unloading)
writes back the stock bytes and the override object's old flag and height.

## Matched and not matched
- Matched: all five patches, their values and checks, and the 0.5 s hold of the ceiling override with restore on stop.
- Added: the two ini switches (ViceUnbound has no settings, so both are on by default and together match it).
- Not ported: ViceUnbound's shared support banner. It's an in-game credit, which ViceFixes doesn't show.
- Host: ViceUnbound writes from a ViceHook script loop. Here the hold runs in the fix's `tick` on VISE's script thread.
  No natives or hooks are needed, so nothing had to be mapped to VISE.

## In-game test
1. Start the game and load a save. Expect `[NoFlightLimits] no altitude limit, no map limit` and `0.2.0 running`.
   A line saying "isn't what this fix expects" or "unexpected value" means that part stayed off. Send the log.
2. Take a plane and climb. It should keep lift and engine power past 840 m, past 2000 m and past 2700 m. The minimap
   altimeter shouldn't show the red ceiling line or a warning.
3. Keep climbing past 5400 m. The aircraft must not vanish.
4. Save first, then fly far out past the map. The aircraft shouldn't be taken away from you.
5. Switch the fix off in the Settings screen. Expect `stopped`. Climbing should stall again. Switch it back on and expect
   the line from step 1.
6. Set `NoHeightLimit=0` or `NoMapLimit=0` and restart to check each part on its own.
