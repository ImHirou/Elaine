# SPDX-License-Identifier: GPL-3.0-or-later
# What a data pack's files are laid upon (docs/conventions/data-packs.md): the jar's own, numbers that a world keeps, tables that change.
# What a single kind of file does is its own scenarios' matter.


def _ground_pack(world: str, name: str, files: dict, blocks: list | None = None) -> None:
    """A pack of these files (as _packs_write has them; a dict is JSON), whose filter takes away what these patterns of a path say."""
    _packs_write(world, name, {path: json.dumps(what) if isinstance(what, dict) else what for path, what in files.items()})
    if blocks is not None:
        with open(os.path.join(world, "datapacks", name, "pack.mcmeta"), "w") as f:
            json.dump({"pack": {"description": name, **PACKS_META}, "filter": {"block": [{"path": path} for path in blocks]}}, f)


def _ground_read(c: Client, line: str = "reload") -> None:
    """A line about packs, and the packs are read: it is answered at once, and a line behind it when a worker is done."""
    _packs_ask(c, line, "datapack list available", answers=2)  # (a third would say that it failed)


@test()
def packs_ground_a_filter_takes_a_table_of_the_jars(srv: Server):
    """A pack's filter takes a loot table and a predicate of the jar's away: the block drops nothing, and no line knows the name - what
    another pack has of that name is there. Beneath `vanilla` neither the filter nor a file says anything, and with the pack off all
    is as it was."""
    a = wet_start(srv)
    x, y, z = (int(v) for v in SPAWN)
    at = f"{x + 2} {y} {z}"

    def drops() -> str:
        run_command(a, f"setblock {at} dirt")
        return _loot(a, f"loot give @s mine {at}")

    def known(name: str) -> bool:
        return not _loot(a, f"loot give @s loot {name}").startswith("! ")

    assert drops() == "success.single_with_table 1 dirt minecraft:blocks/dirt"
    _ground_pack(srv.world, "taker", {}, [r"^loot_table/blocks/dirt\.json$", "^loot_table/blocks/gravel"])
    _ground_read(a)
    assert drops() == "success.multiple_with_table 0 minecraft:blocks/dirt"
    run_command(a, f"setblock {at} air destroy", 4)
    run_command(a, "tick step 2", 6)
    assert not items_of(a, "kDirt"), a.entities
    assert not known("minecraft:blocks/dirt") and not known("blocks/gravel") and known("minecraft:blocks/sand")
    # Another pack over it has one of that name.
    _ground_pack(srv.world, "zgiver", {"minecraft/loot_table/blocks/dirt.json": _loot_one("minecraft:emerald")})
    _ground_read(a)
    assert drops() == "success.single_with_table 1 emerald minecraft:blocks/dirt"
    assert known("minecraft:blocks/dirt") and not known("blocks/gravel")
    # Beneath the jar's own both say nothing.
    for name in ("taker", "zgiver"):
        _ground_read(a, f'datapack disable "file/{name}"')
        _ground_read(a, f'datapack enable "file/{name}" first')
    assert drops() == "success.single_with_table 1 dirt minecraft:blocks/dirt"
    assert known("blocks/gravel")


@test()
def packs_ground_what_is_gone_takes_nothing_else_with_it():
    """A vanilla world was played with a pack that nobody has here. A sword loses that enchantment and no other, a banner that layer; the box
    that the sword lies in is as full as it was - as the world is taken over, and from what was written of it. The world has given no
    number to anything, and its file says so: it is of the format that keeps the layers vanilla made it of."""
    sword = {"id": "minecraft:diamond_sword", "components": {"minecraft:enchantments": {"minecraft:sharpness": 5, "a:first": 1}}}
    items = [
        {"Slot": mc.Byte(0), **sword},
        {"Slot": mc.Byte(1), "id": "minecraft:shulker_box", "components": {"minecraft:container": [
            {"slot": 0, "item": {"id": "minecraft:diamond", "count": 64}}, {"slot": 4, "item": sword}]}},
        {"Slot": mc.Byte(2), "id": "minecraft:white_banner", "components": {"minecraft:banner_patterns": [
            {"pattern": "a:first", "color": "red"}, {"pattern": "minecraft:creeper", "color": "blue"}]}}]
    chest = {"id": "minecraft:chest", "x": 1, "y": -60, "z": 1, "Items": items}
    left = (I["kDiamondSword"], 1, {"kEnchantments": {ENCHANTMENT["minecraft:sharpness"]: 5}})
    with _PacksWorld() as w:
        anvil_world(w.path)
        anvil_region(os.path.join(w.path, "dimensions", "minecraft", "overworld", "region", "r.0.0.mca"),
                     {(x, z): anvil_chunk(x, z, {(1, 4, 1): "minecraft:chest"}, [chest]) if x == z == 0 else anvil_chunk(x, z)
                      for x in range(3) for z in range(3)})
        for run in ("taken over", "read again"):
            a = _packs_op(w.start(start_timeout=60))
            settle(a)
            click(a, (1, -60, 1), 1, seq=1)
            collect(a)
            assert a.window and a.window["type"] == "kGeneric9x3", (run, a.window)
            bare, box, banner = a.window["slots"][:3]
            assert bare == left, (run, bare)
            assert box[:2] == (I["kShulkerBox"], 1) and box[2]["kContainer"] == [(I["kDiamond"], 64, {}), None, None, None, left], (run, box)
            assert banner[2]["kBannerPatterns"] == [(mc.load_registry("banner_pattern").index("minecraft:creeper"), 11)], (run, banner)
            w.stop()
        with open(os.path.join(w.path, "world.json")) as f:
            world = json.load(f)
        assert world["format"] == 4 and world["registries"] == {}, world


@test()
def packs_ground_a_world_keeps_its_numbers_and_is_held_before_it_is_read():
    """What the numbers in a world's files mean stands in world.json (`registries`), and that is of a format of its own then, which a
    server that knows of no numbers does not open. It is there after a run without the packs; without it the world is not opened. And a
    world that another server has is not so much as looked at."""
    with _PacksWorld() as w:
        w.start()
        w.stop()
        path = os.path.join(w.path, "world.json")

        def kept() -> dict:
            with open(path) as f:
                return json.load(f)

        def refused() -> str:
            try:
                Server(EXE, world=w.path).stop()
            except RuntimeError as e:
                return str(e)
            raise AssertionError("it was opened")

        plain_world, registries = kept(), {"minecraft:enchantment": {"jar": len(ENCHANTMENT), "names": ["a:first", "b:second"]}}
        assert plain_world["format"] == 1 and "registries" not in plain_world
        with open(path, "w") as f:
            json.dump({**plain_world, "format": 2, "registries": registries}, f)
        settle(_packs_op(w.start()))
        with open(path, "a") as f:
            f.write("nonsense")     # (nobody reads it: the world is held)
        assert "is in use by another server" in refused()
        w.stop()
        assert kept()["format"] == 2 and kept()["registries"] == registries
        with open(path, "w") as f:
            json.dump({**plain_world, "format": 2}, f)
        assert "registries" in refused()


_GROUND_LOOKS = {"wild": "x:entity/blue", "tame": "x:entity/blue_tame", "angry": "x:entity/blue_angry"}
GROUND_THREE = {
    "x/enchantment/haste.json": {
        "description": {"text": "Haste", "color": "red"}, "supported_items": "#minecraft:swords", "weight": 5, "max_level": 3,
        "min_cost": {"base": 1, "per_level_above_first": 2}, "max_cost": {"base": 30, "per_level_above_first": 2}, "anvil_cost": 1,
        "slots": ["mainhand"]},
    "x/wolf_variant/blue.json": {"assets": _GROUND_LOOKS, "baby_assets": _GROUND_LOOKS, "spawn_conditions": [{"priority": 0}]},
    "x/painting_variant/wide.json": {"width": 2, "height": 1, "asset_id": "x:wide", "title": "Wide"}}


@test()
def packs_ground_what_a_pack_brings_a_client_is_told_and_what_it_leaves_is_forgotten():
    """A pack brings an enchantment, a wolf and a picture. A client that joins is told what each of the three is, by the numbers that
    everything has which it is shown from then on: a sword in the hand and in a chest, one that a stand holds, a wolf, a picture. All of
    them have it after a restart. Without the pack a client is told what the jar has and nothing else, and what the pack has left is gone,
    and nothing with it: the sword keeps its other enchantment, the wolf and the picture are the first of their kind - and stay so when the
    pack is there again. The world has given its numbers for good."""
    kinds = {"enchantment": ("x:haste", len(ENCHANTMENT)), "wolf_variant": ("x:blue", len(mc.load_registry("wolf_variant"))),
             "painting_variant": ("x:wide", len(mc.load_registry("painting_variant")))}
    haste, sharpness = kinds["enchantment"][1], ENCHANTMENT["minecraft:sharpness"]
    both, bare = {haste: 2, sharpness: 5}, {sharpness: 5}
    x, y, z = (int(v) for v in SPAWN)
    chest, stand = (x + 2, y, z), "@e[type=armor_stand,limit=1]"

    with _PacksWorld() as w:
        def run(brought: bool) -> Client:
            """A server, and Alice on it, whose client was told of the pack's three, or of none."""
            c = w.start().client()
            config = join(c, "Alice")["config"]
            for kind, (name, number) in kinds.items():
                names, values = config["registries"]["minecraft:" + kind], config["values"]["minecraft:" + kind]
                assert len(names) == number + brought and (names[-1] == name) == brought, (kind, names[-3:])
                assert list(values) == [name] * brought, (kind, values)
            if brought:
                told = config["values"]["minecraft:enchantment"]["x:haste"]
                assert told["description"] == {"text": "Haste", "color": "red"} and told["supported_items"] == "#minecraft:swords", told
                assert set(config["values"]["minecraft:wolf_variant"]["x:blue"]) == {"assets", "baby_assets"}, config["values"]
            c.send("player_loaded")
            settle(c)
            make_op(w.srv, c, "Alice")
            return c

        def seen(c: Client, enchanted: dict, wolf: str, picture: str) -> None:
            """What the world has, and what Alice has."""
            sword = (I["kDiamondSword"], 1, {"kEnchantments": enchanted})
            assert c.slots[36] == sword, c.slots[36]
            click(c, chest, 1, seq=1)
            collect(c)
            assert c.window and c.window["slots"][0] == sword, c.window
            close_window(c)
            settle(c)
            worn = [e.equipment for e in of_type(c, "kArmorStand").values()]
            assert len(worn) == 1 and sword in worn[0].values(), worn
            assert _entity_tag(c, "@e[type=wolf,limit=1]", "variant") == f'"{wolf}"'
            assert _entity_tag(c, "@e[type=painting,limit=1]", "variant") == f'"{picture}"'

        def numbers() -> dict:
            with open(os.path.join(w.path, "world.json")) as f:
                world = json.load(f)
            assert world["format"] == 2, world["format"]
            return world["registries"]

        _ground_pack(w.path, "p", GROUND_THREE)
        a = run(True)
        sword = 'diamond_sword[enchantments={"x:haste":2,"sharpness":5}]'
        run_command(a, "give @s " + sword)
        setblock(a, chest, "chest")
        run_command(a, f"item replace block {chest[0]} {chest[1]} {chest[2]} container.0 with {sword}")
        run_command(a, f'summon armor_stand {x} {y} {z + 3} {{equipment:{{mainhand:{{id:"diamond_sword",components:'
                       '{enchantments:{"x:haste":2,"sharpness":5}}}}}')
        run_command(a, f'summon wolf {x - 2} {y} {z} {{variant:"x:blue",NoAI:1b}}')
        run_command(a, f"fill {x - 2} {y} {z + 6} {x + 2} {y + 3} {z + 6} stone")
        run_command(a, f'summon painting {x} {y + 1} {z + 5} {{facing:2b,variant:"x:wide"}}')
        settle(a, ticks=6)
        seen(a, both, "x:blue", "x:wide")
        w.stop()
        given = {"minecraft:" + kind: {"jar": number, "names": [name]} for kind, (name, number) in kinds.items()}
        assert numbers() == given

        seen(run(True), both, "x:blue", "x:wide")
        w.stop()
        shutil.rmtree(os.path.join(w.path, "datapacks", "p"))
        first = ("minecraft:pale", mc.load_registry("painting_variant")[0])
        seen(run(False), bare, *first)
        w.stop()
        assert numbers() == given
        _ground_pack(w.path, "p", GROUND_THREE)
        a = run(True)
        seen(a, bare, *first)
        # A client that is told of an enchantment may name it: a creative player's makes its own list of what there is.
        a.send("set_creative_mode_slot", struct.pack(">h", 37) + mc.item_stack(I["kDiamondSword"], 1, {"kEnchantments": varint(1) + varint(haste) + varint(3)}))
        settle(a)
        assert _entity_tag(a, "Alice", 'Inventory[{Slot:1b}].components."minecraft:enchantments"') == '{"x:haste": 3}'
        w.stop()
        assert numbers() == given


@test()
def packs_ground_a_mistake_in_a_file_takes_nothing_from_anybody():
    """Somebody has made a mistake in two files of a pack. The server starts, says which, and has their entries by their numbers: the sword
    keeps its enchantment and the wolf what it is, though they do nothing, and a client is told of both, for it is shown them. Nobody is
    given that enchantment. With the files mended all is as it was."""
    with _PacksWorld() as w:
        _ground_pack(w.path, "p", GROUND_THREE)
        a = _packs_op(w.start())
        run_command(a, 'give @s diamond_sword[enchantments={"x:haste":2}]')
        x, y, z = (int(v) for v in SPAWN)
        run_command(a, f'summon wolf {x - 2} {y} {z} {{variant:"x:blue",NoAI:1b}}')
        haste = len(ENCHANTMENT)
        sword = (I["kDiamondSword"], 1, {"kEnchantments": {haste: 2}})
        for wrong in (True, False):
            w.stop()
            _ground_pack(w.path, "p", {**GROUND_THREE, **({"x/enchantment/haste.json": '{"weight": 5,}', "x/wolf_variant/blue.json": {}} if wrong else {})})
            c = w.start().client()
            config = join(c, "Alice")["config"]
            assert config["registries"]["minecraft:enchantment"][haste:] == ["x:haste"], config["registries"]["minecraft:enchantment"][-3:]
            assert config["registries"]["minecraft:wolf_variant"][-1] == "x:blue"
            told = config["values"]["minecraft:enchantment"]["x:haste"]["description"]
            assert told == ("x:haste" if wrong else {"text": "Haste", "color": "red"}), told
            c.send("player_loaded")
            settle(c)
            make_op(w.srv, c, "Alice")
            assert c.slots[36] == sword, (wrong, c.slots[36])
            assert _entity_tag(c, "@e[type=wolf,limit=1]", "variant") == '"x:blue"'
            said = run_command(c, "enchant Alice x:haste")["said"]  # (what cannot be read is answered twice: why, and where)
            assert len(said) == 1 + wrong and ("argument.resource.not_found" in json.dumps(said)) == wrong, said
            log = w.srv.read_log()
            assert ("data/x/enchantment/haste.json is left out" in log and "data/x/wolf_variant/blue.json is left out" in log) == wrong, log[-3000:]


GROUND_THERE, GROUND_CHEST = ("overworld", "the_nether", "the_end"), "8 100 8"


def _ground_everywhere(a: Client) -> None:
    """A chest in each dimension, in a chunk that stays - which a worker has to make first -, and an objective to count in."""
    run_command(a, "gamerule minecraft:command_block_output false")
    for d in GROUND_THERE:
        run_command(a, f"execute in minecraft:{d} run forceload add 8 8")
        _ground_put(a, d, f"{GROUND_CHEST} chest")
    run_command(a, "scoreboard objectives add n dummy")
    said_one(a, "scoreboard players set torn n 0"), said_one(a, "scoreboard players set drawn n 0")


def _ground_put(a: Client, d: str, block: str) -> None:
    def stands() -> bool:
        run_command(a, f"execute in minecraft:{d} run setblock {block}")
        looked = said_one(a, f"execute in minecraft:{d} if block {block.partition('{')[0]}")
        return looked == tr("commands.execute.conditional.pass")
    _packs_until(stands, f"{block} stands in {d}", a)


def _ground_draws(item: str, **more) -> dict:
    """A pack whose table is of that item. Its `load` has every dimension fill a chest by it, and say what lies there then; and with every tick
    all three draw from it: what they draw in one line's time is one thing, or it is counted in `torn` (`data modify` that changes nothing has
    no success)."""
    load = [line for d in GROUND_THERE for line in (
        f"execute in minecraft:{d} run loot replace block {GROUND_CHEST} container.0 loot x:t",
        f"execute in minecraft:{d} run data modify storage x:s {d} set from block {GROUND_CHEST} Items[0].id")]
    both = [line for d in GROUND_THERE for line in (
        f"execute in minecraft:{d} run loot replace block {GROUND_CHEST} container.1 loot x:t",
        f"execute in minecraft:{d} run data modify storage x:now {d} set from block {GROUND_CHEST} Items[{{Slot:1b}}].id")]
    for d in GROUND_THERE[1:]:
        both += ["data modify storage x:now one set from storage x:now overworld",
                 f"execute store success score differs n run data modify storage x:now one set from storage x:now {d}",
                 "execute if score differs n matches 1 run scoreboard players add torn n 1"]
    both.append("scoreboard players add drawn n 1")
    return {"x/loot_table/t.json": _loot_one(f"minecraft:{item}"), "x/function/load.mcfunction": load, "x/function/both.mcfunction": both,
            "minecraft/tags/function/load.json": ["x:load"], "minecraft/tags/function/tick.json": ["x:both"], **more}


@test()
def packs_ground_a_reload_is_in_force_everywhere_at_once(srv: Server):
    """Every dimension has a game of its own, and what a reload brings is in force for all of them from one moment on. Time and again a table
    comes to say something else, and each time `load` has every dimension fill a chest of its own by it, and say what lies there then.
    With every tick a function of the overworld has all three draw from the table as well, and no two of them ever have another thing: not in
    the loop in which the new packs come, nor in the next. Meanwhile command blocks want the overworld with every tick, three of the nether
    and one of the end: a reload finds them in the middle of that, and whichever is through with its line has another behind it. It is so
    while the server sprints, too."""
    a = _packs_op(srv)
    _ground_everywhere(a)
    beats = [f"beat_{d}" for d in GROUND_THERE[1:]]
    for d, at in (("the_nether", "9 100 8"), ("the_nether", "10 100 8"), ("the_nether", "11 100 8"), ("the_end", "9 100 8")):
        _ground_put(a, d, f"{at} repeating_command_block{{auto:1b,Command:"
                          f'"execute in minecraft:overworld run data modify storage x:s beat_{d} set from block {GROUND_CHEST} Items[0].id"}}')
    for turn, item in enumerate(("emerald", "diamond", "coal", "stick", "bone", "feather", "emerald", "coal")):
        _ground_pack(srv.world, "p", _ground_draws(item))
        sprints = turn % 3 == 2
        if sprints:
            said_one(a, "tick sprint 1000000")      # (it is stopped behind the reload: a worker reads for longer than some ticks of one take)
        _ground_read(a)
        if sprints:
            mark = len(a.chat)
            a.send("chat_command", mc.mc_str("tick sprint stop"))
            _packs_until(lambda: len(a.said(mark)) >= 2, "the sprint is over, and reported", a)      # noqa: B023
            assert "commands.tick.sprint.report" in json.dumps(a.said(mark)), a.said(mark)
            a.mark_chat_read()
        shown = _data_storage(a, "x:s")
        assert all(f'{d}: "minecraft:{item}"' in shown for d in (*GROUND_THERE, *beats)), (item, shown)
    # (A reload takes a loop or two of these, whatever the command blocks do: it is not put off for their lines.)
    drawn, torn = _packs_score(a, "drawn"), _packs_score(a, "torn")
    assert 16 <= drawn and torn == 0, (drawn, torn)


@test(tick_on_ping="false")
def packs_ground_a_dimension_in_a_long_tick_is_let_end_it(srv: Server):
    """The nether is in a tick of millions of lines as a reload is to be put in force. It is not in force anywhere until the nether has come to
    its end, and then everywhere. (Where that takes more than ten seconds it is in force nowhere, the log says whose fault it was, and who
    asked is told that it failed: which of the two it is the machine's to say.)"""
    a = _packs_op(srv)
    _ground_everywhere(a)
    said_one(a, "gamerule max_command_sequence_length 10000000")
    long = {"x/function/long.mcfunction": ["scoreboard players add #n n 1"] * 200 + ["execute if score #n n matches ..3000000 run function x:long"]}
    _ground_pack(srv.world, "p", _ground_draws("emerald", **long))
    _ground_read(a)
    _ground_put(a, "the_nether", '4 70 8 command_block{Command:"function x:long"}')
    _ground_pack(srv.world, "p", _ground_draws("diamond", **long))
    since, mark = len(srv.read_log()), len(a.chat)
    a.send_together(("chat_command", mc.mc_str("execute in minecraft:the_nether run setblock 4 71 8 redstone_block")),
                    ("chat_command", mc.mc_str("reload")), ("chat_command", mc.mc_str("datapack list available")))
    _packs_until(lambda: any(m.get("translate", "").startswith("commands.datapack.list") for m in a.said(mark)), "the reload is through", a)
    log, item = srv.read_log()[since:], "diamond"
    if "The data packs are in force" not in log:
        assert re.search(r"Failed to execute reload: in 1\d\.\d seconds minecraft:the_nether did not come to the end of a tick\. What there was is kept", log), log
        assert failure(tr("commands.reload.failure")) in a.said(mark), a.said(mark)
        item = "emerald"
        # (The tick that was not waited for goes on: what it counts to is asked behind it.)
        _packs_until(lambda: _packs_score(a, "#n") > 3_000_000, "the nether's tick has come to its end", a)
    settle(a, ticks=4)
    a.mark_chat_read()
    shown = _data_storage(a, "x:s")
    assert all(f'{d}: "minecraft:{item}"' in shown for d in GROUND_THERE), (item, shown)
    assert _packs_score(a, "#n") > 3_000_000 and _packs_score(a, "torn") == 0, (_packs_score(a, "#n"), _packs_score(a, "torn"))


@test()
def packs_ground_a_reload_where_nobody_is_on():
    """A server that stands, for nobody is on, puts a reload in force all the same, whether its console has asked for it or somebody by RCON. And
    what is in force as it is told to stop is what its world is kept with: a pack that is switched off in the line ahead of `stop` is off the
    next time if it was off for as much as a moment, and else on."""
    with _PacksWorld() as w:
        port = free_port()
        srv = w.start(pause_when_empty_seconds=1, **{"enable_rcon": "true", "rcon.port": port, "rcon.password": RCON_PASSWORD})
        srv.wait_log("pausing")
        c = _RconClient(port).login()
        assert "Unknown function" in c.run("function x:one")
        in_force = "The data packs are in force"
        for ask, name in ((lambda: srv.console("reload"), "one"), (lambda: c.run("reload"), "two")):
            _ground_pack(w.path, "p", {f"x/function/{name}.mcfunction": ["data modify storage x:s said set value 1"]})
            since = len(srv.read_log())
            ask()
            srv.wait_log(in_force, since=since)
            assert "Unknown function" not in c.run(f"function x:{name}"), name
        c.close()
        since = len(srv.read_log())
        srv.console('datapack disable "file/p"\nstop')
        log = w.stop()[since:]
        with open(os.path.join(w.path, "world.json")) as f:
            kept = json.load(f)["data_packs"]
        assert ("file/p" in kept["disabled"]) == (in_force in log) and ("file/p" in kept["enabled"]) != ("file/p" in kept["disabled"]), (kept, log)
