# Jacket Restore

Version 0.1.0, on by default (set in `ViceFixes.ini` only; the game's Settings screen holds 8 switches). Puts your
jacket back on when you take body armor off, for Jason and Lucia, and for the companion when they're with you.

## Source and credit
Ported from **Auto Jacket Restore** by kAly (https://github.com/kAly-59/auto-jacket-restore, v1.1.2, commit `bcc5699`),
MIT. Its logic is ported closely and restructured into our framework. The MIT notice is at the top of
`jacket_restore.cpp` and in full in `THIRD_PARTY_NOTICES.txt`. Its MetaPed layout follows the public MetaPed research
notes it cites (kerosene.gg).

## What it does
1. **Every 0.5 s** the controlled ped's MetaPed outfit is read from the ECS component pools, **twice**. It's used only
   if both reads agree (same ped, handle, model, body, pieces and keys).
2. While **no torso armor** is worn, each outer piece (jacket category) is remembered. One seen in the last 4 polls
   still counts when the armor goes on.
3. When the armor **comes off**, it restores only if **exactly one** outer piece was remembered for the same ped,
   handle, model and body. Preflight, all read-only:
   - no outer piece is worn now (already worn, or a different one, means skip);
   - the item key can be derived from the piece's record (item, pack seen twice, category, pack equals the definition's);
   - the item database (followed through its parents) confirms the pack, read twice and stable;
   - the item isn't on the builder's exclusion list (an unreadable list counts as "skip").
4. **Key**: the game's builder (`+01A67930`) rebuilds the key. It must match the derived key (with LOD byte 3), or skip.
   Then the LOD byte becomes `0x0F`.
5. **Load and equip**, one step per poll: if the asset is resident (`+019E4DD0`) and the ped has its proxy (`+0x28`),
   equip it (`+019E4E60`). Otherwise request it (`+007A0E80`) on every other step, and the request must echo the key.
   It gives up after 12 polls (~6 s). Before every step, the five request/resident/equip code blocks are checked again
   and a fresh outfit read must still equal the one the restore started from.
6. **Watch**: for 12 polls after the equip, the outfit must show the same item back in an outer category ("jacket is
   back on"). Armor or a character change stops the watch.
7. **Companion** (`RestorePartner=1`): within 8 entity slots (`0x100` apart) of the controlled ped, exactly one ped
   must have the other protagonist's exact model identity and its own live handle. After a character switch, the one
   just left is the first candidate. The companion gets its own armor/jacket history, read twice per poll while the
   controlled ped stays the same, and it restores through the same steps with every identity rechecked. The player's
   restore goes first. One restore runs at a time; a player restore that comes during a companion's waits up to 12 s.

If any check fails, it logs one line and does nothing (fail closed). If any code bytes fail at start, the fix stays off.

## Settings (`[JacketRestore]`)
| Key | Default | Meaning |
|---|---|---|
| `Enabled` | 1 | core switch |
| `RestorePartner` | 1 | also restore the companion's jacket |
| `VerboseLog` | 0 | log every outfit change and its jacket/armor pieces |

## Facts used (build 1.0.2.1, PE `0x6AF783D4`)
| Fact | Value |
|---|---|
| Controlled ped | `+0AB56E38` (u64). Ped: `+0x30` type byte = 3, `+0x9C` ECS handle (`& 0x3E0000 == 0x60000`, index `& 0x1FFFF`), `+0x20` model, `+0x28` proxy |
| Model | `+0x264` body field (gender 0 if 0 or `0xF6A70676`, else 1). Identity: `+0x110` 3×u32 equal to `+0x218`, pair `+0x170`, detail `+0x25C` |
| Jason / Lucia models | id `2FE5AF54`, pair `FF31A8C6 D058819F`, detail `1F1BEC15` / id `257E5BAC`, pair `2B161C68 072B3FF4`, detail `080B4E9B` |
| ECS | stride `+0ABBEECC` (u32, ≤512), dense index table `+0ABBEED8` (u16, `0xFFFF` = none), pools `+0ABBEEE8` (16 bytes per component: storage, element size `0x170..0x10000`) |
| MetaPed slot | decoded from the getter `+00FE83B0` (head bytes checked, never called): it must reference all three ECS globals; an `imul`/`add` pair gives offset = slot×16, stride = offset+8 |
| MetaPed object | `storage + size × dense`. `+0x160` piece count (1..256), `+0x168` blocks of 3 entries × `0x28`. Entry: `+0` definition (`+0x50` item, category; `+0x3C` pack), `+8` record (item, pack, pack, category; key within `+0..+0x2C`) |
| Key | 12 bytes: item, pack, `gender<<4 \| 1`, 4, LOD (3 from the builder, `0x0F` worn), `0xFF` |
| Outer categories | `B82D0DBA AD664D61 53D302D9 E06D30CE ECE2D351 9DEBFCC2 485EE834 52B16A2E 995B4F19 AC641C9A 69BE105F 58FED40C` |
| Torso armor categories | `F8BB65BE D61925EE 67C09EC8` |
| Item database | `+0AB566C0` → 48-byte header per gender. Hash groups `0xD0` (16 control bytes, 16 × 12-byte entries), records `0x58` (id, parent, …, pack count, packs of `0xB8`) |
| Exclusion list | `+0AB56730`, same layout, records `0x50` |
| Called, bytes checked right before | builder `+01A67930` (128 bytes); resident `+019E4DD0` (40); request `+007A0E80` (96) and `+007A0EE0` (16); equip `+019E4E60` (128) and `+019E4EE0` (24) |
| Checked at start only (layout evidence) | player worker `+05172940`, builder tail `+01A679B0`, stream-and-equip `+02F800E0`, gender helper `+04EAD9E0`, item lookup `+00065FB0`, `+03E24460`, `+03E244E0`, `+03E24560`, pack check `+03E47940`, exclusion `+006D2A80`, `+03E22FC0`, `+03E23040`, `+03E230C0` |
| Timing | poll 500 ms; recent outer piece 4 polls; load 12 polls (request on odd polls); watch 12 polls; companion wait 12 polls; player retry 24 polls |

All bytes are in `jacket_sigs.inc`, unchanged from the source's VODKA profile.

## Differences from Auto Jacket Restore
- **No vtable hook.** AJR redirects four script-thread `Run` vtable slots (`+0654FDA8`, `+0654FE68`, `+065604B8`,
  `+06560578`) with an assembly wrapper, so its builder/request/equip calls run inside the script context. Ours runs
  them from the fix's tick, which VISE runs on the script thread (the same place natives are called). So the `Run`
  code fingerprints, the vtable checks and the Darner/LMB `Run` profiles are gone.
- **No script-thread state check.** AJR only ran when the hooked thread's state byte (`thread +0x344`) was 2 or 3. We
  have no thread pointer in the tick; VISE ticks only while scripts run.
- **One thread.** AJR read on a worker thread and queued work for the hook. Ours reads and calls on the tick, throttled to
  500 ms, so the key build and the first load step happen in the same poll that sees the armor come off.
- **Start.** AJR waited for the game image and then for a stable outfit. Ours checks every code block when the fix starts
  (the core gives us the image) and stays off if one doesn't match.
- **Log.** Short outcome lines in `ViceFixes.log`; the per-poll dumps, database/exclusion evidence lines and raw
  record bytes are gone. `VerboseLog=1` adds outfit changes and pieces.

## In-game test list
1. Log shows `JacketRestore: ready (MetaPed slot …)`, then `outfit readable; watching`. No "doesn't match" lines.
2. **Jason**, jacket on: put body armor on (`armor on; remembered 1 outer piece(s)`), take it off. The jacket comes
   back within a few seconds (`restoring item …`, `jacket equipped`, `jacket is back on`).
3. Same with **Lucia**.
4. Repeat 2 several times in a row, and with a different jacket each time.
5. **No jacket**: armor on and off with no jacket. Nothing is put on, no errors.
6. **Swap while armored**: armor on over jacket A, change to jacket B in a store or wardrobe (if the game lets you),
   take the armor off. It must not stack a second outer piece (`another outer piece is worn; skipped`, or B stays).
7. Armor off while wearing a different jacket than before: skipped, nothing doubles.
8. **Companion**: with Jason and Lucia together, the log shows `companion found (…)`. Give the companion armor
   over a jacket (if a mission or outfit change does it), remove it: `companion: jacket is back on`.
9. Both characters lose their armor about the same time: both jackets return, the player's first.
10. Switch characters with armor on, then take it off on the new one: no wrong jacket is put on either character.
11. `RestorePartner=0`: the companion is left alone, the player still works.
12. Turn the fix off in `ViceFixes.ini` (`Enabled=0`): no restores, no log lines from it.
13. Cutscenes, loading screens and missions with forced outfits: no crash, no jacket over mission outfits.
