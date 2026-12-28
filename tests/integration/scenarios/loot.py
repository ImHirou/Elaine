# SPDX-License-Identifier: GPL-3.0-or-later
# Loot tables that are read while the server runs (docs/conventions/mining-and-loot.md, "Tables that are read while the server runs"):
# /loot and /compute, item predicates in a line, and what a data pack's tables, predicates and modifiers do. What each kind of condition,
# number and modifier makes is tests/unit/commands/loot_test.cpp's; what a vanilla server answers, tools/vanilla/record_steps/loot.py's.


def _loot_words(m) -> str:
    """A command's answer in words: the end of its key, and each argument - a stack as "stone*5"; a failure with a "!" in front."""
    if not isinstance(m, dict):
        return str(m)
    if m.get("color") == "red" and m.get("extra") and not m.get("text"):
        return "! " + _loot_words(m["extra"][0])
    key = m.get("translate", "")
    if key == "chat.square_brackets":
        of = m.get("hover_event")
        return "nothing" if not of else of["id"].split(":")[1] + (f"*{of['count']}" if of.get("count", 1) != 1 else "")
    if key:
        return " ".join([key.removeprefix("commands.drop.").removeprefix("commands.compute.result.")]
                        + [_loot_words(w) for w in m.get("with", [])])
    return shown(m)


def _loot(a: Client, line: str) -> str:
    """What `/<line>` answers. (One that cannot be read has a second message, with the place of the mistake: left out.)"""
    said = run_command(a, line)["said"]
    assert len(said) in (1, 2), (line, said)
    return _loot_words(said[0])


def _loot_table(*items: str) -> str:
    """A table that makes these, each of a pool of its own: "stone*3"."""
    pools = []
    for item in items:
        name, _, n = item.partition("*")
        pools.append("{rolls:1,entries:[{type:item,name:%s,modifier:{type:set_count,count:%s}}]}" % (name, n or 1))
    return "{pools:[%s]}" % ",".join(pools)


def _loot_pack(a: Client, srv: Server, files: dict, taken: bool = True) -> None:
    """A data pack of these files (their paths under data/), taken in by /reload - or refused, and what there was stays."""
    _packs_write(srv.world, "loot", {path: json.dumps(what) for path, what in files.items()})
    said = _packs_ask(a, "reload", "datapack list available", answers=2 if taken else 3)  # (the line behind it waits until they are read)
    assert said[0] == tr("commands.reload.success") and (taken or said[1] == failure(tr("commands.reload.failure"))), said


def _loot_one(item: str, **more) -> dict:
    return {"pools": [{"rolls": 1, "entries": [{"type": "minecraft:item", "name": item, **more}]}]}


@test()
def loot_goes_where_the_line_says(srv: Server):
    """/loot give, insert, replace and spawn: what a table makes is given to each player, put into a container's places one after the
    other, set into the slots from one on - as many as it made, or as many as the line says, the rest emptied -, or lies there as
    items; one stack is said by its name, several by their number."""
    a = wet_start(srv)
    x, y, z = (int(v) for v in SPAWN)
    three = _loot_table("stone*3", "dirt", "apple*70")
    assert _loot(a, f"loot give @s loot {_loot_table('stone*3')}") == "success.single 3 stone*3"
    assert a.slots[36] == plain("kStone", 3), a.slots[36:45]
    assert _loot(a, f"loot give @s loot {three}") == "success.multiple 4"  # (seventy apples are two stacks)
    assert a.slots[36:40] == [plain("kStone", 6), plain("kDirt"), plain("kApple", 64), plain("kApple", 6)], a.slots[36:45]
    assert _loot(a, "loot give @s loot {}") == "success.multiple 0"
    # Slots: from the first on; behind what was made nothing is touched - unless the line counts further.
    run_command(a, "item fill entity @s hotbar.* with bone")
    assert _loot(a, f"loot replace entity @s hotbar.2 loot {_loot_table('stone*3', 'dirt')}") == "success.multiple 2"
    assert a.slots[36:45] == [plain("kBone")] * 2 + [plain("kStone", 3), plain("kDirt")] + [plain("kBone")] * 5, a.slots[36:45]
    assert _loot(a, f"loot replace entity @s hotbar.0 4 loot {_loot_table('apple')}") == "success.multiple 4"
    assert a.slots[36:45] == [plain("kApple"), None, None, None] + [plain("kBone")] * 5, a.slots[36:45]
    assert _loot(a, f"loot replace entity @s hotbar.0 0 loot {_loot_table('apple')}") == "success.multiple 0"
    # A chest: into the first place that takes it, onto what is the same first.
    chest = f"{x + 2} {y} {z}"
    run_command(a, f"setblock {chest} chest")
    assert _loot(a, f"loot insert {chest} loot {_loot_table('stone*3', 'dirt')}") == "success.multiple 2"
    assert _loot(a, f"loot insert {chest} loot {_loot_table('dirt*5')}") == "success.single 5 dirt*5"
    assert _entity_tag_of_block(a, chest, "Items[1].count") == "6"
    assert _loot(a, f"loot replace block {chest} container.5 loot {_loot_table('bone*2')}") == "success.single 2 bone*2"
    assert _loot(a, f"loot replace block {chest} container.27 loot {_loot_table('bone')}") == "! commands.item.target.no_such_slot 27"
    assert _loot(a, f"loot insert {x} {y + 3} {z} loot {_loot_table('bone')}").startswith("! commands.item.target.not_a_container")
    # Full: nothing went anywhere.
    run_command(a, f"item fill block {chest} container.* with bone 64")
    assert _loot(a, f"loot insert {chest} loot {_loot_table('stone')}") == "success.multiple 0"
    # A furnace takes nothing into its result, and no stone for fuel. (The six that are left over meet what is the same and full:
    # nothing of them goes in, and they count as if it had.)
    run_command(a, f"setblock {chest} furnace")
    assert _loot(a, f"loot insert {chest} loot {_loot_table('stone*70')}") == "success.multiple 2"
    assert _entity_tag_of_block(a, chest, "Items[0].count") == "64"
    assert _loot(a, f"loot spawn {x + 4} {y} {z} loot {_loot_table('emerald*2', 'emerald')}") == "success.multiple 2"
    run_command(a, "tick step 2", 6)
    assert sum(e.data[D_ITEM][1][1] for e in items_of(a, "kEmerald")) == 3, a.entities


@test()
def loot_comes_out_of_what_the_line_names(srv: Server):
    """/loot ... mine, kill, fish: a block's table with the tool that is named or held, a mob's, one of what is fished - and what has
    none, or who holds nothing. Of a block and of a mob the table is said too."""
    a = wet_start(srv)
    x, y, z = (int(v) for v in SPAWN)
    at = f"{x + 2} {y} {z}"
    run_command(a, f"setblock {at} stone")
    stone = "minecraft:blocks/stone"
    # (Whether the tool is the right one is asked by who mines, and by no table.)
    assert _loot(a, f"loot give @s mine {at}") == f"success.single_with_table 1 cobblestone {stone}"
    assert _loot(a, f"loot give @s mine {at} iron_pickaxe") == f"success.single_with_table 1 cobblestone {stone}"
    assert _loot(a, f"loot give @s mine {at} diamond_pickaxe[enchantments={{silk_touch:1}}]") == f"success.single_with_table 1 stone {stone}"
    run_command(a, "item replace entity @s weapon.offhand with diamond_pickaxe[enchantments={silk_touch:1}]")
    run_command(a, "item replace entity @s weapon.mainhand with air")
    assert _loot(a, f"loot give @s mine {at} mainhand") == f"success.single_with_table 1 cobblestone {stone}"
    assert _loot(a, f"loot give @s mine {at} offhand") == f"success.single_with_table 1 stone {stone}"
    run_command(a, f"setblock {at} air")
    assert _loot(a, f"loot give @s mine {at}") == "! no_loot_table.block block.minecraft.air"
    # What lies in a box comes with it.
    run_command(a, f"setblock {at} shulker_box{{Items:[{{Slot:3b,id:apple,count:5}}]}}")
    assert _loot(a, f"loot give @s mine {at}") == "success.single_with_table 1 shulker_box minecraft:blocks/shulker_box"

    run_command(a, f"summon pig {x + 4} {y} {z} {{NoAI:1b,Tags:[loot]}}")
    said = _loot(a, "loot give @s kill @e[tag=loot,limit=1]").split()
    assert said[0] in ("success.single_with_table", "success.multiple_with_table") and said[-1] == "minecraft:entities/pig", said
    run_command(a, f"summon cow {x + 4} {y} {z} {{NoAI:1b,Tags:[own],DeathLootTable:'minecraft:blocks/dirt'}}")
    assert _loot(a, "loot give @s kill @e[tag=own,limit=1]") == "success.single_with_table 1 dirt minecraft:blocks/dirt"
    # ...and what it leaves is that table's, whoever kills it.
    run_command(a, "kill @e[tag=own]", 4)
    run_command(a, "tick step 30", 34)
    assert items_of(a, "kDirt") and not items_of(a, "kBeef"), a.entities
    assert _loot(a, "loot give @s kill @e[tag=nobody,limit=1]") == "! argument.entity.notfound.entity"
    run_command(a, f"summon item {x + 4} {y} {z} {{Item:{{id:stone}},Tags:[thing]}}")
    assert _loot(a, "loot give @s kill @e[tag=thing,limit=1]").startswith("! no_loot_table.entity")

    assert _loot(a, f"loot give @s fish gameplay/fishing/fish {at} fishing_rod").startswith("success.single 1 ")
    assert _loot(a, f"loot give @s fish blocks/dirt {at}") == "success.single 1 dirt"
    line = "loot give @s loot nothing:here"
    assert run_command(a, line)["said"] == [
        failure(tr("argument.resource_or_id.no_such_element", "nothing:here", "minecraft:loot_table")), here(line, len(line))]
    # One that rolls for ever is given up, and nothing is given.
    assert _loot(a, "loot give @s loot {pools:[{rolls:2000000000,entries:[{type:item,name:stone}]}]}").startswith("! That is more")
    # The client is offered the names there are.
    offered = suggestions(a, "/loot give @s loot blocks/sto")[2]
    assert "minecraft:blocks/stone" in offered and "minecraft:blocks/dirt" not in offered, offered


@test()
def loot_a_stack_of_too_many_modifiers_stops_nobody(srv: Server):
    """`attribute_modifiers` of a stack that a client in creative mode made up: twenty thousand of one attribute. In the hand and out of
    it, tick after tick, the game goes on; those that count are as many as a command may put on anybody."""
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    damage = mc.ATTRIBUTE["kAttackDamage"]
    many = b"".join(varint(damage) + mc.mc_str(f"a:{i}") + struct.pack(">d", 1.0) + varint(0) + varint(0) + varint(0) for i in range(20000))
    stack = mc.item_stack(I["kStick"], 1, {"kAttributeModifiers": varint(20000) + many})
    a.send("set_creative_mode_slot", struct.pack(">h", 36) + stack)
    a.send("set_creative_mode_slot", struct.pack(">h", 37) + mc.item_stack(I["kStick"], 1))
    settle(a)
    assert a.slots[36] is None or a.slots[36][0] == I["kStick"]
    for i in range(40):
        a.send("set_carried_item", struct.pack(">h", i % 2))
        settle(a, ticks=1)
    a.send("set_carried_item", struct.pack(">h", 0))
    settle(a, ticks=4)
    make_op(srv, a, "Alice")
    said = run_command(a, "attribute @s attack_damage get")["said"][0]
    assert said["translate"] == "commands.attribute.value.get.success", said
    worth = float(said["with"][-1])
    assert 100 < worth < 400, worth
    a.send("set_carried_item", struct.pack(">h", 1))
    settle(a, ticks=4)
    assert float(run_command(a, "attribute @s attack_damage get")["said"][0]["with"][-1]) == 1.0


@test()
def loot_comes_to_an_end(srv: Server):
    """What a line may cost has an end: a table that rolls for ever, a modifier that draws for ever, stacks past counting to put down are
    refused in words of ours, nobody is given a part of it, and the game goes on. What a player may carry is what /give gives."""
    a = wet_start(srv)
    much = "! That is more to draw than one command may here"
    for table in ("{pools:[{rolls:2147483647,entries:[{type:item,name:stone}]}]}",
                  "{pools:[{rolls:2147483647,entries:[{type:empty,condition:{type:all_of,terms:[%s]}}]}]}" % ",".join(["{type:random_chance,chance:2f}"] * 300),
                  "{pools:[{rolls:9,entries:[{type:item,name:stone,modifier:{type:set_count,count:4194304}}]}]}"):
        assert _loot(a, f"loot give @s loot {table}") == much, table
    # (Sixty-five thousand stacks are made, and are too many to lie about.)
    assert _loot(a, "loot spawn ~ ~ ~ loot {pools:[{rolls:1,entries:[{type:item,name:stone,modifier:{type:set_count,count:4194304}}]}]}") == much
    assert a.slots[36:45] == [None] * 9, a.slots[36:45]
    run_command(a, "item fill entity @s hotbar.* with stone 5")
    draws = "{type:set_count,count:{type:binomial,n:{type:uniform,min:60000,max:60000},p:0.5f}}"
    assert _loot(a, f"item modify entity @s hotbar.* [{','.join([draws] * 5)}]") == much
    assert a.slots[36:45] == [plain("kStone", 5)] * 9, a.slots[36:45]
    assert _loot(a, "compute default integer {type:add,inputs:[%s]}" % ",".join(["{type:binomial,n:60000,p:0.5f}"] * 10)) == much
    # Four hundred stacks of thirty thousand letters: more than a client is given to hold.
    heavy = "{type:set_components,components:{custom_data:{a:\"%s\"}}}" % ("a" * 30000)
    # (Written once and counted: each written by itself would be more than the line may cost, and be said to be that.)
    line = "loot give @s loot {pools:[{rolls:1,entries:[{type:item,name:stick,modifier:[%s,{type:set_count,count:25600}]}]}]}" % heavy
    assert _loot(a, line) == "! Alice cannot carry that much data in items on this server"
    assert _loot(a, "compute default integer {type:constant,value:1}") == "unnamed.exact 1"


@test()
def loot_goes_to_two_dimensions(srv: Server):
    """/loot for players who are in two: the table is run once, each is given what it made, and one of the games says how many stacks
    that were. (A stack is counted for each who took it.)"""
    a, b = srv.client(), srv.client()
    join(a, "Alice"), join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    settle(a, b)
    make_op(srv, a, "Alice")
    b.order = []
    a.send("chat_command", mc.mc_str("execute in minecraft:the_nether run tp Bob 8.5 70 8.5"))
    crossed(b, said=False)
    b.send("player_loaded")
    mark = len(a.chat)
    pass_ticks((a, b), lambda got: len(a.said(mark)) >= 1)
    got = reaches(a, f"loot give @a loot {_loot_table('stone*3', 'dirt')}", (b,))
    assert [_loot_words(m) for m in got] == ["success.multiple 4"], got
    both = [plain("kStone", 3), plain("kDirt")]
    pass_ticks((a, b), lambda _: a.slots[36:38] == both and b.slots[36:38] == both)
    # What has no count may be drawn by one alone: the same for both.
    reaches(a, "clear @a", (b,))
    pass_ticks((a, b), lambda _: not a.slots[36] and not b.slots[36])
    reaches(a, "loot give @a loot {pools:[{rolls:1,entries:[{type:item,name:stone,modifier:{type:set_count,count:{type:uniform,min:1,max:64}}}]}]}", (b,))
    pass_ticks((a, b), lambda _: a.slots[36] and b.slots[36])
    assert a.slots[36] == b.slots[36], (a.slots[36], b.slots[36])


@test()
def loot_a_line_has_one_purse_wherever_it_asks(srv: Server):
    """A predicate that costs more than half of what a line may: of one player it is asked, of two it is not, whichever dimensions they
    are in - and what was not asked to the end is so for nobody, by a selector, by `if` or by `unless`."""
    a, b = srv.client(), srv.client()
    join(a, "Alice"), join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    settle(a, b)
    make_op(srv, a, "Alice")
    draws = {"type": "minecraft:int_value_check", "value": {"type": "minecraft:binomial", "n": 60000, "p": 0.5}, "test": {"min": 0}}
    never = draws | {"test": {"max": -1}}
    _loot_pack(a, srv, {"my/predicate/dear.json": {"type": "minecraft:all_of", "terms": [draws] * 5},
                        "my/predicate/never.json": {"type": "minecraft:any_of", "terms": [never] * 5}})
    much = "! That is more to draw than one command may here"

    def refused() -> None:
        for line in ("effect give @a[predicate=my:dear] speed", "execute as @a[predicate=my:dear] run effect give @s speed",
                     "execute as @a if predicate my:dear run effect give @s speed", "execute as @a unless predicate my:dear run effect give @s speed",
                     # (By one whom nobody fits: `entity` looks no further than to the first who does.)
                     "execute unless entity @a[predicate=my:never] run effect give @s speed"):
            got = reaches(a, line, (b,))
            pass_ticks((a, b), lambda _: True)
            assert [_loot_words(m) for m in got] == [much], (line, got)
        assert not a.effects.get(a.entity_id) and not b.effects.get(b.entity_id), (a.effects, b.effects)

    refused()
    b.order = []
    a.send("chat_command", mc.mc_str("execute in minecraft:the_nether run tp Bob 8.5 70 8.5"))
    crossed(b, said=False)
    b.send("player_loaded")
    mark = len(a.chat)
    pass_ticks((a, b), lambda got: len(a.said(mark)) >= 1)
    refused()
    for line in ("effect give @s[predicate=my:dear] speed", "execute as Bob if predicate my:dear run effect give @s speed"):
        assert [_loot_words(m).split()[0] for m in reaches(a, line, (b,))] == ["commands.effect.give.success.single"], line
    pass_ticks((a, b), lambda _: a.effects.get(a.entity_id) and b.effects.get(b.entity_id))


@test()
def compute_works_a_number_out(srv: Server):
    """/compute: a number of either kind, exact or rounded, of a context - nothing, a block, somebody -, and what is no number."""
    a = wet_start(srv)
    x, y, z = (int(v) for v in SPAWN)
    # A bare number is a name to the argument (createGrammar: an identifier first, and one may be of digits, dots and dashes): it has to be
    # written so that it is none, or out.
    assert _loot(a, "compute default integer 7") == "! argument.resource_or_id.no_such_element minecraft:7 minecraft:context_int_provider"
    assert _loot(a, "compute default float 2.5").startswith("! argument.resource_or_id.no_such_element minecraft:2.5 ")
    assert _loot(a, "compute default integer +7") == "unnamed.exact 7"
    assert _loot(a, "compute default integer {type:constant,value:7}") == "unnamed.exact 7"
    assert _loot(a, "compute default integer {type:add,inputs:[1,2,{type:mul,inputs:[3,4]}]}") == "unnamed.exact 15"
    assert _loot(a, "compute default integer {type:div,left:1,right:0}") == "! unnamed.invalid / by zero"
    assert _loot(a, "compute default float +2.5") == "unnamed.rounded 2.5 2"
    assert _loot(a, "compute default float +2.0") == "unnamed.exact 2"
    assert _loot(a, "compute default float +2.5 10") == "unnamed.rounded 2.5 25"
    assert _loot(a, "compute default float {type:div,left:1,right:0}") == "! unnamed.invalid Infinity"
    assert _loot(a, "compute default float {type:ceil,input:3000000000.0f}") == "unnamed.exact 2147483647"
    assert _loot(a, 'compute default integer "brewing/uses_default"').startswith("! argument.resource_or_id.failed_to_parse ")
    assert _loot(a, "compute default integer brewing/uses_default").startswith("named.exact minecraft:brewing/uses_default ")
    run_command(a, f"setblock {x + 2} {y} {z} oak_log")
    log = "{type:conditional,condition:{type:match_block,blocks:'#logs'},on_true:1,on_false:0}"
    assert _loot(a, f"compute block {x + 2} {y} {z} integer {log}") == "unnamed.exact 1"
    assert _loot(a, f"compute block {x + 3} {y} {z} integer {log}") == "unnamed.exact 0"
    run_command(a, "scoreboard objectives add coins dummy")
    run_command(a, "scoreboard players set @s coins 12")
    assert _loot(a, "compute default integer {type:score,target:this,score:coins}") == "unnamed.exact 12"
    run_command(a, f"summon cow {x + 4} {y} {z} {{NoAI:1b,Tags:[c]}}")
    run_command(a, "scoreboard players set @e[tag=c] coins 5")
    assert _loot(a, "compute entity @e[tag=c,limit=1] integer {type:score,target:target_entity,score:coins}") == "unnamed.exact 5"


@test()
def compute_asks_for_what_things_are_made_of(srv: Server):
    """Components of what is no stack: Entity.get of a painting, a cushion, a cloud, a mannequin, a cube that has swallowed a block;
    collectImplicitComponents of a sign and a command block. Each has those its class names, and of the others none."""
    a = wet_start(srv)
    x, y, z = (int(v) for v in SPAWN)
    has = "{type:conditional,condition:{type:%s,%s},on_true:1,on_false:0}"

    def entity(kind: str, component: str) -> str:
        return _loot(a, f"compute entity @e[type={kind},limit=1] integer " + has % (
            "entity_properties", 'entity:target_entity,predicate:{predicates:{"%s":{}}}' % component))

    def block(pos: str, component: str, more: str = "") -> str:
        return _loot(a, f"compute block {pos} integer " + has % ("match_block", more or 'predicates:{"%s":{}}' % component))

    run_command(a, f"setblock {x + 3} {y} {z} stone")
    run_command(a, f'summon painting {x + 2} {y} {z} {{facing:1b,variant:"minecraft:kebab"}}')
    run_command(a, f"summon cushion {x + 5} {y} {z}")
    run_command(a, f"summon area_effect_cloud {x + 6} {y} {z} {{Duration:2000}}")
    run_command(a, f"summon mannequin {x + 7} {y} {z}")
    run_command(a, f'summon sulfur_cube {x + 9} {y} {z} {{NoAI:1b,Tags:[full],equipment:{{body:{{id:"minecraft:dirt"}}}}}}')
    for kind, its in (("painting", "painting/variant"), ("cushion", "cushion/color"), ("area_effect_cloud", "potion_contents"),
                      ("area_effect_cloud", "potion_duration_scale"), ("mannequin", "profile"), ("sulfur_cube", "sulfur_cube_content")):
        assert entity(kind, its) == "unnamed.exact 1", (kind, its)
        assert entity(kind, "cow/variant") == "unnamed.exact 0", kind
    run_command(a, "item replace entity @e[tag=full] armor.body with air")
    assert entity("sulfur_cube", "sulfur_cube_content") == "unnamed.exact 0"
    sign, command = f"{x + 2} {y} {z + 3}", f"{x + 4} {y} {z + 3}"
    run_command(a, f"setblock {sign} oak_sign")
    assert [block(sign, c) for c in ("sign_text_front", "sign_text_back", "waxed")] == ["unnamed.exact 1", "unnamed.exact 1", "unnamed.exact 0"]
    run_command(a, f"setblock {sign} air")
    run_command(a, f"setblock {sign} oak_sign{{is_waxed:1b}}")
    assert block(sign, "waxed") == "unnamed.exact 1"
    run_command(a, f"setblock {command} command_block{{CustomName:\"Bo\"}}")
    assert block(command, "", 'components:{custom_name:"Bo"}') == "unnamed.exact 1"
    # A barrel to the south lies between north and east: a Direction goes by its ordinal.
    run_command(a, f"setblock {command} barrel[facing=south]")
    assert block(command, "", "state:{facing:{min:north,max:east}}") == "unnamed.exact 1"


@test(level_seed=20261123)
def loot_of_a_mob_goes_by_its_seed_or_its_sequence(srv: Server):
    """A mob with a DeathLootTableSeed leaves what its type's table gives by that seed, every time the same. Without one it is the world's
    sequence of the table, which goes on - of a table that makes a map too, though nobody waits for where that leads."""
    a = wet_start(srv)
    x, y, z = (int(v) for v in SPAWN)

    def leaves(kind: str, tag: str) -> list:
        run_command(a, f"summon {kind} {x + 4} {y} {z} {{NoAI:1b,Tags:[m],{tag}}}")
        run_command(a, "kill @e[tag=m]", 4)
        left = sorted(e.data[D_ITEM][1][:2] for e in of_type(a, "kItem").values())
        run_command(a, "kill @e[type=item]")
        run_command(a, "tick step 25", 30)
        assert not of_type(a, "kItem"), a.entities
        return left

    by_seed = {seed: leaves("witch", f"DeathLootTableSeed:{seed}L") for seed in (5, 6, 7, 8)}
    for seed, left in by_seed.items():
        assert leaves("witch", f"DeathLootTableSeed:{seed}L") == left, (seed, left)
    assert len({str(left) for left in by_seed.values()}) > 1, by_seed
    maps = 'DeathLootTable:"minecraft:chests/shipwreck_map"'
    assert leaves("pig", maps) != leaves("pig", maps)


@test(heavy=True, level_type="minecraft:normal", level_seed=20261123)
def loot_gives_a_map_when_its_place_is_found(srv: Server):
    """/loot of a table that makes maps: the line is answered when a worker has found where they lead. Each leads to a place of its
    own - where a map leads to is passed over from then on (skip_existing_chunks) -, two of one roll and the next one too. And what
    happens while a line or a chest waits: who typed it leaves, the packs are read anew, the chest goes."""
    srv.console("tick freeze")
    srv.wait_log("The game is frozen")
    a = srv.client()
    stood = join(a, "Alice")["teleport"]["pos"]
    a.send("player_loaded")
    srv.console("op Alice")
    srv.wait_log("Made Alice a server operator")
    one = "{type:item,name:map,modifier:{type:exploration_map,destination:\"#minecraft:on_treasure_maps\"}}"

    def loot(rolls: int) -> tuple:
        return "chat_command", mc.mc_str(f"loot give @s loot {{pools:[{{rolls:{rolls},entries:[{one}]}}]}}")

    def said(answers: int, *packets: tuple) -> list:
        """What is said when these have been sent - which a worker has to find first, as long as that takes."""
        pass_ticks((a,), lambda _: True)
        mark = len(a.chat)
        for name, body in packets:
            a.send(name, body)
        pass_ticks((a,), lambda _: len(a.said(mark)) >= answers, 3000)
        return sorted(_loot_words(m).split()[0] for m in a.said(mark))

    assert said(1, loot(2)) == ["success.multiple"]
    # Who has gone when the place is found gets nothing, and holds nobody up.
    b = srv.client()
    join(b, "Bob")
    b.send("player_loaded")
    srv.console("op Bob")
    srv.wait_log("Made Bob a server operator")
    b.send(*loot(1))
    pass_ticks((b,), lambda _: True)  # (it is read: a search takes longer than this answer, or he has his map)
    b.close()
    assert said(1, loot(1)) == ["success.single"]
    # The packs are read anew while a line waits.
    _packs_write(srv.world, "loot", {"my/loot_table/map.json": json.dumps({"pools": [{"rolls": 1, "entries": [{
        "type": "minecraft:item", "name": "minecraft:map",
        "modifier": {"type": "minecraft:exploration_map", "destination": "#minecraft:on_treasure_maps"}}]}]})})
    assert said(2, loot(1), ("chat_command", mc.mc_str("reload"))) == ["commands.reload.success", "success.single"]
    # A chest that is looked into waits; it is gone when it is known where its map leads.
    chest = tuple(math.floor(v) + d for v, d in zip(stood, (0, 3, 0)))
    at = "%d %d %d" % chest
    assert said(1, ("chat_command", mc.mc_str(f"setblock {at} chest{{LootTable:'my:map'}}"))) == ["commands.setblock.success"]
    assert said(1, clicking(chest, 1, 1), ("chat_command", mc.mc_str(f"setblock {at} air"))) == ["commands.setblock.success"]
    assert said(1, loot(1)) == ["success.single"]
    pass_ticks((a,), lambda _: len([s for s in a.slots[36:45] if s]) >= 5)
    maps = [s for s in a.slots[36:45] if s]
    places = [(s[2]["kMapDecorations"]["+"]["x"], s[2]["kMapDecorations"]["+"]["z"]) for s in maps]
    assert len(places) == 5 and len(set(places)) == 5, maps
    assert len({s[2]["kMapId"] for s in maps}) == 5, maps


@test(heavy=True, level_type="minecraft:normal", level_seed=20261123)
def loot_finds_a_map_at_once_where_somebody_asks(srv: Server):
    """Where somebody takes what comes of the line - `execute store`, a function's `return run` - its maps are looked for here and now, as vanilla looks for all of them: the answer is how many stacks
    there were, the line behind it knows it, and each map leads to a place of its own. So does /locate, which finds nothing for nobody."""
    srv.console("tick freeze")
    srv.wait_log("The game is frozen")
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    srv.console("op Alice")
    srv.wait_log("Made Alice a server operator")
    one = "{type:item,name:map,modifier:{type:exploration_map,destination:\"#minecraft:on_treasure_maps\"}}"
    loot = lambda rolls: f"loot give @s loot {{pools:[{{rolls:{rolls},entries:[{one}]}}]}}"  # noqa: E731
    _packs_write(srv.world, "asks", {"e/function/gives.mcfunction": ["return run " + loot(1)], "e/function/stores.mcfunction": ["execute store result score #in n run " + loot(1)]})
    mark = len(a.chat)
    for line in ("reload", "scoreboard objectives add n dummy"):       # (the second waits for the packs that the first asks for)
        a.send("chat_command", mc.mc_str(line))
    pass_ticks((a,), lambda _: any(m.get("translate") == "commands.scoreboard.objectives.add.success" for m in a.said(mark)), 3000)
    get = lambda who: f"scoreboard players get {who} n"  # noqa: E731
    got = _engine_at_once(a, "execute store result score #maps n run " + loot(2), get("#maps"), "execute store result score #back n run function e:gives", get("#back"), "function e:stores", get("#in"))
    assert [_loot_words(m).split()[0] for m in got[:1]] == ["success.multiple"], got
    assert [m["with"][1] for m in got if m.get("translate") == "commands.scoreboard.players.get.success"] == [2, 1, 1], got
    got = _engine_at_once(a, "execute store success score #none n run locate structure minecraft:end_city", get("#none"))
    assert got[0] == failure(tr("commands.locate.structure.not_found", "minecraft:end_city")) and got[1]["with"][1] == 0, got
    pass_ticks((a,), lambda _: len([s for s in a.slots[36:45] if s]) >= 4)
    maps = [s for s in a.slots[36:45] if s]
    places = {(s[2]["kMapDecorations"]["+"]["x"], s[2]["kMapDecorations"]["+"]["z"]) for s in maps}
    assert len(maps) == len(places) == 4 and len({s[2]["kMapId"] for s in maps}) == 4, maps


@test()
def clear_goes_by_what_an_item_is_made_of(srv: Server):
    """/clear with an item predicate: components, their predicates, how many lie in a stack - and what is wrong with one."""
    a = wet_start(srv)
    run_command(a, "item replace entity @s hotbar.0 with diamond_sword[damage=3]")
    run_command(a, "item replace entity @s hotbar.1 with diamond_sword")
    run_command(a, "item replace entity @s hotbar.2 with stone 5")
    run_command(a, "item replace entity @s hotbar.3 with stone")
    run_command(a, "item replace entity @s hotbar.4 with stone[custom_data={a:1,b:2}]")

    def count(what: str) -> int:
        said = run_command(a, f"clear @s {what} 0")["said"][0]
        return said["with"][0] if said.get("translate") == "commands.clear.test.single" else 0

    assert [count(w) for w in ("*", "diamond_sword[damage=3]", "*[damage~{damage:{min:1}}]", "*[count~{min:2}]", "stone[custom_data~{a:1}]",
                               "stone[!custom_data]", "*[damage|custom_data]", "*[custom_data={a:1}]")] == [9, 1, 1, 5, 1, 6, 3, 0]
    line = "clear @s stone[nonsense=1] 0"
    assert run_command(a, line)["said"] == [failure(tr("arguments.item.component.unknown", "minecraft:nonsense")), here(line, 23)]
    assert run_command(a, "clear @s stone[custom_data~{a:1}]")["said"][0]["with"][0] == 1
    assert a.slots[36:41] == [(I["kDiamondSword"], 1, a.slots[36][2]), plain("kDiamondSword"), plain("kStone", 5), plain("kStone"), None], a.slots[36:41]


@test()
def loot_of_a_pack_takes_the_place_of_the_jars(srv: Server):
    """A data pack's tables where the game draws by itself: a block that breaks, a mob that dies, a chest that names one; its modifiers
    in /item, its predicates in a selector - and what it has not is as it was."""
    a = wet_start(srv)
    x, y, z = (int(v) for v in SPAWN)
    _loot_pack(a, srv, {
        "minecraft/loot_table/blocks/dirt.json": _loot_one("minecraft:emerald"),
        "minecraft/loot_table/entities/pig.json": _loot_one("minecraft:gold_ingot"),
        "my/loot_table/chest.json": _loot_one("minecraft:diamond"),
        "my/item_modifier/five.json": {"type": "minecraft:set_count", "count": 5},
        "my/predicate/cow.json": {"type": "minecraft:entity_properties", "entity": "this", "predicate": {"minecraft:entity_type": "minecraft:cow"}},
    })
    at = f"{x + 2} {y} {z}"
    run_command(a, f"setblock {at} dirt")
    assert _loot(a, f"loot give @s mine {at}") == "success.single_with_table 1 emerald minecraft:blocks/dirt"
    run_command(a, f"setblock {at} air destroy", 4)
    run_command(a, "tick step 2", 6)
    assert items_of(a, "kEmerald") and not items_of(a, "kDirt"), a.entities
    run_command(a, f"setblock {at} stone")
    assert _loot(a, f"loot give @s mine {at} iron_pickaxe") == "success.single_with_table 1 cobblestone minecraft:blocks/stone"
    run_command(a, f"summon pig {x + 4} {y} {z} {{NoAI:1b,Tags:[p]}}")
    run_command(a, "kill @e[tag=p]", 4)
    run_command(a, "tick step 30", 34)
    assert items_of(a, "kGoldIngot") and not items_of(a, "kPorkchop"), a.entities
    run_command(a, f"setblock {at} chest{{LootTable:'my:chest'}}")
    assert _loot(a, f"loot give @s mine {at}").startswith("success.single_with_table 1 chest ")
    run_command(a, f"item replace entity @s hotbar.8 from block {at} container.*")  # (whatever looks into it has it filled)
    assert "minecraft:diamond" in _entity_tag_of_block(a, at, "Items[0].id")
    run_command(a, "item replace entity @s hotbar.0 with diamond")
    assert run_command(a, "item modify entity @s hotbar.0 my:five")["said"][0]["translate"] == "commands.item.entity.modify.success.single"
    assert a.slots[36] == plain("kDiamond", 5), a.slots[36]
    run_command(a, f"summon cow {x + 4} {y} {z} {{NoAI:1b}}")
    assert run_command(a, "kill @e[predicate=my:cow]")["said"][0]["translate"] == "commands.kill.success.single"
    assert _loot(a, "kill @e[predicate=my:nonsense]") == "! argument.entity.notfound.entity"
    assert _loot(a, "kill @e[predicate=!my:nonsense]") == "! argument.entity.notfound.entity"


@test()
def loot_of_a_pack_is_drawn_wherever_the_game_draws(srv: Server):
    """...and where it draws beside that: a sheep a dispenser shears, an egg, a barrel a hopper looks into, what is fished. A slot source
    of a pack's that asks for who runs the line finds him by its name too. A pack whose files name one another so often that no line
    could come to the end is refused, and what there was stays."""
    a = wet_start(srv)
    x, y, z = (int(v) for v in SPAWN)
    _loot_pack(a, srv, {
        "minecraft/loot_table/shearing/sheep.json": _loot_one("minecraft:emerald"),
        "minecraft/loot_table/gameplay/chicken_lay.json": _loot_one("minecraft:gold_ingot"),
        "minecraft/loot_table/gameplay/fishing/fish.json": _loot_one("minecraft:amethyst_shard"),
        "minecraft/loot_table/gameplay/fishing/junk.json": _loot_one("minecraft:amethyst_shard"),
        "minecraft/loot_table/gameplay/fishing/treasure.json": _loot_one("minecraft:amethyst_shard"),
        "my/loot_table/chest.json": _loot_one("minecraft:diamond"),
        "my/slot_source/mine.json": {"type": "minecraft:slot_range", "source": "this", "slots": "hotbar.0"},
        "my/slot_source/again.json": {"type": "minecraft:group", "terms": ["my:mine"]},
    })
    run_command(a, f"setblock {x + 2} {y} {z} dispenser[facing=east]{{Items:[{{Slot:0b,id:\"minecraft:shears\",count:1}}]}}")
    run_command(a, f"summon sheep {x + 3.5} {y} {z + 0.5} {{NoAI:1b}}")
    run_command(a, f"summon chicken {x + 8.5} {y} {z + 0.5} {{{NO_SPEED},EggLayTime:5}}")
    run_command(a, f"setblock {x + 2} {y + 1} {z} redstone_block")
    run_command(a, f"setblock {x - 3} {y} {z} hopper")
    run_command(a, f"setblock {x - 3} {y + 1} {z} barrel{{LootTable:'my:chest'}}")
    run_command(a, "tick step 20", 24)
    assert items_of(a, "kEmerald") and not items_of(a, "kWhiteWool"), a.entities
    assert items_of(a, "kGoldIngot") and not items_of(a, "kEgg"), a.entities
    assert "minecraft:diamond" in _entity_tag_of_block(a, f"{x - 3} {y} {z}", "Items[0].id")
    assert _loot(a, f"loot give @s fish minecraft:gameplay/fishing {x} {y} {z}") == "success.single 1 amethyst_shard"
    run_command(a, "clear @s")
    run_command(a, "item replace entity @s hotbar.0 with stone 7")
    for source, slot in (("my:mine", 3), ("my:again", 4)):
        said = run_command(a, f"item replace entity @s hotbar.{slot} from entity @s {source}")["said"][0]
        assert said["translate"].startswith("commands.item.entity.replace.success.single"), said
        assert a.slots[36 + slot] == plain("kStone", 7), (source, a.slots[36:45])
    since = len(srv.read_log())
    names = {f"my/predicate/p{i}.json": {"type": "minecraft:all_of", "terms": [f"my:p{i + 1}"] * 1000} for i in range(3)}
    _loot_pack(a, srv, {**names, "my/predicate/p3.json": {"type": "minecraft:random_chance", "chance": 2.0},
                        "minecraft/loot_table/shearing/sheep.json": _loot_one("minecraft:apple")}, taken=False)
    assert "my:p1 (minecraft:predicate): it names so much" in srv.read_log()[since:]
    assert _loot(a, f"loot give @s loot minecraft:shearing/sheep") == "success.single 1 emerald"


@test()
def loot_of_a_sequence_goes_on_from_where_it_was(srv: Server):
    """A table with a random sequence draws from the server's of that name: what comes after the first roll is not what the first gave,
    and begun anew (/random reset) it gives the same again, one roll after the other."""
    a = wet_start(srv)
    draw = "{random_sequence:'my:seq',pools:[{rolls:1,entries:[{type:item,name:stone,modifier:{type:set_count,count:{type:uniform,min:1,max:64}}}]}]}"
    run_command(a, "random reset my:seq")
    first = [_loot(a, f"loot give @s loot {draw}") for _ in range(5)]
    assert len(set(first)) > 1, first
    run_command(a, "random reset my:seq")
    assert [_loot(a, f"loot give @s loot {draw}") for _ in range(5)] == first
    assert [_loot(a, f"loot give @s loot {draw}") for _ in range(5)] != first
