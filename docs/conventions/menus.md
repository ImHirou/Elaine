# Menus

`server::Menu` is every menu. A new one is a slot table (`at`, `kind_of`), its `quickMoveStack`,
and - if its container does more than store - a case in `Menu::set` / `remove` / `on_take`; the stacks
behind it are handed in per operation (`Containers`), never kept. What it shows is compared with vanilla
by `container_probe.py` before it is called done. A menu that makes a result of what lies in it (`AnvilMenu`: `server/blocks/anvil.cpp`) keeps its stacks in the `Menu` - they are nobody's but its player's - makes the result anew at every change of them (`SlotKind::kCombine`: `Menu::set`, `remove`, and a merge in `move_to`), and says what taking it does to the world as an `Effect` (`kAnvilTaken`: the levels, the block) - never by reaching for the game. What an enchantment or an item is to it is a row of the jar's (`loot::enchantment_*`, `loot::repairs`), not a list in code. A menu over a block entity that has numbers beside its stacks (a brewing stand's four, a lectern's page) is handed that block entity as `Containers::numbers` and says how many of them it shows (`Menu::numbers_shown`); a menu that has none of the inventory's slots is the lectern's alone (`Kind::kLectern`: `slot_count`, `close`), and a button of a screen arrives as `Game::on_container_button`. A beacon's menu (`Kind::kBeacon`) keeps its payment as a station keeps its inputs (`table_[0]`: `Menu::payment`) and throws it out when it closes (BeaconMenu.removed); its numbers are the beacon's own (`Beacon::data`, as `Containers::numbers`), and its screen's choice arrives as `Game::on_set_beacon` (`compare.py container_probe -k beacon`). An enchanting table's menu (`Kind::kEnchantment`) keeps its item and its lapis in `table_` and its ten numbers in the menu itself (`enchant_`: what `send_all` / `send_changes` show of it); its `slotsChanged` is `Menu::enchant_changed`, a function of the item, the seed and the bookshelves - which the game counts into `Ctx::shelves` for every operation (`Game::enchanting_shelves`) - over the pure arithmetic of `server/blocks/enchanting.hpp`, which a unit test holds to the offers a vanilla server made (`tests/unit/data/enchanting.bin`, recorded by `container_probe.py -k enchanting` and `emit-enchanting`). Its button is the game's (`Game::enchant_button`): what it does to the player - levels, a new seed, the sound - is no `Effect`, and what changed goes out once, behind the sound, as vanilla's does (its slotsChanged sends only of an item that may still be enchanted).

What a client is **told** of its menu because of what it sent goes through `Game::tell_menu` (what changed),
`Game::resend_menu` (all of an open one, once more: broadcastFullState) and `Game::send_menu` (all of one that
opens) - not through `Menu::send_changes` and `send_all`: they hand in what lies behind the menu that is open,
whichever that is, without which it has no slots to look at. Vanilla answers each stale click with the whole
menu; here the first of a loop is, and the others with one more when the loop ends (`Menu::owe_all`, paid by
`Game::sync_menus`): nothing leaves before that, and a client is left with the last whole menu it is told. What
is made of the stacks in a menu is counted where it is made (`Menu::works`: a new result slot calls it), and a
click, a button or a name asks `Game::may_work` first; its client has done by itself what is not done then, and
is shown its menu (`Game::owe_menu`).

Each of these - and `sync_menus`, and the menu of one that joins or comes back - **begins with a look at what its player has** (`Game::Criteria::look`:
`AbstractContainerMenu.triggerSlotListeners`, `ServerPlayer`'s listener), whether anything can be told now or not: a stack that is another than when
its slot was last looked at is `INVENTORY_CHANGED` of the advancements. A menu that opens has looked at nothing yet and finds everything (`Menu::open` forgets the 36
slots all of them have); one that is closed has handed on what it saw, so there is one memory for all (`Menu::seen_`); a lectern shows none
of them. An award comes in the middle of it: the look hands on copies and goes by index. What a look finds goes out ahead of the slots' own
packets, where vanilla has them slot by slot: no client can tell. Another way to tell a menu looks first as well.

A **grid** says which recipe made its result (`used_`), asks whether its player may make it (`MenuWorld::may_make`) and says when it is taken
(`award_used`); a click in the recipe book fills it (`Menu::place_recipe`): `records.md`, "The recipe book".

Who **opens what piglins think theirs** - a chest of any kind, a barrel, a shulker box, an ender chest, a cart or a boat with a chest - is
minded by those at ease that see it: whatever opens one calls `piglins::anger_nearby(*this, pi, true)` behind `send_menu` (or behind the word
that it is locked), where vanilla has `PiglinAi.angerNearbyPiglins`. A hopper, a dispenser, a furnace is nobody's. (Who breaks one, or a block of
gold, is minded by those that do not see it, too: `Game::player_will_destroy`, `#guarded_by_piglins`.)

The screen of what one **rides** (`Kind::kMount`: `HorseInventoryMenu`, `NautilusInventoryMenu`) is an entity's, not a block's: `Game::open_mount_screen` - behind
`open_horse_inventory`, or whatever a class asks first (`ClassHooks::open_screen`) - opens it with
`mount_screen_open` in the place of `open_screen`, `Player::open_entity` is the mount, and whoever takes that entity away, or gives it
another inventory, shuts it first (`close_mount_menus`). `rows_` are its columns. Its first two slots (`SlotKind::kGear`) are what the mount wears:
`Containers::worn` is `Cold::worn` by equipment slot, `mount_slots` which of the two its class lets be used now; every change of one goes out as
`Effect::kMountGear`, and `Game::mount_gear_changed` does what `Mob.createEquipmentSlotContainer` does - heard, kept, shown, its attributes. The rest
is what its chest holds (`Game::holds_`). Compared by `compare.py mob_probe -k horse` ("the screen of ...").

A click with a **bundle** on the cursor, or on one in a slot, is another click (`AbstractContainerMenu.tryItemClickBehaviourOverride`:
`Menu::bundle_click`, `server/items/bundles.cpp`), in every menu and on every kind of slot: it changes the stack where it lies, so a slot
whose change its menu must hear of has its case in `Menu::bundle_changed`, too - the anvil's two, a station's, the enchanting table's - as it
has in `set`. An item that answers a click in another way than a bundle would be a second case there. Its steps are `compare.py
container_probe -k bundle`.

A menu whose block keeps nothing is a **station** (`Menu::station`: the stonecutter, the loom, the grindstone,
the smithing table, the cartography table): its inputs are `table_`, its result `table_result_`, its one
`DataSlot` `data_`. Its `slotsChanged` is `Menu::station_changed`, called wherever vanilla's container says
`setChanged` - more often than anything changed, so it must be a function of what the menu holds; it sends
nothing (a click's changes go out when the click is done). What a station makes of its stacks is a pure
function in `item/stations.hpp` over the recipes there are (`item/recipe_tables.hpp`: the generator's tables, `gen_game.py`, `Recipes`, or
a world's data packs': stonecutting, smithing) and the generator's tags and costs that the others ask. (A stonecutter's
list is by the recipes its client was told of last, and stays as it is over a `/reload` until another item lies there:
`Menu::cuts_by_`, `Ctx::recipes`.) What a result that is taken does to the world is an `Effect`
(`kTakeSound`, `kLevelEvent`, `kGrindstoneTaken`: `Game::station_effect`), and the little a menu asks of
the game - a cartography table's maps - goes through `MenuWorld` in its `Ctx`, two plain functions. A new
station: a row in `kStations` (`server/blocks/stations.cpp`), a `Menu::Kind`, its cases in `inventory_base`,
`may_place`, `station_changed`, `on_take` and `quick_move`, its steps in the probe's `stations` part
(`compare.py container_probe -k stations`).

**A chest by itself over a jukebox** (26.4: `JukeboxMenu`) is a chest's menu of three rows with a type of its own (`gen::menu::kJukebox`)
and one number, the slot the jukebox's list came to last, -1 before the first: `Menu::over_jukebox`, `Player::open_jukebox`, `Containers::numbers`.
Whether a jukebox is there is asked as it is opened and not again; one that has gone leaves the number as it was.

A **crafting grid** - the inventory's, a crafting table's, a crafter's - asks `item::craft` what it makes and, when the
result is taken, `item::remaining` what it leaves: both of the recipe that matches, looked up again as `ResultSlot` does.
Never `crafting_remainder` alone - a recipe has its own `getRemainingItems` (a banner copied stays). A recipe type of the
jar that works its result out (a `CustomRecipe`) is a `Kind` of `proto::gen::recipe` in `gen_game.SPECIAL_CRAFTING` (its
fields as ingredients), a function of `item/recipes.cpp` beside the others, and a row of `kSerializers` in `packs/read/recipes.cpp`; what it asks of the level goes through
`item::CraftWorld` (a `MenuWorld` is one), what taking its result does through `MenuWorld::crafted`. Its steps go into a
part of `container_probe.py` of its group (`-k dyeing`, `banner_copy`, `assembled`, `book_copy`, `repair`, `fireworks`,
`map_extend`; a crafter's into a barrel there, by `into_barrel`).
