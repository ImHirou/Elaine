# What is put up and stays: item frames, paintings, cushions, armor stands

What hangs on a block - an item frame, plain or glowing, and a painting (`HangingEntity`, `BlockAttachedEntity`) - is a row of the
entity table that nothing moves and a `Hung` by its slot (`Game::hung_`, `server/entities/hanging.cpp`). Status and what is left out:
`docs/status.md`, "Entities".

- **One way in, one way out.** `Game::hang` makes a row one of them - whoever asks: its item (`hang_item`), `/summon`, a chunk that comes
  back (`persist.cpp`), a tag that generation or an import left (`structure_mobs.cpp`) - and `unhang`, which `remove_entity` calls,
  ends it. Nothing else writes `hung_`, `hung_of_slot_` or `hung_due_`.
- **Where it is.** The block it is in is `Hung::pos` (what the tag calls `block_pos`), the way it faces the table's (`Store::hung_dir`). From
  both, and from what it shows, `Game::rehang` works out its box (`hanging::frame_box`, `painting_box`: pure, `Hanging.*`), and it stands in
  the middle of that. Its box is asked of `Game::box_of`, never made of its type. `add_entity` does not say where it stands but the
  corner of its block, and which way it faces for `data`; that corner is what every later packet counts from too, of a frame as of a painting
  (`HangingEntity.trackingPosition`).
- **What it shows is in columns that others use for something else**, each with one writer in `entity::Store`: `item` (what a frame holds:
  `set_framed`), `fuse` (how that is turned, which picture a painting is: `set_framed_turn`, `set_painting`), `start_pos` and `shot_flags`
  (the block, the direction: `set_hung`). A new use of one of those columns asks `entity::is_attached(type)` first. In the game a frame is
  filled and emptied by `Game::set_framed` alone: the sound, the box (a map's is larger) and the comparators behind it go with it.
- **It has no tick.** `BlockAttachedEntity.tick` counts to a hundred and looks whether it still hangs; here each is in one of a hundred and one
  lists by the tick its count is up in (`hung_due_`), and a list is looked through in its own (`tick_hung`). A wall that goes is noticed
  within a hundred and one ticks, in the same one as in vanilla. A new thing to do every tick would cost every frame in the world: find
  what sets it off instead.
- **Whatever hurts it takes it down** (`Game::hurt_hung`), however little: no health, no cooldown. A frame that holds something loses that
  first, but to a blast. A player's hit is no attack (`skipAttackInteraction`): it comes before the strength, the sweep and the sounds of one
  (`hung_struck`), and only where it could not - a fixed frame - the attack goes on. Pushed or moved by anything it goes as well (`push_hung`:
  `Game::push`, `move_entity`, a piston), and that asks neither whether it can be hurt nor who did it: a blast pushes what it does not
  hurt, wind and what is invulnerable - but a wind charge's own burst, which leaves the like of blocks alone. So whatever pushes or moves an entity may take its row away: go by slots and handles behind it.
- **Whoever takes one down says who did it, and how** (`Game::take_down(slot, by, killed)`: `by` is any entity's row, not only a player's; not
  `killed` is a wall that went), for that is what is told of it (`docs/conventions/game-events.md`): that it died, but not of one that is only gone, and of
  a frame a change of its block behind that, by whoever did it. `kill_hung` is the death alone, without what falls (`/kill`). Lightning does nothing to
  a frame or a painting and breaks a cushion (`Game::struck_by_lightning`); what falls of that is hurt by nothing for a second (`Game::keep_safe`).
- **The world's border keeps one from being put up and takes none down** (`HangingEntity.canBePlaced` asks it, `survives` does not): `Game::hung_fits` asks it of one that is not made yet (`but` is `kNone`).
- **What falls of a frame on a ceiling** begins a quarter of a block lower than of any other (`ItemFrame.dropItem`), or it would lie in the block above.
- **It is found by box**, in `still_grid_`, with what else nothing ticks: `pickable_in` (what flies), `entities_in`, a spear, a piston, an
  explosion. The grid is by the middle of each, and as wide as the widest in it (`Game::side_of`: a painting is four blocks wide).
- **A map in a frame** (`server/items/map_frames.cpp`) is told once for all who see it. All of them are one holder of the map
  (`MapData::Holder::kFrames`), which gathers what changes as a player's does; each map in frames has a turn every tenth loop, in which that is
  written once and copied to whoever has been told the rest (`Game::FramedMap::told`, a bit a seat). Who begins to see a frame - the
  tracker says so, `Tracker::frames_shown` - stands in line for all of the map (`FramedLine`, pure: `FramedLine.*`): eight a loop for one player,
  half a megabyte a loop for all of them, and nobody has a second before everybody has a first. What changes has as much room again
  (`framed_room_`). Who is another player from now on has been told nothing (`forget_framed`, out of `leave_maps`). The frame's mark is the map's
  (`MapData::put_frame`, `take_frame`: by the block it is in; kept in the map's file, version 4), off it when the map is taken out or the
  frame down and not when its chunk goes; it is its block's, so another frame in the same block has it then (`unmark_frame`). What the stack
  brings (a treasure's cross) is put on it with the frame. Only a filled map is a map: anything may name one in its components, which
  makes the frame's box as large and is all. A map of another dimension is a copy here, as for who carries one; the mark of such a frame
  is not on it. Whatever changes what a frame holds calls `Game::frame_takes`.
- **On disk** it is a row like any other whose tag is always written (`write_entity`: `hangs`), in the keys vanilla has. No version was
  spent on it: a record from before had an empty tag, and hangs as that reads.
- **In worlds that are there already.** A frame that generation left as a tag - the elytra's, in the ship of an end city - is made when its
  chunk next begins to tick. An import's frames, paintings, cushions and armor stands are moved from what the chunk keeps to what is to be made
  as the chunk is read, once (`world/chunk_io.cpp`, `part_kept_entities`; the first byte of `Chunk::keep` says that it was). What an import
  brings that moves or thinks stays a tag: enter a type in `made_of_import` only if it stands where it was put. So does a stand that
  somebody rides, for its rider is in its tag, and a frame with a map in it: no map is imported, and its number is, or will be, that
  of a map made here. Whoever makes riding or maps come with a world takes these out: a next number for that first byte.
- **A cushion** (`server/entities/cushions.cpp`) lies on what is below it, at whatever height that is: it is one of those in `Game::hung_`
  (`entity::is_attached`), and whatever hurts or pushes them takes it away as well, but it has no face, and stands where it was put, not in
  the middle of a box (`put_cushion`; `hung_goes` asks which it is). Whether it stays asks the outline of the block below and
  what suffocates it; with that go fire and lava, which burn it - and burn what falls of it. Its colour is in the column of a painting's
  picture. Who uses one without sneaking sits on it (`Game::sit_on_cushion`; `riding.md`).
- **An armor stand** (`server/entities/armor_stands.cpp`) lives and falls, so it is none of these: what is its own there is its item, a hand
  on it (`Game::use_armor_stand`: which slot is by how high it was clicked, `sb::Interact::y`) and a dispenser. What it wears is its Cold's and
  goes on by `Game::equip_in_world`, as a mob's; what hurts and breaks it is `Game::hurt_armor_stand`. It is made by `Game::hatch_egg`, the one way
  a stack makes an entity that stands: its name, its data, its `entity_data`, which is merged over the way it was turned by then. What gives way
  to it is asked as for a block (`Game::can_be_replaced`), and so for a cushion. A small one and a marker are not made (their boxes are others).
- **Compared by** `tools/vanilla/compare.py entity_probe -k frames`, `-k maps`, `-k paintings`, `-k cushions` and `-k stands` (the script: `tools/vanilla/placed_steps.py`). What a
  step records is what is there at its end, not the packets: an item that drops is compared by where, not how fast. A step in which nothing is
  to happen says so (`nothing=True`), and one that does not do what it says fails the run: two servers that both do nothing are the same.
  Not compared, by name in the script: that an armor stand has the health its type is made with (nobody is told of it here), the
  parts of a map's picture for which vanilla loads chunks, and a hand on a cushion, on which one sits down.
