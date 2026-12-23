# Attributes

An entity's attributes are `entity::Attributes`' (`ents_.attrs`), which anybody reads - and nobody
writes but through `Game::change_attribute` / `attribute_changed` (`server/entities/attributes.cpp`): a write that goes
another way tells no client, wakes nothing that rests on the old value, and leaves the tick with a `Kind` that
is not the entity's. What reads an attribute reads its value there, never a number of its own - and a new
reader on the tick's path is a field of `phys::AttributeValues`, a name in `PHYSICS_ATTRIBUTES` (gen_physics.py,
which stops at a class that answers the question by itself: a squid's gravity) and scenarios in the `attr_` lot
of `physics_probe.py`. `entity::Attributes` keeps vanilla's three maps of an instance apart and sums in the order
of fastutil's (`OpMap`): a change there is held to `tests/unit/data/attribute_sums.bin`, which
`command_probe.py vectors` writes from a vanilla server's answers. What vanilla does only when an entity ticks
(`onAttributeUpdated`) is done when it ticks (`Game::refresh_attributes`), not where the attribute changed - and is
asked of the attribute that changed: the health is cut to the most it may be where that changed, the hits in store where
the most of those did, and by no other's change (`Mover::attr_update` says which it was). An
attribute this server would only half honour is refused where it is asked for (`Game::attribute_refused`: a
scale, a player's `max_health`), never stored and ignored. Who is told what is `entity::kShown`: an attribute
joins it when a client comes to read it of an entity it merely sees - read the client's jar for that
(`mcgen.py find --client`), and name the reader in the comment. A new writer of vanilla's (an effect, equipment,
a mob's own draw) is a function in `server/entities/attributes.cpp`, with its cases in the section `attribute` of
`command_probe.py` before it is called done. What a class sets by its own state it sets as it is made: a slime, a magma cube and a sulfur cube by
their size (`CubeCode::set_size`, in `made`), each base with `attrs.set_base`, which makes the instance as vanilla's
`getAttribute(..).setBaseValue(..)` does. What of its tag that hangs on is read **ahead of** the attributes the tag gives, which lie
over it (`ClassHooks::loading`) - those a chunk keeps too, which go along with the tag (`EntityTag::kept_attributes`). What a class
gives them by what it holds or wears - the block in a sulfur cube - is `ClassHooks::equipped`'s, ahead of what the stack itself says:
modifiers that no tag saves (`addOrUpdateTransientModifier`), for they come again with the stack.

**What an enchantment does to an attribute while its wearer is somewhere** (LOCATION_CHANGED: soul speed) is not equipment's to give:
`server/entities/boots.cpp` puts it on and takes it off, and `Mover::quick` says that it is on - whoever makes a new `ServerPlayer` or a
new body of somebody (a respawn, a crossing) says what becomes of the two together. Its rows are `tools/mcgen/gen_boots.py`'s, which holds
every enchantment's LOCATION_CHANGED and TICK to the few shapes there are; an effect or a requirement of another shape stops it, and so
does an enchantment of another slot than the feet. When it is run is vanilla's (`tick_boots`, `run_boots`): in another block than a tick
ago, down from a fall, just put on - never by a block that changes under who stands still. What is asked of who has no such boots is one
byte. Who rides gets no ice and is not quickened, and that alone: the wear, the souls and their sound ask nothing about a vehicle. Compared by
`compare.py block_probe -k boots`.
