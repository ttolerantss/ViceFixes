# No Flight Limits

Fly as high and as far as you like.

- **No height limit**: planes and helicopters are no longer pushed down as they climb towards 2700 m.
- **No map edge**: vehicles aren't pushed or turned back at the edge of the world, and you don't drown for swimming
  out too far.

> **Save first.** Far outside the map the game can crash (it shows up as a GPU error). This fix only takes away the
> game's own limits. It can't make the world exist out there. The game's push-back stays at 32000 m, just inside
> the engine's own edge.

## Settings
In `NoFlightLimits.ini` (or the `[NoFlightLimits]` section of `ViceFixes.ini`):

| Key | Default | What it does |
|---|---|---|
| `NoHeightLimit` | 1 | 1 = no height limit for aircraft |
| `NoMapLimit` | 1 | 1 = no map edge |

You can also switch the whole fix on and off in the VISE menu (Extensions & Custom Menus) while you play. Switching it
off brings both limits back.

## Needs
GTA VI 1.0.2.1 on a VISE runner. If the game's code isn't what the fix expects, it leaves the game alone and says so in
the log.
