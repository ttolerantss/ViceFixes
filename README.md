# ViceFixes

Small fixes for GTA VI, as VISE plugins. Install them all as one plugin, or pick only the ones you want.

- **ViceFixes.asi**: every fix in one plugin, with one settings file. Each fix can be switched on or off.
- **&lt;Fix&gt;.asi**: one fix on its own, with its own settings file.

If you install both, each fix runs only once: whichever plugin loads first runs it, and the other leaves it alone.

> **Status: early.** Every fix builds, but none has been tested in game yet. Each fix's NOTES.md says what is confirmed and
> what is still a guess.

## The fixes

| Fix | What it does | On by default |
|---|---|---|
| **MoreVehicleStorage** | A roof box adds trunk space. Take the box off and the trunk goes back to normal; nothing in it is lost. | yes |
| **NoScreenFilter** | Takes off the vignette and the yellow-green colour tint. Film grain, lens effects and heat haze are optional. A key shows the game's own look for comparison. | yes |
| **QuitGame** | Adds a Quit Game row to the pause menu, with the game's own yes/no confirmation. | yes |
| **NoFlightLimits** | Removes the aircraft height ceiling and the edge-of-map limit. | yes |
| **Prone** | Hold crouch to go prone, using the game's own prone stance. Crawl, and get up with crouch or jump. | yes |
| **NoForcedWalk** | Lets you run and sprint indoors and in shops, and lifts script speed limits outside missions. | yes |
| **FirstPerson** | Adds the game's first-person camera to the camera-view cycle, on foot and in vehicles. | yes |
| **NpcClothing** | Work in progress: will let you buy NPC-only and other-lead clothing in the game's own stores. This version only watches a shop visit and logs how the stock is built; optional experiments are off. | yes |

`fixes/HideStore` is a read-only probe of the pause menu. It isn't built into ViceFixes yet: there is no safe way to hide
the Store row so far (see its NOTES.md).

**NoFlightLimits warning:** far outside the map the game can crash with a GPU error. Save before you fly far out.

## What you need

- GTA VI, Xbox Series build **1.0.2.1**, running on PC through VODKA (or another runner that loads VISE plugins).
- [VISE](https://github.com/letilav0/VISE). MoreVehicleStorage, NoForcedWalk and FirstPerson need VISE ABI 1.6 or newer for
  hooks. NoScreenFilter needs VISE 0.4.0 or newer.

On any other game build, the fixes that use addresses switch themselves off and say so in the log.

## Install

1. Close the game.
2. Copy `ViceFixes.asi`, or only the fix `.asi` files you want, into your runner's `plugins` folder.
3. Start the game. Each plugin writes its `.ini` and `.log` next to itself on first start.

To uninstall, delete the `.asi`, `.ini` and `.log` files.

## Settings

Each fix has its own `[<Fix>]` section in the ini, with `Enabled=` and its own settings. Every setting is explained in the
file. A new fix gets its section added when you update; your values are kept.

You can also switch fixes on and off while playing, in the game's own **Settings** screen (pause menu → Settings), in the
**ViceFixes** section. A change takes effect when you go back to the game. Settings with numbers or keys stay in the ini.
The VISE menu (**Extensions & Custom Menus → ViceFixes**) has the same switches.

`DebugLog=1` in the `[ViceFixes]` section writes more detail to the log. Please include that log when you report a problem.

## Build from source

Run `build.bat`. You need Visual Studio 2022 or its Build Tools, with "Desktop development with C++". The output goes to
`build\`. `build.bat <Fix>` builds only that fix.

To add a fix: create `fixes\<Fix>\` with one `VF_FIX(<Fix>)` (see `core\vf.h`), then add `X(<Fix>)` to `fixes\fixes.inc`.

## Credits

Every fix here is our own code. Credit to the people whose work made it possible:

- [VISE](https://github.com/letilav0/VISE) by letilav0 (MIT), the plugin host and its SDK headers.
- [Realistic Trunks](https://github.com/Tokochev23/realistic-trunks) by Tokochev23 (MIT), the trunk method behind
  MoreVehicleStorage.
- [Kerosene](https://github.com/ACDevkit/Kerosene) by ACDevkit (MIT), for reading a vehicle's fitted parts.
- The openrage native database, for native names and ids.

The fixes were inspired by features other modders made for GTA VI. Each fix's NOTES.md lists the sources it used.
THIRD_PARTY_NOTICES.txt has the licences.

## Licence

MIT, see LICENSE. Not affiliated with Rockstar Games or Take-Two. No game files are included.
