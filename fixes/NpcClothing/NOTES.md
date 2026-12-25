# NpcClothing: NPC clothing in shops (probe, v0.1.0)

**Status: probe.** This build does not add NPC or other-lead clothing to any shop. It watches what a shop script asks
the game while a shop is open and logs it, so the next build can widen the stock in the right place. It also has opt-in
experiments (all off by default) that change a few answers the shop script gets, so one test run can show whether
they widen the stock. `defaultOn=false`.

## What we learned about 1.0.2.1 (why a probe)

- GTA VI has **no GTA V style clothing natives**. SET_PED_COMPONENT_VARIATION (0x262B14F48D29DE80),
  GET_NUMBER_OF_PED_DRAWABLE_VARIATIONS (0x27561561732A7842), SET_PED_PROP_INDEX (0x93376B65A266EB5F) and
  GET_PED_DRAWABLE_VARIATION (0x67F3780DD425D4FC) are not in the game's native table (0 hits in the openrage merged DB
  and in OnlyMoisties; NotHGM lists them only as community hash collisions). The RDR2 metaped shop natives
  (_APPLY_SHOP_ITEM_TO_PED 0xD3A7B003ED343FD9, _GET_NUM_COMPONENTS_IN_PED 0x90403E8107B60E81) are absent too.
  So "available component counts per slot vs game-wide counts" doesn't apply to this game. The probe logs item
  counts instead.
- Clothing is **item based**, close to RDR2's catalog:
  - the item database (ITEMDATABASE namespace, 53 natives): item info, tags (`_ITEMDATABASE_DOES_ITEM_HAVE_TAG`,
    711 script call sites), acquire costs (scripts pick the cost named `cost_shop_default`), shop cost
    (`_ITEMDATABASE_GET_ITEM_SHOP_COST`), shop overrides and price modifiers;
  - ownership is the ped's inventory (INVENTORY, 68 natives): `_INVENTORY_GET_ITEM_QUANTITY_WITH_ITEMID`, item requests
    and commits;
  - visibility and access are unlocks (UNLOCK_IS_UNLOCKED 205 call sites, UNLOCK_IS_VISIBLE 60);
  - what a ped wears is an outfit collection of kits and garments (`_REQUEST_OUTFIT_COLLECTION`,
    `_INSERT_OUTFIT_COLLECTION_ITEM`, `_GET_GARMENTS_OF_KIT`, `IS_META_PED_USING_COMPONENT`, perschar outfits).
- Shop stock is built by the shop scripts (`worldshops`, the shared shop browser) out of those natives. The scripts are
  compiled programs in script.rpf. We didn't decompile them: no decompiler of our own exists, and the rules forbid
  running third-party code (openrage has one, in Rust). So which unlock or tag hides NPC/other-lead items from a
  shop is **unknown**. NPC-only garments may not be shop items at all: they may be kits with no item database entry.
  If so, no shop can sell them without new item records, and that is the save risk below.

## How the probe works

`start()` hooks 19 native **script handlers** through VISE (`vf::hook`, expected-bytes checked). Every handler has the
same shape: `void handler(ctx)`, `ctx+0` → argument cells (8 bytes each), `ctx+8` → the return cell, `ctx+0x10` an int
that is negative on the "name query" path (that path writes the native's hash into cell 0). Each detour calls the
game's handler first and then reads its arguments and answer under SEH. Nothing is changed unless an experiment is on.

A **capture** runs from `_TELEMETRY_SHOP_ENTRY(shopHash, guid)` to `_TELEMETRY_SHOP_EXIT()`. The shop scripts call
these when the shop menu opens and closes. `CaptureKey` starts and stops a capture by hand for shops that don't call
them. During a capture each distinct call (native, arg0, arg1, arg2, answer) is kept with a count, in a fixed
16384-slot table. Purchases, commits, collections and category views are logged as they happen (up to 60 lines per
native per session). When the capture ends, `tick` logs a summary.

Experiments (ini only, act only during a capture started by the game's shop entry, never in a manual one, optionally
only in `ExperimentShops`):
- `UnlockInShops=1`: when UNLOCK_IS_UNLOCKED / UNLOCK_IS_VISIBLE answer 0, the return cell is set to 1.
- `ForceTagsTrue=` / `ForceTagsFalse=`: `_ITEMDATABASE_DOES_ITEM_HAVE_TAG(item, tag, type)` answers yes / no for these tags.

These answers reach any script that asks during the shop visit, not only the shop.

## Saves and uninstalling

- The probe itself never writes game memory, the inventory or the save.
- The experiments only change what scripts are told. A purchase still goes through the game's own inventory code, so
  only items that exist in the game's item database can end up in the save, and they stay valid after the fix is
  removed. Known risks: an item normally unlocked later by the story could be bought early (and maybe granted again
  later); with a forced tag, a piece meant for the other lead could be bought, and equipping it on the wrong body is
  untested. That's why they default to off and the log warns when one is on. Keep a backup save.
- A future write path that creates new item records for NPC-only kits would put hashes into the save that the game
  doesn't know once the fix is off. That path won't be built until a probe shows how the inventory saves an item and
  how it handles an unknown hash. If it gets built, it goes behind a default-off switch.

## Natives and RVAs used (build 1.0.2.1)

Called directly (start / after each capture): PLAYER_ID 0xBE0F39BFDF49C015 (as in NoForcedWalk/Prone),
_GET_PLAYER_CHARACTER_HASH 0x6BB683FC651CCE47, _GET_PARTNER_PLAYER_CHARACTER_HASH 0xD619914E19AA62DD,
_INVENTORY_GET_INVENTORY_ID_FROM_PED 0x5C09919CEC2DCB5D, PLAYER_PED_ID (core).

Hooked handlers (hash, handler RVA, expected bytes = entry through the `js` to the name-query path). Names, RVAs and
argument meanings come from the openrage merged native DB (`natives-gta6-merged.json`, handlers.tsv). The entry bytes
were read from game_scarlett_master.exe (file offset = RVA − 0xC00 in .text) and checked with dumpbin:

| Native | Hash | RVA | Args the probe reads |
|---|---|---|---|
| _TELEMETRY_SHOP_ENTRY | 0x4A08B8D89855593D | 0x044CAFC0 | shop hash (cell 0) |
| _TELEMETRY_SHOP_EXIT | 0xD7E9B1D714DD08B9 | 0x044CB020 | none |
| _STAT_RECORD_VIEWED_SHOP_CATEGORY | 0x96EBBC979964A1E8 | 0x044647A0 | category hash |
| UNLOCK_IS_UNLOCKED | 0x49FBF18A3B499F38 | 0x044CB870 | unlock hash, int → bool (core 0x01500390) |
| UNLOCK_IS_VISIBLE | 0x8A50F6947A775EB4 | 0x044CB930 | unlock hash, int → bool |
| _ITEMDATABASE_IS_KEY_VALID | 0x77CCC02E92A2AE4E | 0x03E8E030 | key, mode → bool (core 0x020A0480) |
| _ITEMDATABASE_DOES_ITEM_HAVE_TAG | 0xA52A97A900A04A9F | 0x03E8CA90 | item, tag, tag type → bool |
| _ITEMDATABASE_GET_ACQUIRE_COSTS_COUNT | 0x6D2FBEBBFE02252C | 0x03E8D040 | two cells |
| _ITEMDATABASE_GET_ITEM_SHOP_COST | 0xD69755B93B2427DE | 0x03E8DA70 | item, index, out |
| _ITEMDATABASE_CREATE_ITEM_COLLECTION | 0x65186BF78E105866 | 0x03E8C990 | 11 cells, size out (cell 8) |
| _ITEMDATABASE_GET_COMPONENT_ITEM | 0x8DF3D1BE78AF0965 | 0x03E8D880 | collection, index, *key out |
| _INVENTORY_CREATE_ITEM_COLLECTION_WITH_FILTER | 0xC1A5C0029BF076F3 | 0x03E89D00 | inventory, filter*, *count |
| _INVENTORY_GET_ITEM_QUANTITY_WITH_ITEMID | 0x0368842118780FA2 | 0x03E8A820 | inventory, item, bool → qty |
| ITEMDATABASE_FILLOUT_ITEM_INFO | 0x4023EC4D016F5443 | 0x03E8CF10 | key |
| _GET_GARMENTS_OF_KIT | 0xE7622B4886266059 | 0x03E85850 | kit ref |
| _INVENTORY_ADD_ITEM_BY_GUID | 0x89A26B655BE4EE2C | 0x03E89270 | inventory, request* (64 bytes logged) |
| _INVENTORY_COMMIT_ITEM_REQUEST | 0xC9EDCC5CD8AED9FD | 0x03E898E0 | inventory, request* (64 bytes logged) |
| _INVENTORY_COMMIT_ITEM_CHANGE | 0xFE42D314AE5BFD32 | 0x03E89820 | inventory, request* (64 bytes logged) |
| _STAT_RECORD_PURCHASE | 0xC9DF3FBD9F04C379 | 0x04464420 | category, value, p2 |

The handler shape (`ctx+0` args, `ctx+8` return, `ctx+0x10` sign) was read in the disassembly of 0x044CB870,
0x03E8E030, 0x044CAFC0 and 0x044CB020, and it matches what NoForcedWalk and VISE's own phone hooks rely on.

## Verified / assumed / unknown

- Verified (static): every handler's entry bytes in the 1.0.2.1 exe. The handler calling convention. The fact that
  these handlers start with whole instructions VISE can move (push/push/sub = 6 bytes, nothing RIP-relative).
- Assumed: argument meanings from the DB estimates (the tag native's order item, tag, type; the shop cost item first).
  The shop telemetry natives being called by clothing shops (the DB says the shared shop browser reports a "Clothing"
  category; if no capture starts, use CaptureKey). That VISE doesn't already hook any of these handlers (if it does,
  that one watch is refused and logged).
- Unknown: where NPC/other-lead pieces are filtered out. Whether they have item records at all. How a purchase
  request is laid out. How the save stores owned items.

## In-game test (one run answers most of it)

1. In `ViceFixes.ini` (or `NpcClothing.ini`): `[NpcClothing] Enabled=1`, and `DebugLog=1` in the main section. Leave the
   experiments off for the first run. Optional: `CaptureKey=F7`.
2. Load a save, walk into a clothing store, open its menu, browse two or three categories, buy one cheap item, close
   the menu. Then do the same at a barber or tattoo parlour if one is near.
3. Expected log lines (`[NpcClothing]`):
   - `probe running: 19 of 19 native handlers watched; captures each shop visit ...`
   - `player 0: character 0x........, partner 0x........, inventory id N`
   - `shop opened: 0x........ (capture starts)`, `shop category viewed: 0x........`
   - on the purchase: `purchase recorded: ...` and/or `_INVENTORY_COMMIT_ITEM_REQUEST(inventory N) -> 1; request: ...`
   - `shop closed`, then `---- capture of shop 0x........ ended ...` with one line per native, `items the shop asked
     about ...: N`, the UNLOCK lines (`N distinct hashes, M answered no`), the `tags tested` list, and with DebugLog
     the raw distinct calls.
4. Send the log. The tag list and the locked-unlock list show where the filter sits. Second run (backup save first):
   `UnlockInShops=1`. If the shop then lists more pieces, the unlock gate is the filter. Next, try the tag the
   first log shows splitting Jason's items from Lucia's (`ForceTagsTrue=` / `ForceTagsFalse=`).
5. If a line says `has other bytes than build 1.0.2.1` or `couldn't hook`, that watch is skipped. If the shop entry or
   exit hook is missing and no CaptureKey is set, the fix stays off and says so.

Barber, tattoo and nails (the stretch goal) aren't done. The same probe captures those shops if they report shop
entry. Their stock likely goes through the same item/unlock natives.

## Clean room

Written from the feature description only. The other shop mod named in the task wasn't opened, searched or fetched,
and neither were the projects on the brief's list. No code was copied from anywhere. The handler-hook pattern is our
own (NoForcedWalk in this repo).

## Search log

| Query / source | Hits | Used |
|---|---|---|
| openrage handlers.tsv, keywords SHOP / STORE / CATALOG / CLOTH / COMPONENT / OUTFIT / WARDROBE / PED_COMP / TATTOO / OVERLAY / UNLOCK / DRAWABLE / PROP_INDEX / HEAD_BLEND / HAIR | 0/1/0/0/1/2/0/0/0/0/10/1/0/0/0 | UNLOCK_*, _GET_PERSCHAR_OUTFIT |
| OnlyMoisties natives.tsv, same keywords | 2/0/0/0/0/1/0/0/0/0/0/1/0/0/0 | 0xD69755B93B2427DE, 0x985DA88A988D57C3 |
| openrage natives-gta6-merged.json namespaces (sizes) | ITEMDATABASE 53, INVENTORY 68, UNLOCK 7, ITEMSETS 7, PERSCHAR 80 | read in full |
| merged DB, name/estimate regex COMPONENT\|OUTFIT\|DRAWABLE\|VARIATION\|METAPED\|SHOP\|CLOTH\|WARDROBE\|TATTOO\|OVERLAY\|HAIR\|BEARD\|MAKEUP\|NAIL\|BARBER\|APPAREL\|GARMENT\|WEAR\|CATALOG\|STOCK\|PURCHAS\|_PROP | 161 | shop telemetry, outfit collection, shop cost/override natives |
| merged DB, PLAYER_CHARACTER_HASH\|INVENTORY_ID_FROM_PED | 5 | character / inventory natives |
| GTA V component natives by hash (4) and RDR2 metaped natives (3) in merged / OnlyMoisties / NotHGM | 0 / 0 / community collisions only | shows no component API |
| NotHGM natives.tsv, shop\|cloth\|wardrobe\|tattoo\|barber\|apparel | 7 | same natives as above |
| openrage names-programs.tsv (747 programs), shop\|cloth\|wardrobe\|barber\|tattoo\|nail\|store\|outfit\|apparel | 13 (worldshops, storepage, gettattoo, hangoutpartnertattoo, gunshoptutorial, ...) | script names only |
| openrage or-wardrobe crate (MIT) | GTA V freemode packs only | not applicable |
| openrage GTA_VI_Script_Decompiler.md | exists (Rust) | not run (no third-party code) |
| game folder (read-only listing) | data/ttdb (texture DBs), RPF archives | nothing readable without a tool; nothing copied |
| exe disassembly (dumpbin) | 6 handlers disassembled; 23 handler heads read | expected bytes, ctx layout |
| VISE source (core/src/offline_core.cpp add_hook, entry_hook.cpp, core_dll.cpp phone hooks) | 128 hook slots, 5-byte entry patch, handler prologues hooked by VISE itself | hook limits, prologue pattern |
| gta-6-decompile src, grep for the unlock/tag core addresses | 0 hits before the 100 s grep limit (the tree is large, so the search didn't finish) | not needed for this build |
| PortWatch /api/lab/mods (first 100k of 1.79M chars) | 4 related of 27+ visible: Minimal Outfits (MIT, Luau), Real Brands VI (textures), DiVIne (trainer wardrobe, asi), Grand Theft Oxygen | none on shop stock; no code taken |
