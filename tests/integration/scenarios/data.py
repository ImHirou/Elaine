# SPDX-License-Identifier: GPL-3.0-or-later
# /data (src/server/commands/data.cpp, data_access.cpp): an entity, a block entity and a storage read, changed along a path and written
# back, and what follows from it for whoever sees them; the storages over a restart; what a text shows of data. What each kind of path does
# to a tag is tests/unit/commands/data_test.cpp's, and the same lines are compared with a vanilla server by
# tools/vanilla/record_steps/data.py.


def _data(a: Client, line: str, **how) -> dict:
    """The one answer to `/data <line>`."""
    said = run_command(a, "data " + line, **how)["said"]
    assert len(said) == 1, (line, said)
    return said[0]


def _data_shows(a: Client, of: str, path: str = "") -> str:
    """The tag that /data get shows of that, as text."""
    got = _data(a, f"get {of} {path}".rstrip())
    assert got.get("translate", "").endswith(".query"), (of, path, got)
    return shown(got["with"][-1])


def _data_storage(a: Client, name: str = "some:where") -> str:
    return _data_shows(a, "storage " + name)


def _data_changed(a: Client, line: str) -> None:
    got = _data(a, line)
    assert got.get("translate", "").endswith(".modified"), (line, got)


def _data_refused(a: Client, line: str, key: str, *args) -> None:
    got = _data(a, line)
    assert got == failure(tr(key, *args)), (line, got)


def _data_misread(a: Client, line: str, key: str, *args) -> None:
    """A line that is refused as it is read: what is wrong, and where in the line."""
    said = run_command(a, "data " + line)["said"]
    assert len(said) == 2 and said[0] == failure(tr(key, *args)), (line, said)


UNCHANGED = "commands.data.merge.failed"
_DATA_STAND = mc._constants("entities.hpp", "armor_stand")


@test()
def data_changes_a_storage_along_a_path(srv: Server):
    """/data merge, modify - set, insert, prepend, append, merge; from, string, value - and remove, of a storage: what it holds then and what
    is answered; each error of theirs. A change that came to nothing leaves what was made on its way: a storage hands out its own tag."""
    a = wet_start(srv)
    it = "storage some:where"
    assert _data(a, f"merge {it} {{a:1,b:{{c:[1,2]}}}}") == tr("commands.data.storage.modified", "some:where")
    assert _data_storage(a) == "{a: 1, b: {c: [1, 2]}}"
    _data_refused(a, f"merge {it} {{a:1}}", UNCHANGED)
    _data_changed(a, f"modify {it} b.c append value 3")
    _data_changed(a, f"modify {it} b.c prepend value 0")
    _data_changed(a, f"modify {it} b.c insert 1 value 9")
    _data_changed(a, f"modify {it} b.c insert -2 value 8")
    assert _data_shows(a, it, "b.c") == "[0, 9, 1, 2, 8, 3]"
    _data_refused(a, f"modify {it} b.c insert 7 value 1", "commands.data.modify.invalid_index", 7)
    _data_refused(a, f"modify {it} a append value 1", "commands.data.modify.expected_list", "1")
    _data_changed(a, f"modify {it} b merge value {{d:'x'}}")
    _data_refused(a, f"modify {it} b merge value [1]", "commands.data.modify.expected_object", "[1]")
    _data_changed(a, f"modify {it} e.f set from {it} b.c[-1]")
    _data_changed(a, f"modify {it} whole set from {it}")
    assert _data_shows(a, it, "whole.e.f") == "3"
    _data_changed(a, f"remove {it} whole")
    _data_refused(a, f"remove {it} whole", UNCHANGED)
    _data_refused(a, f"modify {it} x set from {it} nope.deeper", "arguments.nbtpath.nothing_found", "nope")
    # As text: of a string its letters from here to there, of a number how it is written; of what is neither nothing.
    _data_changed(a, f"modify {it} s set value 'abcdef'")
    for ends, want in (("", "abcdef"), (" 2", "cdef"), (" -2", "ef"), (" 1 -1", "bcde"), (" 6", "")):
        _data_changed(a, f"modify {it} t set string {it} s{ends}")
        assert _data_shows(a, it, "t") == f'"{want}"', (ends, _data_shows(a, it, "t"))
    _data_changed(a, f"modify {it} t set string {it} b.c[0]")
    assert _data_shows(a, it, "t") == '"0"'
    _data_refused(a, f"modify {it} t set string {it} s 4 2", "commands.data.modify.invalid_substring", 4, 2)
    _data_refused(a, f"modify {it} t set string {it} s -9", "commands.data.modify.invalid_substring", -3, 6)
    _data_refused(a, f"modify {it} t set string {it} b", "commands.data.modify.expected_value",
                  "{c:[0,9,1,2,8,3],d:\"x\"}")
    # A number that is asked for of it, and its size.
    assert _data(a, f"get {it} b.c[1] 0.5") == tr("commands.data.storage.get", "b.c[1]", "some:where", "0.50", 4)
    # What a path is made for on the way stays made, though nothing came of it (IndexedElementNode takes no list that is empty).
    _data_refused(a, f"modify {it} new[0] set value 1", UNCHANGED)
    assert _data_shows(a, it, "new") == "[]"
    # ...but one that nobody has written is nobody's.
    _data_refused(a, "modify storage some:other new[0] set value 1", UNCHANGED)
    assert _data_storage(a, "some:other") == "{}"
    # What is taken out of it down to nothing is no storage, and is suggested no more.
    assert suggestions(a, "/data get storage ")[2] == ["some:where"]
    for key in ("a", "b", "e", "s", "t", "new"):
        _data_changed(a, f"remove {it} {key}")
    assert _data_storage(a) == "{}" and suggestions(a, "/data get storage ")[2] == []


@test()
def data_storages_are_kept_over_a_restart():
    """storages.bin: what there was when the server stopped is there when it starts again - and a namespace is suggested from once somebody has
    named it (CommandStorage.keys tells of those that were opened). So is what a falling block hurts, which its record has no place for."""
    world = tempfile.mkdtemp(prefix="world-storages-")
    srv = None
    try:
        srv = Server(EXE, world=world)
        a = wet_start(srv)
        _data_changed(a, "merge storage one:a/b {x:1b,list:[[1],['y',{z:2L}]]}")
        _data_changed(a, "merge storage two {deep:{er:1.5f}}")
        was = [_data_storage(a, "one:a/b"), _data_storage(a, "two")]
        assert was == ['{x: 1b, list: [[1], ["y", {z: 2L}]]}', "{deep: {er: 1.5f}}"], was
        x, y, z = SPAWN
        run_command(a, f'summon falling_block {x + 2} {y + 5} {z} {{BlockState:"minecraft:stone",NoGravity:1b,HurtEntities:1b,FallHurtAmount:3f}}')
        falls = "entity @e[type=falling_block,limit=1]"
        _data_changed(a, f"modify {falls} FallHurtMax set value 7")
        hurts = [_data_shows(a, falls, key) for key in ("HurtEntities", "FallHurtAmount", "FallHurtMax", "NoGravity")]
        assert hurts == ["1b", "3.0f", "7", "1b"], hurts
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        assert os.path.exists(os.path.join(world, "storages.bin"))

        srv = Server(EXE, world=world)
        a = wet_start(srv)
        assert suggestions(a, "/data get storage ")[2] == []
        assert _data_storage(a, "one:a/b") == was[0]
        assert suggestions(a, "/data get storage ")[2] == ["one:a/b"]
        assert _data_storage(a, "two") == was[1]
        assert suggestions(a, "/data get storage tw")[2] == ["minecraft:two"]
        assert [_data_shows(a, falls, key) for key in ("HurtEntities", "FallHurtAmount", "FallHurtMax", "NoGravity")] == hurts
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def data_storages_of_a_vanilla_world_are_imported():
    """data/<namespace>/command_storage.dat (CommandStorage.Container.CODEC): what it has is there."""
    import gzip
    world = tempfile.mkdtemp(prefix="world-storages-old-")
    srv = None
    try:
        anvil_world(world)
        os.makedirs(os.path.join(world, "data", "pack"), exist_ok=True)
        with open(os.path.join(world, "data", "pack", "command_storage.dat"), "wb") as f:
            f.write(gzip.compress(anvil_named({"DataVersion": mc.META["world_version"],
                                               "data": {"contents": {"main": {"score": 5}, "bad": 7}}})))
        srv = Server(EXE, world=world, start_timeout=30)
        a = wet_start(srv)
        assert _data_storage(a, "pack:main") == "{score: 5}"
        assert _data_storage(a, "pack:bad") == "{}"
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def data_changes_a_mob_that_somebody_sees(srv: Server):
    """EntityDataAccessor.setData - Entity.load of one that is there: who sees it is told what of it is another and no more, it keeps its UUID,
    what is taken away is as it is made, and what is said to it is what is read of it then."""
    a = wet_start(srv)
    x, y, z = SPAWN
    run_command(a, f"summon pig {x + 2} {y} {z} {{{NO_SPEED},Tags:[it]}}")
    step_game(a, 3)
    (pig,) = of_type(a, "kPig").values()
    uuid = pig.uuid
    it = "entity @e[tag=it,limit=1]"
    said = _data(a, f'merge {it} {{CustomName:"Ham",Glowing:1b,Silent:1b,Invulnerable:1b,UUID:[I;1,2,3,4],data:{{k:1}},Health:4f}}')
    assert said["translate"] == "commands.data.entity.modified" and said["with"][0]["text"] == "Ham", said
    step_game(a, 1)
    assert pig.uuid == uuid and pig.id in a.entities
    shows = lambda key, default=None: pig.data.get(mc.DATA[key], (0, default))[1]      # noqa: E731
    assert shows("kCustomName") == "Ham" and shows("kSilent") and shows("kSharedFlags", 0) & 0x40 and shows("kHealth") == 4.0, pig.data
    assert _data_shows(a, it, "Health") == "4.0f" and _data_shows(a, it, "data") == "{k: 1}"
    assert _data_shows(a, it, "Invulnerable") == "1b"
    # The same again is nothing new, and nobody is told anything.
    log = len(a.entity_log)
    _data_refused(a, f"merge {it} {{Health:4f}}", UNCHANGED)
    _data_changed(a, f"merge {it} {{data:{{k:2}}}}")
    step_game(a, 1)
    assert not [e for e in a.entity_log[log:] if e[0] == "set_entity_data" and e[1] == pig.id], a.entity_log[log:]
    # Taken away: it is as it is made - all the health it may have among it -, and is told of that.
    for key in ("CustomName", "Glowing", "Silent", "Health"):
        _data_changed(a, f"remove {it} {key}")
    step_game(a, 1)
    assert shows("kCustomName") is None and not shows("kSilent", False) and not shows("kSharedFlags", 0) & 0x40 and shows("kHealth") == 10.0, pig.data
    # A baby, and grown again; where it is, how it is turned and how it moves.
    _data_changed(a, f"modify {it} Age set value -500")
    step_game(a, 1)
    assert pig.data[mc.AGEABLE_DATA["kBaby"]][1], pig.data
    _data_changed(a, f"modify {it} Age set value 0")
    _data_changed(a, f"merge {it} {{Pos:[{x + 4}d,{y}d,{z}d],Rotation:[90f,0f]}}")
    assert _data_shows(a, it, "Rotation") == "[90.0f, 0.0f]" and _data_shows(a, it, "Pos") == f"[{x + 4}d, {y}d, {z}d]"
    step_game(a, 2)
    assert not pig.data[mc.AGEABLE_DATA["kBaby"]][1] and pig.pos == (x + 4, y, z), (pig.pos, pig.data)
    _data_changed(a, f"merge {it} {{Motion:[0d,1d,0d]}}")
    step_game(a, 1)
    assert pig.pos[1] > y + 0.5, pig.pos
    # Its attributes: what the tag names is another, and its viewers hear of it.
    _data_changed(a, f'modify {it} attributes append value {{id:"minecraft:max_health",base:30d}}')
    _data_changed(a, f"modify {it} Health set value 25f")
    step_game(a, 1)
    assert shows("kHealth") == 25.0, pig.data
    # Dead by its tag: its death is counted, and it is gone.
    _data_changed(a, f"modify {it} Health set value 0f")
    step_game(a, 25)
    assert pig.id not in a.entities


@test()
def data_changes_other_entities_that_somebody_sees(srv: Server):
    """...of an item, which lies at rest: its stack, its age, how it moves; of an armor stand: its pose and what it wears; of a painting: its
    picture; of a villager: its trade; of a TNT its fuse. An item whose stack is taken is gone, and is named as it was."""
    a = wet_start(srv)
    x, y, z = SPAWN
    run_command(a, f'summon item {x + 2} {y} {z} {{Item:{{id:"stone",count:3}},PickupDelay:32767,Tags:[it]}}')
    step_game(a, 60)                                                     # (it has come to rest)
    (item,) = of_type(a, "kItem").values()
    it = "entity @e[tag=it,limit=1]"
    _data_changed(a, f'merge {it} {{Item:{{id:"diamond",count:2}}}}')
    step_game(a, 1)
    assert item.data[mc.ITEM_DATA["kItem"]][1][:2] == (I["kDiamond"], 2), item.data
    _data_changed(a, f"modify {it} Motion set value [0d,1d,0d]")
    for _ in range(24):     # (one that is on the ground moves in every fourth tick alone, and an item's place is told every twentieth)
        step_game(a, 1)
        if item.pos[1] > y + 0.5:
            break
    assert item.pos[1] > y + 0.5, item.pos
    _data_changed(a, f"modify {it} Age set value 5995s")
    assert _data_shows(a, it, "Age") == "5995s"
    step_game(a, 8)
    assert item.id not in a.entities
    run_command(a, f'summon item {x + 2} {y} {z} {{Item:{{id:"stone",count:3}},PickupDelay:32767,Tags:[it]}}')
    step_game(a, 2)
    (item,) = of_type(a, "kItem").values()
    assert _data(a, f"remove {it} Item")["with"][0]["translate"] == "block.minecraft.stone"
    settle(a)
    assert item.id not in a.entities

    run_command(a, f"summon armor_stand {x + 3} {y} {z} {{Tags:[it]}}")
    step_game(a, 1)
    (stand,) = of_type(a, "kArmorStand").values()
    _data_changed(a, f'merge {it} {{Pose:{{Head:[10f,20f,30f]}},ShowArms:1b,Invisible:1b,equipment:{{head:{{id:"iron_helmet"}}}}}}')
    step_game(a, 1)
    assert stand.data[_DATA_STAND["kHeadPose"]][1] == (10.0, 20.0, 30.0) and stand.data[_DATA_STAND["kClientFlags"]][1] == 4, stand.data
    assert stand.data[mc.DATA["kSharedFlags"]][1] & 0x20 and [s[0] for s in stand.equipment.values()] == [I["kIronHelmet"]], (stand.data, stand.equipment)
    _data_changed(a, f"remove {it} equipment")
    _data_changed(a, f"merge {it} {{Pose:{{Head:[0f,0f,0f]}},ShowArms:0b,Invisible:0b}}")
    step_game(a, 1)
    assert stand.data[_DATA_STAND["kHeadPose"]][1] == (0.0, 0.0, 0.0) and stand.data[_DATA_STAND["kClientFlags"]][1] == 0, stand.data
    assert not stand.data[mc.DATA["kSharedFlags"]][1] & 0x20 and not stand.equipment, (stand.data, stand.equipment)
    assert _data(a, f"merge {it} {{Small:1b}}") == failure("Armor stands that are small or markers are not supported by this server yet")
    run_command(a, "kill @e[tag=it]")
    step_game(a, 1)

    run_command(a, f"fill {int(x) + 1} -60 14 {int(x) + 5} -57 14 stone")
    run_command(a, f'summon painting {int(x) + 3} -59 13 {{facing:2b,variant:"minecraft:kebab",Tags:[it]}}')
    step_game(a, 1)
    (painting,) = of_type(a, "kPainting").values()
    _data_changed(a, f'merge {it} {{variant:"minecraft:aztec"}}')
    step_game(a, 1)
    assert _data_shows(a, it, "variant") == '"minecraft:aztec"' and painting.id in a.entities
    assert [e for e in a.entity_log if e[0] == "set_entity_data" and e[1] == painting.id], a.entity_log[-5:]
    run_command(a, "kill @e[tag=it]")
    step_game(a, 1)

    run_command(a, f"summon villager {x + 2} {y} {z} {{{NO_SPEED},Tags:[it]}}")
    step_game(a, 2)
    (villager,) = of_type(a, "kVillager").values()
    _data_changed(a, f'merge {it} {{VillagerData:{{type:"minecraft:desert",profession:"minecraft:cleric",level:3}}}}')
    step_game(a, 1)
    assert mc.VILLAGER_DATA["kVillagerData"] in villager.data, villager.data
    assert _data_shows(a, it, "VillagerData.profession") == '"minecraft:cleric"'
    run_command(a, "kill @e[tag=it]")
    step_game(a, 25)

    run_command(a, f"summon tnt {x + 2} {y} {z} {{fuse:80s,Tags:[it]}}")
    _data_changed(a, f"modify {it} fuse set value 1000s")
    step_game(a, 85)
    assert _data_shows(a, it, "fuse") == "915s"


@test()
def data_changes_a_block_entity_that_is_open(srv: Server):
    """BlockDataAccessor.setData - loadWithComponents, setChanged, sendBlockUpdated: who has the chest open sees what lies in it now, the
    comparator behind it reads it, and what a sign says is told to who sees it."""
    a = wet_start(srv)
    run_command(a, "setblock 8 -60 10 chest")
    run_command(a, "setblock 9 -60 10 comparator[facing=west]")
    click(a, (8, -60, 10), 1, seq=1)
    step_game(a, 1)
    assert a.window and a.window["type"] == "kGeneric9x3", a.window
    it = "block 8 -60 10"
    assert _data(a, f'merge {it} {{Items:[{{Slot:0b,id:"stone",count:64}},{{Slot:26b,id:"dirt",count:5}}]}}') == \
        tr("commands.data.block.modified", 8, -60, 10)
    step_game(a, 4)
    assert a.window["slots"][0] == plain("kStone", 64) and a.window["slots"][26] == plain("kDirt", 5), a.window["slots"]
    assert _data_shows(a, "block 9 -60 10", "OutputSignal") == "1"
    _data_changed(a, f"remove {it} Items[{{Slot:0b}}]")
    step_game(a, 1)
    assert a.window["slots"][0] is None and a.window["slots"][26] == plain("kDirt", 5), a.window["slots"]
    close_window(a)
    assert _data_shows(a, it, "Items") == '[{count: 5, Slot: 26b, id: "minecraft:dirt"}]'

    run_command(a, "setblock 10 -60 10 oak_sign")
    told = len(a.block_entity_data)
    _data_changed(a, 'merge block 10 -60 10 {front_text:{messages:["a","b","",""]}}')
    step_game(a, 1)
    assert [t[2]["front_text"]["messages"][:2] for t in a.block_entity_data[told:]] == [["a", "b"]], a.block_entity_data[told:]
    # A furnace that was cold burns from its next tick on.
    run_command(a, "setblock 12 -60 10 furnace")
    _data_changed(a, 'merge block 12 -60 10 {lit_time_remaining:50,lit_total_time:50,Items:[{Slot:0b,id:"iron_ore",count:1}]}')
    step_game(a, 10)
    assert _data_shows(a, "block 12 -60 10", "lit_time_remaining") == "40"


@test()
def data_refuses(srv: Server):
    """A player is no entity of /data's to write (ERROR_NO_PLAYERS) - but only once there is something to write -, a block without a block
    entity none; of two there is no one; a value too deep, a change that is none; who is no operator has no such command."""
    a = wet_start(srv)
    b = srv.client()
    join(b, "Bob")
    skip_tab_updates(a, 1)
    b.send("player_loaded")
    settle(a, b)
    _data_refused(a, "merge entity Bob {Health:3f}", "commands.data.entity.invalid")
    _data_refused(a, "merge entity Bob {}", UNCHANGED)
    _data_refused(a, "remove entity Bob Nothing", UNCHANGED)
    _data_refused(a, "remove entity Bob Health", "commands.data.entity.invalid")
    _data_misread(a, "merge entity @a {Health:3f}", "argument.entity.toomany")
    _data_refused(a, "merge block 8 -60 12 {a:1}", "commands.data.block.invalid")
    _data_refused(a, "get storage x:y a", "arguments.nbtpath.nothing_found", "a")
    _data_refused(a, "merge entity @e[type=pig,limit=1] {a:1}", "argument.entity.notfound.entity")
    # NbtPath.isTooDeep: "depth >= 512", of the value where the path puts it.
    deep = "{a:" * 120 + "1" + "}" * 120
    _data_refused(a, f"modify storage x:deep {'b.' * 391}c set value {deep}", "arguments.nbtpath.too_deep")
    _data_changed(a, f"modify storage x:deep {'b.' * 390}c set value {deep}")
    said = run_command(b, "data get storage x:y")["said"]
    assert said[0] == failure(tr("command.unknown.command")), said


@test()
def data_takes_any_number(srv: Server):
    """What a merged tag says is any number of its type (docs/for-opus.md, 2): a place no world reaches, a time at an int's end, a motion of
    none. The game goes on, and what is read of it is what was said, or what the class makes of it."""
    a = wet_start(srv)
    x, y, z = SPAWN
    run_command(a, f"summon pig {x + 2} {y} {z} {{{NO_SPEED},Tags:[it]}}")
    step_game(a, 2)
    it = "entity @e[tag=it,limit=1]"
    for tag, path, want in (("{Motion:[1e300d,0d,-1e300d]}", "Motion[0]", "0.0d"),
                            ("{InLove:2147483647}", "InLove", "2147483647"), ("{InLove:-2147483648}", "InLove", "-2147483648"),
                            ("{PortalCooldown:-2147483648}", "PortalCooldown", "-2147483648"), ("{Air:-2147483648}", "Air", "0s"),
                            ("{HurtTime:-32768s}", "Health", "10.0f"), ("{Fire:-32768s}", "Fire", "-32768s"),
                            ("{ticks_since_last_hurt_by_mob:-2147483648,last_hurt_by_mob:[I;1,2,3,4]}", "Health", "10.0f"),
                            ("{Age:2147483647}", "Age", "2147483647"), ("{Age:-2147483648}", "Age", "-2147483648"),
                            ("{Health:3.4028235E38f}", "Health", "10.0f"),
                            ("{fall_distance:1e300d}", "fall_distance", "1.0E300d")):
        _data_changed(a, f"merge {it} {tag}")
        assert _data_shows(a, it, path) == want, (tag, _data_shows(a, it, path))
        step_game(a, 2)
    for n, at in enumerate(("[1e300d,-60d,0d]", "[-1e300d,1e300d,1e300d]", "[0d]")):
        run_command(a, f"summon pig {x + 2} {y} {z} {{{NO_SPEED},Tags:[it{n}]}}")
        step_game(a, 1)
        _data_changed(a, f"merge entity @e[tag=it{n},limit=1] {{Pos:{at}}}")
        settle(a)
        step_game(a, 3)
    # A chest's stacks in slots there are none of, a brewing stand's numbers.
    run_command(a, "setblock 8 -60 10 chest")
    _data_changed(a, 'merge block 8 -60 10 {Items:[{Slot:-1b,id:"stone"},{Slot:27b,id:"stone"},{Slot:3b,id:"stone",count:2147483647},{Slot:4b,id:"nothing"}]}')
    settle(a)
    run_command(a, "setblock 9 -60 10 brewing_stand")
    _data_changed(a, "merge block 9 -60 10 {BrewTime:-2147483648,Fuel:2147483647,total_brew_time:-2147483648}")
    step_game(a, 3)


@test()
def data_goes_from_one_to_another(srv: Server):
    """`from` an entity, a block, a storage into another, across dimensions: a storage is the server's one, whose data an entity's is comes
    with it, and what a line reads where it is typed goes with the line to where it is about somebody."""
    a = wet_start(srv)
    x, y, z = SPAWN
    run_command(a, "setblock 8 -60 10 oak_sign")
    run_command(a, "summon pig 10.5 -60 10.5 {NoAI:1b,Tags:[here],CustomName:'Ham'}")
    reaches(a, "execute in minecraft:the_nether run summon pig 8.5 70 9.5 {NoAI:1b,NoGravity:1b,Tags:[there],data:{far:1}}")
    a.mark_chat_read()

    def ok(line: str) -> dict:
        (said,) = reaches(a, "data " + line)
        a.mark_chat_read()
        assert said.get("translate", "").startswith("commands.data."), (line, said)
        return said

    ok("modify storage a:b name set from entity @e[tag=here,limit=1] CustomName")
    assert _data_storage(a, "a:b") == '{name: "Ham"}'
    ok("modify storage a:b far set from entity @e[tag=there,limit=1] data")
    assert shown(ok("get storage a:b far")["with"][-1]) == "{far: 1}"
    ok("modify entity @e[tag=here,limit=1] data set from entity @e[tag=there,limit=1] data")
    ok("modify entity @e[tag=there,limit=1] data.sign set from block 8 -60 10 id")
    ok("modify entity @e[tag=there,limit=1] data.name set string entity @e[tag=here,limit=1] CustomName 1")
    assert shown(ok("get entity @e[tag=there,limit=1] data")["with"][-1]) == '{far: 1, sign: "minecraft:sign", name: "am"}'
    assert shown(ok("get entity @e[tag=here,limit=1] data")["with"][-1]) == "{far: 1}"
    (said,) = reaches(a, "data modify entity @e[tag=there,limit=1] data.x set from block 8 -60 12 id")
    assert said == failure(tr("commands.data.block.invalid")), said
    a.mark_chat_read()
    (said,) = reaches(a, "execute in minecraft:the_nether run data get storage a:b name")
    assert said == tr("commands.data.storage.query", "a:b", said["with"][1]) and shown(said["with"][1]) == '"Ham"', said


@test()
def data_shows_in_a_text(srv: Server):
    """NbtContents and SelectorContents, where a text is resolved: as a tag in colours, plain, or read as a text of its own; several with what
    stands between them; of an entity, a block, a storage - and nothing of what is not there. On a sign, too, that a level has."""
    a = wet_start(srv)
    _data_changed(a, "merge storage a:b {n:5,s:'x',list:[1,2],text:{text:'T',color:'red'},texts:['p',{text:'q'},7],me:{nbt:'n',storage:'a:b'}}")

    def tells(text: str):
        said = run_command(a, "tellraw @s " + text)["said"]
        assert len(said) == 1, (text, said)
        return said[0]

    assert tells("{nbt:'n',storage:'a:b'}") == {"text": "", "extra": [{"text": "5", "color": "gold"}]}
    assert tells("{nbt:'n',storage:'a:b',plain:true}") == {"text": "", "extra": ["5"]}
    assert shown(tells("{nbt:'list[]',storage:'a:b'}")) == "1, 2" and shown(tells("{nbt:'list[]',storage:'a:b',separator:'+'}")) == "1+2"
    assert tells("{nbt:'text',storage:'a:b',interpret:true}") == {"text": "T", "color": "red"}
    assert tells("{nbt:'text',storage:'a:b',interpret:true,color:'blue'}") == {"text": "T", "color": "blue"}
    assert tells("{nbt:'texts[]',storage:'a:b',interpret:true}") == {"text": "p", "extra": [", ", "q"]}      # (7 is no text)
    assert shown(tells("{nbt:'me',storage:'a:b',interpret:true}")) == "5"
    assert tells("{nbt:'nope',storage:'a:b'}") == "" and tells("{nbt:'n',storage:'no:body'}") == "" and tells("{nbt:'n',block:'8 -60 12'}") == ""
    assert shown(tells("{nbt:'Health',entity:'@s'}")) == "20.0f" and shown(tells("{nbt:'x',block:'8 -60 10'}")) == ""
    run_command(a, "setblock 8 -60 10 chest")
    assert shown(tells("{nbt:'x',block:'8 -60 10'}")) == "8"
    assert tells("{selector:'@s'}") == player_name("Alice")
    run_command(a, "summon armor_stand 10 -60 10")
    both = tells("{selector:'@e',separator:'/'}")
    assert both["text"] == "" and both["extra"][1] == "/" and len(both["extra"]) == 3, both
    assert tells("{selector:'@e[type=pig]'}") == ""
    # One that shows itself ends.
    _data_changed(a, "modify storage a:b loop set value {nbt:'loop',storage:'a:b',interpret:true}")
    tells("{nbt:'loop',storage:'a:b',interpret:true}")
    # A name of a stack is resolved by nobody, and is told as it is written; a sign's text is, as it is written into the level.
    run_command(a, "setblock 10 -60 12 oak_sign{allow_op_features:1b,front_text:{messages:[{nbt:'n',storage:'a:b',plain:1b},'','','']}}")
    settle(a)
    assert a.block_entity_data[-1][2]["front_text"]["messages"][0] == {"text": "", "extra": ["5"]}, a.block_entity_data[-1]
    # Who may use no selector is shown none: ComponentUtils.resolve throws, and the book stays as it was written.
    for wrong in ("{selector:'@x'}", "{nbt:'a..b',storage:'a:b'}", "{nbt:'a',storage:'a:b',plain:1b,interpret:1b}"):
        said = run_command(a, "tellraw @s " + wrong)["said"]
        assert said[0]["color"] == "red" and said[0]["extra"][0]["translate"] == "argument.component.invalid", (wrong, said)


@test()
def data_unties_a_mob_and_touches_nobody_else(srv: Server):
    """A lead that a tag takes away takes the knot with it, and rows move: the mob that was the last row is written where it is by then, and
    the player in the first seat keeps what it has."""
    a = wet_start(srv)
    x, y, z = SPAWN
    fence = (int(x) + 3, int(y), int(z) + 2)
    run_command(a, "tag Alice add mine")
    run_command(a, f"setblock {fence[0]} {fence[1]} {fence[2]} oak_fence")
    run_command(a, f'summon item {x + 1} {y} {z + 1} {{Item:{{id:"stone"}},PickupDelay:32767}}')
    run_command(a, f'summon cow {x + 3} {y} {z} {{{NO_SPEED},Tags:[it],CustomName:"Tied",Health:7f,leash:[I;{fence[0]},{fence[1]},{fence[2]}]}}')
    step_game(a, 2)
    (cow,) = of_type(a, "kCow").values()
    assert len(of_type(a, "kLeashKnot")) == 1, a.entities
    run_command(a, "kill @e[type=item]")                                 # (the knot is in its row now, and the cow is the last)
    step_game(a, 1)
    it = "entity @e[tag=it,limit=1]"
    _data_changed(a, f"remove {it} leash")
    settle(a)
    assert not of_type(a, "kLeashKnot"), of_type(a, "kLeashKnot")
    assert _data_shows(a, "entity Alice", "Tags") == '["mine"]' and _data_shows(a, "entity Alice", "Health") == "20.0f"
    assert _data(a, "get entity Alice CustomName") == failure(tr("arguments.nbtpath.nothing_found", "CustomName"))
    assert (_data_shows(a, it, "Tags"), _data_shows(a, it, "CustomName"), _data_shows(a, it, "Health")) == ('["it"]', '"Tied"', "7.0f")
    step_game(a, 2)
    assert cow.id in a.entities and cow.data[mc.DATA["kHealth"]][1] == 7.0, cow.data


@test()
def data_makes_grown_and_moves_out_of_the_wall(srv: Server):
    """Entity.refreshDimensions of one that has had ticks: fudgePositionAfterSizeChange - who is made grown beside a wall stands beside it."""
    a = wet_start(srv)
    x, y, z = SPAWN
    wall = int(x) + 5
    run_command(a, f"fill {wall} {int(y)} {int(z) - 6} {wall} {int(y) + 3} {int(z) + 6} stone")
    for kind, young, grown, width in (("cow", "Age:-5000", "{Age:0}", 0.9), ("zombie", "IsBaby:1b", "{IsBaby:0b}", 0.6),
                                      ("zoglin", "IsBaby:1b", "{IsBaby:0b}", 1.3964844), ("piglin", "IsBaby:1b,IsImmuneToZombification:1b", "{IsBaby:0b}", 0.6)):
        # (No further into it than it is moved: by half of what it has grown, each way - a young zombie is a tenth of a block less wide.)
        run_command(a, f"summon {kind} {wall - width / 2 + 0.04} {y} {z} {{NoAI:1b,{young},Tags:[it]}}")
        step_game(a, 2)
        it = "entity @e[tag=it,limit=1]"
        _data_changed(a, f"merge {it} {grown}")
        at = float(_data_shows(a, it, "Pos[0]").rstrip("d"))
        assert wall - 2 < at and at + width / 2 <= wall + 1e-6, (kind, at)
        run_command(a, "kill @e[tag=it]")
        step_game(a, 25)
        run_command(a, "kill @e[type=item]")


@test()
def data_leaves_what_no_tag_says(srv: Server):
    """What a load does not touch: whom a cloud has reached, and who is seen of an effect that is gone (LivingEntity.effectsDirty is set by
    the effects a tag has, not by those it has not). An arrow is of whom its tag says from then on; a frame's stack is heard."""
    a = wet_start(srv)
    x, y, z = SPAWN
    it = "entity @e[tag=it,limit=1]"
    run_command(a, f'summon pig {x + 2} {y} {z} {{NoAI:1b,Tags:[it],active_effects:[{{id:"minecraft:invisibility",duration:10000}}]}}')
    step_game(a, 2)
    (pig,) = of_type(a, "kPig").values()
    flags = lambda: pig.data.get(mc.DATA["kSharedFlags"], (0, 0))[1] & 0x60                                                      # noqa: E731
    assert flags() == 0x20, pig.data
    _data_changed(a, f"remove {it} active_effects")
    step_game(a, 2)
    assert flags() == 0x20, pig.data
    _data_changed(a, f'merge {it} {{active_effects:[{{id:"minecraft:glowing",duration:10000}}]}}')
    step_game(a, 2)
    assert flags() == 0x40, pig.data
    run_command(a, "kill @e[tag=it]")
    step_game(a, 25)

    # A cloud reaches whoever is in it once in two hundred ticks, whatever a command makes of it meanwhile.
    run_command(a, f"summon cow {x + 2} {y} {z} {{NoAI:1b,Tags:[it]}}")
    run_command(a, f'summon area_effect_cloud {x + 2} {y} {z} {{Tags:[cloud],Radius:3f,WaitTime:0,Duration:10000,ReapplicationDelay:200,potion_contents:{{potion:"minecraft:harming"}}}}')
    step_game(a, 6)
    hurt = _data_shows(a, it, "Health")
    assert hurt != "10.0f", hurt
    for n in range(8):
        _data_changed(a, f"merge entity @e[tag=cloud,limit=1] {{Radius:{3 + (n + 1) % 2 / 2}f}}")
        step_game(a, 4)
    assert _data_shows(a, it, "Health") == hurt
    run_command(a, "kill @e[type=!player]")
    step_game(a, 25)

    # Whose an arrow is: known of one, and said to be another's.
    run_command(a, f"summon cow {x + 2} {y} {z} {{NoAI:1b,Tags:[it]}}")
    run_command(a, f"summon pig {x + 5} {y} {z} {{NoAI:1b,UUID:[I;1,2,3,4]}}")
    run_command(a, f"summon pig {x + 5} {y} {z + 2} {{NoAI:1b,UUID:[I;5,6,7,8]}}")
    run_command(a, f"summon arrow {x + 2} {y + 4} {z} {{NoGravity:1b,Owner:[I;1,2,3,4],Motion:[0d,-0.6d,0d]}}")
    step_game(a, 1)
    _data_changed(a, "modify entity @e[type=arrow,limit=1] Owner set value [I;5,6,7,8]")
    step_game(a, 8)
    assert _data_shows(a, it, "last_hurt_by_mob") == "[I; 5, 6, 7, 8]"

    run_command(a, f"fill {int(x) + 1} {int(y)} {int(z) + 4} {int(x) + 4} {int(y) + 3} {int(z) + 4} stone")
    run_command(a, f'summon item_frame {int(x) + 2} {int(y) + 1} {int(z) + 3} {{Facing:2b,Item:{{id:"stone"}},Tags:[frame]}}')
    step_game(a, 1)
    since = len(a.sounds)
    _data_changed(a, 'merge entity @e[tag=frame,limit=1] {Item:{id:"dirt"}}')
    settle(a)
    assert [s[0] for s in a.sounds[since:]] == [mc.SOUND["kEntityItemFrameAddItem"]], a.sounds[since:]


@test()
def data_counts_what_is_too_large_to_show(srv: Server):
    """`/data get` of a list that no message shows has succeeded, and says so in words of ours; a text that asks for more than one text may
    cost shows nothing from there on - and the server goes on."""
    a = wet_start(srv)
    _data_changed(a, "merge storage a:b {n:5,l:[{s:1}],few:[1,2]}")
    for _ in range(15):
        _data_changed(a, "modify storage a:b l append from storage a:b l[]")
    said = _data(a, "get storage a:b l")
    assert said["translate"] == "commands.data.storage.query" and shown(said["with"][1]) == "(more than one message shows)", said
    assert _data(a, "get storage a:b l[-1].s 2")["with"][-1] == 2
    # The whole list is looked through for what is not in it, again and again.
    looks = "{nbt:'l[{s:9}]',storage:'a:b'}"
    want = "{nbt:'n',storage:'a:b'}"
    for times, last in ((2, "5"), (60, "")):
        (told,) = run_command(a, "tellraw @s [''," + ",".join([looks] * times + [want]) + "]")["said"]
        assert shown(told) == last, (times, told)
    assert shown(run_command(a, f"tellraw @s ['',{want}]")["said"][0]) == "5"      # (the next text has its own)


@test()
def data_changes_who_rides_and_who_thinks(srv: Server):
    """One that is ridden, the one that rides, and a villager at its day: a load leaves who sits on whom, puts the rider where its vehicle is
    with the next tick, and a mind goes on from what the tag says."""
    a = wet_start(srv)
    x, y, z = SPAWN
    run_command(a, f"summon pig {x + 2} {y} {z} {{{NO_SPEED},Tags:[it],Passengers:[{{id:chicken,NoAI:1b,Tags:[up]}}]}}")
    step_game(a, 2)
    it, up = "entity @e[tag=it,limit=1]", "entity @e[tag=up,limit=1]"
    _data_changed(a, f"merge {it} {{CustomName:'Below'}}")
    _data_changed(a, f"merge {up} {{CustomName:'Above',Health:2f}}")
    _data_changed(a, f"merge {it} {{Pos:[{x + 5}d,{y}d,{z}d]}}")
    step_game(a, 2)
    assert _data_shows(a, it, "Passengers[0].CustomName") == '"Above"' and _data_shows(a, up, "Health") == "2.0f"
    assert _data_shows(a, up, "Pos[0]") == f"{x + 5}d", _data_shows(a, up, "Pos[0]")
    run_command(a, "kill @e[type=!player]")
    step_game(a, 25)
    run_command(a, f'summon villager {x + 2} {y} {z} {{Tags:[it],VillagerData:{{type:"minecraft:plains",profession:"minecraft:farmer",level:2}}}}')
    step_game(a, 30)
    for n in range(4):
        _data_changed(a, f"merge {it} {{CustomName:'Farmer {n}'}}")
        step_game(a, 10)
    (villager,) = of_type(a, "kVillager").values()
    assert villager.data[mc.DATA["kCustomName"]][1] == "Farmer 3", villager.data
    assert _data_shows(a, it, "VillagerData.level") == "2" and _data_shows(a, it, "VillagerData.profession") == '"minecraft:farmer"'


@test()
def data_computes_what_it_puts(srv: Server):
    """`modify ... compute`: what /compute works out, as an int or a float - nought where that says there is no such number -, of nothing, a
    block, somebody; put in each of the five ways; and worked out where the line is typed for one that is in another dimension. (A number is
    written "+7": "7" is a name, ResourceOrIdArgument reads an identifier first - and there is none of that name.)"""
    a = wet_start(srv)
    x, y, z = (int(v) for v in SPAWN)
    it = "storage a:b"

    def computed(of: str, how: str = "set", path: str = "n") -> str:
        _data_changed(a, f"modify {it} {path} {how} compute {of}")
        return _data_shows(a, it, path)

    assert computed("default integer {type:add,inputs:[1,2,{type:mul,inputs:[3,4]}]}") == "15"
    assert computed("default float +2.5") == "2.5f"
    # getInt, getFloat: "catch (ArithmeticException) { return 0; }", and what is not finite is nought, too.
    assert computed("default integer {type:div,left:1,right:0}") == "0"
    assert computed("default float {type:div,left:1,right:0}") == "0.0f"
    _data_refused(a, f"modify {it} n set compute default float +0", UNCHANGED)
    _data_misread(a, f"modify {it} n set compute default integer 7", "argument.resource_or_id.no_such_element", "minecraft:7", "minecraft:context_int_provider")
    # Each way of putting it.
    assert computed("default integer +1", "append", "l") == "[1]"
    assert computed("default integer +3", "append", "l") == "[1, 3]"
    assert computed("default integer +0", "prepend", "l") == "[0, 1, 3]"
    assert computed("default integer +2", "insert 2", "l") == "[0, 1, 2, 3]"
    _data_refused(a, f"modify {it} l merge compute default integer +7", "commands.data.modify.expected_object", "7")
    # Of a block - whatever kind of target the line has -, of somebody, by a name.
    run_command(a, f"setblock {x + 2} {y} {z} oak_log")
    log = "{type:conditional,condition:{type:match_block,blocks:'#logs'},on_true:1,on_false:2}"
    assert computed(f"block {x + 2} {y} {z} integer {log}") == "1"
    assert computed(f"block {x + 3} {y} {z} integer {log}") == "2"
    _data_refused(a, f"modify {it} n set compute block 1000000 64 0 integer +1", "argument.pos.unloaded")
    run_command(a, "scoreboard objectives add coins dummy")
    run_command(a, "scoreboard players set @s coins 12")
    run_command(a, f"summon cow {x + 4} {y} {z} {{NoAI:1b,Tags:[c]}}")
    run_command(a, "scoreboard players set @e[tag=c] coins 5")
    assert computed("default integer {type:score,target:this,score:coins}") == "12"
    assert computed("entity @e[tag=c,limit=1] integer {type:score,target:target_entity,score:coins}") == "5"
    _data_changed(a, "modify entity @e[tag=c,limit=1] data.coins set compute default integer {type:score,target:this,score:coins}")
    assert _data_shows(a, "entity @e[tag=c,limit=1]", "data") == "{coins: 12}"
    _data_refused(a, f"modify {it} n set compute entity @e[tag=nobody,limit=1] integer +1", "argument.entity.notfound.entity")
    said = run_command(a, "compute default integer brewing/uses_default")["said"][0]
    assert computed("default integer brewing/uses_default") == str(said["with"][1]), said
    # Another dimension's: the number is of here.
    reaches(a, "execute in minecraft:the_nether run summon pig 8.5 70 9.5 {NoAI:1b,NoGravity:1b,Tags:[there]}")
    a.mark_chat_read()
    (said,) = reaches(a, "data modify entity @e[tag=there,limit=1] data.coins set compute entity @e[tag=c,limit=1] integer {type:score,target:target_entity,score:coins}")
    assert said["translate"] == "commands.data.entity.modified", said
    a.mark_chat_read()
    (said,) = reaches(a, "data get entity @e[tag=there,limit=1] data.coins")
    assert shown(said["with"][-1]) == "5", said
