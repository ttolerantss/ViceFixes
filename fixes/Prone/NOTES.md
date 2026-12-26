# Prone

Hold crouch to lie down. Crawl with the normal movement controls (the run button gives the fast crawl). While prone,
press crouch to get up into a crouch, or jump to stand up. Aim, shoot and reload while lying down. Getting down and
getting up use the game's own prone transition clips, picked by how fast you're moving, so you can drop from a walk or a
run and come up straight into a walk or a run.

Version 0.2.0.

Method learned from ProneRestored-VI (GPL-3.0); no code copied. That mod works in game; 0.1.x of this fix didn't (see
"Why 0.1.x failed"). 0.2.0 is a rewrite in our own code from the facts below.

## Why 0.1.x failed

0.1.x timed a hold of `IS_CONTROL_PRESSED(0, INPUT_DUCK)`. In game that control reads "down" for only about 50 ms per
press, however long crouch is held, so the hold never finished. It also asked for the stance with `_SET_PED_MODE_TYPE`,
which goes through the game's stance gates. 0.2.0 does what the working mod does: it lets the **game's own crouch-hold
prompt** (the one that normally starts Rest) time the hold, and it writes the stance itself.

## How it works

### Lying down: the game's crouch-hold prompt

Holding crouch normally shows a "Rest" prompt; when the hold finishes, the game runs one small handler, entry 63 of
the function table at `+0x064CA9D0` (`+0x036FC360`, `mov byte [x], 1 ; ret`). The fix points that entry at a stub of
its own that only sets a flag. The game never rests; the next tick sees the flag and lies the player down. The game
still decides when the prompt shows.

The prompt has conditions that suit resting, not prone. Before it shows, `+0x00CAE4E0` asks:

- `+0x00CAE6B0` "standing still?" (called from `+0x00CAE4EF`) and `+0x00B8DE00` "starting or stopping?" (called from
  `+0x00CAE4FC`): each call goes to a stub that calls the game's function, then answers yes while lying down is
  possible.
- `+0x00CAEA30`, a long list of reasons to say no. Two are changed: "on a prop or a car" (`jb` at `+0x00CAEBEA`, nopped)
  and "player state isn't 0" (the call at `+0x00CAEA36` to `+0x0048DEF0`): state 5 (running, read at `+0x0A94542C`) is
  let through while lying down is possible, every other state still goes to the game. Jumping still blocks it through
  a different exit (`+0x00CAEABF`), left alone.
- The prompt's own "can show" check (`+0x02043010`) tests a "can rest on this spot" flag; the `jne` at `+0x02043070` is
  nopped so tables and car roofs work.

The prompt's label: where the game resolves label `0x36118290` ("Rest") at `+0x00C3F49E`, a stub hands it the word
"Prone" instead.

"Lying down is possible" (`mayLieDown`, set every tick) = not prone, no transition playing, not in a vehicle, not
swimming, falling or ragdolling.

### The stance

The player's locomotion component (ped handle -> ped through `+0x0526E340`; ped `+0x9C` id -> component through
`+0x04D9F7C0`) holds the stance in two slots at `+0x14` / `+0x18` (0 stand, 1 crouch, 2 prone) and the live slot in bit 0
of the byte at `+0x40`. Writing both slots and then calling `+0x05C193F0` (ped, gait 1 idle / 2 walk / 4 run, blend)
asks for the locomotion state of that stance and gait, which is what the game's own stance change does. Writing the
slots alone does nothing.

| Stance | Idle | Walk | Run |
|---|---|---|---|
| 0 | `MotionState_Idle` 0x9072A713 | `_Walk` 0xD827C3DB | `_Run` 0xFFF7E7A4 |
| 1 | `MotionState_Crouch_Idle` 0x43FB099E | `_Crouch_Walk` 0x08C31A98 | `_Crouch_Run` 0x3593CF09 |
| 2 | `MotionState_Prone_Idle` 0x67F65CA9 | `_Prone_Walk` 0x86C9EB50 | `_Prone_Run` 0xAE5197DB |

If that call can't be made, `FORCE_PED_MOTION_STATE` with the target state is the fallback.

**Hold.** Every stance change goes through `+0x00A00F00` (component, stance, ...). Without its own prone aim the game
asks for crouch there as soon as the player aims. A stub at its entry drops any stance other than 2 for the player's
component while the fix has the player prone. Our own get-ups write the slots directly, so they aren't affected.

**Settle.** Once a get-down is over, the stance record is set to the game's settled form, slots 2 / 2 and live slot 0.
Until then one slot still holds the old stance (a reload then picks the standing one) and live slot 1 raises the camera.

### Transitions

Dictionaries `gameplay@locomotion@male_generic@normal@prone@transition@<name>`:

| Move | Dictionary | Clip | Ends in | Speed setting |
|---|---|---|---|---|
| down, still | `on_foot_to_prone` | `idle_transition` | prone idle | GetDownStillSpeed |
| down, still from crouch | `crouch_to_prone` | `idle_transition` | prone idle | GetDownStillSpeed |
| down, walking | `walk_to_prone_walk` | `transition_l` | prone walk | GetDownWalkingSpeed |
| down, crouch-walking | `crouch_walk_to_prone_walk` | `transition_l` | prone walk | GetDownWalkingSpeed |
| down, running | `run_to_prone_run` | `transition_l` | prone run | GetDownRunningSpeed |
| up to standing | `prone_to_on_foot` | `idle_transition` | idle | GetUpStillSpeed |
| up to walk | `prone_walk_to_walk` | `transition_l` | walk | GetUpWalkingSpeed |
| up to run | `prone_run_to_run` | `transition_l` | run | GetUpRunningSpeed |
| up to crouch | `prone_to_crouch` | `idle_transition` | crouch idle | GetUpStillSpeed |
| up to crouch-walk | `prone_walk_to_crouch_walk` | `transition_l` | crouch walk | GetUpWalkingSpeed |
| up to crouch-run | `prone_run_to_crouch_run` | `transition_l` | crouch run | GetUpRunningSpeed |

- Getting down: speed (`GET_ENTITY_SPEED`) at or above `RunTransitionAbove` (3.0) -> running; at or above
  `WalkTransitionAbove` (0.4) -> walking; else still. "From crouch" = the stance one tick before the hold finished was 1.
- Getting up: fast if `IS_PED_RUNNING` or `IS_PED_SPRINTING` or speed >= 1.2 m/s (crawl and fast crawl both move at
  about 1 m/s); moving if speed >= half of `WalkTransitionAbove`.
- The clip is played with `PLAY_ENTITY_SCRIPTED_ANIM` and a 0x90-byte parameter block filled the way the game's scripts
  fill it: `+0x08` dict hash, `+0x0C` clip hash, `+0x10` start phase, `+0x14` rate, `+0x18` weight 1.0, `+0x20` blend in
  (0), `+0x24` blend out 0.25, `+0x28` duration -1, `+0x40` = 1 (secondary layer, what the game uses for the player),
  `+0x50` -1.0, the rest 0. The dictionary is requested first (`REQUEST_ANIM_DICT` / `HAS_ANIM_DICT_LOADED`, 4 s limit).
- The stance changes in the **same tick** the clip starts, with no blend: later cuts the clip off, a blend shows the
  target pose for a frame.
- The clip ends when `IS_ENTITY_PLAYING_ANIM` (flags 3) is false or `GET_ENTITY_ANIM_CURRENT_TIME` >= 0.97 (after
  0.3 s), or after 4 s. Then `STOP_ENTITY_ANIM` (blend -4, a quarter second) and `0x2DC73A2E11F7366D` (ped, unread cell,
  secondary = true).
- Movement let go (stick under 0.2, `GET_CONTROL_NORMAL` of `INPUT_MOVE_UD` / `_LR`) for 3 ticks during a moving
  transition, 150 ms in: a get-down ends and hands over to the prone locomotion. A get-up still before 60 % restarts as
  the still get-up from `phase / 0.6 * 0.85` with a 0.15 s blend (the run get-ups are upright from about 60 %, the still
  ones at about 85 %); later than that it ends.
- While a transition plays: `INPUT_SPRINT` off, and `SET_PED_MAX_MOVE_BLEND_RATIO` to the speed the clip ends in (crouch
  run 2 x rate, crouch walk 1 x rate, run 2, walk 1, still 0), else the player slides at run speed under the clip.
  While prone: held at 2 (sprinting prone only slides). Cleared with `_CLEAR_PED_MAX_MOVE_BLEND_RATIO` otherwise.

### Input

- The hold is the game's prompt (above), so no hold timing is ours.
- `INPUT_DUCK` read by `IS_CONTROL_PRESSED` is used for taps only. On a tap the game saw while standing or crouching,
  whatever keyboard key (`GetAsyncKeyState`, not mouse buttons) or pad button went down in the last 4 ticks is learned
  as the crouch button. While prone the game may not report crouch, so that learned button is read directly. Works for
  any binding, keyboard or controller.
- Pads are read through VODKA's own `SDL3.dll` (`SDL_GetGamepads`, `SDL_GetGamepadFromID`, `SDL_GetGamepadButton`,
  `SDL_GetGamepadAxis`, relisted once a second), mapped to XInput's button bits; XInput when SDL3 has no pad.
- Prone: `IS_CONTROL_JUST_PRESSED(INPUT_JUMP)` stands up, a crouch tap gets up into a crouch. Only after those is a
  stance other than 2 (or ragdoll, fall, water, vehicle) read as the game ending prone.
- Melee is off while prone (`INPUT_MELEE_ATTACK` 0xB2F377E8, `_LIGHT` 0x215BD5F2, `_HEAVY` 0x72C288E6, `_BLOCK`
  0xB5EEEFB7, `_GRAPPLE` 0x2277FAE9, `_GRAPPLE_ATTACK` 0xADEAF48C, `INPUT_SHOVE` 0xFEDBB790): on keyboard the reload
  key is also melee, and a kick stands the player up.

### Aiming prone

- `+0x00C7B0A0` ("may this ped use its weapon") refuses prone three times: being entered (`+0x00C7B0FD`, lasts about
  six seconds after getting down), prone (`+0x00C7B113`), being left (`+0x00C7B128`). Each is a 6-byte `jne` to "return
  0", nopped. All three or none.
- The aim tree has no prone branch. `+0x00AE9890` (selector, ped, request) gathers 16 keys and asks the tree
  `+0x042B9CA0` for an aim definition. A stub at its entry notes the player's selector. A stub right after the tree walk
  (`+0x042B9CEC`, `test rax, rax ; je +0x042B9D93`) answers a walk of the player's selector that found nothing, with key
  2 = aim (`0xB01E2F36`, at keys `+0x10`), with our definition for key 1 = LongArms (`0x2CA88393`) or ShortArms
  (`0x74D02303`), written to the answer in `rsi`, and leaves through the "nothing found" exit.
- Our definitions use the game's types (definition type word `+0x0634A698`, entry `+0x066A69C0`; each must hold a
  pointer into the image). Definition (0x30): type, name, entry list, count | room << 16, blend list (none). Entry
  (0x38): type, pose id `+0x08`, intro / limits / extra (set, item) at `+0x0C` / `+0x14` / `+0x1C`, pose (set, item)
  `+0x28`, sweep (set, item) `+0x30`.
  - Long gun, two entries: pose 5C7759F3, intro 30B75C70/243C2D87, limits F64EC6FE/81946E07, pose C686A03F/5C7759F3,
    sweep F64EC6FE/12DC1F91; and pose A4B5F85D, intro 30B75C70/ED153FFB, same limits, pose C686A03F/A4B5F85D, sweep
    F64EC6FE/D6373976.
  - Handgun, one entry (so it isn't scored against a body pose the handgun lacks prone). Chest-down: pose 5C7759F3,
    intro 59D562E0/CBBDF588, limits F64EC6FE/81946E07, pose C686A03F/5C7759F3, sweep 6BFDB276/67CA466D. Raised:
    pose CDC8C228, intro 8D985375/FA8FA4E3, limits 8D985375/D33AD1F6, extra AC9E7E35/99EB4537, pose 3BEFED58/CDC8C228,
    sweep 8D985375/FF1F07D7. `HandgunStyle` swaps the entry in place; it applies at the next aim.
- Handgun body pose: each aim state gets a body pose controller, `+0x00F24870` (controller, request). With no pose table
  at controller `+0xA0` it clears the body pose and leaves, so a prone handgun aim never turns with the camera and
  wraps past about 87 degrees right. A stub at that check (`+0x00F248D0`) gives the player's prone aim (request weapon
  state `+0xE8` or next state `+0xF0` = aim) the rifle's prone pose table, and the pick then answers with the rifle's
  prone body pose. Both are found once in pose set C686A03F through the registry at `+0x07C26480` (sorted {id, set}
  pairs at `+0x128`, u16 count at `+0x130`): table type word `+0x0634A508` id 99E25FB1, body pose type word
  `+0x0634CEF8` id 5C7759F3.
- Reload side: prone reloads come as a left/right pair by camera yaw, and the pose is re-picked every frame (`+0x00F24E36`,
  right after the pick: `mov r14, rax ; mov byte [rdi+0xCF], 1`; request in `rsi`, controller in `rdi`, current pose at
  controller `+0xA8`). While the player's request (component `+0x1EB0`) is in a reload state (AE2016C6 prone, 5DA46B68
  plain) for 120 ms with a pose at request `+0x78`, the pose in use is kept.
- Firing without aim uses a weapon state with no prone poses (the player looks like standing up). While prone the attack
  control stays off until the aim state has been on for `ShotDelay`; the fire press is read directly (left mouse while
  the game window is in front, or a pad's right trigger past 40), aim is pressed for the player
  (`SET_CONTROL_VALUE_NEXT_FRAME`, 1.0) for 0.9 s after, and the shot is owed until `IS_PED_SHOOTING` (2.5 s at most).
  An injected attack never fires the weapon, so the shot is a real press, 70 ms every 160 ms: a `SendInput` left click,
  or on a controller a right-trigger press on a virtual pad attached to VODKA's SDL3 (`SDL_AttachVirtualJoystick`,
  gamepad type, 6 axes, 15 buttons; both triggers set to -32768 at once, since a new trigger sits half pressed), so the
  game stays on the controller. Holding aim yourself switches all of this off.

### Hook mechanics

One 4 KB page within rel32 reach after the game image holds a small data block and the stubs (never freed: a game
thread may be inside one). Every patch checks the game's bytes first and is put back on stop only if our bytes are still
there. Patched: the table entry (8 bytes), three `call` targets, the prop-rule `jb`, the spot-rule `jne`, 5-byte jumps
at the label lookup, the stance setter, the selector, the tree walk, the pose pick and the table check, and the three
refusal `jne`s. Stubs use only `r10` / `r11` / `rax` where the game doesn't need them, as the working mod does.

## Settings ([Prone])

| Key | Default | |
|---|---|---|
| `HoldCrouch` | 1 | 0 = the fix does nothing (holding crouch rests as in the game) |
| `HandgunStyle` | empty | key that switches the prone handgun aim between chest-down and raised |
| `GetDownStillSpeed`, `GetDownWalkingSpeed`, `GetDownRunningSpeed` | 0.8 | clip rates, 0.5 to 1.5 |
| `GetUpStillSpeed`, `GetUpWalkingSpeed`, `GetUpRunningSpeed` | 0.8 | clip rates, 0.5 to 1.5 |
| `WalkTransitionAbove` | 0.4 | m/s, 0.1 to 3.0 |
| `RunTransitionAbove` | 3.0 | m/s, 1.0 to 8.0 |
| `ShotDelay` | 150 | ms, 0 to 1000 |
| `DetailedLog` | 0 | every get-down, get-up and prone aim in the log (`DebugLog=1` does the same) |

The on/off switch is in the game's Settings screen through the core. 0.1.x keys (`HoldTime`, `ToggleKey`, `Method`,
`CrouchKey`, `JumpKey`, `PadButtons`, ...) are no longer read.

## Differences from the source mod

- Ours: switching the fix off while prone stands the player up at once (nothing else would get them up).
- Ours: a new player ped (character switch, respawn) resets the fix's state.
- The source's own ini file and its self-updating are replaced by the core's `[Prone]` section.
- Nothing else is left out. Every fact above maps onto VISE 0.9.8 natives or direct patches; none needed the source's
  own loader.

## Known interaction

**NoForcedWalk** holds the player's move blend ratio cap at 3, ignores script caps below 3 for the player through its
hook on the `SET_PED_MAX_MOVE_BLEND_RATIO` handler, and switches the sprint button back on each frame. With both fixes on,
Prone's caps (transition speeds, 2 while prone) and its sprint block are undone, so the player may slide under
transitions and slide when sprinting prone. Needs a small cross-fix change (see the report).

## In-game test list

1. Standing still, hold crouch: the prompt says "Prone"; when it fills, the player lies down with the standing get-down.
2. Tap crouch: still a normal crouch. Crouching still, hold crouch: the crouch get-down.
3. Walk, hold crouch: the walking get-down, ending in a crawl. Run: the running get-down into the fast crawl. Crouch-walk:
   the crouch-walk get-down.
4. Hold crouch on a table or car roof, and while running: prone still works. Mid-jump: no prompt.
5. Crawl with the stick / WASD; the run button gives the fast crawl; sprint doesn't slide.
6. Prone still: jump stands up; crouch gets up into a crouch. Crawling: jump comes up into a walk, crouch into a
   crouch-walk. Fast crawl: into a run / crouch-run. Let go of movement early in a get-up: finishes rising in place.
7. Change the six speed settings and the two thresholds; the transitions follow.
8. Prone with a rifle: aim (LT / right mouse), shoot, reload; turning while reloading doesn't flip the reload side.
   The player stays prone when aiming.
9. Prone with a pistol: aim right past 90 degrees, the body turns. With `HandgunStyle` set, the key switches between
   chest-down and raised (next aim).
10. Prone, fire without aiming (left mouse, then RT on a controller): the gun comes up and fires after `ShotDelay`; on a
    controller the game stays in controller mode.
11. Prone, press the reload key with a full magazine: no kick.
12. Ragdoll, fall, water or a vehicle while prone: the fix lets go; holding crouch works again after.
13. Switch the fix off in Settings while prone: the player stands up; holding crouch rests as in the game again.
14. With `HoldCrouch=0`: holding crouch rests as in the game.
15. With NoForcedWalk on too: check transitions and sprinting prone for sliding (known interaction).
