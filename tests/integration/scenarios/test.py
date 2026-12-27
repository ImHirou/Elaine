# SPDX-License-Identifier: GPL-3.0-or-later
# Structure templates in and out of the world, the blocks that do it - the structure block, the jigsaw, the test instance block -
# and what their screens send (server/structures.hpp, server/templates.hpp, server/tests/instance.hpp). What each answers is held to
# a vanilla server by tools/vanilla/record_steps/test.py.
import gzip
import random

SAVE, LOAD, CORNER, DATA = range(4)              # StructureMode
UPDATE, SAVE_AREA, LOAD_AREA, SCAN_AREA = range(4)   # StructureBlockEntity.UpdateType
IGNORES, SHOWS_AIR, SHOWS_BOX, STRICT = 1, 2, 4, 8


def _test_start(srv: Server) -> Client:
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    return a


def _screen(c: Client, pos: tuple, update: int, mode: int, name: str, offset: tuple = (0, 1, 0), size: tuple = (0, 0, 0), mirror: int = 0,
            rotation: int = 0, integrity: float = 1.0, seed: int = 0, flags: int = SHOWS_BOX, word: bool = True) -> tuple:
    """What a structure block's screen sends (ServerboundSetStructureBlockPacket): what is said of it - waited for, if `word` - and the
    blocks that changed. (A structure that is saved is said to be when it is on the disk.)"""
    blocks, mark = {}, len(c.chat)
    c.send("set_structure_block", mc.pack_block_pos(*pos) + varint(update) + varint(mode) + mc.mc_str(name) + struct.pack(">6b", *offset, *size) +
           varint(mirror) + varint(rotation) + mc.mc_str("") + struct.pack(">f", integrity) + varint(seed) + bytes([flags]))
    blocks.update(collect(c))
    if word:
        let(c, lambda: len(c.chat) > mark, blocks=blocks)
    said = c.said(mark)
    c.mark_chat_read()
    return said, blocks


def _template(path: str) -> dict:
    with open(path, "rb") as f:
        raw = gzip.decompress(f.read())
    assert raw[:3] == b"\x0a\x00\x00", raw[:8]    # a compound under the empty name
    r = mc.Reader(raw[:1] + raw[3:])
    tag = r.nbt()
    r.done()
    return tag


def _write_template(srv: Server, space: str, name: str, tag: dict) -> None:
    path = os.path.join(srv.world, "generated", space, "structure", name + ".nbt")
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(gzip.compress(b"\x0a\x00\x00" + mc.nbt(tag)[1:]))


def _test_entries(said: str) -> list:
    """The entries of a compound without another in it, as `/data get` says it: sorted, for their order is a HashMap's."""
    assert said[0] == "{" and said[-1] == "}", said
    return sorted(re.split(r", (?=\w+: )", said[1:-1]))


def _test_behind_a_reload(c: Client, line: str) -> dict:
    """`/reload`, which answers at once, and a line behind it, which waits until the packs are read: what that one says."""
    mark = len(c.chat)
    for typed in ("reload", line):
        c.send("chat_command", mc.mc_str(typed))
    let(c, lambda: len(c.said(mark)) >= 2)
    collect(c)
    said = c.said(mark)
    c.mark_chat_read()
    assert len(said) == 2 and said[0] == tr("commands.reload.success"), said
    return said[1]


def _of(srv: Server, who: str, path: str) -> str:
    """`data get entity`, on the console: what it answers, behind the colon."""
    since = len(srv.read_log())
    srv.console(f"data get entity {who} {path}")
    head = " has the following entity data: "
    return srv.wait_log(head, since=since)[since:].split(head, 1)[1].splitlines()[0]


@test()
def test_a_structure_is_saved_and_loaded_turned_round(srv: Server):
    """A structure block saves what lies before it - blocks, what a chest holds, who stands there - into the world's own folder, in
    vanilla's file; another shows how large it is, then sets it down a quarter turned: every block, the way it faces, the chest's
    diamonds, the frame on its wall and the armor stand."""
    a = _test_start(srv)
    B = mc.BLOCK
    STAIRS, CHEST = B["kOakStairs"], B["kChest"]   # (both face north; a way on is twenty states of the one, six of the other)
    for line in ("fill 10 -60 10 12 -60 11 stone", "setblock 10 -59 10 oak_stairs[facing=east]",
                 'setblock 11 -59 10 chest{Items:[{Slot:3b,id:"minecraft:diamond",count:5}]}', "setblock 12 -59 10 torch",
                 "setblock 10 -59 11 structure_void", "setblock 12 -59 11 stone",
                 'summon item_frame 11 -59 11 {Facing:4b,Item:{id:"minecraft:apple",count:1}}',
                 'summon armor_stand 10.25 -59 11.5 {Rotation:[90f,0f],Tags:["guard"]}',
                 "setblock 10 -60 8 structure_block[mode=save]", "setblock 10 -50 10 structure_block"):
        srv.console(line)
    srv.typed()
    collect(a)
    path = os.path.join(srv.world, "generated", "minecraft", "structure", "a", "house.nbt")
    said, _ = _screen(a, (10, -60, 8), SAVE_AREA, SAVE, "a/house", (0, 0, 2), (3, 2, 2))
    assert said == [tr("structure_block.save_success", "minecraft:a/house")], said

    tag = _template(path)
    assert list(tag) == ["size", "entities", "blocks", "palette", "DataVersion"], list(tag)    # (as a HashMap has them)
    assert tag["size"] == [3, 2, 2] and tag["DataVersion"] == mc.META["world_version"]
    # Whole blocks, then the rest, then what carries a tag; from below, by x, by z. No structure void.
    assert [b["pos"] for b in tag["blocks"]] == [
        [0, 0, 0], [0, 0, 1], [1, 0, 0], [1, 0, 1], [2, 0, 0], [2, 0, 1], [2, 1, 1], [0, 1, 0], [1, 1, 1], [2, 1, 0], [1, 1, 0]], tag["blocks"]
    of = lambda b: tag["palette"][b["state"]]
    assert of(tag["blocks"][0]) == {"id": "minecraft:stone"} and of(tag["blocks"][8]) == {"id": "minecraft:air"}
    assert of(tag["blocks"][7]) == {"id": "minecraft:oak_stairs", "properties": {"facing": "east", "half": "bottom", "shape": "straight", "waterlogged": "false"}}
    assert [i for i, b in enumerate(tag["blocks"]) if "nbt" in b] == [10]
    assert tag["blocks"][10]["nbt"] == {"id": "minecraft:chest", "components": {},
                                        "Items": [{"Slot": mc.Byte(3), "id": "minecraft:diamond", "count": 5}]}, tag["blocks"][10]
    who = {e["nbt"]["id"]: e for e in tag["entities"]}
    assert set(who) == {"minecraft:item_frame", "minecraft:armor_stand"}, who
    assert who["minecraft:armor_stand"]["pos"] == [0.25, 1.0, 1.5] and who["minecraft:armor_stand"]["blockPos"] == [0, 1, 1]
    assert who["minecraft:item_frame"]["blockPos"] == [1, 1, 1]

    # The first press only says how large it is; the second sets it down.
    turned = dict(offset=(0, 1, 0), rotation=1)
    said, blocks = _screen(a, (10, -50, 10), LOAD_AREA, LOAD, "a/house", **turned)
    assert said == [tr("structure_block.load_prepare", "minecraft:a/house")] and not {p for p in blocks if p != (10, -50, 10)}, (said, blocks)
    assert [block_data(srv, (10, -50, 10), "size" + c) for c in "XYZ"] == ["3", "2", "2"]
    said, blocks = _screen(a, (10, -50, 10), LOAD_AREA, LOAD, "a/house", size=(3, 2, 2), **turned)
    assert said == [tr("structure_block.load_success", "minecraft:a/house")], said
    # A quarter turn to the right about its corner: from (x, z) to (-z, x), and who faced east faces south.
    stone = {(10 - z, -49, 10 + x): B["kStone"] for x in range(3) for z in range(2)}
    assert {p: s for p, s in blocks.items() if p[1] >= -49} == {
        **stone, (9, -48, 12): B["kStone"], (10, -48, 10): STAIRS + 20, (10, -48, 11): CHEST + 18, (10, -48, 12): B["kTorch"]}, blocks
    assert _test_entries(block_data(srv, (10, -48, 11), "Items[0]")) == ["Slot: 3b", "count: 5", 'id: "minecraft:diamond"']
    assert _of(srv, "@e[type=item_frame,x=9,y=-48,z=11,dx=0,dy=0,dz=0,limit=1]", "Facing") == "2b"
    assert _of(srv, "@e[type=item_frame,x=9,y=-48,z=11,dx=0,dy=0,dz=0,limit=1]", "Item.id") == '"minecraft:apple"'
    guard = "@e[tag=guard,x=9,y=-49,z=10,dx=1,dy=2,dz=1,limit=1]"
    assert _of(srv, guard, "Pos") == "[9.5d, -48.0d, 10.25d]"
    assert _of(srv, guard, "Rotation[0]") in ("180.0f", "-180.0f")
    # Whoever was there before is there still, and is another.
    assert _of(srv, "@e[tag=guard,x=10,y=-59,z=11,dx=0,dy=1,dz=0,limit=1]", "UUID") != _of(srv, guard, "UUID")

    # Who rode on another is not made again, and the one it rode on is (EntityType.create reads one entity).
    srv.console('summon pig 20.5 -60 20.5 {NoAI:1b,Tags:["mount"],Passengers:[{id:"minecraft:chicken",NoAI:1b,Tags:["rider"]}]}')
    srv.typed()
    collect(a)
    said, _ = _screen(a, (10, -60, 8), SAVE_AREA, SAVE, "a/pair", (9, 0, 11), (3, 3, 3))
    assert said == [tr("structure_block.save_success", "minecraft:a/pair")], said
    pair = _template(os.path.join(os.path.dirname(path), "pair.nbt"))["entities"]
    assert sorted(e["nbt"].get("id", "nobody") for e in pair) == ["minecraft:pig", "nobody"], pair
    assert _screen(a, (10, -50, 10), LOAD_AREA, LOAD, "a/pair", offset=(0, 5, 0), size=(3, 3, 3))[0] == [
        tr("structure_block.load_success", "minecraft:a/pair")]
    assert _of(srv, "@e[tag=mount,x=10,y=-46,z=10,dx=3,dy=4,dz=3,limit=1]", "Tags") == '["mount"]'
    assert said_one(a, "kill @e[tag=rider,x=10,y=-46,z=10,dx=3,dy=4,dz=3]") == failure(tr("argument.entity.notfound.entity"))
    assert said_one(a, "kill @e[tag=mount]") == tr("commands.kill.success.multiple", 2)

    # Without its entities, mirrored, and as good as none of it.
    said, blocks = _screen(a, (10, -50, 10), LOAD_AREA, LOAD, "a/house", offset=(0, 10, 0), size=(3, 2, 2), mirror=2, flags=IGNORES)
    assert blocks[(10, -39, 10)] == STAIRS + 40 and blocks[(9, -39, 10)] == CHEST and (8, -39, 11) in blocks, blocks
    assert said_one(a, "kill @e[tag=guard,x=0,y=-41,z=0,dx=20,dy=5,dz=20]") == failure(tr("argument.entity.notfound.entity"))
    said, blocks = _screen(a, (10, -50, 10), LOAD_AREA, LOAD, "a/house", offset=(0, 20, 0), size=(3, 2, 2), integrity=0.0, seed=5, flags=IGNORES)
    assert said == [tr("structure_block.load_success", "minecraft:a/house")] and not {p for p in blocks if p[1] >= -31}, blocks


@test()
def test_a_signal_works_a_structure_block(srv: Server):
    """A signal has a structure block do what its mode is: it saves - in memory, and no file is made -, loads, whatever size it was
    thought to be, and forgets; and what was forgotten and is in no file is not there."""
    a = _test_start(srv)
    B = mc.BLOCK

    def signal(pos: tuple, state: str, tag: str) -> dict:
        srv.console(f"setblock {pos[0]} {pos[1]} {pos[2]} structure_block[mode={state}]{tag}")
        srv.typed()
        collect(a)
        return run_command(a, f"setblock {pos[0] + 1} {pos[1]} {pos[2]} redstone_block", ticks=5)["blocks"]
    srv.console("setblock 4 -60 6 gold_block")
    signal((4, -60, 4), "save", '{mode:"SAVE",name:"nugget",posX:0,posY:0,posZ:2,sizeX:1,sizeY:1,sizeZ:1}')
    assert block_data(srv, (4, -60, 4), "powered") == "1b"
    assert not os.path.exists(os.path.join(srv.world, "generated")), "a signal saves to the disk"
    got = signal((8, -60, 4), "load", '{mode:"LOAD",name:"nugget",posX:0,posY:0,posZ:2}')
    assert got.get((8, -60, 6)) == B["kGoldBlock"], got
    assert block_data(srv, (8, -60, 4), "sizeX") == "1"
    # (A block that is powered already does it no second time: the signal has to go first.)
    run_command(a, "setblock 8 -60 6 air")
    assert (8, -60, 6) not in run_command(a, "setblock 7 -60 4 redstone_block", ticks=5)["blocks"]
    signal((12, -60, 4), "corner", '{mode:"CORNER",name:"nugget"}')
    got = signal((4, -60, 10), "load", '{mode:"LOAD",name:"nugget",posX:0,posY:0,posZ:2}')
    assert (4, -60, 12) not in got, got
    # One in data mode does nothing, and nothing is there to load by a name that is none.
    signal((8, -60, 10), "data", '{mode:"DATA",name:"nugget"}')
    signal((12, -60, 10), "load", '{mode:"LOAD",name:""}')


def _write_pack(srv: Server, structures: dict) -> None:
    """The pack `built`, which holds these templates."""
    _packs_write(srv.world, "built", {})
    for name, tag in structures.items():
        space, path = name.split(":")
        at = os.path.join(srv.world, "datapacks", "built", "data", space, "structure", path + ".nbt")
        os.makedirs(os.path.dirname(at), exist_ok=True)
        with open(at, "wb") as f:
            f.write(gzip.compress(b"\x0a\x00\x00" + mc.nbt(tag)[1:]))


@test()
def test_a_structure_of_a_pack_is_brought_up_to_this_version(srv: Server):
    """A pack's structure as 1.20.1 wrote it: its blocks by their names of today, its chest with its stack, its sign with its text. A pack
    has the jar's place where it has one of the jar's names; what was read stays until the packs are read anew."""
    a = _test_start(srv)
    B = mc.BLOCK
    line = lambda text: json.dumps({"text": text})
    side = lambda *texts: {"messages": [line(t) for t in (*texts, "", "", "", "")][:4], "color": "black", "has_glowing_text": mc.Byte(0)}
    hut = {
        "DataVersion": 3465, "size": [3, 1, 1], "entities": [],
        "palette": [{"Name": "minecraft:chest", "Properties": {"facing": "east", "type": "single", "waterlogged": "false"}},
                    {"Name": "minecraft:oak_sign", "Properties": {"rotation": "3", "waterlogged": "false"}}, {"Name": "minecraft:grass"}],
        "blocks": [{"pos": [2, 0, 0], "state": 2},
                   {"pos": [0, 0, 0], "state": 0, "nbt": {"id": "minecraft:chest", "Items": [
                       {"Slot": mc.Byte(4), "id": "minecraft:diamond_sword", "Count": mc.Byte(1), "tag": {"Damage": 7}}]}},
                   {"pos": [1, 0, 0], "state": 1, "nbt": {"id": "minecraft:sign", "is_waxed": mc.Byte(0), "front_text": side("Old", "times"),
                                                         "back_text": side()}}]}
    of_one = lambda name: {"DataVersion": mc.META["world_version"], "size": [1, 1, 1], "entities": [], "palette": [{"id": name}],
                           "blocks": [{"pos": [0, 0, 0], "state": 0}]}
    assert said_one(a, "place template built:hut 8 -60 8") == failure(tr("commands.place.template.invalid", "built:hut"))
    _write_pack(srv, {"built:hut": hut, "minecraft:igloo/top": of_one("minecraft:gold_block")})
    assert _test_behind_a_reload(a, "place template built:hut 8 -60 8") == tr("commands.place.template.success", "built:hut", 8, -60, 8)
    assert said_one(a, "execute if block 8 -60 8 chest[facing=east]") == tr("commands.execute.conditional.pass")
    assert said_one(a, "execute if block 9 -60 8 oak_sign[rotation=3]") == tr("commands.execute.conditional.pass")
    assert said_one(a, "execute if block 10 -60 8 short_grass") == tr("commands.execute.conditional.pass")
    stack = block_data(srv, (8, -60, 8), "Items[0]")
    assert '"minecraft:diamond_sword"' in stack and 'Slot: 4b' in stack and '"minecraft:damage": 7' in stack and "count: 1" in stack, stack
    assert block_data(srv, (9, -60, 8), "front_text.messages") == '["Old", "times", "", ""]'
    log = srv.read_log()
    assert "does not read yet" not in log and "is not understood" not in log, log
    # In the place of the jar's.
    got = run_command(a, "place template igloo/top 8 -60 4")
    assert got["said"] == [tr("commands.place.template.success", "minecraft:igloo/top", 8, -60, 4)] and got["blocks"] == {(8, -60, 4): B["kGoldBlock"]}
    # What was read is in memory until the packs are read anew; what an older one says that nobody understands is in the log, once.
    _write_pack(srv, {"built:hut": of_one("minecraft:iron_block"), "built:odd": {
        "DataVersion": 3465, "size": [1, 1, 1], "palette": [{"Name": "minecraft:stone"}], "blocks": [{"pos": [0, 0, 0], "state": 0}],
        "entities": [{"pos": [0.5, 1.0, 0.5], "blockPos": [0, 1, 0], "nbt": {"id": f"other:{who}"}} for who in ("one", "two")]}})
    assert said_one(a, "place template built:odd 12 -60 8") == failure(tr("commands.place.template.invalid", "built:odd"))
    run_command(a, "place template built:hut 8 -60 6")
    assert said_one(a, "execute if block 8 -60 6 chest") == tr("commands.execute.conditional.pass")
    _test_behind_a_reload(a, "place template built:hut 12 -60 6")
    assert run_command(a, "place template built:hut 8 -60 6")["blocks"] == {(8, -60, 6): B["kIronBlock"]}
    assert run_command(a, "place template built:odd 12 -60 8")["blocks"] == {(12, -60, 8): B["kStone"]}
    said = [entry for entry in srv.read_log().splitlines() if "is not understood" in entry]
    assert len(said) == 1 and "the data pack file/built" in said[0] and '"other:one"' in said[0], said


@test()
def test_a_large_structure_is_read_ahead_of_its_line(srv: Server):
    """A structure of a large file is read by a worker, and the line that places it waits for that, with what is typed behind it: a block
    that is set in the middle of it stands there in the end. A function's line reads it where it stands, and the next finds it placed."""
    a = _test_start(srv)
    side, high = 24, 6
    names = [f"minecraft:{color}_{kind}" for color in ("white", "red", "blue", "lime", "black", "cyan", "pink", "gray")
             for kind in ("concrete", "wool", "terracotta", "stained_glass")]
    dice = random.Random(26)
    blocks = [{"pos": [x, y, z], "state": dice.randrange(len(names))} for y in range(high) for x in range(side) for z in range(side)]
    tag = {"DataVersion": mc.META["world_version"], "size": [side, high, side], "entities": [], "palette": [{"id": n} for n in names],
           "blocks": blocks}
    for name in ("big", "bigger"):
        _write_template(srv, "minecraft", name, tag)
        assert os.path.getsize(os.path.join(srv.world, "generated", "minecraft", "structure", name + ".nbt")) > 4096
    middle = 3 * side * side + 5 * side + 5
    _packs_write(srv.world, "p", {"p/function/lay.mcfunction": [
        "place template bigger 0 -50 0", f"execute if block 5 -47 5 {names[blocks[middle]['state']]} run setblock 5 -47 5 gold_block"]})
    _test_behind_a_reload(a, "place template p:none 0 -60 0")
    mark = len(a.chat)
    for line in ("place template big 0 -60 0", "setblock 5 -57 5 gold_block", "execute if block 5 -57 5 gold_block"):
        a.send("chat_command", mc.mc_str(line))
    let(a, lambda: len(a.said(mark)) >= 3)
    placed, set_, there = a.said(mark)
    a.mark_chat_read()
    assert placed == tr("commands.place.template.success", "minecraft:big", 0, -60, 0), placed
    assert set_ == tr("commands.setblock.success", 5, -57, 5) and there == tr("commands.execute.conditional.pass"), (set_, there)
    assert said_one(a, f"execute if block 6 -57 5 {names[blocks[middle + side]['state']]}") == tr("commands.execute.conditional.pass")
    run_command(a, "function p:lay")
    assert said_one(a, "execute if block 5 -47 5 gold_block") == tr("commands.execute.conditional.pass")


@test()
def test_a_structure_that_loads_itself_is_loaded_so_often_and_no_more(srv: Server):
    """A structure that lies over the block that loads it, and powers it anew each time, is loaded sixty-four times in a tick; then it is
    left as it is, once in the log, and the server goes on."""
    a = _test_start(srv)
    _write_template(srv, "minecraft", "again", {
        "size": [2, 1, 1], "entities": [], "DataVersion": mc.META["world_version"],
        "palette": [{"id": "minecraft:structure_block", "properties": {"mode": "load"}}, {"id": "minecraft:redstone_block"}],
        "blocks": [{"pos": [1, 0, 0], "state": 1, "nbt": {}},
                   {"pos": [0, 0, 0], "state": 0, "nbt": {"id": "minecraft:structure_block", "mode": "LOAD", "name": "minecraft:again",
                                                         "posX": 0, "posY": 0, "posZ": 0}}]})
    srv.console('setblock 8 -60 8 structure_block[mode=load]{mode:"LOAD",name:"again",posX:0,posY:0,posZ:0}')
    srv.typed()
    collect(a)
    mark = len(srv.read_log())
    word = "Structure blocks were told by a signal to load 64 structures in one tick: the one at 8, -60, 8 is left out"
    run_command(a, "setblock 9 -60 8 redstone_block", ticks=6)
    srv.wait_log(word, since=mark)
    assert run_command(a, "setblock 8 -50 8 stone")["blocks"] == {(8, -50, 8): mc.BLOCK["kStone"]}
    # Set off once more, it is so once more - and the log has it already.
    run_command(a, "setblock 9 -60 8 air")
    run_command(a, "setblock 9 -60 8 redstone_block", ticks=6)
    assert srv.read_log()[mark:].count(word) == 1


@test(view_distance=2)
def test_a_signal_saves_what_nobody_sees(srv: Server):
    """What a signal has saved is what is there, as far as a structure reaches: chunks that are not loaded are read for it, and are no
    air."""
    a = _test_start(srv)
    # The grass of the flat world, forty-eight blocks of it from forty-eight blocks on: as far as eight chunks from here.
    srv.console('setblock 47 -60 8 structure_block[mode=save]{mode:"SAVE",name:"lawn",posX:48,posY:-1,posZ:0,sizeX:48,sizeY:1,sizeZ:1}')
    srv.typed()
    collect(a)
    a.mark_chat_read()
    assert said_one(a, "setblock 130 -60 8 stone") == failure(tr("argument.pos.unloaded")), "somebody has loaded it"
    run_command(a, "setblock 47 -60 9 redstone_block", ticks=5)
    assert block_data(srv, (47, -60, 8), "powered") == "1b"
    assert said_one(a, "place template lawn -16 -40 8") == tr("commands.place.template.success", "minecraft:lawn", -16, -40, 8)
    assert said_one(a, "fill -16 -40 8 31 -40 8 glass replace grass_block") == tr("commands.fill.success", 48)


@test()
def test_a_structure_laid_over_a_hive_as_a_bee_leaves_it(srv: Server):
    """A bee that comes out sets its hive's honey, and whoever stands beside it hears of that: a structure block that has a signal nobody
    told it of loads then, over the hive - which is gone with the bees it still had, and the server goes on."""
    a = _test_start(srv)
    B = mc.BLOCK
    _write_template(srv, "minecraft", "lid", {
        "size": [1, 1, 1], "entities": [], "DataVersion": mc.META["world_version"], "palette": [{"id": "minecraft:gold_block"}],
        "blocks": [{"pos": [0, 0, 0], "state": 0}]})
    bee = lambda least: ('{entity_data:{id:"minecraft:bee",HasNectar:1b},ticks_in_hive:0,min_ticks_in_hive:%d}' % least)
    for line in ("time set noon", "gamerule minecraft:advance_time false",
                 'setblock 8 -60 8 structure_block[mode=load]{mode:"LOAD",name:"lid",posX:0,posY:0,posZ:1}',
                 "setblock 7 -60 8 redstone_block strict"):
        srv.console(line)
    srv.typed()
    collect(a)
    assert block_data(srv, (8, -60, 8), "powered") == "0b"
    blocks: dict = {}
    # (Set strictly as well, or the structure block would hear of it: two bees, of which one is to go soon.)
    blocks.update(run_command(a, f"setblock 8 -60 9 beehive[facing=south]{{bees:[{bee(100)},{bee(90000)}]}} strict")["blocks"])
    let(a, lambda: blocks.get((8, -60, 9)) == B["kGoldBlock"], blocks=blocks)
    assert run_command(a, "setblock 8 -50 8 stone")["blocks"] == {(8, -50, 8): B["kStone"]}
    assert len(of_type(a, "kBee")) == 1


@test(view_distance=4)
def test_a_structure_that_loads_the_next_ends_where_nobody_is(srv: Server):
    """A structure that holds a structure block and what powers it sets the next one down beside itself, and that the next: in vanilla
    until the world ends, here as far as chunks tick - and the server goes on."""
    a = _test_start(srv)
    air = {"id": "minecraft:air"}
    _write_template(srv, "minecraft", "walk", {
        "size": [2, 1, 1], "entities": [], "DataVersion": mc.META["world_version"],
        "palette": [{"id": "minecraft:structure_block", "properties": {"mode": "load"}}, {"id": "minecraft:redstone_block"}, air],
        "blocks": [{"pos": [1, 0, 0], "state": 1},
                   {"pos": [0, 0, 0], "state": 0, "nbt": {"id": "minecraft:structure_block", "mode": "LOAD", "name": "minecraft:walk",
                                                         "posX": 8, "posY": 0, "posZ": 0}}]})
    srv.console('setblock 0 -50 0 structure_block[mode=load]{mode:"LOAD",name:"walk",posX:8,posY:0,posZ:0}')
    srv.typed()
    collect(a)
    got = run_command(a, "setblock 1 -50 0 redstone_block", ticks=6)["blocks"]
    steps = sorted(x for (x, y, z), s in got.items() if y == -50 and z == 0 and s == mc.BLOCK["kRedstoneBlock"])
    assert steps[:4] == [1, 9, 17, 25] and steps[-1] < 16 * 12, steps
    assert run_command(a, "setblock 0 -40 0 stone")["blocks"] == {(0, -40, 0): mc.BLOCK["kStone"]}


@test()
def test_a_structure_block_says_what_it_cannot(srv: Server):
    """What is not there is said not to be, and so is what has no name a file can have; nothing is saved but in save mode, nothing
    loaded but in load mode; of no size at all an empty structure is saved. And only a game master's screen is listened to: an
    operator in creative mode."""
    a = _test_start(srv)
    b = srv.client()
    join(b, "Bob")
    b.send("player_loaded")
    settle(b)
    at = (8, -60, 8)
    run_command(a, "setblock 8 -60 8 structure_block")
    run_command(a, "setblock 8 -60 10 stone")
    ask = lambda *args, **kw: _screen(a, at, *args, **kw)[0]
    assert ask(LOAD_AREA, LOAD, "nothing/here") == [tr("structure_block.load_not_found", "minecraft:nothing/here")]
    assert ask(LOAD_AREA, LOAD, "../../world") == [tr("structure_block.load_not_found", "minecraft:../../world")]
    assert ask(LOAD_AREA, SAVE, "igloo/top") == [tr("structure_block.load_not_found", "minecraft:igloo/top")]
    assert ask(LOAD_AREA, LOAD, "igloo/top") == [tr("structure_block.load_prepare", "minecraft:igloo/top")]    # (the jar's)
    assert ask(SAVE_AREA, LOAD, "it", (0, 0, 2), (1, 1, 1)) == [tr("structure_block.save_failure", "minecraft:it")]
    for name in ("con", "a/../it", "nul.old"):
        assert ask(SAVE_AREA, SAVE, name, (0, 0, 2), (1, 1, 1)) == [tr("structure_block.save_failure", f"minecraft:{name}")], name
    assert ask(SAVE_AREA, SAVE, "Upper", (0, 0, 2), (1, 1, 1)) == [tr("structure_block.invalid_structure_name", "Upper")]
    assert ask(SCAN_AREA, SAVE, "it") == [tr("structure_block.size_failure")]
    folder = os.path.join(srv.world, "generated")
    assert not os.path.exists(folder), list(os.walk(folder))

    # Bob is nobody; Bob is an operator who cannot build at will; Alice is no operator any more.
    def ignored(c: Client) -> None:
        said, _ = _screen(c, at, SAVE_AREA, SAVE, "secret", (0, 0, 2), (1, 1, 1), word=False)
        assert said == [] and block_data(srv, at, "name") == '"minecraft:it"', said
        assert not os.path.exists(folder)
    ignored(b)
    make_op(srv, b, "Bob")
    change_mode(b, "gamemode survival")
    ignored(b)
    change_mode(b, "gamemode creative")
    assert _screen(b, at, SAVE_AREA, SAVE, "bobs", (0, 0, 2), (1, 1, 1))[0] == [tr("structure_block.save_success", "minecraft:bobs")]
    assert _template(os.path.join(folder, "minecraft", "structure", "bobs.nbt"))["palette"] == [{"id": "minecraft:stone"}]

    collect(a)    # (what an operator is told of what another has done)
    assert ask(SAVE_AREA, SAVE, "other:empty") == [tr("structure_block.save_success", "other:empty")]
    tag = _template(os.path.join(folder, "other", "structure", "empty.nbt"))
    assert tag == {"size": [0, 0, 0], "entities": [], "blocks": [], "palette": [], "DataVersion": mc.META["world_version"]}, tag


@test()
def test_a_template_of_the_worlds_folder_is_placed_by_its_name(srv: Server):
    """/place template finds what lies in the world's `generated/`, ahead of the jar's own and of whatever version; it is offered; a
    file that is none is none."""
    a = _test_start(srv)
    B = mc.BLOCK
    hut = {"size": [1, 2, 1], "entities": [], "DataVersion": 3465,
           "palette": [{"Name": "minecraft:bricks"}, {"Name": "minecraft:oak_log", "Properties": {"axis": "x"}}],
           "blocks": [{"pos": [0, 0, 0], "state": 0}, {"pos": [0, 1, 0], "state": 1}, {"pos": [0, 5, 0], "state": 9}]}
    _write_template(srv, "mine", "old/hut", hut)
    _write_template(srv, "minecraft", "igloo/top", hut)
    with open(os.path.join(srv.world, "generated", "mine", "structure", "torn.nbt"), "wb") as f:
        f.write(gzip.compress(b"\x0a\x00\x00\x09\x00\x06blocks\x0a\x7f\xff\xff\xff"))
    for name, x in (("mine:old/hut", 4), ("igloo/top", 8)):
        got = run_command(a, f"place template {name} {x} -60 4")
        assert got["said"] == [tr("commands.place.template.success", name if ":" in name else "minecraft:" + name, x, -60, 4)], got["said"]
        assert got["blocks"] == {(x, -60, 4): B["kBricks"], (x, -59, 4): B["kOakLog"] - 1}, got["blocks"]
    for name in ("mine:torn", "mine:none"):
        assert said_one(a, f"place template {name} 4 -50 4") == failure(tr("commands.place.template.invalid", name))
    start, length, texts = suggestions(a, "/place template mine:")
    assert texts == ["mine:old/hut", "mine:torn"], texts
    assert suggestions(a, "/place template igloo/t")[2] == ["minecraft:igloo/top"]


@test()
def test_a_jigsaw_block_generates_from_its_pool(srv: Server):
    """The button of a jigsaw block's screen: from its pool on, where it looks, its jigsaws become what they name - or stay, and say
    where they lead, if that is asked for. A pool there is not, and whoever is no game master: nothing."""
    a = _test_start(srv)
    b = srv.client()
    join(b, "Bob")
    b.send("player_loaded")
    settle(b)
    B = mc.BLOCK
    JIGSAWS = range(B["kJigsaw"] - 10, B["kJigsaw"] + 2)

    def press(c: Client, y: int, pool: str, keep: bool, levels: int = 1) -> dict:
        run_command(a, f'setblock 8 {y} 8 jigsaw[orientation=up_north]{{pool:"{pool}",target:"minecraft:bottom",name:"minecraft:mine"}}')
        c.send("jigsaw_generate", mc.pack_block_pos(8, y, 8) + varint(levels) + bytes([keep]))
        return {p: s for p, s in collect(c, ticks=5).items() if p != (8, y, 8)}
    fountain = "minecraft:village/plains/town_centers"
    assert press(b, -60, fountain, False) == {}     # (nobody, then an operator who cannot build at will)
    make_op(srv, b, "Bob")
    change_mode(b, "gamemode survival")
    assert press(b, -60, fountain, False) == {} == press(a, -60, "minecraft:no/such", False) == press(a, -60, "other:village/plains/town_centers", False)
    got = press(a, -60, fountain, False)
    # (The middle of a village over it, and its streets on the ground.)
    assert len(got) > 50, got
    heights, left = sorted({y for _, y, _ in got}), [p for p, s in got.items() if s in JIGSAWS]
    assert -61 in heights and heights[-1] >= -59 and not left, (heights, left)
    got = press(a, -30, fountain, True)
    kept = [p for p, s in got.items() if s in JIGSAWS]
    assert len(kept) >= 5 and any(y == -29 for _, y, _ in got), (kept, len(got))
    pools = {block_data(srv, p, "pool") for p in kept}
    assert '"minecraft:village/plains/streets"' in pools, pools
    assert press(a, -30, fountain, True, levels=0) == {}      # (no level: not even the first piece)
    # Its own is as it was.
    assert block_data(srv, (8, -30, 8), "name") == '"minecraft:mine"'


@test()
def test_a_test_instance_block_sets_up_its_room(srv: Server):
    """The screen of a test instance block: reset, it takes the barriers about its room away, empties the room, forces its chunk and
    sets down its test's structure, turned as it says; saved, that structure is what stands there but for the air; it says how large it
    is; exporting is off, and a block that names no test has nothing to save. A size of two thousand million blocks is walked through by
    nobody."""
    a = _test_start(srv)
    B = mc.BLOCK
    INIT, QUERY, SET, RESET, SAVE_TEST, EXPORT, RUN = range(7)
    at = (8, -60, 8)     # ...so its room begins at (8, -59, 9)

    def press(action: int, test_: str | None = "minecraft:always_pass", size: tuple = (3, 2, 3), rotation: int = 0) -> tuple:
        mark = len(a.chat)
        a.send("test_instance_block_action", mc.pack_block_pos(*at) + varint(action) + (b"\x01" + mc.mc_str(test_) if test_ else b"\x00") +
               b"".join(varint(v & 0xFFFFFFFF) for v in size) + varint(rotation) + b"\x00" + varint(0) + b"\x00")
        blocks = collect(a, ticks=5)
        said = a.said(mark)
        a.mark_chat_read()
        return said, {p: s for p, s in blocks.items() if p != at}
    red = lambda t: {**t, "color": "red"}
    for line in ("setblock 8 -60 8 test_instance_block", "setblock 9 -58 10 stone", "setblock 7 -59 9 barrier", "setblock 9 -57 9 barrier",
                 "setblock 6 -59 9 barrier", f'summon cow 9.5 -59 10.5 {{Tags:["lost"],{NO_SPEED}}}'):
        srv.console(line)
    srv.typed()
    collect(a)
    said, blocks = press(RESET)
    assert said == [{**tr("test_instance_block.reset_success", "minecraft:always_pass"), "color": "green"}], said
    assert blocks == {(9, -58, 10): 0, (7, -59, 9): 0, (9, -57, 9): 0}, blocks
    assert said_one(a, "kill @e[tag=lost]") == failure(tr("argument.entity.notfound.entity"))
    assert said_one(a, "forceload query 8 8") == tr("commands.forceload.query.success", "[0, 0]", "minecraft:overworld")
    assert _test_entries(block_data(srv, at, "data")) == [
        "ignore_entities: 0b", 'rotation: "none"', "size: [I; 3, 2, 3]", 'status: "cleared"', 'test: "minecraft:always_pass"']

    # What stands there is its test's structure from now on - the world's own, over the jar's empty one.
    srv.console("setblock 8 -59 9 emerald_block")
    srv.typed()
    collect(a)
    path = os.path.join(srv.world, "generated", "minecraft", "structure", "empty.nbt")
    assert press(SAVE_TEST) == ([], {})
    let(a, lambda: os.path.exists(path))
    tag = _template(path)
    assert tag["size"] == [3, 2, 3] and tag["blocks"] == [{"pos": [0, 0, 0], "state": 0}] and tag["palette"] == [{"id": "minecraft:emerald_block"}], tag
    press(QUERY)
    assert a.test_statuses[-1][1] == (3, 2, 3), a.test_statuses[-1]
    # A quarter turned its corner is the other end of the room.
    said, blocks = press(RESET, rotation=1)
    assert blocks == {(8, -59, 9): 0, (10, -59, 9): B["kEmeraldBlock"]}, blocks
    # (It is saved all the same, turned as it stands.)
    assert press(EXPORT)[0] == [{"text": "Test structure exporting is disabled", "color": "red"}]
    let(a, lambda: _template(path)["blocks"] == [{"pos": [2, 0, 0], "state": 0}])
    tag = _template(path)

    assert press(SAVE_TEST, None)[0] == press(EXPORT, None)[0] == [red(tr("test_instance_block.error.unable_to_save", *at))]
    assert press(RUN, "minecraft:nothing")[0] == [red(tr("test_instance_block.error.no_test", *at))]
    assert press(RESET, "minecraft:nothing") == ([], {})
    # Nobody's but a game master's: not of who is none, nor of an operator who cannot build at will - and so it is with a test block.
    b = srv.client()
    join(b, "Bob")
    b.send("player_loaded")
    settle(b)
    run_command(a, "setblock 8 -60 4 test_block[mode=log]")

    def ignored() -> None:
        collect(b)
        b.mark_chat_read()
        statuses = len(b.test_statuses)
        for action in (QUERY, SET, RESET, SAVE_TEST, RUN):
            b.send("test_instance_block_action", mc.pack_block_pos(*at) + varint(action) + b"\x01" + mc.mc_str("minecraft:bobs") +
                   varint(1) * 3 + varint(0) + b"\x00" + varint(0) + b"\x00")
        b.send("set_test_block", mc.pack_block_pos(8, -60, 4) + varint(3) + mc.mc_str("Bob was here"))
        b.mark_chat_read()
        assert collect(b, ticks=5) == {} and b.recv_pending_chat() == [] and len(b.test_statuses) == statuses
        assert '"minecraft:bobs"' not in block_data(srv, at, "data") and block_data(srv, (8, -60, 4), "message") == '""'
    ignored()
    make_op(srv, b, "Bob")
    change_mode(b, "gamemode survival")
    ignored()
    collect(a)    # (what an operator is told of what another has done)
    a.mark_chat_read()
    for size in ((2147483647, 2147483647, 2147483647), (-2147483648, 1, 1), (1, 1, 100000)):
        assert press(RESET, size=size) == ([], {}), size
        assert press(SAVE_TEST, size=size) == ([], {}), size
    assert _template(path) == tag, (_template(path), tag)
