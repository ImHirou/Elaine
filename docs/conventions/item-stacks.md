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
would take; `world::block_transform` reads the table, `Game::transform_block` runs it. Where a data pack says something of `block_transformer/`,
or changes a tag that the jar's name, all of them are trees (`packs::BlockTransformers`, `Library::transformers`) and the table is not asked: `transform_by_rows` and
`transform_by_packs` each fill a `Transformed`, and what comes of that is one piece of code. What the trees of all clicks of a tick may ask together
is `transform_left_` (some three milliseconds). A stack is used up (`BlockTransform::consumes`: a transform says so unless it says otherwise, as those do that scrape copper), or worn, ahead of the block, as in
vanilla: what the block sets off finds it so. **Honeycomb has a class and no such component**: a player waxes by `HoneycombItem.useOn` (`Game::use_honeycomb`); the entry `minecraft:honeycomb` is
there for its `dispense_behavior`, which runs it with nobody's hand (`Game::transform_by_nobody`) - and for a stack that says it.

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

**What a dispenser does with a stack** is the component `dispense_behavior`: the name of an entry of `minecraft:dispense_behavior`, or a list of behaviours that
stands in the stack. `item/dispense_behavior.hpp` has the one codec for both, a pack's files too (`read_dispense_behaviors`), and what a stack says
(`dispense_behavior_of`: an entry by its number, a list, nothing); what each behaviour does is the dispenser's (`server/redstone/`). It goes to a client as a tag.

**Whether there may be such a stack** is `item::valid_stack` (`ItemStack.validateStrict`), asked where a line, a pack or a container makes one of what it was told: not
damageable and stackable at once, no more than its stack takes, not worn down to its end - in vanilla's words, which a line answers with.

## What a stack says of itself

What the server acts by - what is eaten, worn, mined and hit with - is a row of the generated tables for an item's own components, and
stands in the patch of a stack that says otherwise. **One accessor each** knows both (`item/food.hpp`, `tool.hpp`, `combat.hpp`, `stack.hpp`,
`equippable.hpp`, `using.hpp`), and nobody asks `ItemInfo` or a table beside it: `edible_of`, `food_of`, `remainder_of`, ... A stack without a patch costs what the
row costs (`UNLIKELY(has_patch())` is the first thing asked); one with a patch is asked by a bit whether that says anything of the component
(`Patches::find`), and read where it does.

- **It is read where it is acted on, and to a bound.** A value is a stranger's (a client in creative mode writes a megabyte of it), and is gone
  through again with every bite and every hit. So each list has a number of entries that count (`kMostConsumeEffects`, `kMostGiven`...), which
  stands beside its reader with the reason; what is behind them is kept, sent and shown, and does nothing. A set of a registry's entries is no
  longer than the registry (`t_holder_set`), and a tag of one is asked by its bits (`item::tag_holds`).
- **What an accessor hands out lies in the patch** where the patch says it: a sound's name (`item::Sound`), a list of effects
  (`item::ConsumeEffects`). Whoever acts by it holds a copy of the stack for as long, for what it does may be the end of the one in the hand.
- **A sound may be nobody's**: `item::Sound` is an entry of the registry or a name that is written out, with a range of its own perhaps.
  **Or there is none** (26.4: `consumable`, `equippable`, `block_transformer`, a dispensed projectile, whose sound may be left out): then it is false,
  `play_sound` passes over it, and what would be drawn for its pitch is not drawn. `Game::play_sound` takes either; a row's is `Sound::of_row`, whose none is 0xFFFF. It asks whose stack says it, for that player pays: a name may be 32 KB long and be heard
  everywhere, a bite may end with sixty-four of them and be over in a tick. So they are counted (`count_loud`) in a tick too, and a name over
  `Tracker::kHeavyBytes` goes only if the purse has it (`pay_long_name`).
- **What is done in a tick is paid for as what a packet does.** A heavy stack that is had over time is asked for as one that is had at once
  (`admit_copy` in `complete_using` and `use_consumable`): in creative mode it is never used up, and may be had with every tick.
- **A class goes before the components.** `item::uses_itself` (a bit for each kind whose class has a method `use`: `gen.py`) is asked before any
  component is: a bow with `consumable` is drawn, a snowball thrown. `item::use_duration` is `ItemStack.getUseDuration`, the class's own first.
- **A tool of a stack's own is made flat once** (`tool.cpp`): its rules, sixty-four kilobytes of them at the most, become a speed and a yes or no for
  every block the first time it mines. The patch remembers where that is (`Patches::flat_tool`), one that says the same - the tool a block later - finds
  it by a hash that no client can aim at (`Patches::hash_of`), and of sixty-four by thread the one not asked for longest goes. A block is
  asked every tick it is mined; the rules never are. Making it is up to a quarter of a millisecond, so whoever digs pays (`tool_to_make`, asked in
  `Game::destroy_progress` alone: everything else that asks a tool comes behind it). What keeps something worked out of a set of blocks says which
  tags it was worked out by (`proto::tags().number()`), for tags are read anew.
- **A cooldown belongs to a group** (`item::cooldown_group`): the item, or the name a stack gives - of 256 letters at the most, for it is sent with
  every use. A player waits for sixty-four of them at the
  most, since whoever writes stacks makes up as many names as there are. Nobody adds one but `Game::add_cooldown`.
- **What a stack resists is asked by the type of the damage** (`item::resists`), not by a tag of it: a patch may name a single type. An item that lies
  about is asked once whether it burns, so another stack is put in its place by `Game::set_lying`.
- **What broke by what it did is nothing any more.** Vanilla goes on asking the same object, which is empty then: of a shield that broke under a
  hit no block is heard. Where an accessor is asked of a copy, whoever holds the copy looks whether the one in the hand is still there.
- **A number may be a name** (`item::Resolvable`: fuels, compost): a number, or what a `context_int_provider` or a `context_float_provider` is
  called - of the jar's or of a pack's. It is worked out where it is used up, by the block it is used in: `Game::Tables::resolved`, which has the
  value for a name that nobody has. An item's own is a row that `mcgen` has worked out. Asked once for each that is lit, put in or burnt - but a
  fuel that comes to no tick at all is asked with every tick there is something to cook, as vanilla's is.
- **What an item's own numbers with a name come to is a table, until a pack says one of them anew** (`ItemInfo::fuel_ticks`, `kBrewingFuels`, `kCompostChance`, worked out by `mcgen`). `packs::Loot::own_numbers` has whether one of a kind - or a condition it asks - is another; then `said_fuel`,
  `said_brewing_fuel` and `said_compostable` say of plain coal what its component names, as of a stack that has one of its own (`item::t_own_numbers`, a game's thread's). So **who asks what a stack burns for asks `said_...` first**, and the table where it says no.
- **Whoever may not build asks the stack** (`Game::action_restricted`, `may_use_at`; `Tables::names_block` for `can_break` and `can_place_on`).
  Its predicates are gone through as they stand in the patch (`item::BlockPredicates`), sixteen kilobytes of them at the most, and only of an
  adventurer whose stack has a patch, who pays for it: nothing is made of one that is of other blocks, and the block entity is written as a tag only
  for one that asks for `nbt`. A test of a component in one (`predicates`) is not read: the stack is refused.
- **A tag that is kept is read in part** (`Out::partial` in `codec.cpp`; `partial` of `text::transcode`), as `TagValueInput.read` takes the
  "partialValue" of a codec that complains: lists and maps through `all_of` / `some_of`, a field that need not be there through `maybe` (it has no
  default) or `optional` (it has one), so that what is wrong or gone takes nothing else with it, at any depth. What a number may be is asked where
  it is read (`as_int_of`, `as_amount`...), for one out of its range is a field that is not there; `check_value` behind it would refuse the whole.
  A field that is `lenientOptionalFieldOf` is read with `partial` off. **Which way a tag came says how it is read, not what is in it**: whatever is an
  entity's or a block entity's is kept - a chunk's, a template's, `/summon`'s, `/data`'s, `/setblock`'s -; what `/give`, `/item`, a pack or a client
  says is right as a whole or refused. `records_probe.py -k kept_` has the rows, of every shape of codec. **The bytes that a file of ours has are read so too** (`Out::gone` in `components.cpp`; a value by itself: `value_from_file`), and a text or another tag in them with `partial`:
  lists through `t_list_of_entries`, what need not be there through `t_optional`. A list written by hand loses the whole component for one entry.
  So a `can_break` or a `can_place_on` whose blocks went with a pack names any block, and an adventurer breaks everything with it: vanilla's does
  (`tools/vanilla/gone_probe.py`, which starts a world twice, the second time without its pack).
- **What would throw in vanilla's own encoder is malformed where it is read**: a map collected from a list (`Collectors.toMap`) with a name twice. A
  client that is sent such a stack hashes it by the same Codec with its next click.
- **A mob's stack says as much as a player's.** What it uses keeps hits off (`Game::apply_item_blocking`), is eaten, leaves what it leaves; only what the
  jar asks of a `Player` - the shield's wear, its cooldown, a use that is counted - is not done of a mob.
- Another component: its decoder and its tag form (above), its accessor, the places in the game that vanilla reads it in - all of them: the
  classes that name `DataComponents.X` - and its cases in `patched_test.cpp`, `component_probe.py` (`acting_cases`), `inventory_probe.py`
  (`hashed`), `record_steps/components.py` and `scenarios/components.py`.
