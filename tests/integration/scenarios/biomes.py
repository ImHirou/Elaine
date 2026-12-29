# SPDX-License-Identifier: GPL-3.0-or-later
# Biomes of data packs (docs/conventions/data-packs.md, "Biomes"): what a client is told of one, that it stands in chunks and stays there, what
# goes by it, what spawns in it, and when a server does not start for one. What generation makes of its features is held by the unit
# tests (tests/unit/biomes_test.cpp, tests/unit/packs/biomes_test.cpp) and, with the packs of features, by feature_probe.

BIOMES_EMBER = {
    "has_precipitation": False, "temperature": 2.0, "downfall": 0.0, "effects": {"water_color": 255, "grass_color": "#FF0000"},
    "attributes": {
        "visual/sky_color": "#ff8000", "gameplay/snow_golem_melts": True, "gameplay/creature_world_gen_spawn_probability": 0.5,
        "audio/ambient_sounds": {"loop": {"sound_id": "x:crackle"}},
        "gameplay/natural_mob_spawns": {"spawn_costs": {}, "spawns_by_category": {
            "monster": [{"type": "husk", "count": {"type": "uniform", "min_inclusive": 1, "max_inclusive": 4}, "weight": 70000},
                        {"type": "somebody:elses_mob", "count": 4, "weight": 100}]}}},
    "carvers": [], "features": []}


def _biomes_start(w: _PacksWorld, **args) -> tuple:
    """A server on the world, Alice in it as an operator, and what joining told her."""
    a = w.start(**args).client()
    joined = join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    make_op(w.srv, a, "Alice")
    a.ignore = a.ignore | {"chunks_biomes"}     # (what /fillbiome tells is land_fillbiome's to look at)
    return a, joined


def _biomes_of(joined: dict, chunk: tuple) -> set:
    """By their names, those of the lowest section of a chunk that joining brought."""
    names = joined["config"]["registries"]["minecraft:worldgen/biome"]
    return {names[mc.paletted_get(joined["chunks"][chunk]["sections"][0]["biomes"], i)] for i in range(4096)}


def _biomes_refused(w: _PacksWorld) -> str:
    """The world is not opened: what the server says of that."""
    try:
        Server(EXE, world=w.path).stop()
    except RuntimeError as e:
        return str(e)
    raise AssertionError("it was opened")


@test()
def biomes_one_of_a_packs_stands_in_a_chunk_and_is_told():
    """A pack's biome: whoever joins is told it as vanilla writes it - its colors, its sounds, and nothing of what is the server's -; a line names
    it, by a tag of the pack's as well; a chunk has it after a restart; what goes by a biome goes by it: a snow golem melts. Without the
    pack the chunk is the plains, for good, and the log says that new chunks may not meet the old."""
    with _PacksWorld() as w:
        w.start()
        assert "of world generation" not in w.stop()
        _packs_write(w.path, "ember", {"x/worldgen/biome/ember.json": json.dumps(BIOMES_EMBER), "x/tags/worldgen/biome/hot.json": ["x:ember"]})
        a, joined = _biomes_start(w)
        names, told = (joined["config"][of]["minecraft:worldgen/biome"] for of in ("registries", "values"))
        assert names == [*mc.load_registry("worldgen_biome"), "x:ember"] and list(told) == ["x:ember"], (names[-3:], list(told))
        assert told["x:ember"] == {
            "has_precipitation": 0, "temperature": 2.0, "downfall": 0.0, "effects": {"water_color": "#0000ff", "grass_color": "#ff0000"},
            "attributes": {"minecraft:visual/sky_color": "#ff8000", "minecraft:audio/ambient_sounds": {"loop": {"sound_id": "x:crackle"}}}}, told
        log = w.srv.read_log()
        assert "do not say of world generation what they said" in log and "does not read yet" not in log, log[-3000:]
        assert "Spawn data: " in log and "somebody:elses_mob" in log, log[-3000:]

        x, y, z = (int(v) for v in SPAWN)
        here_is = lambda what: run_command(a, f"execute if biome {x} {y} {z} {what}")["said"] == [tr("commands.execute.conditional.pass")]    # noqa: E731
        assert here_is("minecraft:plains") and not here_is("x:ember") and not here_is("#x:hot")
        run_command(a, "fillbiome 0 -64 0 15 -49 15 x:ember")
        assert here_is("x:ember") and here_is("#x:hot") and not here_is("minecraft:plains")
        run_command(a, "tick freeze")
        golem = _mob(a, "kSnowGolem", f"summon snow_golem {x + 3} {y} {z} {{{NO_SPEED}}}")
        step_game(a, 11)
        assert golem.data.get(mc.DATA["kHealth"], (0, 4.0))[1] < 4.0, golem.data
        run_command(a, "kill @e[type=snow_golem]")
        run_command(a, "tick unfreeze")
        a.close()
        w.stop()

        a, joined = _biomes_start(w)
        assert _biomes_of(joined, (0, 0)) == {"x:ember"} and _biomes_of(joined, (1, 0)) == {"minecraft:plains"}
        assert "do not say of world generation what they said" not in w.srv.read_log()
        a.close()
        w.stop()

        shutil.rmtree(os.path.join(w.path, "datapacks", "ember"))
        for again in (False, True):
            a, joined = _biomes_start(w)
            assert _biomes_of(joined, (0, 0)) == {"minecraft:plains"}, again
            assert ("do not say of world generation what they said" in w.srv.read_log()) != again
            a.close()
            w.stop()


@test()
def biomes_whoever_stands_in_one_goes_on_standing_there():
    """Where a player stands is asked once a second, of the criteria that name a biome (Adventuring Time): a pack's biome is in none of them, and
    is behind all that the jar's tables have. Alice stands in one for three seconds in survival and is given none; it becomes the plains
    around her, and she is given those."""
    with _PacksWorld() as w:
        _packs_write(w.path, "ember", {"x/worldgen/biome/ember.json": json.dumps(BIOMES_EMBER)})
        a, _ = _biomes_start(w)
        x, y, z = (int(v) for v in SPAWN)
        run_command(a, f"fillbiome {x - 8} -64 {z - 8} {x + 8} -52 {z + 8} x:ember")
        run_command(a, "advancement revoke @s everything")
        run_command(a, "advancement grant @s only minecraft:adventure/root")    # (who has not that is not told of what is below it)
        change_mode(a, "gamemode survival")
        settle(a, ticks=60)
        met = lambda: _asks_met(a, "adventure/adventuring_time")    # noqa: E731
        assert run_command(a, f"execute if biome {x} {y} {z} x:ember")["said"] == [tr("commands.execute.conditional.pass")]
        assert met() == set()
        run_command(a, f"fillbiome {x - 8} -64 {z - 8} {x + 8} -52 {z + 8} minecraft:plains")
        settle(a, ticks=45)
        assert met() == {"plains"}
        a.close()


@test()
def biomes_what_spawns_is_the_packs_to_say():
    """In a world that is a pack's biome, which names husks and nothing else, by night husks come and nothing else does - and none where one of
    them is one too many ("energyChange <= budget")."""
    def world_of(w: _PacksWorld, costs: dict) -> None:
        says = json.loads(json.dumps(BIOMES_EMBER))
        says["attributes"]["gameplay/natural_mob_spawns"]["spawn_costs"] = costs
        _packs_write(w.path, "ember", {"x/worldgen/biome/ember.json": json.dumps(says)})

    def come(w: _PacksWorld) -> dict:
        a = w.start(spawn_mobs="true", level_seed=20261223).client()
        join(a, "Alice", view=10)
        a.send("player_loaded")
        settle(a)
        make_op(w.srv, a, "Alice")
        run_command(a, "tick freeze")
        run_command(a, "difficulty normal")
        run_command(a, "time set 18000")
        step_game(a, 80)
        kinds: dict = {}
        for e in a.entities.values():
            if e.passengers:    # (a young husk may have come on a chicken, a grown one on a camel husk: Husk.finalizeSpawn)
                continue
            name = next((k for k, v in mc.ENTITY_TYPE.items() if v == e.type), str(e.type))
            if name in MONSTERS_THAT_SPAWN + ANIMALS_THAT_SPAWN + ("kHusk", "kCamelHusk", "kParched"):
                kinds[name] = kinds.get(name, 0) + 1
        a.close()
        w.stop()
        return kinds

    with _PacksWorld() as w:
        w.start()
        w.stop()
        path = os.path.join(w.path, "world.json")
        with open(path) as f:
            meta = json.load(f)
        meta["generator"]["biome"] = "x:ember"
        for name in os.listdir(w.path):
            at = os.path.join(w.path, name)
            if name != "world.json":
                shutil.rmtree(at) if os.path.isdir(at) else os.unlink(at)
        with open(path, "w") as f:
            json.dump(meta, f)
        world_of(w, {})
        kinds = come(w)
        assert 40 <= kinds.pop("kHusk", 0) <= 90 and set(kinds) <= {"kParched", "kChicken"}, kinds     # (who sits behind it on the camel, and what a young one now and then rides)
        with open(path, "w") as f:
            json.dump(meta, f)
        shutil.rmtree(os.path.join(w.path, "chunks"), ignore_errors=True)
        world_of(w, {"husk": {"energy_budget": -1.0, "charge": 1.0}})
        assert come(w) == {}


@test()
def biomes_one_that_is_wrong_keeps_a_server_from_starting():
    """What a world is made of is made for good: with a mistake in a biome the server does not start, and names the file and what is wrong with it
    - a field, a feature that there is not, an attribute that is no biome's to say; and biomes that have two features the other way round
    are named, as vanilla names them. With that mended it starts."""
    plain = {k: v for k, v in BIOMES_EMBER.items() if k != "attributes"}
    with _PacksWorld() as w:
        for says, why in (({k: v for k, v in plain.items() if k != "temperature"}, "No key temperature"),
                          ({**plain, "features": [["x:none"]]}, "Failed to get element x:none from registry minecraft:worldgen/placed_feature"),
                          ({**plain, "attributes": {"gameplay/fast_lava": True}}, "cannot be positional: [minecraft:gameplay/fast_lava]")):
            _packs_write(w.path, "ember", {"x/worldgen/biome/ember.json": json.dumps(says)})
            log = _biomes_refused(w)
            assert "data/x/worldgen/biome/ember.json of file/ember" in log and why in log and "does not start" in log, log[-2000:]
        os.unlink(os.path.join(w.path, "datapacks", "ember", "data", "x", "worldgen", "biome", "ember.json"))
        for name, features in (("plains", ["ice_spike", "blue_ice"]), ("desert", ["blue_ice", "ice_spike"])):
            _packs_write(w.path, "ember", {f"minecraft/worldgen/biome/{name}.json": json.dumps({**plain, "features": [features]})})
        assert "Feature order cycle found, involved sources: [minecraft:plains, minecraft:desert]" in _biomes_refused(w)
        _packs_write(w.path, "ember", {"minecraft/worldgen/biome/desert.json": json.dumps({**plain, "features": [["ice_spike", "blue_ice"]]})})
        a, joined = _biomes_start(w)
        assert set(joined["config"]["values"]["minecraft:worldgen/biome"]) == {"minecraft:plains", "minecraft:desert"}
        a.close()
