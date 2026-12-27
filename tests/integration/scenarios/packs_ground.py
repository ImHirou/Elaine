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
