# Item stacks

Pass them by value (`item::ItemStack`, 8 bytes); a copy of one with components takes a
reference on its patch, so move where a copy is not meant. Nothing from a client becomes a stack except
through `item::read_untrusted`, nothing from a file of ours except through `item::read_kept` (which takes what `write_kept` wrote, in the
world's numbers: `data-packs.md`, "Numbers"), nothing from a tag except through `item::stack_from_nbt` - with `partial` where the
world has kept that tag, for what is gone or wrong in it takes nothing else with it, at any depth; without where somebody types it; the server makes
a patch of its own with `item::PatchBuilder`. A new component gets a decoder in `src/item/components.cpp`
written from both of its vanilla codecs (StreamCodec = layout, Codec = ranges) with a test of hand-written
bytes, and its tag form both ways in `src/item/codec.cpp` (the Codec over NbtOps: what a command spells,
what `/data get` shows) with its cases in `tools/vanilla/component_probe.py` - the probe asks a vanilla
server for the tag of every stack it hands it. The same `to` is what a click's hash of the component is
made of (`item::value_hash`: HashOps), and a tag says less than a Codec: a byte the Codec writes as a byte
(not a boolean) is written with `put_real_byte`, a tag that is passed on as it is with `passed_on`, a list
of things of different kinds with `put_tags` - and the component gets a case in `inventory_probe.py`'s part
`hashed` (`compare.py inventory_probe -k hashed`), where a vanilla server says whether the hash is its own. A value that is read again after its
codec has written it is read as `item::Known` (`check_value`), or what lies deep in it is read twice at every level. An item class whose use the server implements (beyond
placing a block) is entered in `PORTED_ITEMS` (gen_game.py) with every hook it overrides, as a block class
is in `PORTED_BLOCKS`; `ItemInfo::kind` says which it is (`item_kind::kSpawnEgg`), and its `useOn` is a
case where `Game::on_use_item_on` asks the item, its `use` one in `Game::on_use_item`. An item that acts by its
`block_transformer` component (26.x: the axe, the hoe, the shovel are no classes) is not a class to enter: the
transformer is entered in `PORTED_TRANSFORMERS` (gen_game.py) when every transform of its file is one the
generator has a table for - it stops at the first that is not - or in `UNPORTED_TRANSFORMERS` with what it
would take; `world::block_transform` reads the table, `Game::transform_block` runs it.

A use that copies what a stack holds into something that keeps it - a block entity, a mob - asks `Game::may_use`
before it does, and does nothing where that says no: a stack may be a megabyte, and a click is twenty bytes
(architecture.md, "A heavy stack").

**A bundle's contents** are changed by `item::Bundle` and nothing else (`item/bundle.hpp`: open, put in, take out, `write`), which weighs
them as vanilla does and keeps them within what a patch may be; that costs all of what is in it, every time, so whoever does it for a
packet asks `Menu::at_work` (a click) or `Game::may_use` (a hand) first, and pays for the stacks that were read besides the bytes
(`item::stacks_read`, which counts every stack in a stack that is decoded: four bytes may be one). One with more of them than
`item::kMostStacksRead` is shut. Which stack the wheel has picked is in `ItemStack` beside the count
(`bundle_pick`), not in the component: no codec has it, and two bundles that differ in it alone are the same. What an item held when it is
destroyed - hurt until nothing is left of it, not taken away - lies there: `Game::spill_destroyed`, called where an item entity's health ends.

**A book** opens for what is in it, not for which item it is (`written_book_content`: `Game::open_book`), and is resolved first
(`server::resolve_book`, the lectern's too: there is no text here that resolving changes, so it only says so). What a player wrote comes with
`edit_book`, for a slot of the hotbar or the off hand that has `writable_book_content`, and is paid for as a creative client's stack is
(`admit_heavy`): a hundred pages are three hundred kilobytes. Its steps, and those of the other things used in a hand, are
`compare.py swing_probe -k book` (`horn`, `spyglass`, `compass`, `stick`, `map`).

**What is held up and only seen and heard** - a horn, a spyglass - is `server/items/held_up.cpp`: begun by `Game::start_using`, counted down in
`Game::tick_use`, which every such item has a branch in, and ended by `Game::complete_using`. What an instrument sounds like, how far
and how long is generated (`gen_food.py`: `item::instrument_of`), by its id in `minecraft:instrument`.

**What a stack does with every tick it is carried** (`inventoryTick`: a map, a compass on a lodestone) is asked in one walk over what a player
has, `Game::tick_maps`, which passes over every stack without a patch first; another such item is a case there, and no walk of its own.
A compass (`server/items/compasses.cpp`) reads the one block it points at and nothing else; where no chunk is, one is asked for, once a
second for each player, until the compass has seen it: a view that goes takes the requests in it along (`Game::forget_view`).

**The debug stick** (`server/items/debug_stick.cpp`) sets a block to a state its neighbours were not asked about, through `Game::set_block` with
vanilla's flags (18), and only a block that `/setblock` would set; what it has chosen of each block is its own component.
