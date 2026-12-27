# SPDX-License-Identifier: GPL-3.0-or-later
# The tags of a world's data packs (docs/conventions/data-packs.md, "Tags"): who knows them by their names, what a client is told of them, and
# what the game does by them. What a tag's files say together is tests/unit/packs/tags_test.cpp's, what a vanilla server makes of the same pack
# tools/vanilla/record_steps/tags.py's.


def _tags_pack(world: str, name: str, tags: dict, **files) -> None:
    """A pack of these tags and nothing else but `files`: "x:block/mine" -> what it names; a dict is the whole file."""
    root = os.path.join(world, "datapacks", name)
    shutil.rmtree(root, ignore_errors=True)
    _packs_write(world, name, {**{f"{of.split(':')[0]}/tags/{of.split(':')[1]}.json": json.dumps(what) if isinstance(what, dict) else what
                                  for of, what in tags.items()}, **files})


def _tags_read(c: Client, *others: Client, line: str = "reload") -> None:
    """A line about packs, and they are read; and who is here has been told what there is to tell (two players a loop)."""
    _packs_ask(c, line, "datapack list available", answers=2)
    settle(c, *others, ticks=4 + len(others))


def _tags_holds(c: Client, what: str) -> bool:
    """`/execute if <what>`: whether it does."""
    said = said_one(c, f"execute if {what}")
    if said == failure(tr("commands.execute.conditional.fail")):
        return False
    assert said["translate"].startswith("commands.execute.conditional.pass"), (what, said)
    return True


def _tags_of(c: Client, tag: str) -> list | None:
    """What a client knows a tag to hold ("minecraft:item/planks"), by numbers; None: it knows of none."""
    space, _, path = tag.partition(":")
    registry, _, name = path.partition("/")
    return c.tags[f"minecraft:{registry}"].get(f"{space}:{name}")


TAGS_MINE = {"x:block/mine": ["stone", "#minecraft:logs"], "x:item/mine": ["stick", {"id": "x:none", "required": False}], "x:entity_type/mine": ["pig"],
             "x:worldgen/biome/mine": ["plains"], "x:worldgen/structure/mine": ["village_plains"], "minecraft:item/planks": ["bedrock"]}


@test()
def tags_of_a_pack_are_known_by_their_names(srv: Server):
    """Behind a /reload a line knows the tags of a pack - of blocks, items, types, biomes and structures -, and every client is told of them, one of
    the jar's with what the pack adds behind what it had; with the pack gone nobody knows them, and the client has the jar's again. One that
    names what is not there is none, and the log says what it misses."""
    a = _packs_op(srv)
    b = srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    settle(a, b)
    run_command(a, "gamemode creative")
    run_command(a, "setblock 2 -58 2 oak_log")
    run_command(a, "setblock 3 -58 2 dirt")
    run_command(a, "give @s stick 3")
    run_command(a, "summon pig 5 -60 5 {" + NO_SPEED + "}")
    own = a.tags
    asked = ("execute if block 2 -58 2 #x:mine", "clear @s #x:mine 0", "execute if entity @e[type=#x:none]", "locate structure #x:mine")

    def unknown() -> None:
        for line in asked[:2]:
            assert run_command(a, line)["said"][0]["color"] == "red", line
        assert not _tags_holds(a, "entity @e[type=#x:mine]")    # (a selector takes a name it does not know: nobody is one of those)
        assert run_command(a, asked[3])["said"][0] == failure(tr("commands.locate.structure.invalid", "#x:mine"))

    unknown()
    _tags_pack(srv.world, "p", {**TAGS_MINE, "x:item/bad": ["stick", "x:none", "#x:nor_this"]})
    since = len(srv.read_log())
    _tags_read(a, b)
    assert ("Couldn't load tag x:bad as it is missing following references: x:none (from file/p), #x:nor_this (from file/p)" in
            srv.read_log()[since:]), srv.read_log()[since:]
    assert _tags_holds(a, "block 2 -58 2 #x:mine") and not _tags_holds(a, "block 3 -58 2 #x:mine")
    said = said_one(a, "clear @s #x:mine 0")
    assert (said["translate"], said["with"][0]) == ("commands.clear.test.single", 3), said
    assert _tags_holds(a, "entity @e[type=#x:mine]") and not _tags_holds(a, "entity @e[type=!#x:mine,type=!player]")
    assert _tags_holds(a, "biome 0 -60 0 #x:mine")
    assert run_command(a, asked[3])["said"][0] == failure(tr("commands.locate.structure.not_found", "#x:mine"))   # (a flat world has none)
    for c in (a, b):
        assert _tags_of(c, "x:item/mine") == [I["kStick"]] and _tags_of(c, "x:item/bad") is None
        assert _tags_of(c, "minecraft:item/planks") == own["minecraft:item"]["minecraft:planks"] + [I["kBedrock"]]
        assert _tags_of(c, "x:block/mine") == [1] + own["minecraft:block"]["minecraft:logs"]
        assert "minecraft:worldgen/structure" not in c.tags
        assert {r: len(t) for r, t in c.tags.items()} == {
            r: len(t) + (r in ("minecraft:item", "minecraft:block", "minecraft:entity_type", "minecraft:worldgen/biome")) for r, t in own.items()}
    shutil.rmtree(os.path.join(srv.world, "datapacks", "p"))
    _tags_read(a, b)
    unknown()
    assert a.tags == b.tags == own


@test()
def tags_a_line_behind_a_reload_names_what_it_brought(srv: Server):
    """A line that names a tag waits for the reload ahead of it, wherever in the line it stands; so does what an operator typed in the same tick."""
    a = _packs_op(srv)
    run_command(a, "setblock 2 -58 2 oak_log")
    _tags_pack(srv.world, "p", TAGS_MINE)
    said = _packs_ask(a, "reload", "execute if block 2 -58 2 #x:mine", "execute if block 2 -58 2 #x:mine run say hi", answers=3)
    assert said[:2] == [tr("commands.reload.success"), tr("commands.execute.conditional.pass")] and "hi" in json.dumps(said[2]), said


@test()
def tags_are_there_from_the_start_and_told_as_a_client_is_configured():
    """A world whose packs have tags tells whoever joins of them as they are configured, before anybody has said /reload; and what a filter takes of
    the jar's is not told. Without the pack the world starts as if there had been none."""
    with _PacksWorld() as w:
        for on in (True, False):
            if on:
                _tags_pack(w.path, "p", TAGS_MINE)
                with open(os.path.join(w.path, "datapacks", "p", "pack.mcmeta"), "w") as f:
                    json.dump({"pack": {"description": "p", **PACKS_META}, "filter": {"block": [{"path": "^tags/item/boats"}]}}, f)
            else:
                shutil.rmtree(os.path.join(w.path, "datapacks", "p"))
            a = w.start().client()
            tags = join(a)["tags"]
            assert ("x:mine" in tags["minecraft:item"]) == on and ("minecraft:boats" in tags["minecraft:item"]) != on
            assert (I["kBedrock"] in tags["minecraft:item"]["minecraft:planks"]) == on
            settle(a)
            w.stop()


@test()
def tags_change_what_the_jars_loot_tables_draw(srv: Server):
    """A creeper that one of #skeletons has killed leaves a disc of #creeper_drop_music_discs. With a pack that says that a pig is one of the first
    a pig has it, too; with one that says what discs are it is that; and without them it is as it was."""
    a = _packs_op(srv)
    run_command(a, "gamemode creative")
    run_command(a, "summon pig 5 -60 5 {" + NO_SPEED + "}")
    run_command(a, "summon creeper 8 -60 5 {" + NO_SPEED + "}")

    def disc() -> set:
        run_command(a, "clear @s")
        for _ in range(3):
            run_command(a, "execute as @e[type=pig] run loot give Alice kill @e[type=creeper,limit=1]")
        settle(a)
        return {s[0] for s in a.slots if s} - {I["kGunpowder"]}

    assert disc() == set()
    _tags_pack(srv.world, "p", {"minecraft:entity_type/skeletons": ["pig"]})
    _tags_read(a)
    discs = disc()
    assert discs and discs <= set(_tags_of(a, "minecraft:item/creeper_drop_music_discs")), discs
    _tags_pack(srv.world, "p", {"minecraft:entity_type/skeletons": ["pig"], "minecraft:item/creeper_drop_music_discs": {"values": ["bedrock"], "replace": True}})
    _tags_read(a)
    assert disc() == {I["kBedrock"]}
    shutil.rmtree(os.path.join(srv.world, "datapacks", "p"))
    _tags_read(a)
    assert disc() == set()
