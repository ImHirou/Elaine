# SPDX-License-Identifier: GPL-3.0-or-later
# Dimensions of another height than the game's three: up to 4064 blocks (docs/conventions/dimensions.md, "How high one is"). What a chunk knows of its
# sections in each of the ways it is laid out is the units' to say (tests/unit/tall_test.cpp); here somebody lives in such a world.


def _tall_type(min_y: int, height: int, **more) -> dict:
    return {"ambient_light": 0.0, "coordinate_scale": 1.0, "has_skylight": True, "has_ceiling": False, "has_ender_dragon_fight": False,
            "monster_spawn_light_level": 0, "monster_spawn_block_light_limit": 0, "logical_height": height, "min_y": min_y, "height": height,
            "infiniburn": "#minecraft:infiniburn_overworld", **more}


def _tall_pack(world: str, min_y: int, height: int) -> None:
    """A dimension x:tower of layers - bedrock, twenty of stone, grass - that lies from min_y up."""
    _ground_pack(world, "p", {"x/dimension_type/tall.json": _tall_type(min_y, height),
                              "x/dimension/tower.json": _worlds_flat([(1, "bedrock"), (20, "stone"), (1, "grass_block")], "minecraft:plains", "x:tall")})


def _tall_join(w: _PacksWorld, **args) -> tuple:
    """(Something runs, falls or grows here at any moment, the light of it with it.)"""
    a = w.start(**args).client()
    a.ignore = {"light_update"}
    joined = join(a, "Alice")
    a.send("player_loaded")
    _packs_hear(a, ticks=4)
    make_op(w.srv, a, "Alice")
    return a, joined


def _tall_light(c: Client, pos: tuple, sky: bool = False) -> int | None:
    """The light a client was sent of a block, with its chunk; None: of its section it was sent none."""
    low, sections = c.heights[c.dimension]
    x, y, z = pos
    held = c.chunks.of((x >> 4, z >> 4), sections)["light"]["sky" if sky else "block"].get(((y - low) >> 4) + 1)
    return None if held is None else mc.light_get(held, x & 15, y & 15, z & 15)


def _tall_again(c: Client, x: int, y: int, z: int) -> None:
    """She goes far away and comes back: what she holds of the chunks here is what the server has of them by now."""
    run_command(c, "tp @s 3000.5 ~ 3000.5", ticks=8)
    _packs_until(lambda: (187, 187) in c.chunks, "she has the chunks there", c)
    run_command(c, f"tp @s {x + 0.5} {y} {z + 0.5}", ticks=8)
    _packs_until(lambda: (x >> 4, z >> 4) in c.chunks, "she has the chunks here", c)


@test()
def tall_a_world_of_4064_blocks():
    """A dimension as high as any may be: a client is sent all of its 254 sections, with heights of twelve bits and the light of each. She builds at the top
    and is told where it ends, and digs at the bottom. Up there it is as anywhere: a lamp shines, water runs down, sand falls, grass spreads, a cow that is put in
    the air lands. After a restart all of it is there. Then she falls out of the bottom, and dies of that."""
    B, I = mc.BLOCK, mc.ITEM
    low, high = -2032, 2031
    with _PacksWorld() as w:
        _tall_pack(w.path, low, 4064)
        a, joined = _tall_join(w)
        a.heights["x:tower"] = (low, 254)
        cross_over(a, f"execute in x:tower run tp @s 8.5 {low + 22} 8.5")
        parsed = a.chunks.of((0, 0), 254)
        assert [s["non_air"] for s in parsed["sections"]] == [16 * 256, 6 * 256] + [0] * 252
        assert {len(v) for v in parsed["heightmaps"].values()} == {52} and set(parsed["heightmaps"]) == {1, 4, 5}, "Mth.ceillog2(4064 + 1): five to a long"
        assert {mc.heightmap_get(v, i, 12) for v in parsed["heightmaps"].values() for i in range(256)} == {22}
        assert [a.block_at((8, y, 8)) for y in (low, low + 1, low + 20, low + 21, low + 22, 0, high)] == \
            [B["kBedrock"], B["kStone"], B["kStone"], B["kGrassBlock"], AIR, AIR, AIR]
        assert _tall_light(a, (8, low + 22, 8), sky=True) == 15 and _tall_light(a, (8, low + 21, 8), sky=True) == 0

        # The top: a block in the last place there is, and none over it.
        run_command(a, f"setblock 8 {high - 1} 8 stone")
        run_command(a, f"fill 6 {high - 2} 6 10 {high - 2} 10 glass")
        run_command(a, f"tp @s 8.5 {high + 1} 6.5")
        give(a, 36, I["kGlowstone"], 64)
        a.send("set_carried_item", struct.pack(">h", 0))
        click(a, (8, high - 1, 8), 1, 1)
        assert collect(a).get((8, high, 8)) == B["kGlowstone"]
        mark = len(a.chat)
        click(a, (8, high, 8), 1, 2)
        assert collect(a).get((8, high + 1, 8)) == B["kVoidAir"]
        assert [m[1] for m in a.chat[mark:]] == [{**tr("build.tooHigh", high), "color": "red"}] * 2, a.chat[mark:]
        a.mark_chat_read()
        assert said_one(a, f"setblock 8 {high + 1} 8 stone") == failure(tr("argument.pos.outofworld"))
        dig(a, (9, high - 2, 9), 3)
        assert collect(a).get((9, high - 2, 9)) == AIR

        # What goes on up there.
        run_command(a, "tp @s 8.5 1500 8.5")
        run_command(a, "fill 0 1490 0 15 1490 15 dirt")
        run_command(a, "setblock 3 1490 3 grass_block")
        run_command(a, "setblock 12 1496 12 sand")
        run_command(a, "setblock 4 1501 12 stone")  # (it is cold up there: water that nothing covers is ice at any moment)
        run_command(a, "setblock 4 1500 12 water")
        run_command(a, "summon cow 12.5 1494 3.5 {Tags:[\"c\"]}")
        run_command(a, "gamerule minecraft:random_tick_speed 400")
        _packs_until(lambda: sum(a.block_at((x, 1490, z)) == B["kGrassBlock"] for x in range(16) for z in range(16)) > 3, "the grass has spread", a)
        run_command(a, "gamerule minecraft:random_tick_speed 0")
        _packs_until(lambda: a.block_at((12, 1491, 12)) == B["kSand"], "the sand lies on the dirt", a)
        _packs_until(lambda: (a.block_at((4, 1491, 12)) or 0) in range(B["kWater"], B["kWater"] + 16), "the water has run down", a)
        _packs_until(lambda: run_command(a, "execute as @e[tag=c,x=12.5,y=1491,z=3.5,distance=..8] at @s if block ~ ~-0.5 ~ #minecraft:dirt")["said"]
                     == [tr("commands.execute.conditional.pass")], "the cow stands on the ground", a)

        # The bottom, and what is under it.
        run_command(a, f"tp @s 8.5 {low + 22} 8.5")
        run_command(a, f"fill 5 {low + 1} 5 5 {low + 21} 5 air")
        run_command(a, f"tp @s 5.5 {low + 1} 5.5")
        dig(a, (5, low, 5), 4)
        assert collect(a).get((5, low, 5)) == AIR
        a.close()
        w.stop()

        a, joined = _tall_join(w)
        a.heights["x:tower"] = (low, 254)
        if a.dimension != "x:tower":
            cross_over(a, f"execute in x:tower run tp @s 8.5 {high - 3} 8.5")
        assert "cannot be read" not in w.srv.read_log()
        _packs_until(lambda: (0, 0) in a.chunks, "she has the chunk", a)
        assert [a.block_at(p) for p in ((8, high, 8), (8, high - 1, 8), (9, high - 2, 9), (5, low, 5), (12, 1491, 12))] == \
            [B["kGlowstone"], B["kStone"], AIR, AIR, B["kSand"]]
        assert _tall_light(a, (8, high, 8)) == 15 and _tall_light(a, (9, high, 9)) == 13, "the lamp's light, in the highest section there is"

        # And out of it.
        change_mode(a, "gamemode survival")
        run_command(a, f"tp @s 5.5 {low - 70} 5.5")
        _packs_until(lambda: a.death_message is not None, "she is out of the world, and that is death", a)
        assert a.death_message["translate"] == "death.attack.outOfWorld", a.death_message
        a.mark_chat_read()
        a.close()


@test()
def tall_a_low_world():
    """A dimension of 128 blocks: heights of eight bits - what a client of such a level reads them by -, and its top is where it is."""
    B = mc.BLOCK
    with _PacksWorld() as w:
        _tall_pack(w.path, 0, 128)
        a, _ = _tall_join(w)
        a.heights["x:tower"] = (0, 8)
        cross_over(a, "execute in x:tower run tp @s 8.5 22 8.5")
        parsed = a.chunks.of((0, 0), 8)
        assert {len(v) for v in parsed["heightmaps"].values()} == {32} and len(parsed["sections"]) == 8
        assert {mc.heightmap_get(v, i, 8) for v in parsed["heightmaps"].values() for i in range(256)} == {22}
        assert run_command(a, "setblock 3 127 3 stone")["blocks"] == {(3, 127, 3): B["kStone"]}
        assert said_one(a, "setblock 3 128 3 stone") == failure(tr("argument.pos.outofworld"))
        _tall_again(a, 8, 22, 8)
        parsed = a.chunks.of((0, 0), 8)
        assert mc.heightmap_get(parsed["heightmaps"][1], 3 + 3 * 16, 8) == 128
        a.close()


@test()
def tall_a_world_grows_and_shrinks():
    """The pack says the dimension's type anew between two starts: what was built is where it was, over and under it there is air where nothing was made
    yet, and what is made now is made to the new bottom. Back at the old height what lay beyond it is not there - and is there again with the pack, in
    every chunk in which no block has changed since: who came and went meanwhile is no change."""
    B = mc.BLOCK
    with _PacksWorld() as w:
        _tall_pack(w.path, -64, 384)
        a, _ = _tall_join(w)
        cross_over(a, "execute in x:tower run tp @s 8.5 -42 8.5")
        for line in ("setblock 3 -60 3 diamond_block", "setblock 3 319 3 gold_block", "setblock 4 100 4 chest", "setblock 40 100 8 bell"):
            run_command(a, line)
        a.close()
        w.stop()

        def comes(low: int, height: int) -> Client:
            shutil.rmtree(os.path.join(w.path, "datapacks", "p"))
            _tall_pack(w.path, low, height)
            c, joined = _tall_join(w)
            assert joined["login"]["dimension"] == "x:tower", joined["login"]
            c.heights["x:tower"] = (low, height // 16)
            _packs_until(lambda: {(0, 0), (2, 0)} <= set(c.chunks), "she has the chunks", c)
            return c

        a = comes(-128, 1024)
        assert "the chunks of x:tower in this world lie from -64 to 320, and its dimension type says from -128 to 896 now" in w.srv.read_log()
        want = [(3, -60, 3), (3, 319, 3), (3, -64, 3), (3, -65, 3), (3, -43, 3), (3, -42, 3), (3, 320, 3), (40, 100, 8)]
        first = [a.block_at(p) for p in want]
        assert first[:7] == [B["kDiamondBlock"], B["kGoldBlock"], B["kBedrock"], AIR, B["kGrassBlock"], AIR, AIR] and first[7] not in (AIR, None), first
        assert said_one(a, "data get block 4 100 4 id") is not None
        for x in (3, 19, 35):
            run_command(a, f"setblock {x} 800 3 emerald_block")
        run_command(a, 'summon cow 24.5 -42 8.5 {NoAI:1b,PersistenceRequired:1b,Tags:["old"]}')
        run_command(a, "tp @s 1000.5 -100 1000.5", ticks=8)
        _packs_until(lambda: (62, 62) in a.chunks, "a chunk that is made now", a)
        assert [a.block_at((1000, y, 1000)) for y in (-128, -127, -107, -106, -64)] == [B["kBedrock"], B["kStone"], B["kGrassBlock"], AIR, AIR]
        run_command(a, "tp @s 8.5 -42 8.5", ticks=8)
        a.close()
        w.stop()

        a = comes(-64, 384)
        assert [a.block_at(p) for p in want[:3]] == [B["kDiamondBlock"], B["kGoldBlock"], B["kBedrock"]]
        assert said_one(a, "kill @e[tag=old]")["translate"] == "commands.kill.success.single"
        run_command(a, 'summon pig 25.5 -42 8.5 {NoAI:1b,PersistenceRequired:1b,Tags:["new"]}')
        run_command(a, "setblock 35 -42 3 stone")
        a.close()
        w.stop()

        a = comes(-128, 1024)
        _packs_until(lambda: (1, 0) in a.chunks, "she has the chunk between them", a)
        assert [a.block_at((x, 800, 3)) for x in (3, 19, 35)] == [B["kEmeraldBlock"], B["kEmeraldBlock"], AIR], \
            "of the first nothing was written, of the second who is in it, and in the third a block has changed"
        for tag, passes in (("old", "fail"), ("new", "pass")):
            _packs_until(lambda: run_command(a, f"execute if entity @e[tag={tag},x=24,y=-42,z=8,distance=..3]")["said"][0].get(
                "translate", "commands.execute.conditional.fail").startswith(f"commands.execute.conditional.{passes}"), f"{tag}: {passes}", a)
        a.close()


@test()
def tall_what_grows_asks_for_the_biome():
    """Bone meal on grass asks what the biome puts there, and so does what freezes a chunk: at the bottom of a world and at its top, one section higher than an
    ordinary one is, and as high as any."""
    B, I = mc.BLOCK, mc.ITEM
    grown = {B["kShortGrass"], B["kDandelion"], B["kPoppy"], B["kCornflower"], B["kOxeyeDaisy"], B["kAzureBluet"]}
    for low, height in ((-128, 400), (-2032, 4064)):
        with _PacksWorld() as w:
            _tall_pack(w.path, low, height)
            a, _ = _tall_join(w)
            a.heights["x:tower"] = (low, height // 16)
            cross_over(a, f"execute in x:tower run tp @s 8.5 {low + 22} 8.5")
            high = low + height - 1
            run_command(a, f"fill 0 {high - 1} 0 15 {high - 1} 15 grass_block")
            give(a, 36, I["kBoneMeal"], 64)
            a.send("set_carried_item", struct.pack(">h", 0))
            for i, ground in enumerate((low + 21, high - 1)):
                run_command(a, f"tp @s 8.5 {ground + 1} 8.5")
                for k in range(4):
                    click(a, (9, ground, 9), 1, i * 4 + k + 1)
                    run_command(a, f"setblock 9 {ground + 1} 9 air")
                has = [a.block_at((x, ground + 1, z)) for x in range(16) for z in range(16)]
                assert sum(b in grown for b in has) > 10, (height, ground, set(has))
                assert said_one(a, f"place feature minecraft:freeze_top_layer 8 {ground + 1} 8")["translate"] == "commands.place.feature.success"
            a.close()


@test(heavy=True)
def tall_terrain_goes_from_the_bottom_to_the_top():
    """Dimensions whose noise is as high as they are, of 576 blocks and of 4064: ground from the lowest layer to a surface far above where an ordinary world
    ends, a pack's rules at both ends of it, hollows where its carver digs - a thousand blocks and more over the bottom -, and what grows on top, or the
    snow that lies there. After a restart it is what it was."""
    bedrock, stone, grass, dirt = (mc.BLOCK[k] for k in ("kBedrock", "kStone", "kGrassBlock", "kDirt"))
    for low, height, top in ((-64, 576, 420), (-2032, 4064, 1900)):
        hills = {"type": "add", "left": _noise_slope(top), "right": {"type": "noise", "noise": "x:hills", "xz_scale": 1.0, "y_scale": 0.0}}
        rule = {"type": "sequence", "sequence": [_noise_if(NOISE_LOWEST, _noise_block("bedrock")), _noise_if(NOISE_ON_TOP, _noise_block("grass_block"))]}
        digs = {**NOISE_NEVER, "probability": 1.0, "count": 6, "thickness": 4.0,
                "y": {"type": "uniform", "min_inclusive": {"absolute": top - 300}, "max_inclusive": {"absolute": top - 250}}}
        files = {**NOISE_WHOLE, "minecraft/worldgen/carver/cave.json": digs, "x/worldgen/noise/hills.json": {"base_octave": -5, "octave_count": 2, "base_amplitude": 0.08},
                 "x/dimension_type/high.json": _tall_type(low, height),
                 "x/dimension/hills.json": _worlds_noise("x:high", {**_noise_settings(hills, rule), "noise": {"min_y": low, "height": height}},
                                                         {"type": "minecraft:fixed", "biome": "minecraft:plains"})}
        with _PacksWorld() as w:
            _ground_pack(w.path, "p", files)
            a, _ = _tall_join(w, level_seed=20261123, generate_structures="false")   # (a trial chamber is hollow as well)
            a.heights["x:hills"] = (low, height // 16)
            cross_over(a, f"execute in x:hills run tp @s 8.5 {top + 30} 8.5")
            near = _noise_near(a, (8, 0, 8))
            tops, hollow, kinds, seen = set(), 0, set(), {}
            for cx, cz in near:
                for x, z in ((cx * 16 + 1, cz * 16 + 3), (cx * 16 + 9, cz * 16 + 12)):
                    column = seen[x, z] = _noise_column(a, x, z, low, low + height - 1)
                    ground = max(i for i, state in enumerate(column) if state in (grass, grass - 1, dirt))    # (under snow; a tree's)
                    tops.add(low + ground)
                    assert column[0] == bedrock and column.count(stone) > (top - low) // 2, (x, z, column[:3], column[ground - 3:ground + 2])
                    # (A tunnel is 112 blocks long at the most, whichever way it goes, and some ten wide.)
                    open_at = [low + i for i, state in enumerate(column[:ground]) if state == AIR]
                    assert not open_at or top - 440 < min(open_at) and max(open_at) < top - 120, (x, z, low + ground, min(open_at), max(open_at))
                    hollow += len(open_at)
                    assert column[top + 60 - low:] == [AIR] * (height - (top + 60 - low)), (x, z)
                kinds |= {a.block_at((x, y, z)) for x in range(cx * 16, cx * 16 + 16, 2) for z in range(cz * 16, cz * 16 + 16, 2) for y in range(top - 20, top + 24)}
            assert len(tops) > 3 and top - 20 < min(tops) and max(tops) < top + 20, tops
            assert hollow > 10, "the carver has dug"
            # (At y 1900 it is so cold that it snows on plains: what is on top there is decorated by its height.)
            assert kinds & ({mc.BLOCK["kSnow"]} if top > 1000 else {mc.BLOCK["kShortGrass"], mc.BLOCK["kDandelion"], mc.BLOCK["kPoppy"]}), kinds
            assert said_one(a, f"execute positioned 8 {low} 8 positioned over world_surface if entity @s[distance=..80]") == \
                tr("commands.execute.conditional.pass_count", 1), "the surface is under her"
            a.close()
            w.stop()

            a, joined = _tall_join(w)
            assert joined["login"]["dimension"] == "x:hills" and "cannot be read" not in w.srv.read_log()
            a.heights["x:hills"] = (low, height // 16)
            _noise_near(a, (8, 0, 8))
            for (x, z), column in seen.items():
                now = _noise_column(a, x, z, low, top - 20)
                assert now == column[:len(now)], (x, z)
            a.close()


@test(heavy=True)
def tall_the_games_own_terrain_lies_in_a_higher_world_as_ever():
    """A pack that says nothing but that the overworld goes up to 2032 (as one that people play with does): from -64 to 319 every block of it is what it is
    without the pack, what grows there too, and over that is room to build in."""
    seen = []
    for height in (384, 2096):
        with _PacksWorld() as w:
            files = {} if height == 384 else {"minecraft/dimension_type/overworld.json": {**_tall_type(-64, height), "logical_height": 384}}
            if files:
                _ground_pack(w.path, "p", files)
            srv = w.start(**NOISE_TERRAIN)
            srv.console("tick freeze")
            srv.typed()
            a = srv.client()
            a.ignore = {"light_update"}
            a.heights["minecraft:overworld"] = (-64, height // 16)
            at = tuple(math.floor(v) for v in join(a, "Alice")["teleport"]["pos"])
            a.send("player_loaded")
            hears(4, a)
            seen.append((at, [a.block_at((cx * 16 + dx, y, cz * 16 + dz)) for cx, cz in _noise_near(a, at) for dx in range(0, 16, 3) for dz in range(0, 16, 3)
                              for y in range(-64, 320)]))
            if files:
                make_op(srv, a, "Alice")
                run_command(a, f"setblock {at[0]} 2031 {at[2]} glowstone")
                assert a.block_at((at[0], 2031, at[2])) == mc.BLOCK["kGlowstone"] and a.block_at((at[0], 1000, at[2])) == AIR
            a.close()
    assert seen[0][0] == seen[1][0], (seen[0][0], seen[1][0])
    assert seen[0][1] == seen[1][1], sum(p != q for p, q in zip(seen[0][1], seen[1][1]))
    assert len(set(seen[0][1])) > 8, "it is terrain"
