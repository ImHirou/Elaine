# SPDX-License-Identifier: GPL-3.0-or-later
# Dimensions out of data packs (docs/conventions/dimensions.md, "How many there are"): that each is there and a thread runs it, what a client is
# told of it, what is kept of it and what becomes of that when its pack is gone - and the world's own three where a pack says them anew. What
# a row of the table has of a file, and what keeps a server from starting, is the units' to say (tests/unit/packs/worlds_test.cpp).


def _worlds_flat(layers: list, biome: str, of: str = "minecraft:overworld", **more) -> dict:
    """A dimension of layers, (how high, of what), with no structure anywhere."""
    return {"type": of, "generator": {"type": "minecraft:flat", "settings": {
        "layers": [{"height": height, "block": block} for height, block in layers], "biome": biome, "structure_overrides": [], **more}}}


def _worlds_noise(of: str, settings, source: dict) -> dict:
    return {"type": of, "generator": {"type": "minecraft:noise", "settings": settings, "biome_source": source}}


WORLDS_PACK = {
    "x/dimension/arena.json": _worlds_flat([(1, "bedrock"), (3, "sandstone")], "minecraft:desert"),
    "x/dimension/nothing.json": _worlds_flat([], "minecraft:the_void"),
    "x/dimension/every.json": {"type": "minecraft:overworld", "generator": {"type": "minecraft:debug"}}}
WORLDS_OF_IT = ["x:arena", "x:every", "x:nothing"]


def _worlds_type(min_y: int, height: int) -> dict:
    """A dimension type with a sky, as high as that."""
    return {"ambient_light": 0, "coordinate_scale": 1, "has_skylight": True, "has_ceiling": False, "has_ender_dragon_fight": False, "monster_spawn_light_level": 0,
            "monster_spawn_block_light_limit": 0, "logical_height": min(height, 256), "min_y": min_y, "height": height,
            "infiniburn": "#minecraft:infiniburn_overworld"}


def _worlds_biomes(c: Client, joined: dict, chunk: tuple, sections: int = 24) -> set:
    """The biomes of a chunk the client holds, by their names."""
    names = joined["config"]["registries"]["minecraft:worldgen/biome"]
    parsed = mc.parse_chunk(mc.Reader(c.chunks.raw(chunk)), sections=sections)
    return {names[mc.paletted_get(s["biomes"], i)] for s in parsed["sections"] for i in range(0, 4096, 61)}


def _worlds_waits(c: Client, done, what: str) -> list:
    """Ticks pass, whatever they bring, until done() says so: for three quarters of a minute at the most, for what a scenario here waits for never comes
    where a dimension has no game. The places she was put at meanwhile."""
    ends, puts = time.monotonic() + 45, []
    while not done():
        assert time.monotonic() < ends, f"it never came to that {what}: {c.said(0)[-3:]}"
        c.send("ping_request", struct.pack(">q", 0x30D1))
        while (got := c.recv())[0] != "pong_response":
            name, r = got
            if name == "keep_alive":
                c.send("keep_alive", r.take(8))
            elif name == "player_position":
                puts.append({"id": r.varint(), "pos": (r.f64(), r.f64(), r.f64()), "delta": (r.f64(), r.f64(), r.f64()), "rot": (r.f32(), r.f32()),
                             "relative": r.i32()})
                accept_teleport(c, puts[-1])
    return puts


def _worlds_there(c: Client, where: str, since: int) -> list:
    """She is in that dimension - for the first time, or anew, since she had been told of so many levels -, and has the chunks about her."""
    puts = _worlds_waits(c, lambda: len(c.respawns) > since and c.dimension == where and c.chunk_center is not None
                         and set(mc.view_chunks(*c.chunk_center, 2)) <= set(c.chunks), f"she is in {where}")
    c.send("player_loaded")
    return puts


def _worlds_goes(c: Client, where: str, x: float, y: float, z: float) -> dict:
    """A line of hers that takes her into a dimension: what she is told of the level."""
    since = len(c.respawns)
    c.send("chat_command", mc.mc_str(f"execute in {where} run tp @s {x} {y} {z}"))
    puts = _worlds_there(c, where, since)
    assert puts[-1]["pos"] == (x, y, z), puts
    collect(c, ticks=2)     # (blocks change where something lives, and that is no matter)
    c.mark_chat_read()
    return c.respawns[-1]


def _worlds_join(w: _PacksWorld, **args) -> tuple:
    a = w.start(**args).client()
    joined = join(a, "Alice")
    a.send("player_loaded")
    collect(a)
    make_op(w.srv, a, "Alice")
    return a, joined


def _worlds_refused(w: _PacksWorld, **args) -> str:
    """What a server says that does not start."""
    try:
        w.start(**args)
    except RuntimeError as e:
        w.srv = None
        return str(e)
    raise AssertionError(f"it has started with {args}")


@test()
def worlds_a_packs_dimensions_are_there():
    """Three dimensions of a pack - layers, nothing, every state there is -: the login names them behind the world's own, a thread runs each, a line
    may name them and is offered them; who goes there is told the level's type, its sea and that the world is a flat one (which is of the
    overworld), and stands on what the pack says, in its biome. What is built there is there after a restart, and so are who was there, the
    chunks that were forced and the place to come back to. Without the pack the server starts, offers none of them, and who was in one comes to
    the world's spawn; with it all is as it was left."""
    B = mc.BLOCK
    own = [DIMS_OVERWORLD, DIMS_NETHER, DIMS_END]
    with _PacksWorld() as w:
        _ground_pack(w.path, "p", WORLDS_PACK)
        a, joined = _worlds_join(w)
        assert joined["login"]["dimensions"] == own + WORLDS_OF_IT, joined["login"]
        assert _dims_threads(w.srv) in (None, sorted(["tick-overworld", "tick-the_nether", "tick-the_end", "tick-arena", "tick-every", "tick-nothing"]))
        assert suggestions(a, "/execute in x:") == (12, 2, WORLDS_OF_IT)

        told = _worlds_goes(a, "x:arena", 8.5, -60.0, 8.5)
        types = joined["config"]["registries"]["minecraft:dimension_type"]
        assert (told["dimension"], types[told["dimension_type"]], told["sea_level"], told["flat"]) == \
            ("x:arena", "minecraft:overworld", -63 & 0xFFFFFFFF, True), told
        assert [a.block_at((8, y, 8)) for y in range(-64, -58)] == [B["kBedrock"], *[B["kSandstone"]] * 3, AIR, AIR]
        assert _worlds_biomes(a, joined, (0, 0)) == {"minecraft:desert"}
        assert run_command(a, "setblock 3 -60 3 diamond_block")["blocks"] == {(3, -60, 3): B["kDiamondBlock"]}
        assert said_one(a, "forceload add 1000 1000") == tr("commands.forceload.added.single", "[62, 62]", "x:arena")
        assert said_one(a, "spawnpoint @s 5 -60 5")["translate"] == "commands.spawnpoint.success.single"
        # A line reaches into another of them, which nobody is in.
        assert said_one(a, "execute in x:nothing run forceload add 0 0") == tr("commands.forceload.added.single", "[0, 0]", "x:nothing")
        ends = time.monotonic() + 45
        while run_command(a, "execute in x:nothing if loaded 0 70 0")["said"] != [tr("commands.execute.conditional.pass")]:
            assert time.monotonic() < ends, "the chunk that was forced never came"
        assert said_one(a, "execute in x:nothing run setblock 0 70 0 stone") == tr("commands.setblock.success", 0, 70, 0)

        told = _worlds_goes(a, "x:every", 4.5, 72.0, 4.5)
        assert (told["dimension"], told["sea_level"]) == ("x:every", 63), told
        # (Of 37840 states: the next row begins with the 195th - "ceil(sqrt(ALL_BLOCKS.size()))".)
        assert [a.block_at((x, 70, z)) for x, z in ((1, 1), (1, 3), (3, 1), (2, 3), (-1, 3))] == [AIR, B["kStone"], 195, AIR, AIR]
        assert a.block_at((-20, 60, 7)) == B["kBarrier"] and a.block_at((-20, 61, 7)) == AIR
        _worlds_goes(a, "x:nothing", 0.5, 71.0, 0.5)
        assert a.block_at((0, 70, 0)) == B["kStone"] and {a.block_at((9, y, 9)) for y in range(-64, 320)} == {AIR}
        a.close()
        w.stop()

        # Who was there is there again; and dies, and comes back where the arena has a place for her.
        a, joined = _worlds_join(w)
        assert joined["login"]["dimension"] == "x:nothing" and joined["teleport"]["pos"] == (0.5, 71.0, 0.5), (joined["login"], joined["teleport"])
        assert a.block_at((0, 70, 0)) == B["kStone"]
        since = len(a.respawns)
        a.send("chat_command", mc.mc_str("kill @s"))
        _worlds_waits(a, lambda: a.death_message is not None, "she dies")
        a.send("client_command", varint(0))     # PERFORM_RESPAWN
        assert _worlds_there(a, "x:arena", since)[-1]["pos"] == (5.5, -59.9, 5.5), a.respawns[-1]
        settle(a, ticks=2)
        a.mark_chat_read()
        assert a.block_at((3, -60, 3)) == B["kDiamondBlock"]
        assert said_one(a, "forceload query 1000 1000") == tr("commands.forceload.query.success", "[62, 62]", "x:arena")
        a.close()
        w.stop()

        os.rename(os.path.join(w.path, "datapacks", "p"), os.path.join(w.path, "p"))
        a, joined = _worlds_join(w)
        assert (joined["login"]["dimensions"], joined["login"]["dimension"]) == (own, DIMS_OVERWORLD), joined["login"]
        assert "Alice was in x:arena, which this server does not have: it comes to the world's spawn" in w.srv.read_log()
        assert joined["teleport"]["pos"] == SPAWN, joined["teleport"]
        assert said_one(a, "execute in x:arena run list") == failure(tr("argument.dimension.invalid", "x:arena"))
        assert suggestions(a, "/execute in ") == (12, 0, sorted(own))
        a.close()
        w.stop()

        os.rename(os.path.join(w.path, "p"), os.path.join(w.path, "datapacks", "p"))
        a, joined = _worlds_join(w)
        assert joined["login"]["dimensions"] == own + WORLDS_OF_IT and joined["login"]["dimension"] == DIMS_OVERWORLD, joined["login"]
        _worlds_goes(a, "x:arena", 8.5, -60.0, 8.5)
        assert a.block_at((3, -60, 3)) == B["kDiamondBlock"]
        assert said_one(a, "forceload query 1000 1000") == tr("commands.forceload.query.success", "[62, 62]", "x:arena")
        a.close()


@test()
def worlds_none_lies_where_anothers_files_are():
    """The folder of x:a/b lies in that of x:a, beside its regions and what else is kept there. Whatever a pack calls a dimension - as the overworld's
    first region, as another's points of interest -, what was built in each of them is there after a restart. And nobody was ever in x:low, only in
    x:low/in it: its type may say another height at the next start, for no chunk is there that has the old one."""
    B = mc.BLOCK
    arena = WORLDS_PACK["x/dimension/arena.json"]
    wild = [DIMS_OVERWORLD, "minecraft:overworld/r.0.0.rgn", "x:a", "x:a/poi.bin", "x:a/r.0.0.rgn", "x:low/in"]
    files = {**{f"{name.replace(':', '/dimension/')}.json": arena for name in wild[1:]}, "x/dimension/low.json": {**arena, "type": "x:low"}}
    kept = [B["kGoldBlock"], B["kDiamondBlock"], B["kEmeraldBlock"], B["kIronBlock"], B["kLapisBlock"], B["kCoalBlock"]]
    with _PacksWorld() as w:
        _ground_pack(w.path, "p", {**files, "x/dimension_type/low.json": _worlds_type(0, 256)})
        a, joined = _worlds_join(w)
        assert set(joined["login"]["dimensions"]) == {*wild, "x:low", DIMS_NETHER, DIMS_END}, joined["login"]
        for where, block, state in zip(wild, ("gold", "diamond", "emerald", "iron", "lapis", "coal"), kept):
            if where != DIMS_OVERWORLD:
                _worlds_goes(a, where, 8.5, -60.0, 8.5)
            assert run_command(a, f"setblock 3 -58 3 {block}_block")["blocks"] == {(3, -58, 3): state}, where
            if where == "x:a":
                assert run_command(a, "setblock 5 -60 5 lectern")["blocks"], "a point of interest"
        a.close()
        w.stop()

        chunks = os.path.join(w.path, "chunks")
        assert os.path.isfile(os.path.join(chunks, "minecraft", "overworld", "r.0.0.rgn")) and os.path.isfile(os.path.join(chunks, "x", "a", "poi.bin"))
        assert not [f for f in os.listdir(os.path.join(chunks, "x", "low")) if f.startswith("r.")], "somebody was in x:low"
        _ground_pack(w.path, "p", {**files, "x/dimension_type/low.json": _worlds_type(0, 320)})
        a, joined = _worlds_join(w)
        assert joined["login"]["dimension"] == wild[-1], joined["login"]
        for where, state in zip(reversed(wild), reversed(kept)):
            if where != wild[-1]:
                _worlds_goes(a, where, 8.5, -60.0, 8.5)
            assert a.block_at((3, -58, 3)) == state, (where, a.block_at((3, -58, 3)))
        assert said_one(a, "execute in x:a positioned 5 -60 5 run locate poi minecraft:librarian")["translate"] == "commands.locate.poi.success"
        assert said_one(a, "execute in x:low run forceload add 0 0") == tr("commands.forceload.added.single", "[0, 0]", "x:low")
        ends = time.monotonic() + 45
        while run_command(a, "execute in x:low if loaded 0 70 0")["said"] != [tr("commands.execute.conditional.pass")]:
            assert time.monotonic() < ends, "the chunk that was forced never came"
        assert said_one(a, "execute in x:low run setblock 0 300 0 stone") == tr("commands.setblock.success", 0, 300, 0)
        assert "in this world lie" not in w.srv.read_log(), "a chunk of x:low was taken for lost"
        _worlds_goes(a, "x:low", 0.5, 301.0, 0.5)
        assert [a.block_at((0, y, 0)) for y in (-1, 0, 3, 4, 300, 320)] == \
            [B["kVoidAir"], B["kBedrock"], B["kSandstone"], AIR, B["kStone"], B["kVoidAir"]], "a level that begins at nought"
        a.close()
        w.stop()


@test()
def worlds_a_portal_of_a_packs_dimension_leads_as_vanillas_do():
    """A dimension of a pack is neither the nether nor the end (NetherPortalBlock, EndPortalBlock.getPortalDestination, BaseFireBlock.inPortalDimension):
    a fire in a frame of obsidian lights no portal there; a nether portal that is put there leads to the nether, an end portal to the end."""
    B = mc.BLOCK
    with _PacksWorld() as w:
        _ground_pack(w.path, "p", WORLDS_PACK)
        a, _ = _worlds_join(w)
        run_command(a, "gamerule minecraft:fire_spread_radius_around_player 0")
        _worlds_goes(a, "x:arena", 8.5, -60.0, 8.5)
        inside = nether_frame(a, 4, 4, 2, 3)
        got = run_command(a, "setblock 5 -60 4 fire")["blocks"]
        assert got.get((5, -60, 4)) == B["kFire"] and not {B["kNetherPortal"], B["kNetherPortal"] + 1} & set(got.values()), got
        assert len(inside) == 6
        for block, leads_to in (("nether_portal[axis=x]", DIMS_NETHER), ("end_portal", DIMS_END)):
            run_command(a, f"setblock 12 -60 12 {block}")
            since = len(a.respawns)
            a.send("chat_command", mc.mc_str("tp @s 12.5 -60 12.5"))
            _worlds_there(a, leads_to, since)       # (in the nether a portal is looked for, and made)
            _worlds_goes(a, "x:arena", 8.5, -60.0, 8.5)
            run_command(a, "setblock 12 -60 12 air")
        a.close()


@test(heavy=True)
def worlds_what_grows_and_stands_on_layers():
    """FlatLevelSource: a dimension of layers has the structures it names, and what its biome brings where it says so, as a world of terrain has them: a
    village stands on its grass with people in it, and about it are flowers. It is there again after a restart, and what the file does not name is nowhere.
    And in a dimension of every state there is a chest is one, with room in it."""
    B = mc.BLOCK
    land = _worlds_flat([(1, "bedrock"), (62, "stone"), (1, "grass_block"), (1, "short_grass")], "minecraft:plains", features=True,
                        structure_overrides=["minecraft:villages"])
    with _PacksWorld() as w:
        _ground_pack(w.path, "p", {"x/dimension/land.json": land, "x/dimension/every.json": WORLDS_PACK["x/dimension/every.json"]})
        a, _ = _worlds_join(w, level_seed=20261123, random_tick_speed=0)
        assert _structures_told(a, "execute in x:land run locate structure minecraft:stronghold") == \
            failure(tr("commands.locate.structure.not_found", "minecraft:stronghold"))
        x, z = _structures_place(_structures_told(a, "execute in x:land run locate structure minecraft:village_plains"))
        _worlds_goes(a, "x:land", x + 8.5, 40.0, z + 8.5)

        def ground() -> list:
            return [a.block_at((bx, -1, bz)) for bx in range(x - 16, x + 32) for bz in range(z - 16, z + 32)]

        was = ground()
        assert {B["kGrassBlock"], B["kDirtPath"]} <= set(was), "no street of a village"
        above = [a.block_at((bx, 0, bz)) for bx in range(x - 32, x + 48) for bz in range(z - 32, z + 48)]
        flowers = {B[k] for k in ("kDandelion", "kPoppy", "kAzureBluet", "kOxeyeDaisy", "kCornflower", "kRedTulip", "kOrangeTulip", "kWhiteTulip", "kPinkTulip")}
        assert above.count(B["kShortGrass"]) > 1000 and flowers & set(above), "the layer that is laid last, and what the plains bring"
        _worlds_waits(a, lambda: of_type(a, "kVillager"), "somebody lives there")
        a.close()
        w.stop()

        a, joined = _worlds_join(w, random_tick_speed=0)
        assert joined["login"]["dimension"] == "x:land" and ground() == was, joined["login"]
        state = B["kChest"]
        px, pz = 2 * (state // 190) + 1, 2 * (state % 190) + 1      # DebugLevelSource.getBlockStateFor
        _worlds_goes(a, "x:every", px + 0.5, 72.0, pz + 0.5)
        assert a.block_at((px, 70, pz)) == state
        has = shown(said_one(a, f"data get block {px} 70 {pz}")["with"][3])
        assert 'id: "minecraft:chest"' in has and "Items: []" in has, has
        a.close()


@test()
def worlds_a_mineshaft_of_a_flat_world_lies_over_nought():
    """StructurePiecesBuilder.moveBelowSeaLevel counts from ChunkGenerator.getMinY, and FlatLevelSource's is nought wherever its world begins: a mineshaft
    that is placed in a flat world hangs in the air, its lowest block two over nought, and does not lie in the ground at -62."""
    B = mc.BLOCK
    with _PacksWorld() as w:
        a, _ = _worlds_join(w, level_seed=20261123)
        assert said_one(a, "forceload add -112 -112 127 127")["translate"] == "commands.forceload.added.multiple"
        ends = time.monotonic() + 45                    # (a mineshaft stands in chunks that are there, or not at all)
        while any(run_command(a, f"execute if loaded {x} 0 {z}")["said"] != [tr("commands.execute.conditional.pass")] for x in (-112, 127) for z in (-112, 127)):
            assert time.monotonic() < ends, "the chunks that were forced never came"
        # (Where there is nothing but air no air of another kind is put - LevelChunk.setBlockState -, and a mineshaft that has no ground over it is
        # nothing but its hollow - StructurePiece.isInterior -: so there is a floor.)
        assert said_one(a, "fill -24 0 -24 39 0 39 stone")["translate"] == "commands.fill.success"
        said = _structures_told(a, "place structure minecraft:mineshaft 8 -60 8")
        assert said.get("translate") == "commands.place.structure.success", said
        collect(a, ticks=3)
        hollow = {y for x in range(-24, 40, 2) for z in range(-24, 40) for y in range(-64, 24) if a.block_at((x, y, z)) == B["kCaveAir"]}
        assert hollow and min(hollow) == 2 and max(hollow) > 8, sorted(hollow)
        a.close()


@test()
def worlds_who_is_elsewhere_is_told_where_the_world_begins(srv: Server):
    """A flat world says nowhere where it begins: whoever comes into the nether or the end is told the place over the overworld's layers, as those who are there, and
    not one at the height that a world of the level they are in would begin at (LevelData.RespawnData is the server's: sendLevelInfo). So is who logs in there."""
    a = srv.client()
    begins = (DIMS_OVERWORLD, (8, -60, 8), 0.0, 0.0)
    joined = join(a, "Alice")
    assert joined["spawn"] == begins, joined["spawn"]
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    for where in (DIMS_NETHER, DIMS_END):
        got = cross_over(a, f"execute in {where} run tp @s 8.5 70 8.5")
        assert got["spawn"] == begins, (where, got["spawn"])
        settle(a)
    a.close()
    srv.wait_log("Alice left the game")
    joined = join(srv.client(), "Alice")
    assert (joined["login"]["dimension"], joined["spawn"]) == (DIMS_END, begins), (joined["login"], joined["spawn"])


def _worlds_taken(srv: Server, c: Client, where: str, x: int, y: int, z: int) -> None:
    """The console takes Alice to a place of a dimension, and she has the chunks about her. (A world of terrain runs meanwhile: what flows and grows
    is heard when it comes.)"""
    srv.console(f"execute in {where} run tp Alice {x} {y} {z}")
    near = set(mc.view_chunks(x >> 4, z >> 4, 2))
    _worlds_waits(c, lambda: c.dimension == where and c.chunk_center == (x >> 4, z >> 4) and near <= set(c.chunks), f"she is at {x}, {z} in {where}")
    c.send("player_loaded")


@test(heavy=True)
def worlds_a_pack_says_the_three_anew():
    """Packs of terrain say their biomes in dimension/overworld.json, which is ahead of what the world was made with (WorldDimensions.bake): the
    overworld is then of the pack's biomes - on the jar's ground -, and the nether of the pack's settings, in a world that was made without one.
    Without the pack a chunk that is made is the world's own again, and what the pack's were made of stays as it is."""
    B = mc.BLOCK
    gold = {**_noise_settings(_noise_slope(60), _noise_block("gold_block")), "noise": {"min_y": 0, "height": 128}, "sea_level": 20}
    files = {**NOISE_WHOLE, "minecraft/dimension/overworld.json": _worlds_noise(DIMS_OVERWORLD, "minecraft:overworld", {"type": "fixed", "biome": "desert"}),
             "minecraft/dimension/the_nether.json": _worlds_noise(DIMS_NETHER, gold, {"type": "minecraft:fixed", "biome": "minecraft:basalt_deltas"})}

    def comes(srv: Server) -> tuple[Client, dict]:
        c = srv.client()
        c.ignore = {"light_update"}
        joined = join(c, "Alice")
        c.send("player_loaded")
        hears(4, c)
        return c, joined

    def nether(c: Client, chunk: tuple, x: int, z: int) -> list:
        parsed = mc.parse_chunk(mc.Reader(c.chunks.raw(chunk)), sections=16)
        return [mc.chunk_block(parsed, x, y, z, min_y=0) for y in range(256)]

    with _PacksWorld() as w:
        _ground_pack(w.path, "p", files)
        srv = w.start(**NOISE_TERRAIN)
        a, joined = comes(srv)
        assert (joined["login"]["dimensions"], joined["login"]["sea_level"], joined["login"]["is_flat"]) == ([DIMS_OVERWORLD, DIMS_NETHER, DIMS_END], 63, False)
        assert _worlds_biomes(a, joined, a.chunk_center) == {"minecraft:desert"}
        _worlds_taken(srv, a, DIMS_OVERWORLD, 1608, 200, 1608)
        assert _worlds_biomes(a, joined, (100, 100)) == {"minecraft:desert"}
        ground = {a.block_at((1608, y, 1608)) for y in range(-64, 319)}
        assert {B["kBedrock"], B["kStone"], B["kDeepslate"]} <= ground, ground
        _worlds_taken(srv, a, DIMS_NETHER, 8, 70, 8)
        assert a.respawns[-1]["sea_level"] == 20, a.respawns[-1]
        assert _worlds_biomes(a, joined, (0, 0), sections=16) == {"minecraft:basalt_deltas"}
        column = nether(a, (0, 0), 8, 8)
        assert column[:20] == [B["kGoldBlock"]] * 20 and set(column[66:]) == {AIR}, column
        a.close()
        w.stop()

        shutil.rmtree(os.path.join(w.path, "datapacks", "p"))
        srv = w.start(**NOISE_TERRAIN)
        a, joined = comes(srv)
        assert "do not say of world generation what they said" in srv.read_log()
        assert joined["login"]["dimension"] == DIMS_NETHER and joined["login"]["sea_level"] != 20, joined["login"]
        assert nether(a, (0, 0), 8, 8)[:20] == [B["kGoldBlock"]] * 20 and _worlds_biomes(a, joined, (0, 0), sections=16) == {"minecraft:basalt_deltas"}
        _worlds_taken(srv, a, DIMS_NETHER, 1608, 70, 1608)
        assert set(nether(a, (100, 100), 8, 8)) == {AIR}, "a nether that the world was made without"
        _worlds_taken(srv, a, DIMS_OVERWORLD, 1608, 200, 1608)
        assert _worlds_biomes(a, joined, (100, 100)) == {"minecraft:desert"}
        seen = set()
        for x, z in ((-4792, 1608), (4808, -3192)):
            _worlds_taken(srv, a, DIMS_OVERWORLD, x, 200, z)
            seen |= _worlds_biomes(a, joined, (x >> 4, z >> 4))
        assert seen != {"minecraft:desert"}, seen
        a.close()


@test()
def worlds_the_settings_of_a_flat_one_are_read_as_vanilla_writes_them():
    """A server.properties that a vanilla server has written has a backslash before every colon of a value (java.util.Properties.store), and a line is as long
    as what is said in it: a new flat world is of what generator-settings says there. What is no JSON object keeps the server from starting, as it does
    vanilla (GsonHelper.parse in DedicatedServerProperties), and so does a file that is none: no world is made of what nobody has said."""
    B = mc.BLOCK
    says = {"biome": "minecraft:desert", "layers": [{"block": "minecraft:sandstone", "height": 1}] * 150 + [{"block": "minecraft:gold_block", "height": 1}],
            "structure_overrides": []}
    folder = tempfile.mkdtemp(prefix="properties-")
    path = os.path.join(folder, "server.properties")

    def written(settings: str) -> None:
        escaped = "".join("\\" + ch if ch in "\\:=#!" else ch for ch in settings)
        with open(path, "w") as f:
            f.write("#Minecraft server properties\n#Mon Dec 28 01:51:34 EET 2026\ngenerate-structures=false\ngenerator-settings=" + escaped
                    + "\nlevel-type=minecraft\\:flat\nmotd=A \\u00A7cred\\u00A7r one\n")
    try:
        with _PacksWorld() as w:
            for wrong in ("{layers", "3;minecraft:bedrock,2*minecraft:dirt;1", "[]"):
                written(wrong)
                said = _worlds_refused(w, config=path, level_type=None)
                assert "generator-settings is no JSON object" in said, said
                assert not os.path.exists(os.path.join(w.path, "world.json")), wrong
            written(json.dumps(says))
            assert os.path.getsize(path) > 5000        # (longer than the 4095 letters that a line was read by once)
            a, joined = _worlds_join(w, config=path, level_type=None)
            assert joined["login"]["is_flat"] and _worlds_biomes(a, joined, (0, 0)) == {"minecraft:desert"}, joined["login"]
            assert [a.block_at((3, y, 5)) for y in (-64, 85, 86, 87)] == [B["kSandstone"], B["kSandstone"], B["kGoldBlock"], AIR]
            a.close()
    finally:
        shutil.rmtree(folder)


@test()
def worlds_one_that_is_wrong_keeps_the_server_from_starting():
    """A world is made of its dimensions, for good: with one that is none, of a type there is not or that no world may be as high as the server does
    not start, and says which file it is and what is wrong with it. Without that file it starts, and has no other than its own."""
    plain = WORLDS_PACK["x/dimension/arena.json"]
    with _PacksWorld() as w:
        for files, which, says in (({"x/dimension/a.json": {**plain, "type": "x:none"}}, "dimension/a", "Failed to get element x:none from registry minecraft:dimension_type"),
                                   ({"x/dimension/a.json": {"type": "minecraft:overworld", "generator": {"type": "x:swirl"}}}, "dimension/a",
                                    "worldgen/chunk_generator]: x:swirl"),
                                   ({"x/dimension/a.json": {**plain, "type": "x:low"}, "x/dimension_type/low.json": _worlds_type(0, 4080)}, "dimension_type/low",
                                    "Value 4080 outside of range [16:4064] (height)")):
            log = _noise_refused(w, files)
            assert "Failed to load the data packs" in log and f"data/x/{which}.json of file/p" in log and says in log, (says, log[-3000:])
        shutil.rmtree(os.path.join(w.path, "datapacks", "p", "data", "x"))
        a, joined = _worlds_join(w)
        assert joined["login"]["dimensions"] == [DIMS_OVERWORLD, DIMS_NETHER, DIMS_END], joined["login"]
        a.close()


@test()
def worlds_a_new_world_is_of_the_preset_that_is_named():
    """level-type names a preset of worlds, a pack's as well as the jar's (WorldDimensionData.create): the world has the dimensions of that and no other -
    here one more, and no end -, begins on its ground, and has them at the next start too, when the pack is gone and the settings say another. Of
    a flat one generator-settings says what it is of."""
    B = mc.BLOCK
    preset = {"dimensions": {DIMS_OVERWORLD: WORLDS_PACK["x/dimension/arena.json"], DIMS_NETHER: _worlds_flat([(5, "netherrack")], "minecraft:nether_wastes", DIMS_NETHER),
                             "x:moon": _worlds_flat([(2, "end_stone")], "minecraft:the_end")}}
    has = [DIMS_OVERWORLD, DIMS_NETHER, "x:moon"]
    with _PacksWorld() as w:
        _ground_pack(w.path, "p", {"x/worldgen/world_preset/islands.json": preset})
        for again in (False, True):
            a, joined = _worlds_join(w, **({} if again else {"level_type": "x:islands"}))
            assert joined["login"]["dimensions"] == has and joined["login"]["is_flat"], joined["login"]
            assert joined["spawn"][1] == (0, -60, 0) and joined["teleport"]["pos"] == (0.5, -60.0, 0.5), (joined["spawn"], joined["teleport"])
            assert [a.block_at((0, y, 0)) for y in range(-64, -59)] == [B["kBedrock"], *[B["kSandstone"]] * 3, AIR]
            assert said_one(a, f"execute in {DIMS_END} run list") == failure(tr("argument.dimension.invalid", DIMS_END))
            assert suggestions(a, "/execute in ") == (12, 0, has)
            _worlds_goes(a, "x:moon", 0.5, -62.0, 0.5)
            assert a.block_at((0, -63, 0)) == B["kEndStone"]
            _worlds_goes(a, DIMS_OVERWORLD, 0.5, -60.0, 0.5)
            a.close()
            w.stop()
            shutil.rmtree(os.path.join(w.path, "datapacks", "p"), ignore_errors=True)
    with _PacksWorld() as w:
        a, joined = _worlds_join(w, generator_settings=json.dumps({"layers": [{"height": 3, "block": "tuff"}], "biome": "minecraft:taiga", "structure_overrides": []}))
        assert joined["login"]["dimensions"] == [DIMS_OVERWORLD, DIMS_NETHER, DIMS_END] and joined["login"]["is_flat"], joined["login"]
        assert {a.block_at((3, y, 5)) for y in range(-64, -61)} == {B["kTuff"]} and _worlds_biomes(a, joined, (0, 0)) == {"minecraft:taiga"}
        a.close()


@test(heavy=True)
def worlds_what_a_world_is_made_of_is_settled_as_it_is_made():
    """What generator-settings says is read though a pack's dimension/overworld.json is ahead of it: what is wrong in it is said while the world is made, and
    is no reason not to start on the day the pack goes. A pack that says `flat` anew with the ground of the normal one makes a world of that. And a
    world.json that has lost what it says of the dimensions, or of the numbers of what packs brought, is not opened: other ground would lie beside what is there."""
    B = mc.BLOCK
    kept = lambda w: os.path.join(w.path, "world.json")                          # noqa: E731
    with _PacksWorld() as w:
        _ground_pack(w.path, "p", {"minecraft/dimension/overworld.json": _worlds_flat([(2, "gold_block")], "minecraft:desert")})
        a, joined = _worlds_join(w, generator_settings=json.dumps({"biome": "minecraft:desert"}))
        assert a.block_at((3, -63, 5)) == B["kGoldBlock"] and joined["login"]["is_flat"], joined["login"]
        a.close()
        log = w.stop()
        assert re.search("ERROR.*generator-settings: .*No key layers", log), log
        shutil.rmtree(os.path.join(w.path, "datapacks", "p"))
        a, joined = _worlds_join(w)
        # (Where nobody has been: what she stands on was made with the pack.)
        run_command(a, "tp @s 3003.5 -60 3005.5")
        _worlds_waits(a, lambda: (3003 >> 4, 3005 >> 4) in a.chunks, "has the chunk about her")
        assert [a.block_at((3003, y, 3005)) for y in range(-64, -59)] == [B["kBedrock"], B["kDirt"], B["kDirt"], B["kGrassBlock"], AIR]
        a.close()
    with _PacksWorld() as w:
        normal = _worlds_noise("minecraft:overworld", "minecraft:overworld", {"type": "minecraft:multi_noise", "preset": "minecraft:overworld"})
        _ground_pack(w.path, "p", {"minecraft/worldgen/world_preset/flat.json": {"dimensions": {
            DIMS_OVERWORLD: normal, "x:moon": _worlds_flat([(2, "end_stone")], "minecraft:the_end")}}})
        srv = w.start(level_type=":flat", level_seed=1)
        srv.wait_log("the world begins at", timeout=180)        # (it is one of terrain: its first chunks are made)
        a = srv.client()
        joined = join(a, "Alice")
        assert joined["login"]["dimensions"] == [DIMS_OVERWORLD, "x:moon"] and not joined["login"]["is_flat"], joined["login"]
        a.close()
        w.stop()
        with open(kept(w)) as f:
            whole = json.load(f)
        assert whole["format"] == 4 and whole["dimensions"][DIMS_OVERWORLD] == "generator" and whole["generator"]["type"] == "noise", whole
        lost = {"registries": "does not say which", "dimensions": "is not what this server writes"}
        for what, why in [*lost.items(), (DIMS_OVERWORLD, lost["dimensions"])]:
            less = json.loads(json.dumps(whole))
            del (less if what in lost else less["dimensions"])[what]
            with open(kept(w), "w") as f:
                json.dump(less, f)
            said = _worlds_refused(w)
            assert why in said, said
            with open(kept(w)) as f:
                assert json.load(f) == less, "it has written what it does not open"


@test()
def worlds_a_layer_of_chests_is_one_of_chests():
    """The layers of a flat world are laid without a block entity, and each is there as soon as somebody asks for it (Level.getBlockEntity:
    EntityCreationType.IMMEDIATE): a chest of a layer opens, a line finds it, a hopper gives into a barrel nobody has looked into, a dispenser that a signal
    comes to clicks. What is put into one is there at the next start."""
    settings = {"biome": "minecraft:plains", "structure_overrides": [], "layers": [
        {"height": 1, "block": block} for block in ("bedrock", "barrel", "dispenser", "chest")]}
    chest = (3, -61, 3)
    with _PacksWorld() as w:
        a, _ = _worlds_join(w, generator_settings=json.dumps(settings))
        run_command(a, "tick freeze")
        click(a, chest, 1, seq=1)
        collect(a)
        assert a.window and a.window["type"] == "kGeneric9x3" and a.window["slots"][:27] == [None] * 27, a.window
        close_window(a)
        settle(a)
        assert "stone" in str(said_one(a, "item replace block 3 -61 3 container.4 with stone 5"))
        # A line that sets the block that is there already, with a tag (BlockInput.place): as it was, and turned.
        for x, how in ((5, ""), (6, "[facing=east]")):
            assert said_one(a, f'setblock {x} -61 1 chest{how}{{Items:[{{Slot:2b,id:"minecraft:apple",count:7}}]}}')["translate"] == "commands.setblock.success", how
            assert _worlds_holds(a, (x, -61, 1), "2 apple*7"), how
        # Two of them that become a pair are looked into together, from whichever nobody has asked for.
        run_command(a, "setblock 1 -61 3 chest[type=left]")
        click(a, (1, -61, 3), 1, seq=2)
        collect(a)
        assert a.window and a.window["type"] == "kGeneric9x6", a.window
        close_window(a)
        settle(a)
        # One that nobody has asked for yet: by a line of each kind.
        assert "chest" in str(said_one(a, "data get block 5 -61 5 id"))
        assert said_one(a, "execute if block 6 -61 6 chest{x:6} run list")["translate"] == "commands.list.players"
        assert "dirt" in str(said_one(a, "item replace block 7 -61 7 container.0 with dirt"))
        assert said_one(a, "data get block 8 -64 8") == failure(tr("commands.data.block.invalid"))
        # A hopper over a barrel of the ground, in the place of a dispenser.
        run_command(a, 'setblock 9 -62 9 hopper[facing=down]{Items:[{Slot:0b,id:"minecraft:gravel",count:1}]}')
        step_game(a, 2)
        assert "minecraft:gravel" in tag_of(a, (9, -63, 9), "Items[0].id")
        # A dispenser of the ground with nothing in it fails, and is heard to.
        events = len(a.level_events)
        run_command(a, "setblock 11 -61 11 redstone_block")
        step_game(a, 5)
        assert (1001, (11, -62, 11)) in [(e[0], e[1]) for e in a.level_events[events:]], a.level_events[events:]
        a.close()
        w.stop()
        a, _ = _worlds_join(w)
        click(a, chest, 1, seq=1)
        collect(a)
        assert a.window and a.window["slots"][:27] == [None] * 4 + [plain("kStone", 5)] + [None] * 22, a.window
        a.close()


def _worlds_draws(halves: tuple) -> tuple:
    """Xoroshiro128PlusPlus.nextLong, and what is left behind it."""
    turned = lambda v, n: (v << n | v >> 64 - n) & (1 << 64) - 1              # noqa: E731
    lo, hi = halves
    drawn = (turned((lo + hi) & (1 << 64) - 1, 17) + lo) & (1 << 64) - 1
    hi ^= lo
    return drawn, (turned(lo, 49) ^ hi ^ (hi << 21 & (1 << 64) - 1), turned(hi, 28))


def _worlds_count(c: Client, condition: str) -> int:
    """How many `/execute if` counts."""
    said = said_one(c, f"execute if {condition}")
    if said == failure(tr("commands.execute.conditional.fail")):
        return 0
    assert said["translate"] == "commands.execute.conditional.pass_count", (condition, said)
    return said["with"][0]


def _worlds_holds(c: Client, pos: tuple, *stacks: str) -> bool:
    """Whether the block there holds these stacks, "4 diamond*5", and no others."""
    items = "data block {} {} {} Items".format(*pos)
    each = [re.fullmatch(r"(\d+) (\w+)\*(\d+)", stack).groups() for stack in stacks]
    return _worlds_count(c, f"{items}[]") == len(each) and all(
        _worlds_count(c, f'{items}[{{Slot:{slot}b,id:"minecraft:{name}",count:{n}}}]') == 1 for slot, name, n in each)


WORLDS_FULL = 'chest{Items:[{Slot:4b,id:"minecraft:diamond",count:5}]}'


def _worlds_far(w: _PacksWorld, rows: list) -> None:
    """A world with a full chest at (656, -60, z) of each of these rows, and nobody near any."""
    a, _ = _worlds_join(w)
    run_command(a, f"forceload add 656 {rows[0]} 656 {rows[-1]}")
    collect(a, ticks=5)
    for z in rows:
        assert said_one(a, f"setblock 656 -60 {z} {WORLDS_FULL}")["translate"] == "commands.setblock.success", z
    run_command(a, "forceload remove all")
    a.close()
    w.stop()


@test()
def worlds_what_a_line_has_just_brought_holds_what_it_held():
    """A line waits for a chunk that is not here (/fill, /execute if blocks) and goes on with it in the same breath: by then what stands in it has been
    read, whoever asks for it - a filter, a comparison, a comparator and a hopper beside it, a condition, /item, a block that takes its place. An empty chest
    that was made there would be in the place of the full one, for good. Each in a row of chunks of its own, whose ends alone are loaded."""
    row = {name: 565 + 16 * i for i, name in enumerate(("filter", "one", "other", "comparator", "hopper", "asked", "put", "broken"))}
    brings = "fill 560 -50 {0} 720 -50 {0} stone replace bedrock"        # (there is none: it only waits for the chunks)
    lines = [f"forceload add 560 {z}" for z in row.values()] + [f"forceload add 720 {z}" for z in row.values()] + [
        'fill 560 -60 {0} 720 -60 {0} stone replace chest{{CustomName:"none"}}'.format(row["filter"]),
        "execute if blocks 560 -60 {0} 720 -60 {0} 560 -60 {1} all run tag @a add same".format(row["one"], row["other"]),
        brings.format(row["comparator"]), "setblock 655 -60 {} comparator[facing=east]".format(row["comparator"]),
        "setblock 655 -60 {} stone".format(row["comparator"] - 1),
        brings.format(row["hopper"]), 'setblock 655 -60 {} hopper[facing=east]{{Items:[{{Slot:0b,id:"minecraft:gravel",count:1}}]}}'.format(row["hopper"]),
        brings.format(row["asked"]), "execute if data block 656 -60 {} Items".format(row["asked"]),
        brings.format(row["put"]), "item replace block 656 -60 {} container.0 with stone 2".format(row["put"]),
        brings.format(row["broken"]), "setblock 656 -60 {} air destroy".format(row["broken"])]
    with _PacksWorld() as w:
        _worlds_far(w, list(row.values()))
        _packs_write(w.path, "p", {"t/function/go.mcfunction": lines})
        for start in ("as it was brought", "out of the file"):
            a, _ = _worlds_join(w)
            if start == "as it was brought":
                run_command(a, "function t:go", ticks=10)
                assert _worlds_count(a, "entity @a[tag=same]") == 1, "two rows that are the same are not"
                run_command(a, f"forceload add 656 {row['filter']} 656 {row['broken']}")
            collect(a, ticks=5)
            for name, z in row.items():
                if name != "broken":
                    more = {"hopper": ["0 gravel*1"], "put": ["0 stone*2"]}.get(name, [])
                    assert _worlds_holds(a, (656, -60, z), *more, "4 diamond*5"), (start, name, tag_of(a, (656, -60, z), "Items"))
            assert _worlds_count(a, "data block 655 -60 {} {{OutputSignal:1}}".format(row["comparator"])) == 1, start
            assert _worlds_count(a, 'entity @e[type=item,x=656.5,y=-60,z={}.5,distance=..3,nbt={{Item:{{id:"minecraft:diamond",count:5}}}}]'.format(
                row["broken"])) == 1, start
            a.close()
            w.stop()


@test()
def worlds_what_is_saved_as_a_line_brings_it_is_saved_whole():
    """/save-all is heard by a game with its mail, and the lines that come behind it in that loop may bring chunks and change them: what is written of those
    is all that was in them. (Which loop that is the hub says: so every loop from the asking on has a row of its own, until it is said to be done.)"""
    rows = [565 + 16 * i for i in range(40)]
    with _PacksWorld() as w:
        _worlds_far(w, rows)
        _packs_write(w.path, "p", {f"t/function/row{i}.mcfunction": [f"fill 560 -63 {z} 720 -63 {z} stone"] for i, z in enumerate(rows)})
        a, _ = _worlds_join(w)
        for x in (560, 720):
            run_command(a, f"forceload add {x} {rows[0]} {x} {rows[-1]}")
        collect(a, ticks=5)
        said = run_command(a, "save-all", ticks=1)["said"]
        for i in range(len(rows)):
            said += run_command(a, f"function t:row{i}", ticks=1)["said"]
            if tr("commands.save.success") in said:
                break
        a.close()
        w.stop()
        a, _ = _worlds_join(w)
        run_command(a, f"forceload add 656 {rows[0]} 656 {rows[-1]}")
        collect(a, ticks=5)
        lost = [z for z in rows if not _worlds_holds(a, (656, -60, z), "4 diamond*5")]
        assert not lost, (i, lost)
        a.close()


@test()
def worlds_half_a_chest_beside_what_is_no_half_is_a_chest():
    """DoubleBlockCombiner.combineWithNeigbour: the other half of a chest is the same block, of the other type and the same facing - or there is none.
    `strict` lays half a one beside anything: a hopper takes out of it and a comparator reads it as the single chest that it is."""
    beside = ["bell", "furnace", "chest", "chest[type=left,facing=north]", "chest[type=right,facing=south]", "trapped_chest[type=right,facing=north]"]
    with _PacksWorld() as w:
        a, _ = _worlds_join(w)
        run_command(a, "tick freeze")
        # (Bells and furnaces have numbers that no chest has.)
        run_command(a, "fill 0 -50 0 15 -42 15 daylight_detector")
        run_command(a, "fill 0 -41 0 15 -38 15 furnace")
        for i, what in enumerate(beside):
            z = 2 + 2 * i
            run_command(a, f"setblock 9 -60 {z} {what} strict")
            run_command(a, f'setblock 8 -60 {z} chest[type=left,facing=north]{{Items:[{{Slot:0b,id:"minecraft:diamond",count:3}}]}} strict')
            run_command(a, f"setblock 8 -61 {z} hopper[facing=down]")
            run_command(a, f"setblock 7 -60 {z} comparator[facing=east]")
            run_command(a, f"setblock 6 -60 {z} stone")
        step_game(a, 4)
        for i, what in enumerate(beside):
            z = 2 + 2 * i
            assert _worlds_holds(a, (8, -60, z), "0 diamond*2") and _worlds_holds(a, (8, -61, z), "0 diamond*1"), (what, tag_of(a, (8, -60, z), "Items"))
            assert _worlds_count(a, f"data block 7 -60 {z} {{OutputSignal:1}}") == 1, what
        # ...and one whose other half it is.
        run_command(a, 'setblock 13 -60 2 chest[type=right,facing=north]{Items:[{Slot:0b,id:"minecraft:emerald",count:3}]} strict')
        run_command(a, 'setblock 12 -60 2 chest[type=left,facing=north]{Items:[{Slot:0b,id:"minecraft:diamond",count:3}]} strict')
        run_command(a, "setblock 12 -61 2 hopper[facing=down]")
        step_game(a, 1)
        assert _worlds_holds(a, (12, -61, 2), "0 emerald*1"), tag_of(a, (12, -61, 2), "Items")
        a.close()


WORLDS_CHESTS = {"biome": "minecraft:plains", "structure_overrides": [],
                 "layers": [{"height": 1, "block": block} for block in ("bedrock", "stone", "chest")]}


@test()
def worlds_who_looks_into_a_chest_of_the_ground_leaves_it_so():
    """A comparator looks whenever what is beside it has changed - in the middle of what a hopper does with a stack, a crafter, a brewing stand. At its back is
    a chest of a layer, which nobody has asked for: it is empty, and none is made there and then, for all that the others have in hand would move. (A dozen of
    each: somewhere among them the chests do not fit any more where they are.)"""
    at = [(2 + 4 * (i % 4), 2 + 4 * (i // 4)) for i in range(12)]
    comparator = "setblock {x1} -62 {z} comparator[facing=east]"
    kinds = {
        "a hopper takes": (1, ['setblock {x} -61 {z} barrel{{Items:[{{Slot:0b,id:"minecraft:diamond",count:10}}]}}', "setblock {x} -62 {z} hopper[facing=down]", comparator],
                           {-61: ["0 diamond*9"], -62: ["0 diamond*1"]}),
        "a stack falls into one": (1, ['setblock {x} -62 {z} hopper[facing=down]{{Items:[{{Slot:0b,id:"minecraft:stone",count:60}}]}}', comparator,
                                       'summon item {x}.5 -61.2 {z}.5 {{Item:{{id:"minecraft:stone",count:20}},NoGravity:1b}}'], {-62: ["0 stone*64", "1 stone*16"]}),
        "a crafter gives": (8, ['setblock {x} -62 {z} barrel{{Items:[{{Slot:0b,id:"minecraft:oak_planks",count:62}}]}}',
                                'setblock {x} -61 {z} crafter[orientation=down_north]{{Items:[{{Slot:0b,id:"minecraft:oak_log",count:3}}]}}', comparator,
                                "setblock {x} -60 {z} redstone_block"], {-62: ["0 oak_planks*64", "1 oak_planks*2"], -61: ["0 oak_log*2"]}),
        "a brewing stand burns": (3, ['setblock {x} -62 {z} brewing_stand{{Items:[{{Slot:4b,id:"minecraft:blaze_powder",count:3}},{{Slot:3b,id:"minecraft:nether_wart",count:2}},'
                                      '{{Slot:0b,id:"minecraft:potion",count:1,components:{{"minecraft:potion_contents":{{potion:"minecraft:water"}}}}}}]}}', comparator],
                                  {-62: ["0 potion*1", "3 nether_wart*2", "4 blaze_powder*2"]})}
    for kind, (ticks, lines, then) in kinds.items():
        with _PacksWorld() as w:
            a, _ = _worlds_join(w, generator_settings=json.dumps(WORLDS_CHESTS))
            run_command(a, "tick freeze")
            for line in lines:
                for x, z in at:
                    run_command(a, line.format(x=x, x1=x + 1, z=z), ticks=1)
            step_game(a, ticks)
            for x, z in at:
                for y, stacks in then.items():
                    assert _worlds_holds(a, (x, y, z), *stacks), (kind, x, y, z, tag_of(a, (x, y, z), "Items"))
            assert _worlds_count(a, "entity @e[type=item]") == 0, kind
            a.close()


@test()
def worlds_a_hopper_takes_what_lies_on_a_block_and_not_on_a_container():
    """HopperBlockEntity.suckInItems looks for items only where there is no container over it: not on a chest, though that holds nothing - of a layer, whom nobody
    has asked for, as any other -, but on a campfire, a sensor, a head, which have a block entity and are none. And what falls onto a floor of hoppers is in the
    one it falls onto (HopperBlock.entityInside)."""
    settings = {**WORLDS_CHESTS, "layers": [*WORLDS_CHESTS["layers"], {"height": 1, "block": "hopper"}]}
    stone = '{Item:{id:"minecraft:stone",count:20},NoGravity:1b}'
    with _PacksWorld() as w:
        a, _ = _worlds_join(w, generator_settings=json.dumps(settings))
        run_command(a, "tick freeze")
        # Of the layers: a hopper of theirs that something falls into, a chest of theirs with a hopper under it; and one that was put there.
        run_command(a, f"summon item 8.5 -60.2 8.5 {stone}")
        for x, chest in ((3, None), (5, "chest[facing=south]")):
            run_command(a, f"setblock {x} -61 3 air")
            if chest:
                run_command(a, f"setblock {x} -62 3 {chest}")
            run_command(a, f"setblock {x} -63 3 hopper[facing=down]")
            run_command(a, f"summon item {x}.5 -61.1 3.5 {stone}")
        # A chest beside one of the layer's: they are a pair, and what is in the one is taken from under the other, whom nobody has asked for.
        run_command(a, 'setblock 12 -62 3 chest[type=right]{Items:[{Slot:0b,id:"minecraft:emerald",count:3}]}')
        run_command(a, "setblock 11 -63 3 hopper[facing=down]")
        for x, block in ((3, "campfire[lit=false]"), (5, "daylight_detector"), (7, "skeleton_skull")):
            run_command(a, f"setblock {x} -61 12 stone")
            run_command(a, f"setblock {x} -60 12 hopper[facing=down]")
            run_command(a, f"setblock {x} -59 12 {block}")
            run_command(a, f"summon item {x}.5 -58.4 12.5 {stone}")
        step_game(a, 2)
        assert _worlds_holds(a, (8, -61, 8), "0 stone*20"), tag_of(a, (8, -61, 8), "Items")
        assert _worlds_holds(a, (11, -63, 3), "0 emerald*1") and _worlds_holds(a, (12, -62, 3), "0 emerald*2"), tag_of(a, (11, -63, 3), "Items")
        for x in (3, 5):
            assert _worlds_count(a, f"entity @e[type=item,x={x}.5,y=-61.1,z=3.5,distance=..1]") == 1 and _worlds_holds(a, (x, -63, 3)), x
        for x in (3, 5, 7):
            assert _worlds_holds(a, (x, -60, 12), "0 stone*20"), (x, tag_of(a, (x, -60, 12), "Items"))
        a.close()


@test()
def worlds_a_vanilla_world_of_a_preset_is_taken_over():
    """An import takes the dimensions that a world was made with (world_gen_settings.dat, WorldDimensions.CODEC): x:moon is in no pack, only there; the nether is
    of layers; and an end is not named, so there is none. What lies in their regions is there, and beyond it each goes on as it was made; so too at the next
    start, out of this server's own files. It goes on raining, a stopwatch runs on, and a sequence gives what it would have given next."""
    import gzip
    B = mc.BLOCK
    has = [DIMS_OVERWORLD, DIMS_NETHER, "x:moon"]

    def flat(of: str, block: str, biome: str) -> dict:
        its = _worlds_flat([(1, "minecraft:bedrock"), (2, block)], biome, of)
        its["generator"]["settings"].update(features=mc.Byte(0), lakes=mc.Byte(0))
        return its
    with _PacksWorld() as w:
        anvil_world(w.path)
        with open(os.path.join(w.path, "data", "minecraft", "world_gen_settings.dat"), "wb") as f:
            f.write(gzip.compress(anvil_named({"DataVersion": mc.META["world_version"], "data": {"seed": mc.Long(42), "generate_structures": mc.Byte(1), "dimensions": {
                DIMS_OVERWORLD: flat(DIMS_OVERWORLD, "minecraft:sandstone", "minecraft:desert"),
                DIMS_NETHER: flat(DIMS_NETHER, "minecraft:netherrack", "minecraft:crimson_forest"),
                "x:moon": flat(DIMS_OVERWORLD, "minecraft:end_stone", "minecraft:the_end")}}})))
        halves = (0x118891B52E65D271, 0x3FBD5E2C1C6A8F03)
        for name, data in (("weather", {"clear_weather_time": 0, "rain_time": 90000, "thunder_time": 80000, "raining": mc.Byte(1), "thundering": mc.Byte(0)}),
                           ("random_sequences", {"salt": 5, "include_world_seed": mc.Byte(0), "sequences": {"x:seq": {"source": mc.LongArray(halves)}}}),
                           ("stopwatches", {"stopwatches": {"x:w": mc.Long(7_000_000)}})):
            with open(os.path.join(w.path, "data", "minecraft", f"{name}.dat"), "wb") as f:
                f.write(gzip.compress(anvil_named({"DataVersion": mc.META["world_version"], "data": data})))
        # What vanilla was in the middle of: a button that is held for thirty ticks yet, a spring in a chunk that never ticked, and still water over magma.
        # (Water runs seven blocks: from where these are it leaves the gold nowhere, and does not come to where the ground is looked at.)
        button = lambda held: {"id": "minecraft:stone_button", "properties": {"face": "floor", "facing": "north", "powered": held}}    # noqa: E731
        busy = anvil_chunk(0, 0, {(4, 4, 4): button("true"), (12, 4, 12): "minecraft:water", (15, 3, 13): "minecraft:magma_block", (15, 4, 13): "minecraft:water"},
                           ground="minecraft:gold_block")
        busy["block_ticks"] = [{"i": "minecraft:stone_button", "x": 4, "y": -60, "z": 4, "t": 30, "p": 0}]
        busy["PostProcessing"] = [[mc.Short(x | 4 << 4 | z << 8) for x, z in ((12, 12), (15, 13))], *[[]] * 23]
        anvil_region(os.path.join(w.path, "dimensions", "x", "moon", "region", "r.0.0.mca"),
                     {(x, z): anvil_chunk(x, z, ground="minecraft:gold_block") if x or z else busy for x in range(2) for z in range(2)})
        for start in ("taken over", "its own"):
            a, joined = _worlds_join(w)
            assert joined["login"]["dimensions"] == has and joined["login"]["is_flat"], (start, joined["login"])
            # (Asked of the overworld: at the second start she is where she left, and it rains in no nether.)
            assert said_one(a, 'execute in minecraft:overworld if predicate {type:"minecraft:weather_check",raining:true,thundering:false}') == tr(
                "commands.execute.conditional.pass"), start
            assert 7000 <= float(said_one(a, "stopwatch query x:w")["with"][-1]) < 7600, start
            # (Xoroshiro128PlusPlus.nextLong; nextInt(bound): the low 32 bits of it by the bound, and of that the high ones.)
            drawn, halves = _worlds_draws(halves)
            assert said_one(a, "random value 1..1000000 x:seq")["with"][-1] == ((drawn & 0xFFFFFFFF) * 1000000 >> 32) + 1, start
            _worlds_goes(a, "x:moon", 8.5, -59.0, 8.5)
            assert [a.block_at((8, y, 8)) for y in (-64, -63, -62, -61, -60)] == [B["kBedrock"], *[B["kGoldBlock"]] * 3, AIR], start      # (what was there)
            assert [a.block_at((-3, y, 8)) for y in (-64, -63, -62, -61)] == [B["kBedrock"], *[B["kEndStone"]] * 2, AIR], start           # (what is made)
            collect(a, ticks=40)
            assert said_one(a, "execute if block 4 -60 4 stone_button[face=floor,powered=false]") == tr("commands.execute.conditional.pass"), start
            assert said_one(a, "execute if block 13 -60 12 water[level=1]") == tr("commands.execute.conditional.pass"), start
            assert said_one(a, "execute if block 15 -60 13 bubble_column[drag=true]") == tr("commands.execute.conditional.pass"), start
            _worlds_goes(a, DIMS_NETHER, 0.5, 5.0, 0.5)
            assert [a.block_at((0, y, 0)) for y in range(4)] == [B["kBedrock"], *[B["kNetherrack"]] * 2, AIR], start
            assert said_one(a, f"execute in {DIMS_END} run list") == failure(tr("argument.dimension.invalid", DIMS_END))
            a.close()
            w.stop()
