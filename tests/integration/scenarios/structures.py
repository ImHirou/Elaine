# SPDX-License-Identifier: GPL-3.0-or-later
# Structures of data packs: found by their names, by a tag of the pack's and among the suggestions, where their set puts them; what one needs
# that this server does not read yet; a mistake in a file. (What each file says as rows: tests/unit/packs/structures_test.cpp.)


def _structures_files() -> dict:
    """x:tops is an igloo's top on the ground of the plains and all about them, every few chunks; x:hay needs a feature of the pack's own."""
    def piece(what: dict) -> str:
        return json.dumps({"fallback": "minecraft:empty", "elements": [{"weight": 1, "element": {"projection": "rigid", **what}}]})

    def jigsaw(pool: str) -> str:
        return json.dumps({"type": "minecraft:jigsaw", "biomes": "#minecraft:is_overworld", "step": "surface_structures", "spawn_overrides": {}, "start_pool": pool,
                           "size": 1, "start_height": {"absolute": 0}, "project_start_to_heightmap": "WORLD_SURFACE_WG", "use_expansion_hack": False,
                           "max_distance_from_center": 80})

    def spread(structure: str, salt: int) -> str:
        return json.dumps({"structures": [{"structure": structure, "weight": 1}],
                           "placement": {"type": "minecraft:random_spread", "spacing": 5, "separation": 2, "salt": salt}})

    top = {"element_type": "minecraft:single_pool_element", "location": "minecraft:igloo/top", "processors": "minecraft:empty"}
    hay = {"element_type": "minecraft:feature_pool_element", "feature": "x:hay"}
    return {"x/worldgen/template_pool/tops.json": piece(top), "x/worldgen/template_pool/hay.json": piece(hay), "x/worldgen/placed_feature/hay.json": "{}",
            "x/worldgen/structure/tops.json": jigsaw("x:tops"), "x/worldgen/structure/hay.json": jigsaw("x:hay"),
            "x/worldgen/structure_set/tops.json": spread("x:tops", 5), "x/worldgen/structure_set/hay.json": spread("x:hay", 6),
            "x/tags/worldgen/structure/mine.json": ["x:tops"]}


def _structures_located(a: Client, what: str) -> dict:
    """What `/locate structure` answers: a search is a worker's, and takes as many ticks as it takes."""
    mark = len(a.chat)
    a.send("chat_command", mc.mc_str("locate structure " + what))
    for _ in range(4000):
        collect(a, ticks=1)
        if len(a.chat) > mark:
            break
    said = a.said(mark)
    assert len(said) == 1, said
    return said[0]


@test()
def structures_of_a_pack_stand_where_their_set_puts_them():
    """`/locate structure` finds one by its name and by the pack's tag, at the same place; it is suggested beside the game's own. One that needs
    a feature nobody reads yet is named in the log, once, is known by its name - and is found nowhere."""
    with _PacksWorld() as w:
        _packs_write(w.path, "p", _structures_files())
        srv = w.start(**{"level-type": "minecraft:normal", "level-seed": 20261227, "view-distance": 3, "simulation-distance": 3})
        srv.console("tick freeze")      # (water that runs is nobody's question here)
        srv.wait_log("The game is frozen")
        a = srv.client()
        join(a, "Alice")
        a.send("player_loaded")
        collect(a, ticks=4)
        make_op(srv, a, "Alice")
        found = _structures_located(a, "x:tops")
        assert found["translate"] == "commands.locate.structure.success" and found["with"][0] == "x:tops", found
        again = _structures_located(a, "#x:mine")
        assert again["translate"] == "commands.locate.structure.success" and again["with"][1:] == found["with"][1:], (found, again)
        assert _structures_located(a, "x:hay") == failure(tr("commands.locate.structure.not_found", "x:hay"))
        assert _structures_located(a, "x:none") == failure(tr("commands.locate.structure.invalid", "x:none"))
        offered = str(suggestions(a, "/locate structure x:"))
        assert "x:tops" in offered and "x:hay" in offered and "minecraft:x:" not in offered, offered
        says = "The structure x:hay does not start: it needs the placed feature x:hay, which this server does not read yet"
        log = w.srv.read_log()
        assert log.count("does not start") == log.count(says) == 1, log


@test()
def structures_with_a_mistake_in_a_file_stop_the_start():
    """What a world is made of is there for good: with a set whose squares are no larger than what is kept free of them the server does not
    start, and says which file of which pack it is - as a vanilla server does not."""
    with _PacksWorld() as w:
        files = _structures_files()
        files["x/worldgen/structure_set/tops.json"] = files["x/worldgen/structure_set/tops.json"].replace('"spacing": 5', '"spacing": 2')
        _packs_write(w.path, "p", files)
        try:
            w.start()
        except RuntimeError as e:
            said = str(e)
            assert "server exited with 1" in said and "data/x/worldgen/structure_set/tops.json of file/p" in said, said
            assert "Spacing has to be larger than separation" in said, said
        else:
            raise AssertionError("it started")
