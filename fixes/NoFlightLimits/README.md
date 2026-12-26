# No Flight Limits

Fly as high and as far as you like.

- **No altitude limit**: planes and helicopters keep their lift and engine power at any height, the altimeter shows no
  ceiling warning, and aircraft don't vanish above 5400 m.
- **No map limit**: far from the map, the game no longer takes your aircraft away or applies its other out-of-bounds
  penalties.

> **Save first.** Far outside the map the game can crash (it shows up as a GPU error). This fix only takes away the
> game's own limits. It can't make the world exist out there.

## Settings
In `NoFlightLimits.ini` (or the `[NoFlightLimits]` section of `ViceFixes.ini`):

| Key | Default | What it does |
|---|---|---|
| `NoHeightLimit` | 1 | 1 = no altitude limit for aircraft |
| `NoMapLimit` | 1 | 1 = no map limit |

You can also switch the whole fix on and off in the game's Settings screen while you play. Switching it off brings both
limits back.

## Needs
GTA VI 1.0.2.1 on a VISE runner. If the game's code isn't what the fix expects, it leaves the game alone and says so in
the log.

Method from ViceUnbound (MIT). See `THIRD_PARTY_NOTICES.txt`.
