# Quit Game

Adds a **Quit Game** row to the top level of the pause menu, with the stock Quit (door) icon. Picking it asks on the
game's own alert screen whether to quit (Yes / No, with a line saying progress since the last save is lost). Yes closes
the game the same way the window's close button does.

## How it works

1. **The row.** `start()` registers a pause entry through VISE's host API (`register_pause_entry`, ABI 1.5+, the
   `pause_menu` capability): `VISE_PAUSE_ENTRY_FLAG_TOP_LEVEL`, `icon_kind = VISE_PAUSE_ICON_STOCK`, `icon_index = 6`.
   VISE clones the stock Settings row and swaps its icon texture pair for the Quit pair (`0x0BC80642` / `0xBD1D2485`
   in texture set `0xF12C8D5E71C5119B`). If a host refuses the icon tail (`INVALID_ARG` / `NOT_SUPPORTED`), it registers
   again with the default icon. If registration fails (no `pause_menu` capability yet, label already taken), `tick`
   retries every 5 s and logs each new reason once.
2. **The pick.** Scripts (and so VISE's script tick) don't run while the pause menu is open: the first test (0.1.0)
   showed the row, but a pick did nothing, because 0.1.0 only set a flag for the next tick. Since 0.1.1 the pick is
   handled in `on_select` itself, the game's pause menu dispatch, the way VISE menu's own Quit Game row does it. It
   returns 1, so the copied Settings action never runs for our row. `on_command`, `set_pause_page_active` and
   `return_to_pause_entry` aren't used: our question is the game's own modal alert, with no page to return from.
3. **The question.** `on_select` takes a copy of VISE's native Game UI table from `vise_core.dll`
   (`vise_core_get_gameui_api`, now in core/vise_gameui.h) and calls `page_show`. That is the title's own alert screen
   (`WarningScreenMgr`): heading "Quit Game", body text, buttons Yes (A) and No (B), priority 0, no background art. A
   thread of ours polls `page_poll` every 30 ms while the alert is up (the script tick also polls, once the game runs):
   1 (A) quits, 2 (B) closes the alert and leaves the pause menu as it was. A lock guards the state between the
   callback, that thread and the tick. Picks made while the alert is up, or within 0.5 s after it closes, are ignored.
4. **The fallback** (no alert screen: VISE without the Game UI table, page symbols that didn't verify, or a refusal).
   Picking the row arms it, and a second pick within 5 s quits. A reminder is sent as a VISE "tip" notice. The game may
   not draw HUD notices over the pause menu, so the log line is the one thing guaranteed. It is clear (nothing happens
   on one pick) and safe (never quits on one pick).
5. **Quitting.** The fix posts `WM_CLOSE` to the game's window: the largest visible, unowned, non-tool-window top-level
   window of the process. VODKA subclasses the title's window and takes a close addressed to it as the console's
   ending (see Research). It runs the title's app-state (suspend) routines with a 1 s deadline, drains pending saves,
   saves its pipeline cache, then calls `TerminateProcess`. If the process is still alive `ForceQuitAfter` seconds
   later (default 15), a pinned helper thread ends it with `TerminateProcess`. If no window is found, it ends the
   process at once.
6. **stop()** cancels the notice, closes an open alert and unregisters the row. A quit already under way isn't undone.

`Confirm=0` skips the question.

## Settings (`[QuitGame]`)

| Key | Default | Meaning |
|---|---|---|
| `Confirm` | 1 | Ask on the alert screen first (1), or quit on the first pick (0). |
| `Label` | `Quit Game` | The row's text, 1..255 bytes, no control characters. |
| `ForceQuitAfter` | 15 | Seconds to let the game close itself before the process is ended. 0 = never (0..600). |

## Natives, RVAs and APIs used

The fix calls no game function or native itself. Everything goes through VISE:

| What | Where it comes from |
|---|---|
| `register_pause_entry` / `unregister_pause_entry`, top-level flag, stock icon 6 | `external/vise/include/vise.h` (ABI 1.5, icon tail 1.9); VISE `core/src/offline_core.cpp` (registration), `core/src/game_ui.cpp` (`pause_stock_icon_quit = 6`), `docs/ui/pause-settings.md` |
| `vise_core_get_gameui_api` and the table layout (`vise_gameui_api_v1` up to `page_poll`) | VISE `core/include/vise/core_runtime.h`, `core/include/vise/game_ui.hpp`, `docs/ui/c-abi.md`. Mirrored in `vise_gameui.h` (MIT, credited there) |
| Alert screen inside VISE: manager getter `0x053D54B0` (pointer `0x09E24DF8`), push `0x023598B0`, remove `0x02358900`, update `0x02359A50`, button event `0x02358620`, text lookup `0x037580D0` | VISE `core/src/game_ui.cpp` `page_symbols`, `docs/ui/pages.md`. Their entry bytes were checked against `game_scarlett_master.exe` 1.0.2.1 on disk: all match VISE's expected bytes, and the getter's `mov rax,[rip+...]` resolves to `0x09E24DF8` |
| Notice (fallback reminder) | `notice_show` / `notice_cancel` in the same table |
| `WM_CLOSE` to the title window → VODKA ending | larpcity/VODKA `crates/larp-hle/src/modules/lifecycle.rs` (`window_proc`, `close_request`, `end_title`, `end`), `crates/larp-gpu/src/host.rs` (`closes_game_window`). Read for behaviour only, no code taken (GPL-3.0) |

## Verified, assumed, unknown

- **Verified (offline):** compiles clean (/W4 /WX). The VISE APIs exist as described in the cloned VISE source
  (31b8a8a). The alert-screen code VISE calls has the expected bytes in the 1.0.2.1 exe. VODKA (both the skuza and
  larpcity trees) turns a `WM_CLOSE` on the title window into its suspend, save-drain and terminate path.
- **Learned in game (0.1.0):** the script tick does not run while the pause menu is open; the row showed and a pick did
  nothing. 0.1.1 acts in the callback instead.
- **Assumed:** `page_show`, `page_poll` and `page_close` are safe to call from the pause dispatch and from our thread.
  The alert draws above the pause menu (it is the title's modal screen, and VISE's Luau bridge notes native pause rows
  open alert pages). The alert's A/B don't also act on the pause menu. If B also backs out of the pause menu, the
  result is only that the menu closes.
- **Unknown:** VISE's own docs list the alert page as "implemented, byte-checked, not run", so whether it draws on
  1.0.2.1 is unconfirmed. The fallback covers a refusal, but not an alert that is accepted and never drawn. Whether the
  title saves anything in its suspend routine is also unknown, which is why the text warns about unsaved progress. The
  pause menu's own `EXIT_GAME` state (hash `0xF352993A`, VISE ECS reference §8.3) wasn't used: what it does on this
  build isn't documented.
- If the VISE menu's own "Pause Menu: Quit Game" row (off by default) is on, ours is refused as a duplicate label. The
  log says so; turn one off or change `Label=`.

## In-game test

Install `QuitGame.asi` (or `ViceFixes.asi`) in VISE's plugins folder and set `DebugLog=1`.

1. Start the game and load a save. Expect `[QuitGame] 0.1.0 running`, then
   `[QuitGame] pause menu row "Quit Game" added (icon Quit)`. If `VISE's pause menu support isn't live yet` repeats
   forever, the host has no pause menu support.
2. Pause. A Quit Game row with a door icon is in the top-level list.
3. Pick it. Expect `the row was picked` and `asking on the game's alert screen (handle ...)`, with the game's alert on
   screen: heading Quit Game, the body text, Yes / No.
4. Press **B / No**. Expect `the alert was answered no (button 2)`. The alert goes, and the pause menu is still open on
   the row. Note whether the pause menu also closed.
5. Pick it again and press **A / Yes**. Expect
   `quitting (confirmed on the alert): asking the game window to close (process vodka.exe, window class ..., WxH)`.
   The game should end within about a second. VODKA's log shows `title: suspending (window closed (WM_CLOSE))` and
   `title: ending (...)`.
6. If instead you see `the game's alert screen refused the question: ...` or `no alert screen: pick "Quit Game" again
   within 5 s to quit`, the fallback is active. Pick twice to quit. Please send those lines.
7. With `Confirm=0`, one pick quits (`quitting (picked, Confirm=0)`).
8. Switch the fix off in the VISE menu (Extensions & Custom Menus). The row disappears on the next pause, and the log
   shows `stopped`.

## Search log

| Query / source | Hits | Result |
|---|---|---|
| `vise.h`: pause, return_to, icon, accept | 25 lines | Entry API, flags, icon kinds, command routing |
| VISE source: `register_pause_entry\|TOP_LEVEL\|stock child\|quit icon` | 10 files | `offline_core.cpp` registration, `game_ui.cpp` icon 6 → Quit textures, `trainer.cpp` VISE menu's Quit row |
| VISE source: `quit` in `core/src` | 15 | Quit icon constants, game watchdog quit flag (unrelated: stops the watchdog thread) |
| VISE: `ExitProcess\|TerminateProcess\|WM_CLOSE\|watchdog\|quit_flag` | ~60 | VISE core never quits the game. vise-menu's `request_clean_process_exit` posts `WM_CLOSE` to visible top-level windows, then calls `ExitProcess` after 10 s |
| VISE: `warning message\|alert screen\|confirmation\|8D57FCA15522B1C4\|popup` | 30 | `docs/ui/pages.md` alert page (WarningScreenMgr); `vise_core_get_gameui_api` (CHANGELOG, `core_runtime.h`) |
| VISE `profiles/natives.1.0.2.1.json`: `WARNING_MESSAGE` | 0 | No SET_WARNING_MESSAGE family in GTA VI |
| openrage `natives-gta6-merged.json`: WARNING / ALERT / QUIT / EXIT_GAME / CONFIRM / SHUTDOWN / FRONTEND by name | 1 / 6 / 0 / 0 / 0 / 1 / 5 | None useful |
| openrage merged, full text `warning\|alert_screen\|quit\|popup\|confirm\|dialog\|exit_game\|shutdown` | 58 | `0x8D57FCA15522B1C4` estimated `HUD::_SHOW_WARNING_MESSAGE_WITH_OPTIONS` (rva `0x044CE2F0`, 4 args, low confidence, 1 caller, struct-pointer arg, no result-reading native). Not used: VISE's page bridge reaches the same manager with known arguments |
| VISE `docs/ragetools-prs/phase3-medium-cleanup.md` | 1 | The same native named `HUD::_SHOW_DIALOG_WITH_OPTIONS (Hash, Hash, Any*, Hash) -> Any` |
| Exe strings: store / pausemenu / warningscreen / quit / exit | 2 | Only `ms-windows-store://offerwallet`, `store`. Game RTTI is stripped (106 `.?AV`, all std/xsapi) |
| gta-6-decompile `tools/symbols/functions.tsv` (441,668 rows): store / pause / warning / quit / suspend / shutdown | 2 | Only imports (`SuspendThread`, `MFShutdown`) |
| VODKA (skuza_vodka, larpcity_larp): `WM_CLOSE\|ExitProcess\|TerminateProcess\|quit\|shutdown` | ~50 | `lifecycle.rs`: a close on the title window → `end_title` → suspend routines (1 s) → `drain_saves` → `TerminateProcess` |
| PortWatch `/api/lab/mods` (389 mods), regex hide/remove row, quit/exit game, alert, confirm | 47 | HexAbyss/vice-patch (MIT): Exit game row, posts `WM_CLOSE`, ends the process after 10 s, draws its own question. Confirms the close path, nothing copied. Skip Checkpoint uses pick-twice confirmation |
| Clean-room list | n/a | None of the listed projects or their local clones were opened |

## 0.1.2: the alert background

In game the quit alert came up white with its text barely readable: `page_show` was called with background 0, which is
"no picture", so the game drew no backdrop. The last argument picks one of the game's own alert pictures (1 to 6, VISE
checks `background > 6`). 0.1.2 uses 2 by default (`AlertBackground=2`), the same default NativeQuit uses
(fact from its `alert_background` setting; no code copied).
