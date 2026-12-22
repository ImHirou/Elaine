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

A number is read the way vanilla reads that very field, and there are two. What an entity or a block entity reads with a
getter (`getIntOr`, `getShortOr`, `getByteOr`, `getBooleanOr`) is read with those of `server/save/tag_values.hpp`:
`NumericTag`'s conversions, of which a fraction goes down (-0.5 is -1, and true), a short of 40000 is -25536 and a boolean is
a byte that is not nought (256 is false). What it reads with a codec (`input.read(name, SOME_CODEC)`), and every item
component, is read with `Tag::as_int` and its like: `java.lang.Number`'s, of which a fraction goes toward zero, and whose
boolean (`Codec.BOOL`, `Tag::as_bool`) is any number but nought (256 is true). Look which of the two the class calls.
