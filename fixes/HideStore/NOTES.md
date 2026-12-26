# Hide Store

Version 0.2.0, on by default. Removes the Store row from the pause menu's sidebar.

## Source and credit
Method learned from **RemoveStore** (https://github.com/Parkeriscoo/RemoveStore, commit d111580). It has no licence,
so no code was copied. Only the facts below were used, and the code is our own. RemoveStore says it was tested on
VODKA. It got its layout from Meritline 1.7.0.

## What the source mod does
It hooks the pause page's "enter" function inline, at its start (not its vtable slot). After the game's code runs, it
looks for the sidebar list in the live landing page. It finds the Store row by its label. Then it moves the later rows
up one place in the list's child array, lowers the child count, and leaves the row widget unfreed. The game builds the
sidebar (with Store) again on every opening, so the check is re-armed every 500 ms. Each check gets up to 24 enter calls
to find a ready sidebar. Any failed check leaves the menu alone.

## Facts used (build 1.0.2.1; every code byte below was checked against the executable on disk, PE `0x6AF783D4`)

| Fact | Value |
|---|---|
| Pause page enter function (vtable slot `+062F6DA8` points to it) | `+057E5680`, first 16 bytes `41 56 56 57 53 48 83 EC 38 48 89 CF 8B 89 48 01`. Arguments (page, a, b, c) |
| Page id / ready byte | page `+0x188` u32, `+0x181` byte (0 = not set up or torn down) |
| Landing page id (the one with the sidebar) | `0xEC2120BE` |
| Page key from id | `+00019DA0` = `mov [rdx],ecx; ret`, so the key is the id. Bytes checked, not called |
| Live view of a page key | `+0169DA90`, `view(key)`. First 16 bytes checked |
| Child container of a widget | `+00593240`, `container(widget)` or null. Count u32 at `+0x16C`, array of pointers at `+0x170` |
| Sidebar list | vtable `+0631AD00`, layout id at `+0x134` = `0x2482E34C`. Found breadth-first from the view (≤768 widgets, depth ≤16) |
| Sidebar row (button) | vtable `+06310470` |
| Text widget / its label hash | vtable `+061A2C90`, u32 at `+0x198` |
| Store label / Settings label | `0x487E79D9` / `0x2226FB22` |
| Focus behavior | widget `+0x78` → set (`+0` array, `+8` u16 count). Entries with vtable `+061B9AE0`. Byte `+0x40` is nonzero while focused |
| Class sanity | a widget's vtable is in the image and its first slot is executable. The four classes' first four slots point at game code |
| Removal | the list is its own container (its `+0x16C`/`+0x170` match the lookup), 3..64 children. Shift later rows left, then count − 1. Roll back on a failed write. Read back afterwards |
| Timing | re-armed every 500 ms, up to 24 enter calls per check. Done after a removal or when Store isn't there |

## How ours maps onto VISE
- The inline hook becomes `vf::hook` (VISE `register_hook`) with the 16 expected bytes. If VISE refuses it, the fix
  logs that and stays off. The VISE pause hooks we know of are on other functions (the layout parser `+04062610`, attach
  `+057E5AB0`), not on this one.
- Detour: call the real function first, then check. One check at a time. `stop()` unhooks and waits for any check still
  running.
- Settings: RemoveStore has none. The on/off switch is the core's (Settings screen). No extra ini keys.

## Differences from the source, and why
- **Quit Game / VISE rows.** RemoveStore needs exactly one Settings-labeled row. VISE builds its pause rows (our
  QuitGame row, the VISE Plugins row) by cloning the Settings row, so they may carry the Settings label as well. Ours
  needs at least one. A row counts as Store only if it has the Store label and not the Settings label, so a VISE clone
  is never taken for Store. QuitGame uses the stock Quit icon (6), not a Store clone. If more than one Store row is
  found, the menu is left alone. Only the Store row's pointer leaves the array; VISE's rows are moved up, never removed.
- **Meritline wait.** RemoveStore waits for Meritline (achievements.dll) to install its slot hooks first. That isn't
  needed here: VISE owns the hook and Meritline isn't part of this setup. Not ported.
- **Page key.** RemoveStore calls `+00019DA0` to turn the id into a key. That function only stores its first argument,
  so ours uses the id directly after checking the bytes.
- **Row label.** RemoveStore names a row by its first label, or by the Achievements/Settings label if one is present.
  Ours only asks whether the row has the Store or the Settings label.

## Unknown (needs the game)
- Whether VISE tracks its pause rows by position. If it does, removing Store (above Quit Game) might shift which row a
  pick goes to. Test step 4 checks this. RemoveStore ran on VODKA but its notes don't mention VISE rows.

## In-game test
Set `DebugLog=1` for the first run. The log is `HideStore.log` (single build) or `ViceFixes.log`.
1. Start the game. Expect `[HideStore] pause menu hooked: the Store row is removed each time the menu opens` and
   `0.2.0 running`. "couldn't hook" or "aren't what this fix expects" means it stayed off. Send the log.
2. Open the pause menu. Store must be gone, with no gap. Expect `Store row removed (row N of M)` and, with debug on,
   `sidebar: M children, Store at N, ...`.
3. Move up and down through the sidebar. Every row must be reachable and nothing should be skipped or doubled. Open
   Map, Settings and the others, and confirm each one opens.
4. With QuitGame installed: pick **Quit Game**. It must show the quit alert. Choose No. Also open VISE's own rows if
   any are shown.
5. Close and reopen the pause menu five times. Store stays gone and the menu stays stable.
6. Switch Hide Store off in the Settings screen, then close and reopen the menu. Store is back. Switch it on, and it's
   gone again on the next opening.
7. If a line says "left alone" or "doesn't read back as expected", send it.
