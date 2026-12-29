# SPDX-License-Identifier: GPL-3.0-or-later
# The tags of a world's data packs (docs/conventions/data-packs.md, "Tags"): who knows them by their names, what a client is told of them, and
# what the game does by them. What a tag's files say together is tests/unit/packs/tags_test.cpp's, what a vanilla server makes of the same pack
# tools/vanilla/record_steps/tags.py's.


def _tags_pack(world: str, name: str, tags: dict, **files) -> None:
    """A pack of these tags and nothing else but `files`: "x:block/mine" -> what it names; a dict is the whole file, of either."""
    root = os.path.join(world, "datapacks", name)
    shutil.rmtree(root, ignore_errors=True)
    _packs_write(world, name, {**{f"{of.split(':')[0]}/tags/{of.split(':')[1]}.json": json.dumps(what) if isinstance(what, dict) else what
                                  for of, what in tags.items()},
                               **{path: json.dumps(what) if isinstance(what, dict) else what for path, what in files.items()}})


def _tags_read(c: Client, *others: Client, line: str = "reload") -> None:
    """A line about packs, and they are read; and who is here has been told what there is to tell (two players a loop)."""
    _packs_ask(c, line, "datapack list available", answers=2)
    for who in (c, *others):    # (a block that has changed since is no surprise)
        collect(who, 4 + len(others))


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
        assert run_command(a, asked[3])["said"][0] == failure(tr("argument.resource_tag.not_found", "x:mine", "minecraft:worldgen/structure"))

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
    said = _packs_ask(a, "reload", "execute if block 2 -58 2 #x:mine", "execute if block 2 -58 2 #x:mine run tellraw @s \"hi\"", answers=3)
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
            tags = join(a, "Alice")["config"]["tags"]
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


TAGS_BLOCKS = {
    "minecraft:block/snow": ["stone"], "minecraft:block/supports_crops": ["stone"], "minecraft:block/walls": ["oak_fence"],
    "minecraft:block/supports_sugar_cane": ["stone"]}


@test()
def tags_change_what_blocks_ask_of_one_another(srv: Server):
    """What a block asks of the one beside it goes by the packs' tags from the reload on, in a chunk that has been there all along: grass is snowy
    under what is #snow, wheat and sugar cane stay on what holds them, bars reach for what is one of #walls. With the pack gone it is as before."""
    a = _packs_op(srv)
    run_command(a, "gamemode creative")
    a.ignore = {"block_update", "section_blocks_update", "light_update"}      # (water runs on for a while; what is where is asked)

    def asks() -> dict:
        run_command(a, "fill 0 -58 0 12 -54 4 air")
        run_command(a, "setblock 0 -58 2 grass_block")
        run_command(a, "setblock 0 -57 2 stone")            # (it is looked at as what is over it changes)
        run_command(a, "setblock 3 -58 2 stone")
        run_command(a, "setblock 3 -57 2 wheat")
        run_command(a, "setblock 4 -57 2 glass")            # (...and this as what is beside it does: a crop that cannot stay breaks)
        run_command(a, "setblock 6 -58 2 stone")
        run_command(a, "setblock 7 -58 2 water")
        run_command(a, "setblock 6 -57 2 sugar_cane")
        run_command(a, "setblock 5 -57 2 glass")
        collect(a, 6)     # (a cane that cannot stay goes with a tick of its own)
        run_command(a, "setblock 9 -58 2 iron_bars")
        run_command(a, "setblock 10 -58 2 oak_fence")
        return {what: _tags_holds(a, f"block {at}") for what, at in (
            ("snowy", "0 -58 2 grass_block[snowy=true]"), ("wheat", "3 -57 2 wheat"), ("cane", "6 -57 2 sugar_cane"),
            ("bars", "9 -58 2 iron_bars[east=true]"))}

    jars, packs = dict.fromkeys(("snowy", "wheat", "cane", "bars"), False), dict.fromkeys(("snowy", "wheat", "cane", "bars"), True)
    assert asks() == jars
    _tags_pack(srv.world, "p", TAGS_BLOCKS)
    _tags_read(a)
    assert asks() == packs
    shutil.rmtree(os.path.join(srv.world, "datapacks", "p"))
    _tags_read(a)
    assert asks() == jars


@test()
def tags_change_what_mobs_and_what_hurts_them_ask(srv: Server):
    """A pig that a pack has among #inverted_healing_and_harm is hurt by what heals; a cow eats what is #cow_food, and wheat no more where the pack
    says so; and a tag that is gone - of a file that names what is not there - has nobody in it."""
    a = _packs_op(srv)
    run_command(a, "gamemode creative")
    cow = _mob(a, "kCow", 'summon cow 3 -60 3 {' + NO_SPEED + ',Tags:["cow"]}')
    _mob(a, "kPig", 'summon pig 6 -60 3 {' + NO_SPEED + ',Tags:["pig"]}')

    def loves(item: str) -> bool:
        run_command(a, "data merge entity @e[tag=cow,limit=1] {InLove:0}")
        run_command(a, f"item replace entity @s weapon.mainhand with {item}")
        _use_on(a, cow, None)
        return _entity_tag(a, "@e[tag=cow,limit=1]", "InLove") != "0"

    def healed() -> float:
        run_command(a, "data merge entity @e[tag=pig,limit=1] {Health:5f}")
        run_command(a, "effect give @e[tag=pig] instant_health 1 0")
        collect(a)
        return float(_entity_tag(a, "@e[tag=pig,limit=1]", "Health").rstrip("f"))

    assert (loves("wheat"), loves("stick"), healed()) == (True, False, 9.0)
    _tags_pack(srv.world, "p", {"minecraft:item/cow_food": {"values": ["stick"], "replace": True}, "minecraft:entity_type/inverted_healing_and_harm": ["pig"]})
    _tags_read(a)
    assert (loves("wheat"), loves("stick")) == (False, True)
    run_command(a, "data merge entity @e[tag=pig,limit=1] {Health:8f}")
    run_command(a, "effect give @e[tag=pig] instant_health 1 0")
    collect(a)
    assert _entity_tag(a, "@e[tag=pig,limit=1]", "Health") == "2.0f"
    _tags_pack(srv.world, "p", {"minecraft:item/cow_food": ["x:none"]})
    _tags_read(a)
    assert (loves("wheat"), loves("stick"), healed()) == (False, False, 9.0)
    shutil.rmtree(os.path.join(srv.world, "datapacks", "p"))
    _tags_read(a)
    assert (loves("wheat"), loves("stick"), healed()) == (True, False, 9.0)


@test()
def tags_change_what_an_enchantment_goes_on():
    """`/enchant` puts sharpness on a stick where #enchantable/sharp_weapon has one, and on no sword where that has none; so for an enchantment of a pack's that
    names a tag of its own, which is read once and goes by what the tag holds now. A curse is what #curse says."""
    sharp = {"x/enchantment/edge.json": {
        "description": "edge", "supported_items": "#x:mine", "weight": 1, "max_level": 1, "min_cost": {"base": 1, "per_level_above_first": 1},
        "max_cost": {"base": 9, "per_level_above_first": 1}, "anvil_cost": 1, "slots": ["mainhand"]}}
    with _PacksWorld() as w:
        _tags_pack(w.path, "p", {"x:item/mine": ["stick"]}, **sharp)
        srv = w.start()
        a = _packs_op(srv)

        def takes(item: str, enchantment: str) -> dict | None:
            run_command(a, f"item replace entity @s weapon.mainhand with {item}")
            said = said_one(a, f"enchant @s {enchantment}")
            return None if said.get("color") == "red" else said       # (a failure is red, whatever it is)

        assert takes("stick", "x:edge") and not takes("diamond_sword", "x:edge")
        assert takes("diamond_sword", "sharpness")["with"][0]["color"] == "gray" and not takes("stick", "sharpness")
        _tags_pack(w.path, "p", {"x:item/mine": ["diamond_sword"], "minecraft:item/enchantable/sharp_weapon": {"values": ["stick"], "replace": True},
                                 "minecraft:enchantment/curse": ["sharpness"]}, **sharp)
        _tags_read(a)
        assert takes("diamond_sword", "x:edge") and not takes("stick", "x:edge")
        assert takes("stick", "sharpness")["with"][0]["color"] == "red" and not takes("diamond_sword", "sharpness")


@test()
def tags_say_what_a_packs_damage_goes_past():
    """A kind of damage that a pack brings is, as the server starts, what the packs' tags say of it: one of #bypasses_resistance hurts who resists
    everything. With a reload that takes it out of the tag it does not, and with another it does again."""
    ray = {"x/damage_type/ray.json": {"message_id": "ray", "scaling": "never", "exhaustion": 0}}
    past = {"minecraft:damage_type/bypasses_resistance": ["x:ray"]}
    with _PacksWorld() as w:
        _tags_pack(w.path, "p", past, **ray)
        a = _packs_op(w.start())
        _mob(a, "kPig", 'summon pig 6 -60 3 {' + NO_SPEED + ',Tags:["pig"]}')
        run_command(a, "effect give @e[tag=pig] resistance infinite 4")

        def left(kind: str) -> str:
            run_command(a, "data merge entity @e[tag=pig,limit=1] {Health:10f}")
            collect(a, 12)     # (what was hurt a moment ago is hurt by more alone)
            run_command(a, f"damage @e[tag=pig,limit=1] 3 {kind}")
            return _entity_tag(a, "@e[tag=pig,limit=1]", "Health")

        assert (left("x:ray"), left("generic")) == ("7.0f", "10.0f")
        _tags_pack(w.path, "p", {}, **ray)
        _tags_read(a)
        assert (left("x:ray"), left("generic")) == ("10.0f", "10.0f")
        _tags_pack(w.path, "p", past, **ray)
        _tags_read(a)
        assert (left("x:ray"), left("generic")) == ("7.0f", "10.0f")


@test()
def tags_that_items_cannot_be_without_fail_a_reload(srv: Server):
    """#is_fire is in the components that netherite has by itself, what a pickaxe breaks in a pickaxe's - and #rails is in that -, what mends it, whom a
    saddle fits: a pack that breaks such a tag has the reload fail, and what there was is kept."""
    a = _packs_op(srv)
    for broken, registry, missing in (("damage_type/is_fire", "damage_type", "is_fire"), ("block/rails", "block", "mineable/pickaxe"),
                                      ("item/diamond_tool_materials", "item", "diamond_tool_materials"), ("entity_type/can_equip_saddle", "entity_type", "can_equip_saddle")):
        _tags_pack(srv.world, "p", {f"minecraft:{broken}": ["x:none"], "x:item/mine": ["stick"]})
        since = len(srv.read_log())
        said = _packs_ask(a, "reload", answers=2)
        assert said[1] == failure(tr("commands.reload.failure")), (broken, said)
        assert f"Missing tag TagKey[minecraft:{registry} / minecraft:{missing}]" in srv.read_log()[since:], broken
        assert _tags_of(a, "x:item/mine") is None and run_command(a, "clear @s #x:mine 0")["said"][0]["color"] == "red"


@test()
def tags_have_no_empty_hand_in_them(srv: Server):
    """A right click with nothing in either hand, on one of each class that asks a tag what it is given: nobody takes it for food, a dye or a
    seed, and the server goes on (whoever has no item asks with a number that is none's)."""
    a = wet_start(srv)
    change_mode(a, "gamemode survival")
    run_command(a, "clear @s")
    for kind in ("parrot", "wolf", "cat", "sniffer", "bee", "horse", "allay", "piglin", "cow", "goat", "axolotl", "frog", "strider", "llama", "panda",
                 "turtle", "armadillo", "nautilus", "happy_ghast", "sulfur_cube", "copper_golem", "ocelot", "fox"):
        const = "k" + "".join(word.capitalize() for word in kind.split("_"))
        one = _mob(a, const, f"summon {kind} 10 -60 8 {{{NO_SPEED},NoAI:1b,Tags:[\"one\"]}}")
        for hand in (0, 1):
            a.send("interact", mc.interact(one.id, hand))
            collect(a, 2, teleports=[])      # (a horse is sat upon)
        assert _entity_tag(a, "@e[tag=one,limit=1]", "Health") is not None, kind
        run_command(a, "ride @s dismount")
        run_command(a, "kill @e[tag=one]")
        run_command(a, "kill @e[type=item]")
        step_game(a, 21)
    assert srv.proc.poll() is None


@test()
def tags_wake_who_rests(srv: Server):
    """Who lies still is not ticked - until what it rests by is something else: a chicken in stone that chokes nobody, as a pack has it, begins to
    choke when the pack is gone, and does no more as it is back. (Of glass the jar says so itself, whatever #causes_suffocation holds: Blocks.never.)"""
    a = _packs_op(srv)
    run_command(a, "gamemode creative")
    none = {"minecraft:block/causes_suffocation": {"values": ["glass"], "replace": True}}
    _tags_pack(srv.world, "p", none)
    _tags_read(a)
    for block in ("setblock 6 -60 6 stone", "setblock 6 -59 6 stone"):
        run_command(a, block)
    _mob(a, "kChicken", "summon chicken 6.5 -60 6.5 {attributes:[" + NO_SPEED_ATTRIBUTE + ',{id:"max_health",base:1000.0}],Health:1000.0f,Tags:["still"]}')
    health = lambda: float(_entity_tag(a, "@e[tag=still,limit=1]", "Health").rstrip("f"))      # noqa: E731
    collect(a, 80)
    assert health() == 1000.0       # (as much as it takes to choke for as long as a reload may last)
    shutil.rmtree(os.path.join(srv.world, "datapacks", "p"))
    _tags_read(a)
    collect(a, 12)
    assert health() < 1000.0
    _tags_pack(srv.world, "p", none)
    _tags_read(a)
    left = health()
    collect(a, 40)
    assert health() == left > 0


@test()
def tags_are_one_in_every_dimension(srv: Server):
    """All games take a reload over in one moment, each with chunks of its own: grass is snowy under what is #snow in the nether as well."""
    a = _packs_op(srv)
    worlds = ("overworld", "the_nether", "the_end")
    for d in worlds:
        run_command(a, f"execute in {d} run forceload add 8 8")

    def snowy() -> list:
        for block in ("8 100 8 air", "8 99 8 grass_block", "8 100 8 stone"):
            for d in worlds:
                run_command(a, f"execute in {d} run setblock {block}")
        return [_tags_holds(a, f"block 8 99 8 grass_block[snowy=true]") if d == "overworld" else
                said_one(a, f"execute in {d} if block 8 99 8 grass_block[snowy=true]").get("translate") == "commands.execute.conditional.pass" for d in worlds]

    assert snowy() == [False] * 3
    _tags_pack(srv.world, "p", {"minecraft:block/snow": ["stone"]})
    _tags_read(a)
    assert snowy() == [True] * 3
    shutil.rmtree(os.path.join(srv.world, "datapacks", "p"))
    _tags_read(a)
    assert snowy() == [False] * 3


@test()
def tags_are_told_to_all_at_once(srv: Server):
    """A client climbs and swims by the tags it knows, and is held to those that are in force: everybody is told of a reload's in the loop that takes it
    over, however many there are - of recipes and advancements, which are made for each alone, two a loop."""
    a = _packs_op(srv)
    others = [srv.client() for _ in range(15)]
    for i, c in enumerate(others):
        join(c, f"Bot{i}")
        c.send("player_loaded")
    everybody = (a, *others)
    for c in everybody:
        c.ignore = {"player_info_update", "system_chat"}
    settle(*everybody)
    _tags_pack(srv.world, "p", {"x:item/mine": ["stick"]})
    a.ignore = {"player_info_update"}
    a.send("chat_command", mc.mc_str("reload"))
    mark = len(a.chat)
    _packs_until(lambda: a.tags["minecraft:item"].get("x:mine") is not None, "she was told", a)
    settle(*others, ticks=1)            # (one word to all of them, which the next loop answers: two a loop would be at the third pair)
    for c in others:
        assert c.tags["minecraft:item"].get("x:mine") == [I["kStick"]]
    assert a.said(mark)


@test()
def tags_that_changed_while_one_was_let_in_are_known_to_it(srv: Server):
    """Who is being configured as a reload comes was told of the tags of before, or of those behind it: as it plays it knows those that are in force."""
    a = _packs_op(srv)
    _tags_pack(srv.world, "p", {"x:item/mine": ["stick"]})
    a.ignore = {"player_info_update"}
    b = srv.client()
    configure = b.configure

    def late(**more) -> dict:           # (let in, and told how things are: before she says a word of herself there is a reload)
        _packs_ask(a, "reload")
        return configure(**more)
    b.configure = late
    join(b, "Bob")
    b.send("player_loaded")
    let(b, lambda: b.tags["minecraft:item"].get("x:mine") == [I["kStick"]])       # (as soon as the reload is in force)


TAGS_CHARTS = {                         # (as `dungeons-and-taverns` has its maps in the chest of an outpost: those that are there, of whichever packs)
    "x:loot_table/charts/common": {"values": [{"id": "x:charts/village", "required": False}, {"id": "x:charts/elsewhere", "required": False}]},
    "x:loot_table/charts/rare": {"values": [{"id": "x:charts/elsewhere", "required": False}]},
}


def _tags_chest(**more) -> dict:
    def one(item: str) -> dict:
        return {"pools": [{"rolls": 1, "entries": [{"type": "minecraft:item", "name": item}]}]}

    def of(tag: str, **how) -> dict:
        return {"type": "minecraft:loot_table", "value": f"#x:charts/{tag}", **how}
    return {"x/loot_table/charts/village.json": one("minecraft:map"), "x/loot_table/charts/camp.json": one("minecraft:compass"),
            "x/loot_table/chest.json": {"pools": [{"rolls": 1, "entries": [of("common", expand=True, weight=9)]}, {"rolls": 1, "entries": [of("rare", expand=True)]}]},
            "x/loot_table/all.json": {"pools": [{"rolls": 1, "entries": [of("common")]}]}, **more}


@test()
def tags_of_loot_tables_are_drawn_from(srv: Server):
    """A table names tables by a tag of them: each an entry of its own, or all at once. A chest that was put there before a reload is filled by the
    tag that is in force as somebody opens it. A tag that a table names and no pack has any more fails the reload, and what there was stays."""
    a = _packs_op(srv)
    run_command(a, "gamemode creative")
    _tags_pack(srv.world, "p", TAGS_CHARTS, **_tags_chest())
    _tags_read(a)
    assert _loot(a, "loot give @s loot x:chest") == "success.single 1 map"
    assert _loot(a, "loot give @s loot x:all") == "success.single 1 map"
    assert _loot(a, "loot give @s loot {pools:[{rolls:1,entries:[{type:loot_table,value:'#x:charts/common'}]}]}") == "success.single 1 map"
    assert _loot(a, "loot give @s loot {pools:[{rolls:1,entries:[{type:loot_table,value:'#x:charts/none'}]}]}").startswith("! ")
    for x in (2, 4):
        run_command(a, f'setblock {x} -60 2 chest{{LootTable:"x:chest"}}')

    def lies_in(x: int) -> list:
        """What is in that chest: whoever counts it has opened it."""
        return [i for i in ("map", "compass") if said_one(a, f"execute if items block {x} -60 2 container.* {i}").get("translate") == "commands.execute.conditional.pass_count"]

    assert lies_in(2) == ["map"]
    more = {**TAGS_CHARTS, "x:loot_table/charts/common": ["x:charts/camp"], "x:loot_table/charts/rare": ["#x:charts/common"]}
    _tags_pack(srv.world, "p", more, **_tags_chest())
    _tags_read(a)
    assert lies_in(2) == ["map"] and lies_in(4) == ["compass"]
    assert _loot(a, "loot give @s loot x:chest") == "success.multiple 2"
    # The table names what is not there: nothing of the packs is taken, and all is as it was.
    _tags_pack(srv.world, "p", {"x:loot_table/charts/rare": []}, **_tags_chest())
    said = _packs_ask(a, "reload", "datapack list available", answers=3)
    assert "commands.reload.failure" in json.dumps(said), said
    assert _loot(a, "loot give @s loot x:all") == "success.single 1 compass"
