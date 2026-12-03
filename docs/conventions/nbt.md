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
