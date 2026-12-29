# SPDX-License-Identifier: GPL-3.0-or-later
# The commands that change the land or hold it: /clone, /fillbiome, /forceload, /place, /locate biome, /save-all, /save-off, /save-on
# (server/commands/land.hpp). Each form and each error is held to a vanilla server by tools/vanilla/record_steps/land.py.

BIOMES = mc.load_registry("worldgen_biome")


def _land_start(srv: Server) -> Client:
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    return a


def _started(**kw) -> Server:
    """A server of a scenario's own, that has said all it says as it starts: what comes behind that is an answer (_asked)."""
    srv = Server(EXE, **kw)
    srv.typed()
    return srv


def _asked(srv: Server, line: str) -> str:
    """What the console is told of a line it types: the first thing the log has behind it. (A question is typed behind it, so that an
    answer that does not come is found missing at once.)"""
    since = len(srv.read_log())
    srv.console(line)
    srv.console("difficulty")
    srv.wait_log("The difficulty is", since=since)
    said = srv.read_log()[since:].split("The difficulty is", 1)[0]
    return [one.split(" INFO] ", 1)[1] for one in said.splitlines() if " INFO] " in one][0]


def _biomes_told(r) -> dict:
    """ClientboundChunksBiomesPacket: {(chunk x, chunk z): [each section's biomes by name, y << 8 | z << 4 | x]}, of a world of 24."""
    out = {}
    for _ in range(r.varint()):
        x, z = struct.unpack(">ii", struct.pack(">Q", r.u64()))[::-1]
        size = r.varint()
        inner = mc.Reader(r.take(size))
        sections = [mc._paletted(inner, 4096, 9) for _ in range(24)]
        inner.done()
        out[(x, z)] = [[BIOMES[mc.paletted_get(s, i)] for i in range(4096)] for s in sections]
    r.done()
    return out


@test()
def land_a_chest_is_cloned_with_what_is_in_it(srv: Server):
    """/clone: what a block entity holds comes along and stays where it was; a move leaves air and spills nothing; over itself only
    where it is told to; what is masked or filtered away is not set, and a clone that sets nothing has failed."""
    a = _land_start(srv)
    B = mc.BLOCK
    holds = '[{count: 5, Slot: 3b, id: "minecraft:diamond"}]'
    srv.console('setblock 4 -60 4 chest{CustomName:"Hoard",Items:[{Slot:3b,id:"minecraft:diamond",count:5}]}')
    srv.console("setblock 5 -60 4 stone")
    srv.console("setblock 6 -60 4 torch")
    srv.typed()
    collect(a)

    got = run_command(a, "clone 4 -60 4 6 -60 4 4 -58 6")
    assert got["said"] == [tr("commands.clone.success", 3)], got["said"]
    assert got["blocks"] == {(4, -58, 6): B["kChest"], (5, -58, 6): B["kStone"], (6, -58, 6): B["kTorch"]}, got["blocks"]
    assert block_data(srv, (4, -58, 6), "Items") == holds and block_data(srv, (4, -58, 6), "CustomName") == '"Hoard"'
    assert block_data(srv, (4, -60, 4), "Items") == holds, "what is cloned stays as it is"

    # A move: air where they were, and nothing lies there; the corners in any order.
    got = run_command(a, "clone 6 -58 6 4 -58 6 10 -60 10 replace move")
    assert got["said"] == [tr("commands.clone.success", 3)], got["said"]
    assert {p: s for p, s in got["blocks"].items() if p[1] == -58} == {(x, -58, 6): 0 for x in (4, 5, 6)}, got["blocks"]
    assert block_data(srv, (10, -60, 10), "Items") == holds
    assert said_one(a, "kill @e[type=item]") == failure(tr("argument.entity.notfound.entity")), "nothing was spilled"

    # Over itself: refused, and by force done as if what is read had been read before anything is set.
    assert said_one(a, "clone 4 -60 4 6 -60 4 5 -60 4") == failure(tr("commands.clone.overlap"))
    got = run_command(a, "clone 4 -60 4 6 -60 4 5 -60 4 replace force")
    assert got["said"] == [tr("commands.clone.success", 3)] and \
        got["blocks"] == {(5, -60, 4): B["kChest"], (6, -60, 4): B["kStone"], (7, -60, 4): B["kTorch"]}, got
    assert block_data(srv, (5, -60, 4), "Items") == holds

    # masked: no air. filtered: what the predicate takes, a block's data with it. Neither: nothing.
    got = run_command(a, "clone 4 -60 4 7 -59 4 4 -50 4 masked")
    assert got["said"] == [tr("commands.clone.success", 4)] and all(s for s in got["blocks"].values()), got
    got = run_command(a, 'clone 4 -60 4 7 -59 4 4 -48 4 filtered chest{CustomName:"Hoard"}')
    assert got["said"] == [tr("commands.clone.success", 2)] and set(got["blocks"]) == {(4, -48, 4), (5, -48, 4)}, got
    assert said_one(a, "clone 4 -60 4 7 -59 4 4 -46 4 filtered bedrock") == failure(tr("commands.clone.failed"))
    assert said_one(a, "clone 0 -64 0 40 -31 40 0 0 0") == failure(tr("commands.clone.toobig", 32768, mc.Long(41 * 34 * 41)))
    assert said_one(a, "clone 4 -60 4 7 -59 4 4000 -60 4") == failure(tr("argument.pos.unloaded"))
    assert said_one(a, "clone 4 -60 4 7 -70 4 4 -60 4") == failure(tr("argument.pos.outofworld"))


@test()
def land_a_block_that_hangs_on_another_is_cloned_strictly(srv: Server):
    """`strict` tells no neighbour of what it sets or takes away: a torch stays on the side of a block that is gone, where a clone
    that is not strict has it fall."""
    a = _land_start(srv)
    srv.console("setblock 4 -60 4 torch")
    srv.typed()
    collect(a)
    got = run_command(a, "clone 4 -60 4 4 -60 4 4 -50 4 strict", ticks=6)
    assert got["said"] == [tr("commands.clone.success", 1)] and got["blocks"] == {(4, -50, 4): mc.BLOCK["kTorch"]}, got
    srv.console("setblock 8 -60 4 stone")
    srv.console("setblock 9 -60 4 wall_torch[facing=east]")
    srv.typed()
    collect(a)
    got = run_command(a, "clone 8 -60 4 8 -60 4 8 -50 4 strict replace move", ticks=6)
    assert got["said"] == [tr("commands.clone.success", 1)] and got["blocks"] == {(8, -60, 4): 0, (8, -50, 4): mc.BLOCK["kStone"]}, got
    # ...and one that is not strict tells it, and it falls.
    srv.console("setblock 8 -60 4 stone")
    srv.typed()
    collect(a)
    got = run_command(a, "clone 8 -60 4 8 -60 4 8 -48 4 replace move", ticks=6)
    assert got["blocks"] == {(8, -60, 4): 0, (9, -60, 4): 0, (8, -48, 4): mc.BLOCK["kStone"]}, got


@test()
def land_a_clone_goes_into_the_nether(srv: Server):
    """`from` and `to` a dimension: a chest of the overworld's stands in the nether with what is in it, and comes back from there."""
    a = _land_start(srv)
    srv.console("execute in minecraft:the_nether run forceload add 0 0")
    srv.wait_log("to be force loaded")
    srv.console('setblock 4 -60 4 chest{Items:[{Slot:3b,id:"minecraft:diamond",count:5}]}')
    srv.typed()
    collect(a, ticks=8)     # (what the operators read of the console, from the nether too)
    holds = '[{count: 5, Slot: 3b, id: "minecraft:diamond"}]'
    assert said_one(a, "clone 4 -60 4 4 -60 4 to minecraft:the_nether 4 60 4", ticks=8) == tr("commands.clone.success", 1)
    assert block_data_in(srv, "minecraft:the_nether", (4, 60, 4), "Items") == holds
    assert said_one(a, "clone from minecraft:the_nether 4 60 4 4 60 4 8 -60 8 replace move", ticks=8) == tr("commands.clone.success", 1)
    assert block_data(srv, (8, -60, 8), "Items") == holds
    assert said_one(a, "clone from minecraft:the_nether 4 60 4 4 60 4 9 -60 8 masked", ticks=8) == failure(tr("commands.clone.failed"))
    assert said_one(a, "clone from no:where 4 60 4 4 60 4 9 -60 8") == failure(tr("argument.dimension.invalid", "no:where"))


@test()
def land_a_forced_chunk_lives_where_nobody_is():
    """/forceload: a chunk nobody is near is there from the line that forces it on, its hopper works and its cow grows up, over a
    restart that nobody has joined after; and it leaves when it is forced no more."""
    world = tempfile.mkdtemp(prefix="world-forced-")
    srv = None
    try:
        srv = _started(world=world, chunk_unload_seconds=1)
        far = (1000, -60, 1000)
        assert _asked(srv, "setblock 1000 -60 1000 stone") == "That position is not loaded"
        assert _asked(srv, "forceload query") == "No force loaded chunks were found in minecraft:overworld"
        assert _asked(srv, "forceload add 1000 1000 1016 1000") == \
            "Marked 2 chunks in minecraft:overworld from [62, 62] to [63, 62] to be force loaded"
        # At once: a block of it may be set by the next line.
        assert _asked(srv, "setblock 1000 -60 1000 chest") == "Changed the block at 1000, -60, 1000"
        srv.console("setblock 1000 -59 1000 hopper{Items:[%s]}" % ",".join(f'{{Slot:{i}b,id:"minecraft:stone",count:64}}' for i in range(5)))
        srv.console(f"summon cow 1004 -60 1004 {{Age:-20000,{NO_SPEED}}}")
        srv.typed()
        assert _asked(srv, "forceload add 1000 1000") == "No chunks were marked for force loading"
        assert _asked(srv, "forceload query 1000 1000") == "Chunk at [62, 62] in minecraft:overworld is marked for force loading"
        assert _asked(srv, "forceload query 0 0") == "Chunk at [0, 0] in minecraft:overworld is not marked for force loading"
        assert _asked(srv, "forceload query") == "2 force loaded chunks were found in minecraft:overworld at: [62, 62], [63, 62]"
        assert _asked(srv, "forceload add 0 0 256 255") == "Too many chunks in the specified area (maximum 256, but specified 272)"
        assert _asked(srv, "forceload add 30000000 0") == "That position is out of this world!"

        def stones() -> int:
            return sum(int(n) for n in re.findall(r"count: (\d+)", block_data(srv, far)))

        def age() -> int:
            return int(_asked(srv, "data get entity @e[type=cow,tag=!beside,limit=1] Age").rsplit(": ", 1)[1])

        def grows(more: int) -> tuple:
            """Both go on, by the server's own ticks: asked until they have."""
            first = (stones(), age())
            for _ in range(2000):
                now = (stones(), age())
                if now[0] >= first[0] + more and now[1] > first[1]:
                    return now
            raise AssertionError(f"nothing went on in the chunk: {first} -> {now}")
        there = grows(2)

        # Beside a forced chunk blocks tick and no entity does (level 32): a calf there is no older after a while, a hopper has worked.
        for _ in range(4000):
            if _asked(srv, "setblock 1026 -60 1000 chest") == "Changed the block at 1026, -60, 1000":
                break
        else:
            raise AssertionError("the chunk beside the forced ones never came")
        srv.console('setblock 1026 -59 1000 hopper{Items:[{Slot:0b,id:"minecraft:stone",count:64}]}')
        srv.console(f"summon cow 1030 -60 1004 {{Age:-20000,Tags:[\"beside\"],{NO_SPEED}}}")
        srv.typed()

        def beside() -> tuple:
            return (int(_asked(srv, "data get entity @e[tag=beside,limit=1] Age").rsplit(": ", 1)[1]),
                    sum(int(n) for n in re.findall(r"count: (\d+)", block_data(srv, (1026, -60, 1000)))))
        for _ in range(4000):
            stands = beside()
            if stands[1] >= 5:
                break
        assert stands[0] == -20000 and stands[1] >= 5, stands
        # It is left out of what is counted from here on.
        srv.console("kill @e[tag=beside]")
        srv.typed()
        assert srv.stop() == 0
        srv = _started(world=world, chunk_unload_seconds=1)
        with open(os.path.join(world, "world.json")) as f:
            assert json.load(f)["forced_chunks"] == {"minecraft:overworld": [[62, 62], [63, 62]]}
        after = grows(2)
        assert after[0] > there[0] and after[1] > there[1], (there, after)
        assert _asked(srv, "forceload remove 1016 1000") == "Unmarked chunk [63, 62] in minecraft:overworld for force loading"
        assert _asked(srv, "forceload remove all") == "Unmarked all force loaded chunks in minecraft:overworld"
        for _ in range(4000):
            if _asked(srv, "setblock 1000 -58 1000 air") == "That position is not loaded":
                break
        else:
            raise AssertionError("the chunk never left")
        assert srv.stop() == 0
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test(chunk_unload_seconds=1)
def land_a_view_comes_and_goes_over_a_forced_chunk(srv: Server):
    """Who comes near a forced chunk has what stands beside it tick; when they have gone it stands again - what lies there does not
    age -, and the forced one goes on all the while."""
    a = _land_start(srv)
    assert said_one(a, "forceload add 1000 1000") == tr("commands.forceload.added.single", "[62, 62]", "minecraft:overworld")
    change_mode(a, "gamemode spectator")

    def age(tag: str) -> int:
        return int(_asked(srv, f"data get entity @e[tag={tag},limit=1] Age").rsplit(": ", 1)[1].rstrip("s"))   # (an item's is a short)

    def put(where: str, tag: str) -> None:
        for _ in range(4000):
            if _asked(srv, f"summon cow {where} {{Age:-20000,Tags:[\"{tag}\"],{NO_SPEED}}}").startswith("Summoned"):
                return
        raise AssertionError(f"nothing can be summoned at {where}")
    put("1000 -60 1000", "forced")
    put("1018 -60 1000", "beside")
    srv.console('summon item 1020 -59 1004 {Tags:["lies"],Item:{id:"minecraft:stone",count:1}}')
    srv.typed()
    collect(a, ticks=20)
    was = (age("forced"), age("beside"), age("lies"))
    assert was[0] > -20000 and was[1] == -20000, was
    taken_to(srv, a, "Alice", 1010, -50, 1000, 2)
    let(a, lambda: age("beside") > -19990 and age("lies") > was[2])
    taken_to(srv, a, "Alice", 8, -50, 8, 2)
    # (It goes on for as long as a chunk stays that nobody wants: until the walk over the chunks has come by.)
    collect(a, ticks=400)
    was = (age("forced"), age("beside"), age("lies"))
    collect(a, ticks=200)
    now = (age("forced"), age("beside"), age("lies"))
    assert now[0] >= was[0] + 100 and now[1:] == was[1:], (was, now)


@test()
def land_the_forced_chunks_of_a_vanilla_world_are_forced():
    """An import brings a level's tickets of /forceload (data/minecraft/chunk_tickets.dat beside its chunks), and none of another
    kind, which would have ended by themselves."""
    import gzip
    world = tempfile.mkdtemp(prefix="world-anvil-forced-")
    srv = None
    try:
        anvil_world(world)
        for dimension, tickets in (("overworld", [("minecraft:forced", 2, 1), ("minecraft:portal", 1, 1), ("minecraft:forced", -1, -1), ("minecraft:forced", 9999999, 0)]),
                                   ("the_nether", [("minecraft:forced", 5, -7)])):
            folder = os.path.join(world, "dimensions", "minecraft", dimension, "data", "minecraft")
            os.makedirs(folder)
            with open(os.path.join(folder, "chunk_tickets.dat"), "wb") as f:
                f.write(gzip.compress(anvil_named({"DataVersion": mc.META["world_version"], "data": {"tickets": [
                    {"chunk_pos": mc.IntArray([x, z]), "type": kind, "level": 31} for kind, x, z in tickets]}})))
        srv = _started(world=world, start_timeout=30)
        assert _asked(srv, "forceload query") == "2 force loaded chunks were found in minecraft:overworld at: [-1, -1], [2, 1]"
        since = len(srv.read_log())
        srv.console("execute in minecraft:the_nether run forceload query")
        srv.wait_log("A force loaded chunk was found in minecraft:the_nether at: [5, -7]", since=since)
        assert srv.stop() == 0
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def land_a_biome_changes_under_who_looks():
    """/fillbiome: whoever has the chunk is told its biomes, in one packet and at once; the blocks within the box are set, the others
    stay; a filter lets the others be; and the chunk has them after a restart."""
    world = tempfile.mkdtemp(prefix="world-biomes-")
    srv = None
    try:
        srv = _started(world=world)
        a = _land_start(srv)

        def told(line: str, *answers: dict) -> list:
            mark, packets = len(a.chat), []
            a.send("chat_command", mc.mc_str(line))
            for i in range(4):
                a.send("ping_request", struct.pack(">q", 0xB10F00 + i))
                while True:
                    name, r = a.recv()
                    if name == "pong_response":
                        r.i64()
                        break
                    if name == "chunks_biomes":
                        packets.append(_biomes_told(r))
            assert a.said(mark) == list(answers), a.said(mark)
            a.mark_chat_read()
            return packets
        # Seventeen blocks by twelve by fourteen, and those very ones: of (0, 0) all but the edge, two columns of (1, 0).
        def filled(chunk: int, what: str) -> list:
            return [what if 1 <= chunk * 16 + (i & 15) <= 17 and 2 <= i >> 8 <= 13 and i >> 4 & 15 >= 2 else "minecraft:plains"
                    for i in range(4096)]
        line = "fillbiome 1 -62 2 17 -51 15 minecraft:desert"
        got = told(line, tr("commands.fillbiome.success.count", 17 * 12 * 14, 1, -62, 2, 17, -51, 15))
        assert len(got) == 1 and set(got[0]) == {(0, 0), (1, 0)}, [set(g) for g in got]
        for x in (0, 1):
            assert got[0][(x, 0)][0] == filled(x, "minecraft:desert"), x
            assert got[0][(x, 0)][1] == ["minecraft:plains"] * 4096, x
        assert told(line, failure(tr("commands.fillbiome.no_changes"))) == []
        # What has the biome already is counted by nobody; and a filter lets the others be.
        told("fillbiome 1 -62 2 17 -50 15 minecraft:desert", tr("commands.fillbiome.success.count", 17 * 14, 1, -62, 2, 17, -50, 15))
        told("fillbiome 1 -50 2 17 -50 15 minecraft:plains", tr("commands.fillbiome.success.count", 17 * 14, 1, -50, 2, 17, -50, 15))
        got = told("fillbiome 0 -64 0 31 -48 15 minecraft:swamp replace minecraft:desert",
                   tr("commands.fillbiome.success.count", 17 * 12 * 14, 0, -64, 0, 31, -48, 15))
        assert got[0][(1, 0)][0] == filled(1, "minecraft:swamp") and got[0][(1, 0)][1] == ["minecraft:plains"] * 4096
        assert told("fillbiome 0 -64 0 31 -48 15 minecraft:desert replace #minecraft:is_ocean", failure(tr("commands.fillbiome.no_changes"))) == []
        assert told("fillbiome 0 -64 0 15 300 15 minecraft:desert", failure(tr("commands.fillbiome.toobig", 32768, mc.Long(16 * 365 * 16)))) == []
        a.close()
        assert srv.stop() == 0
        srv = _started(world=world)
        b = srv.client()
        j = join(b, "Bob")
        ch = j["chunks"][(0, 0)]
        assert [BIOMES[mc.paletted_get(ch["sections"][0]["biomes"], i)] for i in range(4096)] == filled(0, "minecraft:swamp")
        b.close()
        assert srv.stop() == 0
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def land_a_feature_is_placed(srv: Server):
    """/place feature: a tree where one can stand, and nothing where none can."""
    a = _land_start(srv)
    B = mc.BLOCK
    got = run_command(a, "place feature minecraft:oak 4 -60 4")
    assert got["said"] == [tr("commands.place.feature.success", "minecraft:oak", 4, -60, 4)], got["said"]
    logs = [p for p, s in got["blocks"].items() if B["kOakLog"] - 1 <= s <= B["kOakLog"] + 1]
    assert (4, -60, 4) in logs and len(logs) >= 4 and len(got["blocks"]) > 30, got["blocks"]
    srv.console("setblock 4 -58 12 stone")
    srv.typed()
    collect(a)
    got = run_command(a, "place feature oak 4 -60 12")      # (a stone two blocks up: no oak is that low)
    assert got["said"] == [failure(tr("commands.place.feature.failed"))] and not got["blocks"], got
    # What comes with a feature is there too: a chest that names its loot.
    got = run_command(a, "place feature bonus_chest 4 -60 4")
    at = [p for p, s in got["blocks"].items() if s == B["kChest"]]
    assert len(at) == 1 and block_data(srv, at[0], "LootTable") == '"minecraft:chests/spawn_bonus_chest"', got
    line = "place feature minecraft:no_such_tree"
    assert run_command(a, line)["said"] == [failure(tr("argument.resource_or_id.no_such_element", "minecraft:no_such_tree", "minecraft:worldgen/feature")),
                                            here(line, len(line))]


@test()
def land_a_placed_tree_and_what_stands_beside_it_are_fitted(srv: Server):
    """TreeFeature.place, "StructureTemplate.updateShapeAtEdge": a fence beside the trunk reaches for it."""
    a = _land_start(srv)
    fence = mc.BLOCK["kOakFence"]       # (the last of its 32 states: it reaches for nothing)
    srv.console("setblock 5 -60 4 oak_fence")
    srv.console("setblock 4 -60 5 oak_fence")
    srv.typed()
    collect(a)
    assert a.block_at((5, -60, 4)) in (None, fence)
    got = run_command(a, "place feature minecraft:oak 4 -60 4")
    assert got["said"] == [tr("commands.place.feature.success", "minecraft:oak", 4, -60, 4)], got["said"]
    for at in ((5, -60, 4), (4, -60, 5)):
        assert fence - 31 <= got["blocks"].get(at, 0) < fence, (at, got["blocks"].get(at))


@test()
def land_what_freezes_goes_by_the_light_and_the_sea_of_the_place(srv: Server):
    """/place feature freeze_top_layer, "level.getBrightness(LightLayer.BLOCK, pos) >= 10", "level.getSeaLevel()": no snow about a
    torch; and a taiga is cold a hundred blocks over the sea - of a flat world, whose sea lies at its floor."""
    a = _land_start(srv)
    a.ignore = a.ignore | {"chunks_biomes"}
    snow = mc.BLOCK["kSnow"]
    run_command(a, "fillbiome 0 -64 0 15 -53 15 minecraft:snowy_plains")
    run_command(a, "setblock 4 -60 4 torch", ticks=6)
    got = run_command(a, "place feature minecraft:freeze_top_layer 0 -60 0")
    lies = {p for p, state in got["blocks"].items() if state == snow}
    assert {(15, -60, 15), (0, -60, 15), (15, -60, 0)} <= lies, (got["said"], sorted(lies)[:10])
    assert not [p for p in lies if abs(p[0] - 4) + abs(p[2] - 4) <= 4], sorted(lies)
    run_command(a, "fillbiome 0 56 0 15 71 15 minecraft:taiga")
    run_command(a, "setblock 12 60 12 stone")
    got = run_command(a, "place feature minecraft:freeze_top_layer 0 -60 0")
    assert got["blocks"].get((12, 61, 12)) == snow, got


@test()
def land_what_looks_for_ground_finds_it_from_any_height(srv: Server):
    """/place feature from as high as anybody can be: a spike of ice stands on the snow under it, as from just above."""
    a = _land_start(srv)
    run_command(a, "fill 6 -61 6 10 -61 10 snow_block")
    run_command(a, "tp Alice 8 19000000 8")
    got = run_command(a, "place feature minecraft:ice_spike")
    assert got["said"] == [tr("commands.place.feature.success", "minecraft:ice_spike", 8, 19000000, 8)], got["said"]
    ice = [p for p, state in got["blocks"].items() if state == mc.BLOCK["kPackedIce"]]
    # (Its size is drawn: one in three hundred has nine or ten blocks.)
    assert len(ice) > 4 and min(p[1] for p in ice) < 0, sorted(ice)[:5]


@test()
def land_a_place_of_any_numbers_is_no_place(srv: Server):
    """/place about a place that only a line can name: where no chunk is, beyond the world, and so high that the way down to the ground
    would take seconds (held to the dimension's own height, and a dimension that does not stand still)."""
    a = _land_start(srv)
    assert said_one(a, "execute positioned 4000 -60 8 run place structure minecraft:swamp_hut") == failure(tr("argument.pos.unloaded"))
    assert said_one(a, "execute positioned 99999999999999 -99999999999999 8 run place structure minecraft:swamp_hut") == failure(tr("argument.pos.unloaded"))
    assert said_one(a, "execute positioned 8 2000000000 8 run place feature minecraft:ice_spike") == failure(tr("commands.place.feature.failed"))
    assert said_one(a, "execute positioned 8 -2000000000 8 run place feature minecraft:forest_rock") == failure(tr("commands.place.feature.failed"))


@test()
def land_a_structure_is_placed_with_who_lives_in_it(srv: Server):
    """/place structure: a hut on the ground of a flat world, with its witch and her cat; one whose biome is nowhere about stands
    all the same; one that finds no place, and one that reaches into chunks that are not there, are refused."""
    a = _land_start(srv)
    got = run_command(a, "place structure minecraft:swamp_hut 8 -60 8", ticks=5)
    assert got["said"] == [tr("commands.place.structure.success", "minecraft:swamp_hut", 8, -60, 8)], got["said"]
    planks = [p for p, s in got["blocks"].items() if s == mc.BLOCK["kSprucePlanks"]]
    assert len(planks) > 30 and all(0 <= p[0] < 16 and 0 <= p[2] < 16 for p in planks), planks
    # They are finalized by the level, which knows of no hut there (its start is in no chunk): the cat is any cat, and black no oftener
    # than others are. Eight that were all of them black would be one in a hundred million.
    cats = []
    for i in range(8):
        if i:
            run_command(a, "place structure minecraft:swamp_hut 8 -60 8", ticks=5)
        cats.append(_asked(srv, "data get entity @e[type=cat,limit=1] variant").rsplit(": ", 1)[1])
        assert _asked(srv, "data get entity @e[type=cat,limit=1] PersistenceRequired").endswith(": 1b")
        since = len(srv.read_log())
        srv.console("kill @e[type=witch]")
        srv.console("kill @e[type=cat]")
        srv.wait_log("Killed Cat", since=since)
        assert "Killed Witch" in srv.read_log()[since:]
        collect(a, ticks=4)
    assert set(cats) != {'"minecraft:all_black"'} and all(c.startswith('"minecraft:') for c in cats), cats
    assert said_one(a, "place structure minecraft:monument 8 -60 8") == failure(tr("commands.place.structure.failed"))
    assert not_there(a, "place structure minecraft:no_such_house 8 -60 8", "minecraft:no_such_house", "minecraft:worldgen/structure")


@test()
def land_a_template_is_placed_turned_and_worn(srv: Server):
    """/place template: every block of it, with what its block entities hold; turned and mirrored; of an integrity of nought as good
    as nothing; its jigsaws stay jigsaws, and say what they lead to."""
    a = _land_start(srv)
    B = mc.BLOCK
    F = B["kFurnace"]

    def furnace(line: str) -> tuple:
        got = run_command(a, line, ticks=5)
        x, y, z = (int(v) for v in line.split()[3:6])
        assert got["said"] == [tr("commands.place.template.success", "minecraft:igloo/top", x, y, z)], got["said"]
        at = [p for p, s in got["blocks"].items() if F - 1 <= s < F + 7]
        assert len(at) == 1, at
        assert block_data(srv, at[0], "id") == '"minecraft:furnace"'
        return tuple(p - o for p, o in zip(at[0], (x, y, z))), got["blocks"]

    straight, blocks = furnace("place template igloo/top 16 -50 16")
    assert straight == (1, 1, 3) and all(16 <= p[0] < 23 and -50 <= p[1] < -45 and 16 <= p[2] < 24 for p in blocks), (straight, sorted(blocks))
    # A half turn about its corner: from (x, z) to (-x, -z); mirrored, one of the two alone.
    x, y, z = straight
    assert furnace("place template igloo/top 12 -44 12 180")[0] == (-x, y, -z)
    assert furnace("place template igloo/top 12 -40 12 none left_right")[0] == (x, y, -z)
    assert furnace("place template igloo/top 12 -30 12 none front_back")[0] == (-x, y, z)
    assert furnace("place template igloo/top 12 -20 12 clockwise_90 none 1 0 strict")[0] == (-z, y, x)
    got = run_command(a, "place template igloo/top 12 -10 12 none none 0")
    assert got["said"] == [tr("commands.place.template.success", "minecraft:igloo/top", 12, -10, 12)] and len(got["blocks"]) < 3, got

    got = run_command(a, "place template minecraft:village/plains/town_centers/plains_fountain_01 12 0 12", ticks=5)
    jigsaws = [p for p, s in got["blocks"].items() if B["kJigsaw"] - 11 <= s <= B["kJigsaw"] + 11]
    assert jigsaws, got["said"]
    assert sorted(block_data(srv, p, "pool") for p in jigsaws) == sorted(
        ['"minecraft:village/common/iron_golem"'] + ['"minecraft:village/common/cats"'] * 2 + ['"minecraft:village/plains/villagers"'] * 3 +
        ['"minecraft:village/plains/streets"'] * 4)
    assert said_one(a, "place template no/such 12 0 12") == failure(tr("commands.place.template.invalid", "minecraft:no/such"))
    assert said_one(a, "place template igloo/top 4000 0 12") == failure(tr("argument.pos.unloaded"))


@test()
def land_a_jigsaw_is_generated(srv: Server):
    """/place jigsaw: from a pool, no deeper than it is told; its jigsaws have become what they name."""
    a = _land_start(srv)
    B = mc.BLOCK
    got = run_command(a, "place jigsaw minecraft:village/plains/town_centers minecraft:bottom 1 8 -60 8", ticks=5)
    assert got["said"] == [tr("commands.place.jigsaw.success", 8, -60, 8)], got["said"]
    assert len(got["blocks"]) > 50 and not [p for p, s in got["blocks"].items() if B["kJigsaw"] - 11 <= s <= B["kJigsaw"] + 11], got["blocks"]
    assert said_one(a, "place jigsaw minecraft:village/plains/town_centers minecraft:top_hat 1 8 -60 8") == failure(tr("commands.place.jigsaw.failed"))
    assert not_there(a, "place jigsaw minecraft:no_pool minecraft:bottom 1 8 -60 8", "minecraft:no_pool", "minecraft:worldgen/template_pool")


@test()
def land_the_biome_of_a_flat_world_is_right_here(srv: Server):
    """/locate biome in a world of one biome (FixedBiomeSource): where one stands, or nowhere."""
    a = _land_start(srv)
    place = {"translate": "chat.square_brackets", "with": [tr("chat.coordinates", 8, "-60", 8)], "color": "green",
             "click_event": {"action": "suggest_command", "command": "/tp @s 8 -60 8"},
             "hover_event": {"action": "show_text", "value": {"translate": "chat.coordinates.tooltip"}}}
    assert said_one(a, "locate biome plains") == tr("commands.locate.biome.success", "minecraft:plains", place, 0)
    assert said_one(a, "locate biome #minecraft:is_overworld") == \
        tr("commands.locate.biome.success", "#minecraft:is_overworld (minecraft:plains)", place, 0)
    assert said_one(a, "locate biome desert") == failure(tr("commands.locate.biome.not_found", "minecraft:desert"))
    line = "locate biome dessert"
    assert run_command(a, line)["said"] == [failure(tr("argument.resource.not_found", "minecraft:dessert", "minecraft:worldgen/biome")), here(line, 20)]


@test(heavy=True, level_type="minecraft:normal", level_seed=20261123)
def land_the_nearest_biome_is_located(srv: Server):
    """/locate biome in a world of terrain: a worker looks, and the answer - a place, its height among it - has that biome."""
    a = srv.client()
    j = join(a, "Alice")
    a.send("player_loaded")
    collect(a, ticks=4)
    make_op(srv, a, "Alice")
    x, y, z = (math.floor(v) for v in j["teleport"]["pos"])

    def located(what: str) -> dict:
        mark = len(a.chat)
        a.send("chat_command", mc.mc_str("locate biome " + what))
        let(a, lambda: len(a.chat) > mark, ticks=20000)
        said = a.said(mark)
        a.mark_chat_read()
        assert len(said) == 1, said
        return said[0]
    found = located("minecraft:desert")
    assert found["translate"] == "commands.locate.biome.success" and found["with"][0] == "minecraft:desert", found
    fx, fy, fz = (int(v) for v in found["with"][1]["with"][0]["with"])
    assert (fx - x) % 32 == 0 and (fz - z) % 32 == 0 and (fy - y) % 64 == 0, (found, (x, y, z))
    assert found["with"][2] == math.floor(math.sqrt((fx - x) ** 2 + (fy - y) ** 2 + (fz - z) ** 2)), found
    # ...and it is there: whoever goes sees it in the chunk.
    taken_to(srv, a, "Alice", fx, 200, fz, 2)
    ch = a.chunks[(fx >> 4, fz >> 4)]
    # (What is found is a cell of four blocks; which blocks have its biome is another matter: the nearest to it.)
    section, corner = ch["sections"][(fy + 64) >> 4]["biomes"], (fy & 12) << 8 | (fz & 12) << 4 | fx & 12
    assert "minecraft:desert" in {BIOMES[mc.paletted_get(section, corner + (y << 8 | z << 4 | x))]
                                  for y in range(4) for z in range(4) for x in range(4)}
    assert located("minecraft:nether_wastes") == failure(tr("commands.locate.biome.not_found", "minecraft:nether_wastes"))


@test()
def land_what_is_saved_can_be_copied():
    """/save-off: no chunk is written as its turn comes, nor leaves; /save-all flush writes them all the same, and when it says so
    all of it is on the disk: a copy of the world made there and then is the world. /save-on, and they are written again."""
    world, copy = tempfile.mkdtemp(prefix="world-saved-"), tempfile.mkdtemp(prefix="world-copy-")
    srv = other = None
    try:
        srv = _started(world=world, autosave_seconds=1, chunk_unload_seconds=1)
        a = _land_start(srv)

        def regions() -> dict:
            out = {}
            for folder, _, files in os.walk(os.path.join(world, "chunks")):
                for name in files:
                    with open(os.path.join(folder, name), "rb") as f:
                        out[name] = hash(f.read())
            return out
        assert said_one(a, "save-off") == tr("commands.save.disabled")
        assert said_one(a, "save-off") == failure(tr("commands.save.alreadyOff"))
        # (What was on its way to the disk by then goes there: it is waited for, and what comes behind it is counted.)
        run_command(a, "save-all flush", ticks=1)
        let(a, lambda: any(m == tr("commands.save.success") for m in a.said(0)))
        a.mark_chat_read()
        was = regions()
        run_command(a, "setblock 4 -60 4 gold_block")
        collect(a, ticks=600)       # (six of its autosaves, and six times what a chunk waits to leave)
        assert regions() == was, "nothing is written while saving is off"
        mark = len(a.chat)
        a.send("chat_command", mc.mc_str("save-all flush"))
        let(a, lambda: len(a.said(mark)) >= 2)
        assert a.said(mark) == [tr("commands.save.saving"), tr("commands.save.success")], a.said(mark)
        a.mark_chat_read()
        shutil.rmtree(copy)
        shutil.copytree(world, copy, ignore=shutil.ignore_patterns("*.tmp"))        # (a file on its way: the players' are written as ever)
        other = _started(world=copy)
        b = other.client()
        j = join(b, "Bob")
        settle(b)
        assert b.block_at((4, -60, 4)) == mc.BLOCK["kGoldBlock"]
        b.close()
        assert other.stop() == 0
        other = None

        assert said_one(a, "save-on") == tr("commands.save.enabled")
        assert said_one(a, "save-on") == failure(tr("commands.save.alreadyOn"))
        run_command(a, "setblock 4 -60 5 gold_block")
        saved = regions()
        let(a, lambda: regions() != saved, ticks=4000)
        # Without `flush`: told when every dimension has handed over what it has.
        mark = len(a.chat)
        a.send("chat_command", mc.mc_str("save-all"))
        let(a, lambda: len(a.said(mark)) >= 2)
        assert a.said(mark) == [tr("commands.save.saving"), tr("commands.save.success")], a.said(mark)
        a.close()
        assert srv.stop() == 0
        srv = None
    finally:
        for one in (srv, other):
            if one:
                one.stop()
        for one in (world, copy):
            shutil.rmtree(one, ignore_errors=True)


@test()
def land_what_has_left_is_saved_with_the_rest():
    """/save-all flush is about chunks that are gone too: one that has just left waits five seconds for others of its region, and is on
    the disk when the line is answered. Two such lines at once are two answers each."""
    world, copy = tempfile.mkdtemp(prefix="world-left-"), tempfile.mkdtemp(prefix="world-copy-")
    srv = other = None
    try:
        srv = _started(world=world, chunk_unload_seconds=1)
        a = _land_start(srv)
        taken_to(srv, a, "Alice", 3000, -50, 3000, 2)
        run_command(a, "setblock 3000 -60 3000 gold_block")
        taken_to(srv, a, "Alice", 6000, -50, 6000, 2)
        for _ in range(4000):
            if _asked(srv, "setblock 3000 -58 3000 air") == "That position is not loaded":
                break
        else:
            raise AssertionError("the chunk never left")
        mark = len(a.chat)
        a.send("chat_command", mc.mc_str("save-off"))
        a.send("chat_command", mc.mc_str("save-all flush"))
        a.send("chat_command", mc.mc_str("save-all flush"))
        let(a, lambda: len(a.said(mark)) >= 5)
        assert sorted(a.said(mark), key=str) == sorted([tr("commands.save.disabled")] + [tr("commands.save.saving"), tr("commands.save.success")] * 2, key=str), a.said(mark)
        shutil.rmtree(copy)
        shutil.copytree(world, copy, ignore=shutil.ignore_patterns("*.tmp"))
        a.close()
        assert srv.stop() == 0
        srv = None
        other = _started(world=copy)
        other.console("forceload add 3000 3000")
        other.typed()
        assert _asked(other, "setblock 3000 -60 3000 gold_block") == "Could not set the block", "it is there already"
        assert other.stop() == 0
        other = None
    finally:
        for one in (srv, other):
            if one:
                one.stop()
        for one in (world, copy):
            shutil.rmtree(one, ignore_errors=True)


@test()
def land_a_save_that_fails_is_said_to_and_the_next_does_not():
    """A file that cannot be written: "Unable to save the game", at once, and the log says which and why. When it can be again, the next
    line saves the game."""
    world = tempfile.mkdtemp(prefix="world-full-")
    srv = None
    try:
        srv = _started(world=world)
        a = _land_start(srv)

        def saved(line: str) -> dict:
            mark = len(a.chat)
            a.send("chat_command", mc.mc_str(line))
            let(a, lambda: len(a.said(mark)) >= 2)
            said = a.said(mark)
            a.mark_chat_read()
            assert len(said) == 2 and said[0] == tr("commands.save.saving"), said
            return said[1]
        assert saved("save-all flush") == tr("commands.save.success")
        blocked = os.path.join(world, f"world.json.{srv.proc.pid}.tmp")       # (what it is written into: a directory has the name)
        os.mkdir(blocked)
        assert saved("save-all flush") == failure(tr("commands.save.failed"))
        assert "cannot write " + os.path.join(world, "world.json") in srv.read_log()
        os.rmdir(blocked)
        assert saved("save-all flush") == tr("commands.save.success")
        assert saved("save-all") == tr("commands.save.success")
        a.close()
        assert srv.stop() == 0
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def land_players_are_saved_while_saving_is_off():
    """/save-off is about chunks. The file of a player who gets off a boat meanwhile is written as ever (PlayerList.saveAll asks for no
    level's noSave), and waits for no chunk to have the boat; a stop writes everything, the boat among it."""
    world = tempfile.mkdtemp(prefix="world-off-")
    srv = None
    try:
        srv = _started(world=world, autosave_seconds=1)
        a = _land_start(srv)
        change_mode(a, "gamemode survival")
        run_command(a, "summon oak_boat 4 -60 4")
        said = run_command(a, "ride Alice mount @e[type=oak_boat,limit=1]")["said"]
        assert said and said[0]["translate"] == "commands.ride.mount.success", said
        path = os.path.join(world, "playerstate", player_file("Alice"))

        def kept() -> bytes:
            try:
                with open(path, "rb") as f:
                    return f.read()
            except FileNotFoundError:
                return b""
        # (Somebody who rides is written with what they ride, five seconds after the last time at the latest.)
        collect(a, ticks=800)
        assert said_one(a, "save-off") == tr("commands.save.disabled")
        said = run_command(a, "ride Alice dismount")["said"]
        assert said and said[0]["translate"] == "commands.ride.dismount.success", said
        run_command(a, "give Alice diamond 5")
        run_command(a, "setblock 4 -60 8 gold_block")
        was = kept()
        let(a, lambda: kept() not in (was, b""), ticks=2000)
        a.close()
        srv.wait_log("Alice left the game")
        assert srv.stop() == 0
        srv = _started(world=world)
        b = srv.client()
        join(b, "Bob")
        settle(b)
        assert b.block_at((4, -60, 8)) == mc.BLOCK["kGoldBlock"], "a stop writes what was held back"
        since = len(srv.read_log())
        srv.console("kill @e[type=oak_boat]")
        srv.wait_log("Killed ", since=since)
        assert "Killed Oak Boat" in srv.read_log()[since:], "one boat, and one only"
        b.close()
        assert srv.stop() == 0
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def land_a_server_that_sleeps_saves_and_one_that_only_reads_does_not():
    """/save-all on the console of a server that nobody is on, and that is paused: it wakes for as long as that takes. And where the
    world is not written at all (elaine.json: saving.world) nobody is told that it was saved."""
    srv = _started(pause_when_empty_seconds=1)
    try:
        srv.wait_log("pausing")
        for line in ("save-all flush", "save-all"):
            since = len(srv.read_log())
            srv.console(line)
            srv.wait_log("Saved the game", since=since)
        assert srv.stop() == 0
        srv = _started(options={"saving.world": "false", "saving.players": "false"})
        assert _asked(srv, "save-all") == "This server does not write its world"
        assert srv.stop() == 0
        srv = None
    finally:
        if srv:
            srv.stop()
