# NpcClothing: NPC clothing in shops (v0.2.0)

**What it does.** The game's own clothing stores sell clothes that only NPCs wear: 3,763 pieces (1,987 men's for
Jason, 1,776 women's for Lucia), each on the racks of its kind, next to a store piece of the same kind and body.
They are bought through the store's own menu and purchase, go into the inventory and the wardrobe, and stay in the save.
On by default. **Needs VISE 0.9.9 or newer** (the clothing natives it uses came with 0.9.9; on 0.9.8 the fix logs that
and does nothing). The old shop probe still exists and runs only with `DebugLog=1`.

Not done: the other lead's own clothes (Jason's in Lucia's stores and the other way round). ExtendedShops doesn't do
that for clothes either (only for hair, tattoos and nails, because clothes are made for one body), and the clothing
natives VISE offers can't move a game item to the other body's racks without the unlock check refusing it.
Barber, tattoo and nail styles aren't part of this fix.

## How it works

1. **The pieces** (`npc_pieces.inc`, made by `tools/gen_pieces.py`): NPC kit pieces in their default pack with a
   clothing category and a body, without a catalog record, without a "big body" note, and with a ped model whose kit
   defines them. Each gets a **stand-in**: a catalog item the stores sell, of the same category and body, whose game
   type is that category; stand-ins are handed out round-robin so a category's pieces spread over its racks.
2. **Registration**, from the first frames of a session, `PiecesPerFrame` pieces per frame (about 3 s in all):
   `VISE::_ITEM_INFO_ADD(piece, stand-in)` (an item record cloned from the stand-in),
   `VISE::_ITEM_OWN_KIT(piece)` (wear the piece's own kit, not the stand-in's), `VISE::_ITEM_SET_NAME` (its name),
   `VISE::_ITEM_SET_ADD_LIKE(piece, stand-in)` (listed right after the stand-in in every rack and wardrobe list that
   holds it), `VISE::_STORE_ITEM_ADD(piece, price, stand-in)` (on sale with a price). "Not ready" answers are asked
   again every 2 s (every 30 s after 60 passes). The log then says
   `N NPC pieces on sale in the clothing stores (M men's, K women's)`.
3. **Purchases** go through the game's own store flow. VISE 0.9.9 answers the purchase's unlock check
   (`0x02EC3CA0`) for its items, so nothing of ours touches it.
4. **Saves**: every 10 s the fix reads the player's inventory id and checks 16 pieces per frame with
   `_INVENTORY_GET_ITEM_QUANTITY_WITH_ITEMID`; an owned piece goes on VISE's preload list
   (`VISE::_ITEM_INFO_PRELOAD(piece, stand-in)`, once a session), so its record exists before the next save loads and
   the game doesn't drop it. Log: `owned: XXXXXXXX (name), kept for the next game start`.
5. **Kit pins**: an NPC piece's kit is known to the game only while a kit that defines it is registered (an NPC of that
   model nearby). The fix hooks `_ITEMDATABASE_GET_ITEM_SET_ENTRIES` (asked when a rack or wardrobe list opens),
   finds our pieces in the list it returns, and asks for **look 0 of the piece's ped model** every 3 s (model record
   `0x000BF810`, look key `0x05B56080`, asset request `0x007A0E80`). It also reads what the player wears every 2 s
   (resolver `0x0526E340`, MetaPed object `0x00FE83B0`) and keeps the pins of worn pieces. At most `MaxKitPins` pins
   (the least recently needed goes, never a worn one); a pin not needed for 2 minutes is let go.
6. **Prices**: by kind (tops $35, shirts $55, jackets $120, pants $65, shorts $45, shoes $85, hats $30, glasses $60,
   necklaces $150, watches $200 ...), times `PricePercent`; `Free=1` makes them free.
7. **Switching it off** (Settings → ViceFixes) takes every piece off sale (`VISE::_STORE_ITEM_SHOW(piece, 0)`) and
   removes the hook; switching it on puts them back. The records VISE made last until the game closes; owned pieces
   stay owned.

Settings (`[NpcClothing]`): `PricePercent=100`, `Free=0`, `Names=1`, `MensPieces=1`, `WomensPieces=1`,
`PiecesPerFrame=24`, `MaxKitPins=32`; probe only with `DebugLog=1`: `CaptureKey`, `ListLimit`, `UnlockInShops`,
`ForceTagsTrue`, `ForceTagsFalse`, `ExperimentShops`.

## Sources and facts used

- **ExtendedShops** by iMex6K (https://github.com/iMex6K/ExtendedShops, PolyForm Strict 1.0.0, commit aec3907).
  Method learned from its published modding notes and guide (`docs/notes/*.md`, `docs/guide.md`); no code copied, and
  none of its source files were used. Facts: an item's key is its kit hash; NPC-only kits are in the kit store only
  while an outfit holding them is loaded, and loading one look of a model that wears them brings them in; a store
  rack asks `_ITEMDATABASE_GET_ITEM_SET_ENTRIES` (handler `0x03E8DA00`) when it opens and gets
  `{entries*, u32 count, u32 stride 24}`, item key first, and reads its list only then; the menu filters entries whose
  record doesn't come from an item of that very list (hence a record cloned from a stand-in that hangs there); a
  purchase is refused by the unlock check `0x02EC3CA0` unless the item is unlocked (`B1362542`); the store script's
  memory runs out with very long rack lists (hence the stand-ins spread round-robin); saves keep items whose record
  exists when the save loads. ExtendedShops sells about 27,800 NPC pieces (every color) with its own tables and item
  table entries; this fix sells 3,763 (default color of each piece), through VISE.
- **Kerosene** (https://github.com/ACDevkit/Kerosene, MIT, commit b811081): the piece list and stand-ins are generated
  from its `src/wardrobe_catalog.inc`; the kit pin (look 0 of a model through `0x000BF810` / `0x05B56080` /
  `0x007A0E80`, asked again every 3 s, at most a few dozen kept) and reading a ped's MetaPed components (ped `+0x9C`
  ECS handle, MetaPed `+0x160` count, blocks at `+0x168`, 0x28-byte entries, definition `+0x50` item) are ported from
  `src/looks.cpp` / `src/metaped.cpp` with changes. Credited in THIRD_PARTY_NOTICES.txt.
- **VISE** (https://github.com/letilav0/VISE, MIT, commit bfd9f9d): `docs/native-wardrobe-store.md` and
  `core/include/vise/native_items.hpp` for the clothing natives, their hashes, arguments and answers, and which version
  brought them (0.9.9: `_ITEM_OWN_KIT`, `_STORE_ITEM_SHOW`, the purchase unlock answer, batched UI table copies).
- Our own check of the 1.0.2.1 exe: the first bytes of `0x03E8DA00`, `0x0526E340`, `0x00FE83B0`, `0x000BF810`,
  `0x05B56080`, `0x007A0E80` match what the code expects (read at the file offsets of the .text section).
- The probe's 0.1.0 logs (`ViceFixes.log`): the shop entry/exit telemetry fires for clothing stores (shops
  `0xCF606978`, `0x019F11DC`, `0x6E0E609B`, `0xA157BE14`), and an open shop asks `ITEMDATABASE_FILLOUT_ITEM_INFO` for
  ~140 items, `_ITEMDATABASE_IS_KEY_VALID`, tags and unlocks. None of that is needed by the new path.
- Not mapped: ExtendedShops' color-in-one-tile, its per-store ranges, its rack tabs, prices derived from the store's
  own range, and its body fitting. The other lead's clothes (see above).

## Risks and what can't be confirmed without the game

- **First look at a rack**: a rack reads its list when it opens, and the fix pins the kits it finds in that list. The
  first time, the kits may take a few seconds to arrive, so NPC pieces can show as locked (VISE locks a store item whose
  kit isn't loaded) or bare in the preview. Leaving the rack and opening it again should show them.
- Kerosene found that asking for a piece while no registered kit defines it can spoil that piece for the session. If a
  piece never shows on a ped although its rack was open long enough, that is the likely reason; a game restart clears it.
- A worn NPC piece needs its kit pinned; after a save load it can take a few seconds to come back.
- Stand-ins come from Kerosene's catalog flags; one that hangs on no rack leaves its pieces unlisted (the log counts
  pieces on sale; DebugLog lists refusals).
- If a later VISE hooks the start of `0x03E8DA00` itself, our hook is refused (logged) and pieces are pinned only while
  worn.

## In-game test

0. Update VISE to 0.9.9 or newer (the log line `this VISE has no VISE::_ITEM_OWN_KIT` means it's older). Keep a save
   backup.
1. Start the game, load a save. Within a few seconds `ViceFixes.log` should show
   `[NpcClothing] adding 3763 NPC pieces ...` and then `NNNN NPC pieces on sale in the clothing stores (... men's,
   ... women's)`. `vise.log` should show the item natives ready and no fault.
2. As Jason, go into a clothing store (e.g. Suburban), open a T-shirt, jeans or shoes rack. Expect extra tiles after
   store pieces, with NPC names (e.g. "Work Pants 1", "Sneakers Shoes 31"). If they show locked or bare, back out and
   open the rack again.
3. Preview one, buy it (price by kind), check the money went down and the tile shows as owned. The log should say
   `owned: ... kept for the next game start` within ~5 s.
4. Wear it, leave the store, walk away from the area for a minute: it should stay on.
5. Save, quit to desktop, start again, load: the piece should still be owned (wardrobe) and worn.
6. Switch to Lucia and repeat 2-3 in a store with women's racks (dresses, skirts, swim tops).
7. Settings → ViceFixes → NPC clothing off: the log says `taken off sale`; reopen a rack: the NPC tiles are gone.
   On again: they're back after a few seconds.
8. Send `ViceFixes.log` and `vise.log` if anything looks wrong; with `DebugLog=1` the probe adds a capture of each shop
   visit (it now also counts NPC pieces among the items the shop asked about).

## 0.3.0: the crash with all pieces (12-27)

The first run on VISE 1.1.0 tried all ~3,760 pieces and the game closed itself (0x80000003) about 9 seconds in, with game
memory falling 333, 125, 59 of 1161 MB between VISE's UI data batches. From the VISE 1.1.0 source:

- `native_items.cpp` holds at most 256 mod items (`max_items`), for every VISE mod together. Pieces past that are
  refused, which is the ~3,490 "record refused" lines.
- Every listed item copies game tables: the UI data table (~22,600 entries of 0x30 bytes) is copied once per batch
  every 250 ms, and the old copy waits 10 passes before it is freed; the rack list arrays are copied per item and the old
  ones are kept, since game code may still point into them.

So 0.3.0 is off by default, adds at most `MaxPieces` (40, split men's/women's, at most 200), two per frame, stops for the
session when `VISE::_GAME_MEMORY` reports less than `MemoryFloorMB` (400), and stops after 6 refused records in a row.

Tests: switch it on with `MaxPieces=40`; the log should say how many went on sale and the game memory should stay well
above the floor (VISE's log prints it after each batch). Then try a clothing store.

## 0.3.1: the memory check on Tequila 2.0 (2027-01-02, test runs)

On Tequila 2.0 Native the game's main heap (`VISE::_GAME_MEMORY`) has only about 365 MB free at the start, so 0.3.0's
fixed 400 MB floor stopped the fix before the first piece ("0 NPC pieces on sale"). 0.3.1 notes the free memory at the
start and stops once it has used `MemoryUseMB` (150) of it, or below 150 MB. `MemoryFloorMB` is no longer read.
Test run 0102-101302: "game memory free at the start: 365 MB (adding stops below 215 MB)", then "40 NPC pieces on sale
in the clothing stores (20 men's, 20 women's)" 1.7 s later, no crash. Not tried in a store yet.
