# Hide Store

**Status: not a working fix yet.** This build does not hide the Store row. It finds the row, read-only, and logs what a
later hide would need. `Enabled` defaults to 0. It shouldn't be offered as a feature until a hide operation is verified
in game.

## Why it doesn't hide the row

How the pause menu builds its rows (from VISE `core/src/game_ui.cpp`, `docs/ui/pause-settings.md`, and the MIT
HexAbyss/vice-patch `src/shared/pausehook.cpp` / `pausemenu.cpp`):

- Each time the menu opens, the title parses a layout source. The list is a `Children` element with seven children:
  six rows, then a hidden `rage__fwuiStackPanel`. The children are a linked list (`+0x48` first, `+0x30` next,
  `+0x28` parent). The parser is `0x04062610`, called for every array of every file. VISE adds its rows by copying the
  Settings source child (`0x040786E0`) and linking it in (`0x04FB59E0`) before the parser runs.
- The widgets are attached afterwards (`0x057E5AB0`). The list widget holds the row widgets (vtable `0x06310470`) in
  its child array (`+0x16C` count, `+0x170` array). Each row has an icon widget (vtable `0x0619DBA0`) whose texture
  hash at `+0x190` (set `0xF12C8D5E71C5119B` at `+0x188`) names it: the Store pair is `0xFC40FF6E` / `0x803C5B31`.

The safe way to remove the row would be at the source: unlink the Store child before the parser reads it, the way
VISE inserts its own. Every function on that path (`parse_array`, `copy_element`, `insert_after`, `attach`, `send`,
`route`) is already detoured by VISE's core with its own inline hooks (`core_dll.cpp` installs a `NearHook` at
`0x04062610`). A plugin's `register_hook` there would find changed bytes and be refused. Hooking under VISE's hook
isn't something to do blind.

At widget level, no hide operation is verified. VISE's docs say so for icons (`VISE_PAUSE_ICON_NONE` → "no verified
hide operation"). The other options are:

- moving the row out of the child array and lowering the count;
- clearing the row's shown byte (`+0x155`, read by vice-patch, never written);
- giving the row other style keys.

Each of those could leave a focusable gap, break up/down navigation or VISE's focus index, or leave a widget the tree
no longer frees. None can be checked without the game. Following the brief, no risky patch is shipped.

## What this build does

- `start()`: needs build 1.0.2.1 and checks that the row vtable's first slot is `+0x022CC910` (VISE's data check),
  else returns false.
- `tick()`: reads the HUD screen manager (`[0x0999ABD8]`, table at `+0x20`, `u16` count at `+0x28`) for `PauseMenu`
  (`0x01C46AD2`), with VISE's visibility test (component `+0x34` / `+0x38` / `+0x3A`). On each of the first 3
  openings it starts a worker thread.
- The worker runs a bounded breadth-first walk (5 s, 400k objects, guarded reads) over pointers from the component to
  the widget holding six or more pause rows. vice-patch finds the list the same way; this is our own code. It then logs
  each child: whether it's a row, its icon name, the `u32` at `+0x148` (VISE clears highlight bit `0x2000` there), the
  byte at `+0x155`, and its child count. With DebugLog=1 it also dumps `+0x140..+0x17F`. Finally it says which child
  is Store.
- Nothing is written to game memory. `stop()` stops the worker.

## RVAs used and where they come from

| RVA / value | Meaning | Source |
|---|---|---|
| `0x0999ABD8` | slot holding the HUD screen manager | VISE `docs/ui/pause-settings.md`, ECS reference §8.3 |
| `0x01C46AD2` | `PauseMenu` screen hash | same |
| `0x06310470` → `0x022CC910` | pause row vtable and its first slot | VISE `game_ui.cpp` `pause_data_checks`. Checked in the 1.0.2.1 exe on disk: matches |
| `0x0619DBA0` | pause icon widget vtable (first slot `0x022CA900` on disk) | VISE `game_ui.cpp` |
| `+0x188` / `+0x190`, set `0xF12C8D5E71C5119B`, Store `0xFC40FF6E` / `0x803C5B31` | icon texture set and hash | VISE `game_ui.cpp` `pause_icon_textures` |
| `+0x16C` / `+0x170` | panel child count and array | VISE, vice-patch |
| `+0x148` bit `0x2000`, `+0x155` | row highlight bit, row shown byte (logged only) | VISE `pause-settings.md`, vice-patch `pausemenu.cpp` |

## In-game test (diagnostic)

1. Set `[HideStore] Enabled=1` and `DebugLog=1`, then start the game. Expect
   `this build only reports where the Store row is; it doesn't hide it yet`.
2. Open the pause menu three times.
3. Expect `pause list found: ... N children`, one `child i: row icon=...` line per row, and
   `the Store row is child K of the pause list`. Send those lines; they give the row order and the state bytes for the
   next step.
4. If you see `the pause list wasn't found ...`, send that line too.

## Next step (needs the game)

Using the logged layout, try one hide operation at a time with a live check (the row disappears, up/down skip it,
VISE's rows still work, and closing and reopening the menu is stable). The best candidates:

1. A source-level unlink, through an API VISE would add (VISE owns the parser hook; a `pause_row_hide(stock_index)`
   in its table would be the clean route).
2. The row widget's own visibility virtual, if one is found in vtable `0x06310470`.

## Search log

| Query / source | Hits | Result |
|---|---|---|
| VISE `game_ui.cpp`: `store` | 40 | Only the Store icon texture pair is pause-related |
| VISE: `pause parser\|insert_after\|is_panel\|stock child` | 25 | Parser, copy, insert and attach path and its detours |
| VISE `core_dll.cpp`: `0x4062610` | 1 | VISE installs its own `NearHook` on the parser |
| VISE docs: `fwui` + visible / hidden / flag; `game_ui.cpp` visib / hidden / `0x148` | 9 | No widget hide operation; only the highlight bit and Settings-row visibility (`0x023A36D0`, Settings rows only) |
| openrage merged natives: store / pause / hide / menu row | 0 useful | No native shows or hides pause rows |
| Exe strings: store / pausemenu | 2 | `ms-windows-store://offerwallet`, `store` |
| gta-6-decompile `functions.tsv`: store / pause | 0 game names | Stripped |
| DurtyFree data dumps: pausemenu | 0 | No UI layouts |
| PortWatch mods (389): hide / remove + row / store / pause | 0 (other than banned list) | No allowed mod hides a pause row. vice-patch (MIT) adds rows by overlay and documents the list layout |
| Clean-room list | n/a | Parkeriscoo/RemoveStore and the other listed projects were not opened |
