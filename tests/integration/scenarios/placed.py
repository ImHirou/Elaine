# SPDX-License-Identifier: GPL-3.0-or-later
# Features of world generation that a data pack brings (docs/conventions/world-generation.md, "Features of data packs"): placed by a line, by a
# sapling, and in every chunk that is made - and what becomes of the server where one is no feature, or has no end. That what each type does is
# vanilla's is the units' to say (tests/unit/packs/placed_test.cpp) and the probe's (tools/vanilla/feature_probe.py -k pack).

PLACED_LAYER = {"feature": {"type": "fill_layer", "height": 300, "state": {"id": "gold_block"}}, "placement": []}     # (y 236 of the overworld)
PLACED_TERRAIN = {"level_type": "minecraft:normal", "level_seed": 20261123, "generate_structures": "false", "generate_nether_and_end": "false"}


def _placed_world(w: _PacksWorld, files: dict, **args) -> Client:
    _ground_pack(w.path, "p", files)
    return _packs_op(w.start(**args))


def _placed_refused(w: _PacksWorld, files: dict, **args) -> str:
    """The log of a server that this pack keeps from starting."""
    _ground_pack(w.path, "p", files)
    try:
        w.start(**args)
    except RuntimeError as e:
        w.srv = None
        assert str(e).startswith("server exited with 1:"), e
        return str(e)
    raise AssertionError("it has started")


@test()
def placed_a_line_places_what_a_pack_brings():
    """`/place feature` knows the names that a pack brings, and offers them; what each is made of - another of the pack's, by its name, by a tag,
    or written out - is placed, and one of the jar's that the pack says anew is the pack's. A place where nothing comes of it is answered as ever."""
    stone = {"type": "simple_block", "to_place": {"id": "stone"}}
    up = [{"type": "offset", "x": 0, "y": 1, "z": 0}]
    files = {"x/worldgen/feature/one.json": stone,
             "x/worldgen/feature/tower.json": {"type": "sequence", "features": "#x:floors"},
             "x/tags/worldgen/placed_feature/floors.json": {"values": ["x:ground", "x:first"]},
             "x/worldgen/placed_feature/ground.json": {"feature": "x:one", "placement": []},
             "x/worldgen/placed_feature/first.json": {"feature": {"type": "simple_block", "to_place": "x:roof"}, "placement": up},
             "x/worldgen/block_state_provider/roof.json": {"type": "simple", "state": {"id": "oak_slab", "properties": {"type": "top"}}},
             "x/worldgen/feature/never.json": {"type": "simple_block", "to_place": {"id": "torch"}},      # (on nothing it cannot stand)
             "minecraft/worldgen/feature/oak.json": {"type": "simple_block", "to_place": {"id": "clay"}}}
    with _PacksWorld() as w:
        a = _placed_world(w, files)
        x, y, z = (int(v) for v in SPAWN)
        at = (x + 3, y, z)
        line = "place feature x:tower %d %d %d" % at
        assert said_one(a, line)["translate"] == "commands.place.feature.success"
        settle(a)
        assert a.block_at(at) == mc.BLOCK["kStone"], a.block_at(at)
        run_command(a, f"execute if block {at[0]} {at[1] + 1} {at[2]} oak_slab[type=top] run tag @s add roofed")
        assert "roofed" in _entity_tag(a, "@s", "Tags")
        assert said_one(a, "place feature oak %d %d %d" % (x + 4, y, z))["translate"] == "commands.place.feature.success"
        settle(a)
        assert a.block_at((x + 4, y, z)) == mc.BLOCK["kClay"]
        assert said_one(a, "place feature x:never %d %d %d" % (x, y + 9, z)) == failure(tr("commands.place.feature.failed"))
        assert suggestions(a, "/place feature x:t")[2] == ["x:tower"]


@test(random_tick_speed=0)
def placed_a_sapling_grows_into_what_a_pack_says():
    """Bone meal on an oak's sapling, which the pack has grow into a pillar of three: it stands where the sapling stood, and what is a block with a
    shape of its own took that from the blocks beside it. One that places nothing leaves the sapling."""
    pillar = {"type": "block_column", "direction": "up", "allowed_placement": {"type": "true"}, "prioritize_tip": False,
              "layers": [{"height": 3, "provider": {"id": "hay_block"}}]}
    files = {f"minecraft/worldgen/feature/{name}.json": pillar for name in ("oak", "fancy_oak", "oak_bees_005", "fancy_oak_bees_005")}
    files |= {f"minecraft/worldgen/feature/{name}.json": {"type": "simple_block", "to_place": {"id": "lily_pad"}} for name in ("birch", "birch_bees_005")}
    with _PacksWorld() as w:
        a = _placed_world(w, files)
        x, y, z = (int(v) for v in SPAWN)
        run_command(a, f"setblock {x + 2} {y - 1} {z} dirt")
        run_command(a, f"setblock {x + 2} {y} {z} oak_sapling[stage=1]")
        run_command(a, f"setblock {x + 2} {y - 1} {z + 2} dirt")
        run_command(a, f"setblock {x + 2} {y} {z + 2} birch_sapling[stage=1]")
        give(a, 36, I["kBoneMeal"], 64)
        for i in range(60):         # (forty-five times of a hundred it does something)
            for j, at in enumerate(((x + 2, y, z), (x + 2, y, z + 2))):
                if j or a.block_at(at) != mc.BLOCK["kHayBlock"]:
                    click(a, at, 1, seq=2 * i + j + 1)
                    hears(2, a)
            if i > 12 and a.block_at((x + 2, y, z)) == mc.BLOCK["kHayBlock"]:
                break
        assert [a.block_at((x + 2, y + i, z)) for i in range(4)] == [mc.BLOCK["kHayBlock"]] * 3 + [mc.BLOCK["kAir"]]
        sapling = a.block_at((x + 2, y, z + 2))
        assert mc.BLOCK["kBirchSapling"] <= sapling < mc.BLOCK["kBirchSapling"] + 2, sapling


@test(random_tick_speed=0)
def placed_a_sapling_whose_tree_a_filter_took_stays():
    """A pack may take the game's own trees away (`filter` in its pack.mcmeta): then a square of saplings asks for one that is not there, takes the
    bone meal, and stays what it is."""
    with _PacksWorld() as w:
        _ground_pack(w.path, "p", {"x/worldgen/feature/one.json": {"type": "simple_block", "to_place": {"id": "stone"}}},
                     blocks=["worldgen/feature/pale_oak_bonemeal[.]json"])
        a = _packs_op(w.start())
        x, y, z = (int(v) for v in SPAWN)
        square = [(x + dx, y, z + dz) for dx in (2, 3) for dz in (0, 1)]
        for at in square:
            run_command(a, f"setblock {at[0]} {y - 1} {at[2]} dirt")
            run_command(a, f"setblock {at[0]} {y} {at[2]} pale_oak_sapling[stage=1]")
        give(a, 36, I["kBoneMeal"], 64)
        for i in range(30):
            click(a, square[0], 1, seq=i + 1)
            hears(2, a)
        for at in square:
            assert mc.BLOCK["kPaleOakSapling"] <= a.block_at(at) < mc.BLOCK["kPaleOakSapling"] + 2, (at, a.block_at(at))


def _placed_heights(a: Client, chunks: list, state: int) -> set:
    """At which heights of these chunks a block of the state is."""
    out = set()
    for cx, cz in chunks:
        for y in range(-64, 320):
            if a.block_at((cx * 16 + 3, y, cz * 16 + 11)) == state:
                out.add(y)
    return out


@test(heavy=True)
def placed_every_chunk_has_what_a_pack_says():
    """One of the jar's placed features, which every biome of the overworld has, said anew by a pack: every chunk that is made has the pack's - and
    a chunk is a function of the seed and its place with a pack as without one: made by one worker or by four it is the same, block for block."""
    seen = []
    for workers in (1, 4):
        with _PacksWorld() as w:
            _ground_pack(w.path, "p", {"minecraft/worldgen/placed_feature/freeze_top_layer.json": PLACED_LAYER})
            srv = w.start(worker_threads=workers, view_distance=3, start_timeout=60, **PLACED_TERRAIN)
            srv.console("tick freeze")
            a = srv.client()
            x, _, z = (math.floor(v) for v in join(a, "Alice")["teleport"]["pos"])
            a.send("player_loaded")
            near = [((x >> 4) + dx, (z >> 4) + dz) for dx in (-1, 0, 1) for dz in (-1, 0, 1)]
            let(a, lambda: all(c in a.chunks for c in near), ticks=2000)
            assert _placed_heights(a, near, mc.BLOCK["kGoldBlock"]) == {236}
            seen.append([a.block_at((cx * 16 + dx, y, cz * 16 + dz)) for cx, cz in near for dx in range(0, 16, 3) for dz in range(0, 16, 5) for y in range(-64, 240)])
    assert seen[0] == seen[1], sum(p != q for p, q in zip(*seen))


@test()
def placed_a_mistake_keeps_the_server_from_starting():
    """What a world is made of is there for good, so a feature that is none stops the start, and the log says which pack, which file and what is
    wrong with it: a type there is not, a number out of its range, a feature that is made of itself - and one that names another which is wrong is not
    said to be."""
    stone = {"type": "simple_block", "to_place": {"id": "stone"}}
    for name, bad, says in (("feature/a", {"type": "nonsense"}, "minecraft:nonsense"),
                            ("placed_feature/b", {"feature": stone, "placement": [{"type": "count", "count": 5000}]}, "count"),
                            ("placed_feature/c", {"feature": {"type": "sequence", "features": ["x:c"]}, "placement": []}, "x:c is made of itself")):
        with _PacksWorld() as w:
            log = _placed_refused(w, {f"x/worldgen/{name}.json": bad, "x/worldgen/feature/good.json": stone,
                                      "x/worldgen/feature/names_it.json": {"type": "sequence", "features": ["x:" + name.split("/")[1]]}
                                      if name.startswith("placed") else stone})
            assert f"x/worldgen/{name}.json" in log and "file/p" in log and says in log, log
            assert "names_it" not in log, log


@test()
def placed_what_has_no_end_is_stopped():
    """A feature of features of features, each as many times as may be: a line places what there is room for in a tick, and the game goes on - as it
    does behind a sapling that grows into the like."""
    stone, many = {"type": "simple_block", "to_place": {"id": "stone"}}, [{"type": "count", "count": 4096}]
    endless = stone
    for _ in range(12):
        endless = {"type": "sequence", "features": [{"feature": endless, "placement": many}]}
    column = {"type": "block_column", "direction": "up", "allowed_placement": {"type": "true"}, "prioritize_tip": False,
              "layers": [{"height": 2147483647, "provider": {"id": "hay_block"}}] * 2}
    # (The dearest there are, a hundred thousand times each: they are paid for as what they are, and not as so many blocks.)
    often = many + [{"type": "count", "count": 4096}]
    berg = {"type": "sequence", "features": [{"feature": {"type": "iceberg", "state": {"id": "packed_ice"}}, "placement": often}]}
    blobs = {"type": "sequence", "features": [{"feature": {"type": "netherrack_replace_blobs", "target": {"id": "dirt"}, "state": {"id": "clay"}, "radius": 12},
                                               "placement": often}]}
    with _PacksWorld() as w:
        a = _placed_world(w, {"x/worldgen/feature/endless.json": endless, "x/worldgen/feature/column.json": column,
                              "x/worldgen/feature/berg.json": berg, "x/worldgen/feature/blobs.json": blobs})
        for name in ("endless", "column", "berg", "blobs"):
            run_command(a, f"place feature x:{name}", ticks=40)
        settle(a, ticks=5)
        assert said_one(a, "seed")["translate"] == "commands.seed.success"
