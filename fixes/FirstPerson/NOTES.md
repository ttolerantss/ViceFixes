# First Person: notes

Adds the game's own first-person view to the in-game camera menu, keeps it on once picked, and sets the horizontal
field of view of the gameplay camera. No camera of its own: the game's first-person mode does the work.

Method learned from NativeFirstPerson (GPL-3.0-or-later, a VISE plugin in Rust, v0.6.0); no code copied. The facts
below were read from it and then checked against the 1.0.2.1 exe with dumpbin. 0.1.0 (the view control cycling into
first person) logged no camera activity in game and has been replaced.

## What it does (0.2.0)

1. **Prompt.** Each frame the view update (`+0x42240E0`) adds two camera prompts to the camera menu through
   `AddPrompt(list, action, ctx)` (`+0x417E80`), the second one from `+0x422426F` (action `0xB36375C2`). It reads the
   first-person action `0x5596A781` back and switches first person itself (`+0x42242C6` onward), but nothing adds
   that prompt. The fix hooks `AddPrompt` and, only for the call that returns to `+0x4224274`, first adds
   `0x5596A781` with the same list and context.
2. **Menu allows it.** In the camera menu's availability function (`+0x36CA3C0`), `mov eax,198h` at `+0x36CA407`
   becomes `mov eax,1` (5 bytes, checked). Already-changed bytes are accepted (a host may have done it).
3. **Keeps the choice.** `+0x20B9640(view, ped)` is the last call before the update reads the prompts (one caller,
   `+0x42242BA`). The fix hooks it and, after the original, runs the choice logic on the point-of-view system:
   - prompt picked this frame (`+0x14C9A0(count, entries, 0x5596A781)` on the list at `[+0xA9B3E18]` +0xE94/+0xE98),
     the gameplay director in charge and `+0xE9 == 0`: in first person it records "off"; in third person, if entry is
     allowed, "on". The game itself switches right after.
   - "on" and the game is back in third person (or not yet applied), the director in charge and nothing blocking:
     `SetPov(view, 2)` (`+0x5711080`), `+0xDF = 1`, `+0xD8 = 0`, broadcast (`+0x4224500`).
   - "off" but still applied (toggle key, or something outside the menu): clear `+0xD4`; once the director is in charge,
     `SetPov(view, 0)`, then if `+0xE8` the preferred view `+0x6DE5D0(view)` (0 → 2) through `+0x5710FC0(view, v, 1)`,
     `+0xDF = 1`, `+0xD8 = 1`, broadcast.
   - Blocking: `+0xD3`, `+0xDE`, (`+0xD6` and `+0xA8 == 0`), `+0xD4`, `+0xE9`, or the hold (`+0x30` set and byte
     `*[+0x38]` set). "Director in charge": `[+0x98C14E8] == [+0x99FECE8]`.
4. **No blink.** The camera effect start `+0xB2CB00(fx, layer, ?, float, byte)` (90 callers) is hooked; for the call
   returning to `+0x4238A82` with layer `0x11`, fx is cleared when it equals the gameplay director's blink hash
   (`[gd+0x270]+0x190`), first person is active (`gd+0xBEC`), no switch is under way (`gd+0xBF1`, `gd+0xBF2`) and the
   director is in charge. Optional: first person works without it.
5. **FOV.** The camera frame handoff `+0xF51CB0(frame)` (one caller, `+0xC6CB20`, frame = `rsp+1D0h`) is hooked. Only
   for the plain gameplay camera (director count `[+0x98C14F4] == 1`, camera count `[+0x98C15B4] == 1`, dominant ==
   gameplay director, camera `[+0x98C1580]`, class `[+0x98C1590]` on foot `0xA2E92989` / in vehicle `0x1F13C983`;
   director table `+0x65B6020`, `gd+0x258 == 1`, `gd+0x25E == 0`, `gd+0x238` and `gd+0x910` == the camera; view from
   `+0x5073C20()` with table `+0x65B7D70`), with the director's own vertical FOV `gd+0x1D0` as `native`:
   `vertical = 2·atan(tan(native/2) · tan(h/2) · 9/16 / tan(27°))`, capped at 130° (145° unlocked), written to
   `frame+0x50` only while it still equals `native` (zoom and blends are left alone). First person uses
   FovOnFoot/FovInVehicle (default 90°); third person only when FovThirdPerson(/Vehicle) is set. On foot vs vehicle:
   `IS_PED_IN_ANY_VEHICLE` (`0xE2DA35F466854298`, ped + 3 flags) each tick, else the camera class.

The source patches call sites while pausing threads. VISE 0.9.8 offers function-start hooks instead (its stub jumps to
the detour, so `_ReturnAddress()` is the game's call site). The two single-caller functions need no filter; the two
shared ones are filtered by return address.

## Settings

The on/off switch is in the game's Settings screen (core). The rest is in the `[FirstPerson]` ini section, re-read
every second while playing: `FovOnFoot`, `FovInVehicle` (`default` = 90, or 70–120; invalid → 90), `FovThirdPerson`
(`default` = the game's own; invalid → default), `FovThirdPersonVehicle` (`default` = FovThirdPerson), `UnlockFovCap`
(70–150), `FollowHostFov` (when VODKA's F10 first-person FOV slider, `[picture] first_person_fov` in its
`7952987A\settings.ini`, is moved during play, both first-person values follow and are saved), and `ToggleKey`
(empty by default; a keyboard key that sets the same choice as the menu prompt; this one isn't in the source mod).

## The host's own first person

- **VISE 0.9.8** has none: `vise.h` has no camera API and its log shows no first-person lines.
- **VODKA** (the host exe) has one: F10 → Display → Camera "First-person view", F7, and a FOV slider (its README). The
  source mod treats such a host by checking that the call sites still call the game's functions. This fix does the same
  at start and every second: if `+0x422426F` no longer calls `+0x417E80` (the host adds the camera prompt itself), first
  person is left to the host (hooks removed, the menu byte left as is). Since 0.3.1 a changed `+0x42242BA` alone is not
  a reason: see "Tequila 2.0" below; if `+0xC6CB20` no longer calls `+0xF51CB0`, the FOV is left to
  it. On this install VODKA's settings say `first_person = off`.
- **Kerosene** (bundled with VISE) also has a first-person toggle (`first_person_key`). 0.1.0's log line "first person
  was switched on by something else" was probably one of these. 0.2.0 no longer stands down for it: like the source
  mod, it only acts on its own choice; if something else turns first person off while the player chose it, it is put
  back.

## Not matched

- The source mod's own pause-menu page (sliders, reset) — here the options are ini keys, hot-reloaded.
- Update checker, VISE version warning, feature alerts, Sony HID, button icons — skipped as asked.
- Its F10 sync also copies the host's value at start when the host's file is newer than its own ini; here only changes
  made while playing are followed.

## Test in game

Use `DebugLog=1` for the detail lines.

1. Start: `[FirstPerson] FOV (horizontal at 16:9): first person on foot 90, ...` and `ready: first person is in the
   camera menu ...; FOV settings on`. Or a reason: `the host already has its own first-person view ...`,
   `couldn't hook the game function at +...`.
2. On foot with a gamepad, open the camera menu: `the first-person prompt is in the camera menu`. A first-person
   prompt (Y) should show. Pick it: first person. Debug: `first-person prompt picked (now on)`.
3. Pick it again: back to third person at the preferred distance (`... (now off)`).
4. In first person, get into a car and out again: first person should come back by itself (`first person put back on`).
5. Cutscene / mission camera in first person: the game takes over, first person returns after.
6. FOV: `FOV applied to the camera`. Set `FovOnFoot=110` in the ini while playing: the view widens within a second;
   aim (zoom) still narrows it. Try `FovThirdPerson=100`.
7. `ToggleKey=F7` (with VODKA's F7 shortcut off): the key switches first person.
8. Turn the fix off in Settings while in first person: `first person off (the fix was switched off)`.
9. With VODKA's "First-person view" on: `the host ... has its own first-person view` and F7 works as VODKA intends.

## Facts used (all build 1.0.2.1)

| Item | RVA / value |
|---|---|
| hook: before the prompts (1 caller `+0x42242BA`) | `+0x20B9640`, 16 bytes checked |
| hook: AddPrompt (filter: return `+0x4224274`) | `+0x417E80`, 24 bytes checked |
| hook: effect start (filter: return `+0x4238A82`) | `+0xB2CB00`, 24 bytes checked |
| hook: frame handoff (1 caller `+0xC6CB20`) | `+0xF51CB0`, 18 bytes checked; also `+0xC6CB18`, `+0xF5202A`, `+0x53AFAC5`, `+0x5073C20` checked |
| patch | `+0x36CA407`: `B8 98 01 00 00` → `B8 01 00 00 00` |
| first-person action | `0x5596A781` |
| game functions called | `+0x5711080` SetPov, `+0x6DE5D0`, `+0x5710FC0`, `+0x4224500`, `+0x14C9A0`, `+0x5073C20` |
| globals | `+0xA9B3E18`, `+0x98C14E8`, `+0x99FECE8`, `+0x98C14F4`, `+0x98C1580`, `+0x98C1590`, `+0x98C15B4` |
| view fields | `+0x30/+0x38` hold, `+0x98` pov, `+0xA8`, `+0xD3`, `+0xD4`, `+0xD6`, `+0xD8`, `+0xDE`, `+0xDF`, `+0xE8`, `+0xE9` |
| director fields | `+0x1D0` FOV, `+0x238`, `+0x258`, `+0x25E`, `+0x270`→`+0x190`, `+0x910`, `+0xBEC`, `+0xBF1`, `+0xBF2` |

## 0.3.0: FOV page in the pause menu, and FOV on top of VODKA's (12-27)

- VODKA's FOV patch at `+0xC6CB20` calls a stub of its own that saves the registers, runs VODKA's FOV code and then
  `jmp [rip+0]` to `+0xF51CB0` (read from the running game). So our hook on `+0xF51CB0` still runs after VODKA has
  changed the frame. When the call site's target ends in that jump, the fix keeps its FOV on and sets it after VODKA's
  (the "frame still has the director's value" check is skipped then, since VODKA already changed it).
- First-person "default" is VODKA's `first_person_fov` when it has one (112 here), so installing this doesn't change the
  FOV you had.
- A "First Person FOV" pause menu row (`FovPauseRow=1`) opens a page: A Wider (+5), X Narrower (-5), Y Default, B Done.
  It sets both first-person values and saves them in the ini. Handled in the row callback and a watcher thread, since
  scripts are paused while the pause menu is up (as Quit Game).

Tests: pause menu shows "First Person FOV"; the page shows the current value; Wider/Narrower change the value on the
page; unpause in first person and the view is wider or narrower; Default goes back to VODKA's value; the ini keeps it
after a restart.

Later on 12-27: the FOV row moved into the game's Settings, under Vice Fixes, right after First Person's switch (core
`vf::settingsButton`). VISE lends only switches there, so it is a switch whose every flip opens the page; a thread of
core's polls it, since the Settings screen pauses scripts. The pause menu row is off by default now (`FovPauseRow=0`).

## Tequila 2.0 (2027-01-02, read from its v2.0.0 source, `native/crates/tequila-pc/src/engine/first_person.rs`)

Tequila 2.0.0 runs Native only and has its own first person (setting `first_person`, F7, a pad button).

- At start it **always** redirects the call at `+0x42242BA` to its own function, also with its first person off. That
  function calls the game's `+0x20B9640` first (so our hook on that function still runs), then its own step. FirstPerson
  0.3.0 read the changed call as "the host has first person" and stood down, so with Tequila's option off the player had
  no first person at all.
- It rewrites the prompt call `+0x422426F`, the menu byte `+0x36CA407` and the blink call `+0x4238A7D` only with its
  `first_person_prompt` setting on. That is the one case where the host offers first person in the camera menu itself.
- Its step reads the prompt manager's fired list for the same prompt, 0x5596A781. A pick of the prompt this fix adds is
  taken by Tequila as the title's prompt: it follows the change (and its `first_person` setting with it), and the game's
  own toggle switches the view right after. Both agree on the result; nothing is fought over.
- 0.3.1: stands down only when `+0x422426F` is changed, and logs "the host runs its own camera code where the game
  updates the view ... this fix runs alongside it" when `+0x42242BA` is.
- VISE 1.3.0 is not involved: its own first-person controller (vise-menu) uses `+0x4224457`, and only when its option
  is used. Its `prompt.active` symbol at `+0x4224167` is only read.
