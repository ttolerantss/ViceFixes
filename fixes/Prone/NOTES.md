# Prone

Hold crouch to lie down. Crawl with the normal movement controls. Press crouch to get back to a crouch, or jump to
stand up. Everything you see (the get-down and get-up animations, crawling, fast crawling) is the game's own prone
stance. The fix only asks for that stance and handles the buttons.

Version 0.1.1.

**First in-game test (0.1.0):** `IS_CONTROL_PRESSED(0, INPUT_DUCK)` read "down" for only 40–55 ms however long crouch
was held, so the 0.35 s hold was never reached. The game's crouch toggles a moment later (0.3–0.8 s), which suggests
the action is a tap. 0.1.1 also reads the keys directly (`CrouchKey=Ctrl`, `JumpKey=Space`, matching VODKA's
`bindings.ini`: `LS = Ctrl`, `X = Space`) and L3 / X on an XInput controller (`PadButtons=1`), only while the game
window is in front. The log line `crouch down (control C, key/pad K)` shows which source saw the press.

## How it works

GTA VI has a full prone stance that story missions never give the player. The locomotion component of every ped
(the VISE ECS reference calls it `CPedECS_C2C`, getter `0x04D9F7C0`) holds a **ped mode**: `+0x14` is the current
mode and `+0x18` the requested one. Mode 0 is standing, 1 is crouching and **2 is prone**. When the game picks a
locomotion motion state, mode 2 gives the prone states:

| Mode | Idle | Walk | Run / sprint |
|---|---|---|---|
| 0 | `MotionState_Idle` 0x9072A713 | `MotionState_Walk` 0xD827C3DB | `MotionState_Run` 0xFFF7E7A4 / `_Sprint` 0xBD8817DB |
| 1 | `MotionState_Crouch_Idle` 0x43FB099E | `MotionState_Crouch_Walk` 0x08C31A98 | `MotionState_Crouch_Run` 0x3593CF09 |
| 2 | `MotionState_Prone_Idle` 0x67F65CA9 | `MotionState_Prone_Walk` 0x86C9EB50 | `MotionState_Prone_Run` 0xAE5197DB |

Proof: function `0x02006E50` returns 0x43FB099E for mode 1, 0x67F65CA9 for mode 2 and 0x9072A713 otherwise, each
followed by a per-gait table (`0x063D8E0C`, `0x063D8E1C`, `0x063D8E2C`). Function `0x05C193F0` picks crouch / prone /
standing states for each gait the same way (prone run 0xAE5197DB for both run and sprint, so sprinting while prone gives
the fast crawl). Function `0x009C4EF0` gives the prone states the same gait numbers as crouch (idle 1, walk 2, run 4).
The three prone hashes are also in the motion state validators `0x00213AC0` and `0x00E487A0` and in the motion state
table in `.rdata` around `0x061F0330`. The names are ours, checked by joaat: they hash to exactly the values in the
code. This is the "dormant prone" the brief asked about. It is a full stance, not just loose clips.

The game's prone clip dictionaries (names from the DurtyFree data dumps, `animDicts.json`) match this:
`gameplay@locomotion@male_generic@normal@prone` with `@idle`, `@walk`, `@walk@180`, `@walk@lateral`,
`@walk_backwards`, and the transitions `@transition@on_foot_to_prone`, `walk_to_prone_walk`, `run_to_prone_run`,
`crouch_to_prone`, `crouch_walk_to_prone_walk`, `crouch_run_to_prone_run`, `prone_to_on_foot`, `prone_walk_to_walk`,
`prone_run_to_run`, `prone_to_crouch`, `prone_walk_to_crouch_walk`, `prone_run_to_crouch_run`. That's one get-down and
one get-up for each speed (still / walking / running) and each stance, which is what the brief wants. The fix doesn't
play these clips itself. It relies on the game choosing the right one for the current gait.

**The two natives that do the work:**

- `_GET_PED_MODE` `0xC70D608404473FE8` (ped) -> int. The handler `0x04BCD3C0` calls `0x021455E0`, which returns
  `[C2C + 0x14]`. Used 177 times in 73 scripts.
- `_SET_PED_MODE_TYPE` `0xD1E1C64DF6DEA04F` (ped, mode, bool instant). The handler `0x04BDA0C0` reads the mode from
  `+0x10` and the bool from `+0x18`, then calls `0x04BE0420`. That function rejects mode >= 5, sets the targeting flag
  `0x8000000` for modes 1 **and 2** (a low-profile flag; clears it for 0), then calls the stance setter `0x00A00F00`.
  Used 781 times in 121 scripts. With instant = 0 the setter only posts the request (blackboard key `0x4DCE2F16`) and
  the game's stance update plays the transition. With instant = 1 it runs the transition check `0x0077BC60` and sets
  the requested mode at once. Most of the game's own callers use 0. The setter's check for mode 2 (`0x0077D050`)
  refuses when the component's flags at `+0x174` have bit 0x20 set, and it runs the same gates as crouch (`0x0077CDC0`:
  a global "crouch allowed" switch, the weapon, the ped's state).

**Each frame (`tick`):**

1. Read the player ped's mode with `_GET_PED_MODE`, then read the crouch and jump controls (`IS_CONTROL_PRESSED`)
   before disabling anything.
2. **Standing or crouching:** while crouch is held, time it. At `HoldTime` (0.35 s), if the player can go prone (on
   foot, player control on, not ragdoll, falling, swimming, climbing, vaulting, jumping, getting up or dead, mode 0 or 1,
   not faster than `MaxEnterSpeed`), send `_SET_PED_MODE_TYPE(ped, 2, InstantTransitions)`. From then on, crouch is
   disabled (`DISABLE_CONTROL_ACTION`) every frame until it has read "up" for 4 frames, plus 0.2 s. That stops the
   game's rest (hold crouch) and stops the release being taken as a crouch tap.
3. **Going prone:** wait for `_GET_PED_MODE` to say 2. If it hasn't after `EnterTimeout` (2.5 s), ask once more with
   instant = 1 (`RetryInstant`). If that fails too, log it and give up.
4. **Prone:** if the game leaves mode 2 by itself (ragdoll, water, cutscene, entering a vehicle...) for 0.25 s, the fix
   lets it go and goes back to idle. It never fights the game. After `MinProneTime`, a crouch press asks for mode 1
   (crouch) and a jump press asks for mode 0 (stand). The button is swallowed until it's let go, so the game doesn't
   also act on it. With `CrawlAnimRate` other than 1, `SET_PED_MOVE_RATE_OVERRIDE` is applied each frame while prone and
   cleared afterwards. With `AllowAim=0`, aim and attack are disabled while prone.
5. **Getting up:** wait for the asked mode, or any mode other than 2.

`stop()` (menu toggle or unload) stands the player up if the fix had them prone, and clears the move rate override.

`Method=1` sends the same stance request through `TASK_SET_CROUCH_MOVEMENT` `0x19790927DA74AB5D` (a one-shot script
task, type 0x174, vtable `0x063BC7C0`, that calls the same setter `0x00A00F00`). `Method=2` uses
`FORCE_PED_MOTION_STATE` with the prone motion states directly. Both are only there in case method 0 misbehaves in game.
Method 2 doesn't change the mode, so the game may put the normal motion state straight back.

## Natives used

All hashes are GTA VI 1.0.2.1 script native hashes. "Handler" is the RVA of the native's handler in
`game_scarlett_master.exe`. Cell layouts were read from the handlers with dumpbin.

| Native | Hash | Handler | Cells | Source |
|---|---|---|---|---|
| `_GET_PED_MODE` (name from openrage, "blind second reading") | 0xC70D608404473FE8 | 0x04BCD3C0 | ped -> int | openrage `natives-gta6-merged.json` + our disassembly |
| `_SET_PED_MODE_TYPE` (openrage name, low confidence; meaning is ours) | 0xD1E1C64DF6DEA04F | 0x04BDA0C0 | ped, int, bool | same |
| `TASK_SET_CROUCH_MOVEMENT` (Method=1) | 0x19790927DA74AB5D | 0x044C8120 | ped, int, bool | openrage + disassembly |
| `FORCE_PED_MOTION_STATE` (Method=2) | 0xB0A8F2350D769A2F | 0x04BCA100 | ped, hash, (unread), int, bool -> bool | openrage, VISE docs (`+0x18` unread), disassembly |
| `SET_PED_MOVE_RATE_OVERRIDE` | 0x5AF5C62EF7A407F0 | 0x04BD6370 | ped, float | openrage + disassembly |
| `_CLEAR_PED_MOVE_RATE_OVERRIDE` | 0xA61F8F084BE6748A | 0x04BC8270 | ped | openrage |
| `IS_CONTROL_PRESSED` | 0x6A8DA5B50C5DE432 | 0x04BCF600 | int group, hash -> bool | openrage, VISE `hud-ui-camera` shard |
| `DISABLE_CONTROL_ACTION` | 0xF863094301664992 | 0x04BC94F0 | int group, hash, bool | openrage, VISE (vise-console uses groups 0 and 2) |
| `PLAYER_PED_ID` (core) | 0x6471F11FF69D8A77 | | | core |
| `DOES_ENTITY_EXIST` (core) | 0xD1F0E9882BD42914 | | | core |
| `PLAYER_ID` | 0xBE0F39BFDF49C015 | 0x022D3120 | -> int | openrage |
| `IS_PLAYER_CONTROL_ON` | 0xBF3072E0CFFAE89E | 0x04503000 | player | openrage |
| `IS_PLAYER_FREE_AIMING` (trace only) | 0xB41E31626C906982 | 0x04503140 | player | openrage |
| `IS_PED_ON_FOOT` | 0x4C80A64DFE011982 | 0x04BD1280 | ped | openrage |
| `IS_PED_DEAD_OR_DYING` | 0x7736AFC7CCE82124 | 0x04BD0030 | ped, bool | openrage |
| `IS_PED_RAGDOLL` | 0xA7E3A4AAB81B1688 | 0x04BD1410 | ped | openrage |
| `IS_PED_FALLING` | 0x0E3B205C046D5EFD | 0x04BD0500 | ped | openrage |
| `IS_PED_SWIMMING` | 0xED6A4B3D621CD89C | 0x04BD1AB0 | ped | openrage |
| `IS_PED_CLIMBING` | 0xB74019DCAC1734B0 | 0x04BCFF40 | ped | openrage |
| `IS_PED_VAULTING` | 0x0A8CF4A1EE838F2E | 0x04BD1CD0 | ped | openrage |
| `IS_PED_JUMPING` | 0xFF5F4068312543A6 | 0x04BD0EA0 | ped | openrage |
| `IS_PED_GETTING_UP` | 0x0D0FF113D58B1E2A | 0x044C0660 | ped | openrage |
| `GET_ENTITY_SPEED` | 0x5ACC207E04945AEF | 0x03C0A900 | entity -> float | openrage + disassembly |
| `IS_PED_SHOOTING` (trace only) | 0x32F80E5ECB9E97D7 | 0x04BD1930 | ped | openrage |
| `IS_PED_RELOADING` (trace only) | 0x739BA6AEDB4EFF39 | 0x04BD1550 | ped | openrage |

The condition natives above were checked so none is a stub that always returns 0 (`IS_PED_DUCKING` is such a stub:
its handler `0x04BD0190` always writes 0, so it isn't used).

Control action hashes (joaat of the names, which openrage's `names-text.tsv` lists as `hash-slot` names):
`INPUT_DUCK` 0xDB096B85, `INPUT_JUMP` 0xD9D0E1C0, `INPUT_AIM` 0xF84FA74F, `INPUT_ATTACK` 0x07CE1E61. VISE's
mouse-and-keyboard doc and VODKA's `bindings.ini` put crouch on L3 (`LS = Ctrl`). **That INPUT_DUCK is the action
behind L3 on foot is assumed.** All four are ini settings.

No RVAs are patched or hooked. The fix uses natives only, so it doesn't check the game build itself. The RVAs above are
just evidence.

## Verified, assumed, unknown

**Verified (by reading the 1.0.2.1 executable):**
- Prone is a real stance: ped mode 2, with its own motion states for idle, walk and run, chosen by the same code as
  crouch.
- `_GET_PED_MODE` returns the current mode (`[C2C+0x14]`), and `_SET_PED_MODE_TYPE` reaches the stance setter with any
  mode below 5, including 2. Mode 2 is treated like crouch: it gets the targeting flag and runs the crouch-style gates.
- The prone get-down, get-up and crawl clip dictionaries exist, one per speed and per stance.
- The native cell layouts listed above.

**Assumed (needs the in-game test):**
- That the stance update accepts mode 2 for the player and plays the matching transition. The game's own scripts may
  only ever use 0 and 1. There may be a blackboard or flag the scripts set first. Mode 1 scripts set a `Stealth`
  blackboard value (openrage evidence note), and we don't know of one for prone.
- That `INPUT_DUCK` is the crouch button and reads correctly through `IS_CONTROL_PRESSED(0, ...)`.
- That reading a control before disabling it in the same frame gives its real state, as in earlier RAGE games. If a
  disabled control reads "up", the swallow just ends early. A crouch release could then reach the game and crouch the
  player. The log shows this as `crouch control up (swallowed)` right after going prone.
- That the game's rest starts later than 0.35 s of holding. If rest still starts, lower `HoldTime`.
- That the game picks the speed-matched transition itself.

**Unknown / not done:**
- **Aiming, shooting and reloading while prone.** The game has prone aim data
  (`gameplay@combat@generic@normal@prone_front@ironsight@handgun`, `...@long_gun`, `...@lh_sweep@handgun`,
  `...@rh_sweep@handgun`, `prone_back@ironsight@long_gun`, `mega_gameplay@combat@prone@long_gun`). I couldn't tell from
  the code whether the player's aim task supports mode 2. The fix leaves aiming to the game (`AllowAim=1`) and logs what
  happens with `Trace=1`. If aiming drops you out of prone or looks broken, set `AllowAim=0` to stay down without
  aiming. Making prone aiming work if the game doesn't do it would need the aim task or move network changed, and that
  isn't attempted.
- Playing the prone clips ourselves (a clip-only fallback). The clip names inside the dictionaries come from a database
  whose notice forbids use by automated tools (see the search log), so they aren't used. A clip-only version couldn't
  crawl properly anyway.
- What ped modes 3 and 4 are (game code passes 3 and 4 in a few places).
- What blackboard key `0x4DCE2F16` is called.

## In-game test

Install `Prone.asi` (or ViceFixes.asi) in the VODKA plugins folder with the game closed. In `Prone.ini` (or the
`[Prone]` section of ViceFixes.ini) set `Trace=1` for the first run.

1. Load a save and stand somewhere open. Expect in the log:
   `Prone: player mode at start: 0 (standing)` and the settings line
   `Prone: hold crouch on (0.35 s), toggle key none, method _SET_PED_MODE_TYPE, ...`.
2. Tap crouch. Expect `crouch control down` / `crouch control up` and `ped mode 1 (crouching)`. If tapping crouch shows
   no `crouch control` lines, INPUT_DUCK isn't the crouch button. Try `ToggleKey=F9`, press F9, and report this.
3. Hold crouch while standing still. Expect:
   `going prone (crouch held; ... still at 0.00 m/s; the game should play on_foot_to_prone)`,
   `_SET_PED_MODE_TYPE(ped, 2, instant=0) sent`, `ped mode 2 (prone)`, `prone after N s`.
   The player should lie down with an animation, and the rest should not start.
   - If you get `the game didn't take the prone request in 2.5 s (mode 0); asking again with instant=1` and then
     `prone after ...`, the instant path works but the normal one doesn't. Set `InstantTransitions=1`.
   - If you get `the game didn't take the prone request (mode stayed 0...)`, try `Method=1`, then `Method=2`, and send
     the log.
4. Crawl with the move stick, and sprint for the fast crawl. Mode should stay 2 (no `the game ended prone` line).
5. Press crouch. Expect `leaving prone to crouching (crouch pressed; ...)` and `crouching after N s`.
6. Go prone again and press jump. Expect `leaving prone to standing (jump pressed; ...)` and `standing after N s`.
7. Try going prone while walking and while running, and getting up while crawling and fast crawling. Check the
   animation matches the speed. The log names the dictionary the game should be using.
8. While prone, aim, shoot and reload. Watch for `prone: aiming started (mode 2)` / `(mode 0)` and any
   `the game ended prone` line. Tell us what it looks like.
9. Switch the fix off in the VISE menu while prone. Expect `switched off while prone: standing the player up`.

## Search log

| Query / action | Source | Hits |
|---|---|---|
| `prone\|crawl` in dictionary names | DurtyFree `gta-vi-data-dumps/animDicts.json` (70,119 dicts) | 58 dicts (prone locomotion set listed above, combat prone aim, ai_getup to_prone, grapple, scripted crawls) |
| `prone\|crouch\|stealth\|crawl` in native names and estimates | openrage `natives-gta6-merged.json` | 4 (TASK_SET_CROUCH_MOVEMENT, 2 stealth-kill, 1 flow stealth) |
| `anim\|clip\|motion\|movement\|move_` named natives | same | 112 (anim dict streaming, PLAY_ENTITY_SCRIPTED_ANIM, FORCE_PED_MOTION_STATE, TASK_FORCE_MOTION_STATE, move rate/blend natives) |
| `TASK_PLAY\|SCRIPTED_ANIM\|CONFIG_FLAG\|DUCK...` | same | 12 (TASK_PLAY_ANIM is gone; IS_PED_DUCKING is a stub) |
| PAD namespace | same | 22 (IS_CONTROL_PRESSED, DISABLE_CONTROL_ACTION...; no IS_DISABLED_CONTROL_PRESSED) |
| condition natives (on foot, ragdoll, swimming...) | same | 26 |
| `INPUT_*` names | openrage `names-text.tsv` | 180 (INPUT_DUCK, INPUT_JUMP, INPUT_AIM, INPUT_ATTACK, INPUT_SPRINT) |
| `prone` in text names | same | 3 (`prone`, `injured_prone`, a getup dict) |
| GTA V motion state names, joaat, matched in the exe | our script over `game_scarlett_master.exe` | ActionMode / Crouch / Idle... all match. Hashes for `MotionState_Prone_Idle/_Walk/_Run`: 12 / 11 / 12 occurrences; `MotionState_Prone`: 0 |
| FORCE_PED_MOTION_STATE handler and helpers | dumpbin `0x04BCA100`, `0x04BEC560`, `0x03C93080` | validator lists motion states; prone states are allowed |
| motion state users | dumpbin `0x00213AC0`, `0x00E487A0`, `0x009C4EF0`, `0x02006E50`, `0x05C193F0`, `0x04F14A50` | mode 2 = prone proven |
| TASK_SET_CROUCH_MOVEMENT chain | dumpbin `0x044C8120`, `0x044DF180`, `0x03049940`, `0x03049A60`, `0x00A00F00`, `0x0077BC00/C60`, `0x0077D050`, `0x0077CDC0` | stance setter and checks |
| calls to the C2C getter `0x04D9F7C0` | our call scanner | 4,620 call sites; 320 read `+0x14/+0x18` |
| native handlers reaching a `+0x14/+0x18` reader | our handler matcher over openrage `handlers.tsv` | 5, giving `_GET_PED_MODE` |
| native handlers reaching the stance setter `0x00A00F00` | same | 24 setter call sites, 1 native: `_SET_PED_MODE_TYPE` |
| `anim\|motion\|crouch\|prone\|C2C` | VISE source and docs (MIT) | ECS reference (C2C), ped-flags-anims-tasks (ScriptedAnimParams, JOAAT dicts), vise-console control groups, mnk-controls (crouch = L3). VISE code isn't copied |
| `PLAY_ENTITY_SCRIPTED_ANIM\|REQUEST_ANIM_DICT\|FORCE_PED_MOTION_STATE` hashes | other local mod clones (excluding the seven listed projects) | 40 files (vicehook tables, Kerosene, ML6 DBs). Not needed after the above |
| RTTI class names (`Prone`, `Task`, `Motion`) | q8j-dev gta-6-decompile `rtti_classes.tsv` | 192 classes, none are game task classes (stripped) |
| `prone` | VODKA `bindings.ini` (game folder) | 0; crouch is `LS = Ctrl` |
| `prone` clip names | OnlyMoisties `gta6-native-db` `names/anims.tsv` | Opened before I saw its README notice forbidding use by automated tools. Nothing from it is used: the dictionary names here come from DurtyFree, and clip names aren't used |
| file names | OpenVI-CE `GTA6-StringsDatabase` | "All rights reserved". Not used |
| PortWatch mods API | | Not checked |

None of the seven projects named in the brief, their forks or their local clones were opened.
