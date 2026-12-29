# SPDX-License-Identifier: GPL-3.0-or-later
# Worlds of noise that a data pack makes otherwise (docs/conventions/data-packs.md, "Worlds of noise"): what the ground is of, how high it lies,
# what is on it, where its caves are and where a player first stands - and what becomes of the server where a file of theirs is wrong or has no
# end. That it is vanilla's to the bit is the units' to say (tests/unit/packs/generation_golden_test.cpp) and the probe's
# (tools/vanilla/terrain_probe.py --pack).

NOISE_TERRAIN = {"level_type": "minecraft:normal", "level_seed": 20261123, "generate_structures": "false", "generate_nether_and_end": "false",
                 "start_timeout": 60}
NOISE_AT_ALL = {"temperature": 0, "vegetation": 0, "continents": 0, "erosion": 0, "depth": 0, "ridges": 0, "chunk_surface_level": 0}


def _noise_settings(density, rule, ground: str = "stone", **more) -> dict:
    """Settings of a world whose ground is where this function is above nothing: of this block, where the rule says nothing of it."""
    return {"noise": {"min_y": -64, "height": 384}, "default_fluid": "water",
            "noise_router": {**NOISE_AT_ALL, "final_density": density},
            "material_rule": {"type": "sequence", "sequence": [rule, _noise_block(ground)]}, "spawn_target": [], "sea_level": 63,
            "disable_mob_generation": False, "legacy_random_source": False, **more}


def _noise_slope(top: int) -> dict:
    """Above nothing up to y `top`, and not from there on; a hundredth a block."""
    return {"type": "gradient", "axis": "y", "from_coordinate": top - 1000, "to_coordinate": top + 1000, "from_value": 10, "to_value": -10}


def _noise_cells(xz: int, y: int) -> dict:
    """What is between the corners of cells so wide and so high, along straight lines. (`input`: of what.)"""
    line = lambda size: {"mode": "interpolate_linear", "cell_size": size}
    return {"type": "upscale", "x": line(xz), "y": line(y), "z": line(xz)}


def _noise_block(name: str) -> dict:
    return {"type": "block", "result_state": name}


def _noise_if(condition, then) -> dict:
    return {"type": "condition", "if_true": condition, "then_run": then}


NOISE_ON_TOP = {"type": "stone_depth", "offset": 0, "add_surface_depth": False, "secondary_depth_range": 0, "surface_type": "floor"}
NOISE_LOWEST = {"type": "vertical_gradient", "random_name": "x:floor", "true_at_and_below": {"above_bottom": 0},
                "false_at_and_above": {"above_bottom": 5}}
NOISE_NEVER = {"type": "cave", "probability": 0.0, "y": {"absolute": 0}, "count": 1, "thickness": 1.0, "room_vertical_radius_multiplier": 1.0,
               "horizontal_radius_multiplier": 1.0, "vertical_radius_multiplier": 1.0, "floor_level": -1.0}
# The jar's carvers told to do nothing, and those of its features that leave a hollow.
NOISE_WHOLE = {**{f"minecraft/worldgen/carver/{name}.json": NOISE_NEVER for name in ("cave", "cave_extra_underground", "canyon")},
               **{f"minecraft/worldgen/placed_feature/{name}.json": {"feature": {"type": "no_op"}, "placement": []}
                  for name in ("amethyst_geode", "lake_lava_underground", "lake_lava_surface", "monster_room", "monster_room_deep")}}


def _noise_joined(srv: Server) -> tuple[Client, tuple]:
    """Alice in the world, and the block she stands in. (The world runs: what flows, grows and falls in it comes when it likes.)"""
    a = srv.client()
    a.ignore = {"light_update"}
    at = join(a, "Alice")["teleport"]["pos"]
    a.send("player_loaded")
    hears(4, a)
    return a, tuple(math.floor(v) for v in at)


def _noise_world(w: _PacksWorld, files: dict, still: bool = False, **args) -> tuple[Client, tuple]:
    """`still`: the game stands before anybody comes, so the ground is what was generated, and not what has flowed over it since: a spring's
    water goes a block in five ticks, and how many pass before a chunk is there is the workers' to say."""
    _ground_pack(w.path, "p", files)
    srv = w.start(**{**NOISE_TERRAIN, **args})
    if still:
        srv.console("tick freeze")
        srv.typed()
    return _noise_joined(srv)


def _noise_near(a: Client, at: tuple, reach: int = 1) -> list:
    """The chunks about a place, there."""
    near = [((at[0] >> 4) + dx, (at[2] >> 4) + dz) for dx in range(-reach, reach + 1) for dz in range(-reach, reach + 1)]
    hears_until(lambda: all(c in a.chunks for c in near), a, what="the chunks about her came")
    return near


def _noise_column(a: Client, x: int, z: int, low: int = -64, high: int = 319) -> list:
    return [a.block_at((x, y, z)) for y in range(low, high + 1)]


@test(heavy=True)
def noise_the_ground_is_what_a_pack_says():
    """The overworld's settings said anew: the ground is of tuff and as high as the pack's function says, hills of its own noise on it; what lies on
    top is the pack's rule, what is lowest too, and up to the pack's sea stands the pack's fluid. A player comes in on that ground."""
    hills = {"type": "add", "left": _noise_slope(80), "right": {"type": "noise", "noise": "x:hills", "xz_scale": 1.0, "y_scale": 0.0}}
    rule = {"type": "sequence", "sequence": [_noise_if(NOISE_LOWEST, _noise_block("bedrock")), "x:top"]}
    files = {**NOISE_WHOLE, "minecraft/worldgen/noise_settings/overworld.json":
                 _noise_settings(hills, rule, "tuff", default_fluid="lava", sea_level=78),
             "x/worldgen/noise/hills.json": {"base_octave": -5, "octave_count": 2, "base_amplitude": 0.08},
             "x/worldgen/material_rule/top.json": _noise_if("x:on_top", _noise_block("gold_block")),
             "x/worldgen/material_condition/on_top.json": NOISE_ON_TOP}
    air, tuff, lava, gold, bedrock = (mc.BLOCK[k] for k in ("kAir", "kTuff", "kLava", "kGoldBlock", "kBedrock"))
    with _PacksWorld() as w:
        a, stands = _noise_world(w, files, view_distance=3)
        assert a.block_at((stands[0], stands[1] - 1, stands[2])) == gold and a.block_at(stands) == air, stands
        heights = set()
        for cx, cz in _noise_near(a, stands):
            for x, z in ((cx * 16 + 1, cz * 16 + 3), (cx * 16 + 9, cz * 16 + 12)):
                column = _noise_column(a, x, z)
                top = max(y for y, state in enumerate(column) if state not in (air, lava)) - 64
                heights.add(top)
                assert column[0] == bedrock and tuff in column[5:] and not {bedrock, air, lava, gold} & set(column[5:top + 64]), (x, z, column)
                assert column[top + 64] == gold, (x, z, top, column[top + 60:top + 70])
                above = column[top + 65:]
                assert above == [lava] * max(77 - top, 0) + [air] * (len(above) - max(77 - top, 0)), (x, z, top, above[:12])
        assert len(heights) > 3 and min(heights) > 60 and max(heights) < 100, heights


@test(heavy=True)
def noise_a_chunk_is_the_same_whoever_makes_it():
    """A world of the pack's own functions - cells of a size that the jar has none of, a choice between them, a cache, caves cut out of it, rules by
    noise -: made by one worker or by four it is the same, block for block, and so it is on another day: a chunk is a function of the seed and its
    place, with a pack as without one."""
    bumpy = {**_noise_cells(8, 4), "input": {
        "type": "add", "left": {"type": "cache", "input": _noise_slope(70)}, "right": {"type": "noise", "noise": "x:big", "xz_scale": 1, "y_scale": 1}}}
    odd = {**_noise_cells(3, 5), "input": {
        "type": "sub", "left": _noise_slope(90), "right": {"type": "square", "input": {"type": "noise", "noise": "x:big", "xz_scale": 2, "y_scale": 2}}}}
    density = {"type": "range_choice", "input": {"type": "noise", "noise": "x:big", "xz_scale": 0.5, "y_scale": 0}, "min_inclusive": -10,
               "max_exclusive": 0, "when_in_range": bumpy, "when_out_of_range": odd}
    veins = {"type": "noise_threshold", "noise": "x:big", "min_threshold": -0.1, "max_threshold": 0.1, "is_3d": True}
    files = {"minecraft/worldgen/noise_settings/overworld.json": _noise_settings(density, _noise_if(veins, _noise_block("calcite"))),
             "x/worldgen/noise/big.json": {"base_octave": -5, "octave_count": 3},
             "minecraft/worldgen/carver/cave.json": {
                 "type": "cave", "probability": 1.0, "y": {"type": "uniform", "min_inclusive": {"above_bottom": 8}, "max_inclusive": {"absolute": 60}},
                 "count": 4, "thickness": {"type": "uniform", "min_inclusive": 1.0, "max_exclusive": 3.0}, "room_vertical_radius_multiplier": 0.6,
                 "horizontal_radius_multiplier": 1.0, "vertical_radius_multiplier": 1.0, "floor_level": -0.7}}
    seen, kinds = [], set()
    for workers in (1, 4):
        with _PacksWorld() as w:
            a, stands = _noise_world(w, files, still=True, worker_threads=workers, view_distance=2)
            near = _noise_near(a, stands)
            seen.append([a.block_at((cx * 16 + dx, y, cz * 16 + dz)) for cx, cz in near for dx in range(0, 16, 3) for dz in range(0, 16, 5)
                         for y in range(-64, 140)])
            kinds |= set(seen[-1])
    assert {mc.BLOCK[k] for k in ("kAir", "kStone", "kCalcite")} <= kinds and mc.BLOCK["kDeepslate"] not in kinds, kinds
    assert seen[0] == seen[1], sum(p != q for p, q in zip(*seen))


@test(heavy=True)
def noise_a_cave_is_where_a_biome_says():
    """What digs in a chunk is what its biome's carvers say: with those of the jar's biomes told to do nothing the ground is whole from the lowest
    layer to the top, and with one that a pack says anew there are hollows in it - where the pack's carver begins, and nowhere above."""
    # (With a sea under the world: else what is dug beneath it would be full of water.)
    solid = _noise_settings(_noise_slope(100), _noise_if(NOISE_LOWEST, _noise_block("bedrock")), sea_level=-64)
    files = {**NOISE_WHOLE, "minecraft/worldgen/noise_settings/overworld.json": solid}
    always = {**NOISE_NEVER, "probability": 1.0, "count": 3, "thickness": 3.0, "y": {"type": "uniform", "min_inclusive": {"absolute": 8}, "max_inclusive": {"absolute": 24}}}
    hollows = []
    for carver in (NOISE_NEVER, always):
        with _PacksWorld() as w:
            a, stands = _noise_world(w, {**files, "minecraft/worldgen/carver/cave.json": carver}, view_distance=3)
            open_at = set()
            for cx, cz in _noise_near(a, stands):
                for dx in range(0, 16, 3):
                    for dz in range(0, 16, 3):
                        open_at |= {y for y in range(-60, 60) if a.block_at((cx * 16 + dx, y, cz * 16 + dz)) in (mc.BLOCK["kAir"], mc.BLOCK["kCaveAir"])}
            hollows.append(open_at)
    assert hollows[0] == set(), hollows[0]
    assert hollows[1] and 8 <= (min(hollows[1]) + max(hollows[1])) / 2 <= 30, hollows[1]


def _noise_refused(w: _PacksWorld, files: dict) -> str:
    """The log of a server that this pack keeps from starting."""
    _ground_pack(w.path, "p", files)
    try:
        w.start(**NOISE_TERRAIN)
    except RuntimeError as e:
        w.srv = None
        assert str(e).startswith("server exited with 1:"), e
        return str(e)
    raise AssertionError("it has started")


@test()
def noise_a_mistake_keeps_the_server_from_starting():
    """What the ground is made of is there for good, so a file of it that is none stops the start, and the log says which pack, which file and what is
    wrong with it: a function of no kind there is, one that names nothing, a noise out of its range, settings whose height is no number of sections, a
    function made of itself, one that would never be worked out."""
    stone = _noise_block("stone")
    find = {"type": "noise", "noise": "surface", "xz_scale": 1, "y_scale": 1}
    for _ in range(3):
        find = {"type": "find_top_surface", "density": find, "upper_bound": 4000, "lower_bound": -4000, "cell_height": 1}
    overworld = "minecraft/worldgen/noise_settings/overworld.json"
    for files, named, says in (
            ({"x/worldgen/density_function/a.json": {"type": "nonsense"}}, "x/worldgen/density_function/a.json", "minecraft:nonsense"),
            ({"x/worldgen/density_function/a.json": {"type": "abs", "input": "x:nobody"}}, "x/worldgen/density_function/a.json", "x:nobody"),
            ({"x/worldgen/noise/a.json": {"base_octave": 99}}, "x/worldgen/noise/a.json", "base_octave"),
            ({overworld: {**_noise_settings(0, stone), "noise": {"min_y": -64, "height": 100}}}, overworld, "height has to be a multiple of 16"),
            ({overworld: _noise_settings("x:a", stone), "x/worldgen/density_function/a.json": {"type": "abs", "input": "x:a"}},
             "minecraft:overworld", "It is made of itself"),
            ({overworld: _noise_settings(find, stone)}, "minecraft:overworld", "It takes longer to work out than a server has")):
        with _PacksWorld() as w:
            log = _noise_refused(w, files)
            assert "Failed to load the data packs" in log and named in log and says in log, (says, log)


@test(heavy=True)
def noise_a_reload_leaves_the_ground_as_it_is():
    """A pack that says another ground, there since the world runs: behind `/reload` a chunk that nobody has seen is still made of what the server
    started with - a world is not made of two halves in the middle of a run -, and the next start makes the pack's, and says in the log that new
    chunks may not meet the old ones."""
    gold = {**NOISE_WHOLE, "minecraft/worldgen/noise_settings/overworld.json": _noise_settings(_noise_slope(100), _noise_block("gold_block"))}
    with _PacksWorld() as w:
        a, _ = _noise_joined(w.start(**NOISE_TERRAIN))
        _ground_pack(w.path, "p", gold)
        w.srv.console("reload")
        w.srv.console("datapack list available")    # (which is answered behind it, when a worker has read them)
        w.srv.wait_log("no more data packs available")
        taken_to(w.srv, a, "Alice", 1608, 200, 1608, 2)
        there = _noise_column(a, 1608, 1608)
        assert mc.BLOCK["kDeepslate"] in there and mc.BLOCK["kGoldBlock"] not in there, there
        a.close()
        w.stop()
        a, _ = _noise_joined(w.start(**NOISE_TERRAIN))
        assert "do not say of world generation what they said" in w.srv.read_log(), w.srv.read_log()[-3000:]
        taken_to(w.srv, a, "Alice", -1592, 200, 1608, 2)
        there = _noise_column(a, -1592, 1608)
        assert there[:164] == [mc.BLOCK["kGoldBlock"]] * 164 and set(there[164:]) == {mc.BLOCK["kAir"]}, \
            [(y - 64, state) for y, state in enumerate(there) if state != mc.BLOCK["kGoldBlock" if y < 164 else "kAir"]]
