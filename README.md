# ViceFixes

Small fixes for GTA VI, as VISE plugins. Install them all as one plugin, or pick only the ones you want.

- **ViceFixes.asi**: every fix in one plugin, with one settings file. Each fix can be switched on or off.
- **&lt;Fix&gt;.asi**: one fix on its own, with its own settings file.

If you install both, each fix runs only once: whichever plugin loads first runs it, and the other leaves it alone.

> **Status: early.** Some fixes have been seen working in the game, others not yet. Each fix's NOTES.md says what is
> confirmed and what is still a guess.

## The fixes

| Fix | What it does | On by default |
|---|---|---|
| **MoreVehicleStorage** | A roof box adds trunk space, and bags you carry go on the back seats (one per seat, put in and taken out at the back doors). Behind a car, one button packs the trunk's loot into as few bags as possible. Take the box off and the trunk goes back to normal; nothing is ever lost. | yes |
| **NoScreenFilter** | Takes off the vignette and the yellow-green color tint. Film grain, lens effects and heat haze are optional. A key shows the game's own look for comparison. | yes |
| **GasCan** | Refuel a car by hand with the jerry can: stand at the fuel cap and pour. Shows the tank and the can in liters. Electric cars are skipped. | yes |
| **QuitGame** | Adds a Quit Game row to the pause menu, with the game's own yes/no confirmation. | yes |
| **HideStore** | Takes the Store row out of the pause menu. | yes |
| **NoFlightLimits** | Removes the aircraft height ceiling and the edge-of-map limit. | yes |
| **Prone** | Hold crouch to go prone (the game's crouch-hold prompt becomes "Prone"). Crawl, aim and shoot lying down; get up with crouch or jump. | yes |
| **NoForcedWalk** | Lets you run and sprint indoors and in shops, and lifts script speed limits outside missions. | yes |
| **FirstPerson** | Adds the game's own first-person camera to the camera menu, keeps it on, and sets its field of view from a "First Person FOV" row in the game's Settings (works alongside VODKA's and Tequila's own FOV setting). | yes |
| **NpcClothing** | Sells a selection of NPC-only clothing (40 pieces by default, `MaxPieces`) in the game's own clothing stores, next to similar store items. VISE holds 256 mod items in all and each piece costs game memory, so it adds few and stops if memory runs low. Needs VISE 0.9.9 or newer. | no |
| **JacketRestore** | Puts your jacket back on when you take body armor off. Works for Jason and Lucia, and for the companion when they're with you. | yes |

The game's Settings screen holds 8 rows: the Vice Fixes section has 7 switches and a "First Person FOV" row that opens a page to set the first-person field of view. NpcClothing, QuitGame, HideStore and JacketRestore are switched in `ViceFixes.ini` only.

**NoFlightLimits warning:** far outside the map the game can crash with a GPU error. Save before you fly far out.

## Launchers

| | Tequila Classic | Tequila native |
|---|---|---|
| **QuitGame, HideStore, NoForcedWalk, Prone** | seen working | not tested |
| **FirstPerson** | seen working; the view sometimes sits too low | not tested |
| **NoScreenFilter** | runs and holds its values | not tested |
| **MoreVehicleStorage, GasCan, NoFlightLimits, JacketRestore** | load, not tried out | not tested |
| **NpcClothing** | not tested | not tested |

ViceFixes is made for VODKA as well. The build with Tequila support has not been run there yet.

## What you need

- GTA VI, Xbox Series build **1.0.2.1**, running on PC through VODKA or Tequila (Classic, or its native version, where the game image is mapped a little larger), or another runner that loads VISE plugins.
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

Credit to the people whose work made it possible:

- [VISE](https://github.com/letilav0/VISE) by letilav0 (MIT), the plugin host and its SDK headers.
- [Realistic Trunks](https://github.com/Tokochev23/realistic-trunks) by Tokochev23 (MIT), the trunk method behind
  MoreVehicleStorage.
- [Kerosene](https://github.com/ACDevkit/Kerosene) by ACDevkit (MIT), for reading a vehicle's fitted parts.
- [Back-Seat-Bags](https://github.com/ZBGC/Back-Seat-Bags) by ZBGC (MIT), the back-seat bag storage in
  MoreVehicleStorage.
- [Smart Trunk](https://github.com/jnsdias/smart-trunk) by Jonas, with code from Merge Da Bags by NaveeleaL (MIT),
  the trunk bag tidying in MoreVehicleStorage.
- [viceunbound](https://github.com/paulohenriquekavasouza/viceunbound) by paulohenriquekavasouza (MIT), the
  method and patches behind NoFlightLimits.
- [Auto Jacket Restore](https://github.com/kAly-59/auto-jacket-restore) by kAly (MIT), the jacket restoration behind
  JacketRestore.
- The openrage native database, for native names and ids.

Several fixes follow the method of a mod that already did it, written as our own code (no code copied):
[ProneRestored-VI](https://github.com/ItsReaperGirl/ProneRestored-VI) (Prone),
[NativeFirstPerson](https://github.com/0xAuro/NativeFirstPerson) (FirstPerson),
[nofilter](https://github.com/keiranross/nofilter) (NoScreenFilter),
[NativeQuit](https://github.com/0xAuro/NativeQuit) (QuitGame),
[RemoveStore](https://github.com/Parkeriscoo/RemoveStore) (HideStore) and
[VI-Gas-Can-Refuel](https://github.com/marksam95/VI-Gas-Can-Refuel) (GasCan). Each fix's NOTES.md lists the facts and sources it used.
THIRD_PARTY_NOTICES.txt has the licences.

## Licence

MIT, see LICENSE. Not affiliated with Rockstar Games or Take-Two. No game files are included.
