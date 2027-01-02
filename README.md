<p align="center">
  <img src="assets/hero.webp" alt="Vice Fixes" width="100%">
</p>

<p align="center">
  <a href="https://github.com/ttolerantss/ViceFixes/releases/latest"><img src="https://img.shields.io/github/v/release/ttolerantss/ViceFixes?style=flat-square&amp;label=release&amp;color=ff8ab5&amp;labelColor=1b1829" alt="Latest release"></a>
  <a href="https://github.com/ttolerantss/ViceFixes/releases"><img src="https://img.shields.io/github/downloads/ttolerantss/ViceFixes/total?style=flat-square&amp;label=downloads&amp;color=5fae6e&amp;labelColor=1b1829" alt="Downloads"></a>
  <a href="#what-you-need"><img src="https://img.shields.io/badge/GTA%20VI-1.0.2.1-7a45c4?style=flat-square&amp;labelColor=1b1829" alt="GTA VI 1.0.2.1"></a>
  <a href="#launchers"><img src="https://img.shields.io/badge/runs%20on-VODKA%20%7C%20Tequila-22b8cd?style=flat-square&amp;labelColor=1b1829" alt="Runs on VODKA and Tequila"></a>
  <a href="https://github.com/letilav0/VISE"><img src="https://img.shields.io/badge/VISE-1.x-2a7fff?style=flat-square&amp;labelColor=1b1829" alt="VISE 1.x"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-efb73e?style=flat-square&amp;labelColor=1b1829" alt="MIT license"></a>
</p>

# Vice Fixes

**The small things, fixed.** Vice Fixes is a set of fixes and quality-of-life changes for the PC-playable build of GTA VI: sprint indoors, go prone, play in first person, quit from the pause menu, more trunk space, refuel with a jerry can, and more.

Install them all as one plugin, or pick only the ones you want:

- **ViceFixes.asi**: every fix in one plugin, with one settings file. Each fix can be switched on or off in the game's own Settings screen.
- **&lt;Fix&gt;.asi**: one fix on its own, with its own settings file.

If you install both, each fix runs only once: whichever plugin loads first runs it, and the other leaves it alone.

> **Early release.** Most fixes have been seen working in the game, some not yet. See [Launchers](#launchers) and [Known limits](#known-limits). Each fix's NOTES.md says what is confirmed and what is still a guess.

**[Download the latest release](https://github.com/ttolerantss/ViceFixes/releases/latest)**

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

## Launchers

The same `ViceFixes.asi` works in both launchers. "Seen" means seen in the game's pictures on a test run; "logged" means only its log says so.

| | VODKA | Tequila 2.0 (Native) |
|---|---|---|
| **FirstPerson** | worked on an earlier build | seen: the First Person prompt in the camera menu (hold D-pad down), first person on foot and in a car, back to third person; FOV from Tequila's slider applied |
| **HideStore, QuitGame** | worked on an earlier build | seen: no Store row, a Quit Game row in the pause menu |
| **NpcClothing** | being tested | logged: 40 pieces on sale; not tried in a store yet |
| **JacketRestore** | worked on an earlier build | logged: reads the outfit, finds the companion; armor not taken off yet |
| **NoForcedWalk, Prone, NoScreenFilter, NoFlightLimits, MoreVehicleStorage, GasCan** | worked on an earlier build | logged: start without errors; not tried in a test run |

The current release hasn't been run in VODKA yet.

## Known limits

- **FirstPerson:** the view sometimes sits at chest height (walking, aiming, on scooters). Being looked into. The camera menu opens by holding D-pad down; first person is Y there.
- **Tequila 2.0** adds its own Exit Game row under Quit Game in the pause menu.
- **Back seats:** the bag goes straight onto the seat, with no placing motion.
- **Settings screen:** it holds 8 rows, so NpcClothing, QuitGame, HideStore and JacketRestore are switched in `ViceFixes.ini` only.
- **NoFlightLimits:** far outside the map the game can crash with a GPU error. Save before you fly far out.
- Only game build 1.0.2.1. On any other build, the fixes that use addresses switch themselves off.

## What you need

- GTA VI, Xbox Series build **1.0.2.1**, running on PC through VODKA or Tequila (Classic or native), or another runner that loads VISE plugins.
- [VISE](https://github.com/letilav0/VISE). MoreVehicleStorage, NoForcedWalk and FirstPerson need VISE ABI 1.6 or newer for
  hooks. NoScreenFilter needs VISE 0.4.0 or newer.

On any other game build, the fixes that use addresses switch themselves off and say so in the log.

## Install

1. Close the game.
2. Copy `ViceFixes.asi`, or only the fix `.asi` files you want, into the launcher's `plugins` folder:
   - **VODKA:** `%LOCALAPPDATA%\VODKA\plugins`
   - **Tequila:** the `plugins` folder next to `tequila.exe`
3. Start the game. Each plugin writes its `.ini` and `.log` next to itself on first start.

To uninstall, delete the `.asi`, `.ini` and `.log` files.

## Settings

Each fix has its own `[<Fix>]` section in the ini, with `Enabled=` and its own settings. Every setting is explained in the
file. A new fix gets its section added when you update; your values are kept.

You can also switch fixes on and off while playing, in the game's own **Settings** screen (pause menu → Settings), in the
**Vice Fixes** section. A change takes effect when you go back to the game. Settings with numbers or keys stay in the ini.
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
THIRD_PARTY_NOTICES.txt has the licenses.

## License

MIT, see LICENSE. Not affiliated with Rockstar Games or Take-Two. No game files are included.
