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
    number to anything: its file is what it was before there were any."""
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
        assert world["format"] == 1 and "registries" not in world, world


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
