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
`command_probe.py` before it is called done. What a class sets by something that is not kept here - a slime, a magma cube
and a sulfur cube by their size (`AbstractCubeMob.setSize`) - is entered as of the one there is
(`gen_attributes.SMALLEST_CUBE`, held to the classes): it goes with the port that keeps the `Size`.
