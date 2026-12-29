# NBT

Read with `nbt::Doc` (a tape over the bytes; a `nbt::Tag` is a view that lives as long as the
Doc and the bytes), write with `nbt::Writer`; no trees of heap nodes, no tags assembled by hand. A tag as
text is read by `nbt::read_snbt` and nothing else: its functions are the rules of vanilla's grammar, in
vanilla's order, because the order decides which error a wrong tag gets - a change there goes through the
wrong tags of `command_probe.py`. A tag that is shown (`Game::save_block_entity`, `save_entity`) is
written in the order vanilla's code puts its entries: the order they are shown in follows from it. A tag a
client sent is stored only as `Doc::write` puts it out (one form per value), and a text component only
through `text::transcode`. Anything that is read by a vanilla `Codec` rather than a `StreamCodec` gets
its cases into `component_probe.py` before it is called done.

A compound is a map: of a name that comes twice the last value counts, in the place of the first. `Tag::get`
walks it, which is right for a name or two; whoever asks for one name after another - every loop over the
entries that asks whether this is the last of its name, or for the same name in another compound - does so
through `nbt::ByName`, which walks a few entries and sorts many: a client's tag may hold twenty-seven thousand.
A list that stands for a set is `base::each_once`.

**A tag that is changed where it lies** is an `nbt::Tree` (`nbt/tree.hpp`: vanilla's CompoundTag and ListTag as objects), and what changes one along a path an
`nbt::Edit` (`/data`, `/execute store`). A command storage is kept as one; of an entity or a block one is made of its bytes for the change, and bytes of it again. Everything
else reads a tag where it lies in its bytes, and makes a new one by writing it.

A number is read the way vanilla reads that very field, and there are two. What an entity or a block entity reads with a
getter (`getIntOr`, `getShortOr`, `getByteOr`, `getBooleanOr`) is read with those of `server/save/tag_values.hpp`:
`NumericTag`'s conversions, of which a fraction goes down (-0.5 is -1, and true) and no further than its type goes (a short of 40000.0 is
32767; but of the int 40000 it is -25536, its low bits) and a boolean is a byte that is not nought (the int 256 is false, 256.0 is 127 and true). What it reads with a codec (`input.read(name, SOME_CODEC)`), and every item
component, is read with `Tag::as_int` and its like: `java.lang.Number`'s, of which a fraction goes toward zero, and whose
boolean (`Codec.BOOL`, `Tag::as_bool`) is any number but nought (256 is true). Look which of the two the class calls.

A nought that is written has no sign (`DoubleTag.valueOf`, `FloatTag.valueOf`: one `ZERO`): `nbt::Writer` sees to it, and a motion of
-0.0 is saved and shown as `0.0d`.

What an entity's or a block entity's codec complains of is not thrown away: `TagValueInput.read` takes what the codec made of it
(`error.partialValue()`). Four ints that are a UUID and three that are a place (`Codec.INT_STREAM` behind `Util.fixedSize`) are an
array or a list of numbers of any kind, and of more than so many the first: `uuid_of`, `three_ints`, `ints_of`. Three doubles
that are a place or a motion and two that are a turn (`Vec3.CODEC`, `Vec2.CODEC`) are the first so many numbers of a list,
whatever else is in it: `doubles_of`. Nothing reads any of these by a loop of its own. A list loses the elements that are none and
what is past its limit, and keeps the rest; a record whose optional number is out of its range has the default there; one
without a field it must have is none. There are two exceptions. A field that is `lenientOptionalFieldOf` is its default as soon
as its codec complains of anything, so that a vault's `rewarded_players` are none if one of them is not four ints exactly
(`read_uuids`, `server/save/tag_values.hpp`). And what is asked with `.result()`, as `level.dat` is (`PrimaryLevelData.parse`), is whole or
nothing: a world's spawn of four ints is none (`save/import.cpp`).

A number that was read is any of its type, and what a tick then does with it is Java's arithmetic: `java_add`, `java_sub`,
`java_mul` (`base/types.hpp`), `proto::java_int` and `floor_int` for its casts, and `Math.clamp` as "the smaller of the upper end and
what is not below the lower" where the ends come from a tag as well - `std::clamp` wants them in order
(`docs/for-opus.md`, section 2) -, of floats `base::java_clamp`, which makes 0.0 of a -0.0 where nought is the least. The scenarios `a_blocks_counters_are_any_int` and `an_entitys_counters_are_any_int` give each
its extremes: a new counter gets its line there.
