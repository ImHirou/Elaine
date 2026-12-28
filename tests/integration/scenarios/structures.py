# SPDX-License-Identifier: GPL-3.0-or-later
# Structures of data packs: found by their names, by a tag of the pack's and among the suggestions, where their set puts them, and there made
# of what the pack has - a template of its own, a feature of its own; a mistake in a file. (What each file says as rows:
# tests/unit/packs/structures_test.cpp.)
import gzip


def _structures_template(x: int, y: int, z: int, block: str, on_top: dict) -> bytes:
    """A structure template as a file has it (StructureTemplate.save): so many of one block, and somebody on top."""
    said = {"DataVersion": mc.META["world_version"], "size": [x, y, z], "palette": [{"id": block}],
            "entities": [{"pos": [x / 2, float(y), z / 2], "blockPos": [x // 2, y - 1, z // 2], "nbt": on_top}],
            "blocks": [{"pos": [a, h, b], "state": 0} for h in range(y) for a in range(x) for b in range(z)]}
    return gzip.compress(b"\x0a\x00\x00" + mc.nbt(said)[1:])


def _structures_files() -> dict:
    """Each on the ground, every few chunks: x:tops is an igloo's top, x:hay a feature of the pack's own, one block of gold, and x:own a
    template of the pack's, three blocks of diamonds each way."""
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
    gold = {"feature": {"type": "minecraft:simple_block", "to_place": {"type": "minecraft:simple", "state": "minecraft:gold_block"}}, "placement": []}
    return {"x/worldgen/template_pool/tops.json": piece(top), "x/worldgen/template_pool/hay.json": piece(hay), "x/worldgen/placed_feature/hay.json": json.dumps(gold),
            "x/worldgen/template_pool/own.json": piece({**top, "location": "x:cube"}), "x/structure/cube.nbt": _structures_template(3, 3, 3, "minecraft:diamond_block", {"id": "minecraft:zombie", "Tags": ["ours"]}),
            "x/worldgen/structure/own.json": jigsaw("x:own"), "x/worldgen/structure_set/own.json": spread("x:own", 7),
            "x/worldgen/structure/tops.json": jigsaw("x:tops"), "x/worldgen/structure/hay.json": jigsaw("x:hay"),
            "x/worldgen/structure_set/tops.json": spread("x:tops", 5), "x/worldgen/structure_set/hay.json": spread("x:hay", 6),
            "x/tags/worldgen/structure/mine.json": ["x:tops"]}


def _structures_told(a: Client, line: str) -> dict:
    """What a line answers that a worker has something to do for: it takes as many ticks as it takes."""
    mark = len(a.chat)
    a.send("chat_command", mc.mc_str(line))
    for _ in range(4000):
        collect(a, ticks=1)
        if len(a.chat) > mark:
            break
    said = a.said(mark)
    assert len(said) == 1, said
    return said[0]


def _structures_located(a: Client, what: str) -> dict:
    return _structures_told(a, "locate structure " + what)


def _structures_op(srv: Server) -> Client:
    """Alice, an operator, in a world of noise that stands still. (Water that runs is nobody's question here.)"""
    srv.console("tick freeze")
    srv.wait_log("The game is frozen")
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    collect(a, ticks=4)
    make_op(srv, a, "Alice")
    return a


def _structures_place(said: dict) -> tuple[int, int]:
    """The block that an answer of `/locate` names: "[x, ~, z]"."""
    assert said.get("translate") == "commands.locate.structure.success", said
    at = said["with"][1]
    while at.get("translate") != "chat.coordinates":
        at = at["with"][0]
    x, y, z = at["with"]
    assert y == "~", said
    return int(x), int(z)


@test()
def structures_of_a_pack_stand_where_their_set_puts_them():
    """`/locate structure` finds one by its name and by the pack's tag, at the same place; it is suggested beside the game's own. And where it
    says that they are, there they are: one of a template of the pack's, one of a feature of the pack's."""
    with _PacksWorld() as w:
        _packs_write(w.path, "p", _structures_files())
        srv = w.start(**{"level-type": "minecraft:normal", "level-seed": 20261227, "view-distance": 3, "simulation-distance": 3})
        a = _structures_op(srv)
        found = _structures_located(a, "x:tops")
        assert found["translate"] == "commands.locate.structure.success" and found["with"][0] == "x:tops", found
        again = _structures_located(a, "#x:mine")
        assert again["translate"] == "commands.locate.structure.success" and again["with"][1:] == found["with"][1:], (found, again)
        for name, block in (("x:hay", "gold_block"), ("x:own", "diamond_block")):
            x, z = _structures_place(_structures_located(a, name))
            assert said_one(a, f"forceload add {x} {z}")["translate"] == "commands.forceload.added.single"
            there = said_one(a, f"execute positioned {x} 0 {z} positioned over motion_blocking_no_leaves if block ~ ~-1 ~ {block}")
            assert there["translate"] == "commands.execute.conditional.pass", (name, x, z, there)
        # (Who came with it is there, and is finalized: what the chunk had said of that is said no more.)
        said = said_one(a, f"data get entity @e[tag=ours,x={x},z={z},y=0,limit=1,sort=nearest]")
        assert said["translate"] == "commands.data.entity.query" and "minecraft:random_spawn_bonus" in str(said) and "finalize_spawn" not in str(said), said
        # ...and where somebody has one placed, twice: the first time a worker reads its templates ahead of the line.
        for _ in range(2):
            assert _structures_told(a, f"place structure x:own {x} 0 {z}")["translate"] == "commands.place.structure.success"
        assert not_there(a, "locate structure x:none", "x:none", "minecraft:worldgen/structure")
        offered = str(suggestions(a, "/locate structure x:"))
        assert "x:tops" in offered and "x:hay" in offered and "x:own" in offered and "minecraft:x:" not in offered, offered
        log = w.srv.read_log()
        assert "does not start" not in log and "Couldn't load structure" not in log, log


@test()
def structures_of_a_pack_go_with_it():
    """One world, started with a pack that has structures of its own, without it, with it once more, in safe mode, and with a pack that takes one
    of the game's away: it is the structures that are there which start, each time, and the world is nobody's (a world that was made with
    a pack was one that no server started without)."""
    def asked(a: Client, *names: str) -> list[bool]:
        return [failure(tr("argument.resource.not_found", name, "minecraft:worldgen/structure")) not in run_command(a, "locate structure " + name)["said"]
                for name in names]

    with _PacksWorld() as w:
        there = os.path.join(w.path, "datapacks", "p")
        aside = os.path.join(w.path, "aside")
        _packs_write(w.path, "p", _structures_files())
        for step, args, mine, igloo in (("with it", {}, True, True), ("without it", {}, False, True), ("with it once more", {}, True, True),
                                        ("in safe mode", {"safeMode": True}, False, True), ("with one that takes the game's", {}, True, True)):
            if step == "without it":
                os.rename(there, aside)
            elif step == "with it once more":
                os.rename(aside, there)
            elif step == "with one that takes the game's":
                _ground_pack(w.path, "q", {}, ["^worldgen/structure(_set)?/igloos?\\.json$"])
            a = _structures_op(w.start(**{"level-type": "minecraft:normal", "level-seed": 20261227, "view-distance": 2, "simulation-distance": 2, **args}))
            said = asked(a, "x:tops", "minecraft:village_plains")
            assert said == [mine, igloo], (step, said)
            assert ("Safe mode active" in w.srv.read_log()) == (step == "in safe mode"), step
            log = w.stop()
            assert "which this server does not make" not in log, (step, log)
            kept = json.load(open(os.path.join(w.path, "world.json")))["generator"]["structures"]
            assert "minecraft:igloo" in kept and not any(name.startswith("x:") for name in kept), (step, kept)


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


@test()
def a_structure_is_known_by_its_name_without_a_pack(srv: Server):
    """A condition that a command writes out names a structure of the jar's on a server that has no packs: it is asked, and says no in a
    flat world; one that there is none of is an error, as anywhere."""
    a = _packs_op(srv)
    asks = 'execute if predicate {{type:location_check,predicate:{{structures:"{}"}}}}'
    assert said_one(a, asks.format("minecraft:fortress")) == failure(tr("commands.execute.conditional.fail"))
    said = run_command(a, asks.format("minecraft:sky_castle"))["said"]
    assert said[0]["extra"][0]["translate"] == "argument.resource_or_id.failed_to_parse", said
