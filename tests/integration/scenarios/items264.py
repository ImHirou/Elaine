# SPDX-License-Identifier: GPL-3.0-or-later
# What an item does since 26.4 that it did not before, or did otherwise: a snowball that throws a player back, a boat and a cart that are
# what their stack says, water that is poured out of a bottle that is thrown, who hears a flint and steel, a lily pad that is an item by
# itself, a stack that is broken and so none, a thing on its cooldown, a saddle that is asked for, a ball of ice in a hand, blue ice in a
# sulfur cube. (What is told of a component's bytes: tests/unit/patched_test.cpp, dispense_behavior_test.cpp. What a dispenser does by
# `dispense_behavior`: the scenarios of dispensers.)


def _item_start(srv: Server) -> tuple:
    a, b, ida, idb = hurt_start(srv)
    a.ignore |= {"block_changed_ack", "block_update", "section_blocks_update", "light_update"}
    b.ignore |= {"block_changed_ack", "block_update", "section_blocks_update", "light_update"}
    return a, b, ida, idb


@test(gamemode="survival")
def items_a_snowball_throws_a_player_back(srv: Server):
    """Player.hurtServer: "if (amount == 0.0f && !(source.getWeaponItem() is KNOCKS_BACK_PLAYERS_EVEN_WITH_ZERO_DAMAGE)) return false": a
    snowball hurts nobody and throws a player back all the same, a pearl does not (that is nobody's: an egg would do, but for the
    chick that is in one of eight, and pushes). A shield that is held up to it takes it: he stands,
    the shield is heard, and nought was kept off by it, which is counted (LivingEntity.hurtServer: `damageBlocked.isPresent()`)."""
    a, b, _, idb = _item_start(srv)
    x, y, z = SPAWN[0] + 2, SPAWN[1], SPAWN[2]
    assert said_one(a, "tick freeze") == tr("commands.tick.status.frozen")
    shield = mc.SOUND["kItemShieldBlock"]

    def hit_by(what: str) -> tuple:
        """One of those comes at Bob from the west, two ticks: what Alice is told that he is thrown by, and whether a shield is heard."""
        step_game(a, 25)                    # (who was hit is not hit again at once)
        settle(a, b)
        mark, heard = len(a.entity_log), len(a.sounds)
        run_command(a, f"summon {what} {x - 1.6} {y + 1.0} {z} {{Motion:[1.0d,0.0d,0.0d]}}")
        step_game(a, 3)
        settle(a, b)
        assert _entity_tag(a, "@a[name=Bob,limit=1]", "Health") == "20.0f"
        assert not of_type(a, {"snowball": "kSnowball", "ender_pearl": "kEnderPearl"}[what]), "it has met him"
        return [v for name, v in log_of(a, idb, mark) if name == "set_entity_motion"], shield in [s[0] for s in a.sounds[heard:]]

    thrown, blocked = hit_by("snowball")
    assert thrown and thrown[0][0] > 0.2 and abs(thrown[0][2]) < 0.05 and not blocked, (thrown, blocked)
    assert hit_by("ender_pearl") == ([], False)
    run_command(a, "item replace entity Bob weapon.offhand with shield")
    settle(a, b)
    use(b, 1, 90.0, 0.0, 1)                 # (he looks to where it comes from)
    settle(a, b, ticks=10)                  # (his own ticks go on: a shield is up after five)
    run_command(a, "scoreboard objectives add kept minecraft.custom:minecraft.damage_blocked_by_shield")
    none = said_one(a, "scoreboard players get Bob kept")
    assert "commands.scoreboard.players.get.null" in str(none), none
    assert hit_by("ender_pearl") == ([], False)
    assert said_one(a, "scoreboard players get Bob kept") == none
    assert hit_by("snowball") == ([], True)
    assert said_one(a, "scoreboard players get Bob kept")["with"][1] == 0


@test(gamemode="survival")
def items_a_boat_and_a_cart_are_what_their_stack_says(srv: Server):
    """BoatItem, MinecartItem: `entity_data` says which it is, whatever the item is called; what is no boat is no boat's, and nothing is put
    down and nothing used up. A stack without it puts nothing down."""
    a, b, _, _ = _item_start(srv)
    x, y, z = int(SPAWN[0]) + 5, int(SPAWN[1]), int(SPAWN[2])
    seq = [0]
    KINDS = {"kBambooRaft", "kOakBoat", "kSpruceBoat", "kTntMinecart", "kMinecart", "kPig"}

    def there() -> set:
        settle(a, b)
        return {k for k in KINDS if of_type(a, k)}

    def boat(components: str) -> tuple:
        run_command(a, "kill @e[type=!player]")
        settle(a, b, ticks=25)
        run_command(a, "clear Bob")
        run_command(a, f"item replace entity Bob hotbar.0 with oak_boat{components}")
        settle(a, b)
        seq[0] += 1
        use(b, seq[0], -90.0, 35.0)         # (the ground two blocks before him)
        return there(), b.slots[36] is None

    b.send("set_carried_item", struct.pack(">h", 0))
    assert boat("") == ({"kOakBoat"}, True)
    assert boat('[entity_data={id:"minecraft:bamboo_raft"}]') == ({"kBambooRaft"}, True)
    for wrong in ('[entity_data={id:"minecraft:pig"}]', '[entity_data={id:"minecraft:minecart"}]', "[!entity_data]"):
        assert boat(wrong) == (set(), False), wrong

    setblock(a, (x, y, z), "rail")

    def cart(components: str) -> tuple:
        run_command(a, "kill @e[type=!player]")
        settle(a, b, ticks=25)
        run_command(a, "clear Bob")
        run_command(a, f"item replace entity Bob hotbar.0 with minecart{components}")
        settle(a, b)
        seq[0] += 1
        click(b, (x, y, z), 1, seq=seq[0])
        return there(), b.slots[36] is None

    assert cart("") == ({"kMinecart"}, True)
    assert cart('[entity_data={id:"minecraft:tnt_minecart"}]') == ({"kTntMinecart"}, True)
    for wrong in ('[entity_data={id:"minecraft:oak_boat"}]', "[!entity_data]"):
        assert cart(wrong) == (set(), False), wrong


@test(gamemode="survival")
def items_a_flint_and_steel_is_heard_by_who_uses_it(srv: Server):
    """FlintAndSteelItem.playSound: "level.playSound(null, ...)", of a player as a player's - her client makes no sound of it by itself any
    more. Where it lights nothing it is not heard, and does not wear."""
    a, b, _, _ = _item_start(srv)
    x, y, z = int(SPAWN[0]) + 4, int(SPAWN[1]), int(SPAWN[2])
    FLINT = mc.SOUND["kItemFlintandsteelUse"]
    run_command(a, "give Bob flint_and_steel")
    setblock(a, (x, y, z), "stone")
    settle(a, b)
    marks = len(a.sounds), len(b.sounds)
    click(b, (x, y, z), 1, seq=1)
    settle(a, b)
    assert tag_of_block(a, (x, y + 1, z), "fire")
    for c, mark in zip((a, b), marks):
        assert [s[1] for s in c.sounds[mark:] if s[0] == FLINT] == [7], c.sounds[mark:]       # SoundSource.PLAYERS
    assert server_menu(b)[36][2] == {"kDamage": 1}
    setblock(a, (x, y + 1, z), "water")
    settle(a, b)
    mark = len(a.sounds)
    click(b, (x, y, z), 1, seq=2)
    settle(a, b)
    assert FLINT not in [s[0] for s in a.sounds[mark:]] and server_menu(b)[36][2] == {"kDamage": 1}


def tag_of_block(a: Client, pos: tuple, block: str) -> bool:
    """`/execute if block`"""
    return said_one(a, f"execute if block {pos[0]} {pos[1]} {pos[2]} {block}") == tr("commands.execute.conditional.pass")


@test(gamemode="survival")
def items_a_lily_pad_goes_on_the_water_its_holder_looks_at(srv: Server):
    """PlaceOnFluidBlockItem.use: on a source that is met, one is used up and counted (Stats.ITEM_USED). Where the look meets another block it
    is BlockItem.useOn over that one: it cannot be there, so the pad makes of what stands there what its `block_transformer` says, or is
    eaten if it says it is food; where the look meets nothing it is Item.use's, food again. Used at once, each leaves what it leaves
    (USE_REMAINDER) and is on its cooldown."""
    a, b, _, _ = _item_start(srv)
    x, y, z = int(SPAWN[0]) + 4, int(SPAWN[1]), int(SPAWN[2])
    run_command(a, "scoreboard objectives add pads minecraft.used:minecraft.lily_pad")
    PAD = "lily_pad[consumable={consume_seconds:0},food={nutrition:1,saturation:0,can_always_eat:true},use_remainder={id:bowl}"
    run_command(a, f"item replace entity Bob hotbar.0 with {PAD}] 4")
    b.send("set_carried_item", struct.pack(">h", 0))
    setblock(a, (x, y - 1, z), "water")
    settle(a, b)
    eye = y + 1.62
    pitch = math.degrees(math.atan2(eye - y, x + 0.5 - (SPAWN[0] + 2)))
    use(b, 1, -90.0, pitch)
    settle(a, b)
    assert tag_of_block(a, (x, y, z), "lily_pad") and server_menu(b)[36][1] == 3, server_menu(b)[36]
    assert said_one(a, "scoreboard players get Bob pads")["with"][1] == 1

    def left() -> tuple:
        """The pads in his hand, and the bowls he has."""
        settle(a, b)
        held = server_menu(b)
        return (held[36] or (None, 0))[1], sum(s[1] for s in held if s and s[0] == I["kBowl"])
    got = left()
    assert got == (3, 1), got
    use(b, 2, 90.0, 45.0)                       # grass, on which no pad stands
    got = left()
    assert got == (2, 2) and not tag_of_block(a, (int(SPAWN[0]), y, z), "lily_pad"), got
    use(b, 3, 90.0, -45.0)                      # the sky
    got = left()
    assert got == (1, 3), got
    # ---- one that is an axe: the log over the stone he looks at is stripped, and one is used up by that (`consume_on_use`: true unless a transform says otherwise)
    run_command(a, "clear Bob")
    run_command(a, "scoreboard players reset Bob pads")
    run_command(a, "item replace entity Bob hotbar.0 with lily_pad[block_transformer=axe] 4")
    setblock(a, (x, y, z), "stone")
    setblock(a, (x, y + 1, z), "oak_log")
    use(b, 7, -90.0, math.degrees(math.atan2(eye - (y + 0.5), x - (SPAWN[0] + 2))))
    got = left()
    assert got == (3, 0) and tag_of_block(a, (x, y + 1, z), "stripped_oak_log"), got
    assert said_one(a, "scoreboard players get Bob pads")["with"][1] == 1
    # ---- on its cooldown it is nothing, whichever way it was used
    run_command(a, "clear Bob")
    run_command(a, f"item replace entity Bob hotbar.0 with {PAD},use_cooldown={{seconds:60}}] 4")
    settle(a, b)
    use(b, 4, 90.0, 45.0)
    got = left()
    assert got == (3, 1), got
    use(b, 5, 90.0, 45.0)
    use(b, 6, 90.0, -45.0)
    got = left()
    assert got == (3, 1), got


@test()
def items_a_stack_that_is_broken_is_none(srv: Server):
    """ItemStack.validateStrict: a stack that is worn down to its end is refused where a line makes one; one use short of it is given, and
    so is one that does not wear."""
    a, b, _, _ = _item_start(srv)
    broken = failure(tr("arguments.item.malformed", "Item stack damage 250 was equal to or greater than maximum: 250"))
    assert said_one(a, "give Bob iron_sword[damage=250]") == broken
    assert said_one(a, "give Bob iron_sword[damage=9999]") == broken
    assert said_one(a, "item replace entity Bob hotbar.3 with iron_sword[damage=250]") == broken
    settle(a, b)
    assert not any(b.slots[36:45]), b.slots
    for whole in ("iron_sword[damage=249]", "iron_sword[damage=250,unbreakable={}]"):
        run_command(a, f"give Bob {whole}")
    settle(a, b)
    assert [s[2]["kDamage"] for s in b.slots[36:45] if s] == [249, 250], b.slots


@test(gamemode="survival")
def items_what_is_on_its_cooldown_is_nobodys(srv: Server):
    """Player.interactOn: "if (getCooldowns().isOnCooldown(itemInHand)) return PASS" - a pig takes no carrot of a player whose carrots are on
    their cooldown; behind it, it does."""
    a, b, _, _ = _item_start(srv)
    x, y, z = SPAWN[0] + 4, SPAWN[1], SPAWN[2]
    pig = _mob(a, "kPig", f"summon pig {x} {y} {z} {{{NO_SPEED},Tags:[p]}}")
    run_command(a, "item replace entity Bob hotbar.0 with carrot[use_cooldown={seconds:3},consumable={consume_seconds:0},"
                   "food={nutrition:1,saturation:0,can_always_eat:true}] 5")
    b.send("set_carried_item", struct.pack(">h", 0))
    settle(a, b)
    use(b, 1, 90.0, -45.0)                  # one is eaten: they are on their cooldown
    settle(a, b)
    assert server_menu(b)[36][1] == 4
    b.send("interact", mc.interact(pig.id, 0))
    settle(a, b)
    assert server_menu(b)[36][1] == 4 and _entity_tag(a, "@e[tag=p,limit=1]", "InLove") == "0", "it took one of them"
    settle(a, b, ticks=60)
    b.send("interact", mc.interact(pig.id, 0))
    settle(a, b)
    assert server_menu(b)[36][1] == 3 and int(_entity_tag(a, "@e[tag=p,limit=1]", "InLove")) > 0


@test()
def items_a_saddle_is_asked_for(srv: Server):
    """EntityEquipmentPredicate.saddle: by its slot; what it asks of a saddle that is not there does not hold."""
    a = srv.client()
    join(a, "Alice")
    make_op(srv, a, "Alice")
    x, y, z = SPAWN[0] + 4, SPAWN[1], SPAWN[2]
    run_command(a, f'summon pig {x} {y} {z} {{{NO_SPEED},Tags:[with],equipment:{{saddle:{{id:"minecraft:saddle"}}}}}}')
    run_command(a, f"summon pig {x} {y} {z + 2} {{{NO_SPEED},Tags:[without]}}")

    def wears(tag: str, item: str) -> bool:
        predicate = f'{{type:entity_properties,entity:this,predicate:{{"minecraft:equipment":{{saddle:{{items:"{item}"}}}}}}}}'
        said = run_command(a, f"execute as @e[tag={tag}] if predicate {predicate}")["said"]     # (of a line that forks nobody is told that it failed)
        assert said in ([], [tr("commands.execute.conditional.pass")]), said
        return said != []

    assert wears("with", "saddle") and not wears("with", "stick") and not wears("without", "saddle")


@test(gamemode="survival")
def items_a_ball_of_ice_is_thrown(srv: Server):
    """IceBallItem.use: heard by everybody as a player's, a block and a half a tick, one used up and counted."""
    a, b, _, idb = _item_start(srv)
    run_command(a, "scoreboard objectives add balls minecraft.used:minecraft.ice_ball")
    run_command(a, "give Bob ice_ball 3")
    assert said_one(a, "tick freeze") == tr("commands.tick.status.frozen")
    b.send("set_carried_item", struct.pack(">h", 0))
    b.send("client_tick_end")
    settle(a, b)
    marks = len(a.sounds), len(b.sounds)
    use(b, 1, -90.0, -20.0)
    settle(a, b)
    (ball,) = of_type(a, "kIceBall").values()
    assert ball.object_data == idb, ball.object_data
    want = (1.5 * math.cos(math.radians(20)), 1.5 * math.sin(math.radians(20)), 0.0)
    assert all(abs(got - w) < 1.5 * 0.0172275 + 1e-3 for got, w in zip(ball.spawned[1], want)), (ball.spawned[1], want)
    for c, mark in zip((a, b), marks):
        (thrown,) = [s for s in c.sounds[mark:] if s[0] == mc.SOUND["kEntityIceBallThrow"]]
        assert thrown[1] == 7 and thrown[3] == 0.5 and 0.4 / 1.2 - 1e-6 <= thrown[4] <= 0.5 + 1e-6, thrown
    assert server_menu(b)[36] == plain("kIceBall", 2)
    assert said_one(a, "scoreboard players get Bob balls")["with"][1] == 1


@test()
def sulfur_cubes_with_blue_ice_freeze_water(srv: Server):
    """SulfurCubeArchetype.location_based_effects (`cold`: replace_disk of frosted ice, three blocks about it, one below its feet): as the
    block is put into one that stands, and wherever it goes with it - as it comes down from a fall -; on the ground, and not while mobs may
    not grief. With another block it freezes nothing."""
    a = _sulfur_start(srv)
    x, y, z = int(SPAWN[0]) + 8, int(SPAWN[1]), int(SPAWN[2])
    pool = [(x + dx, y - 1, z + dz) for dx in range(-5, 6) for dz in range(-5, 6)]

    def cube(block: str, falls: bool = True) -> set:
        """One with that block on a stone in the middle of a pool - it comes down there, or lies there with another (one with none hops) and
        is given it: what is frozen."""
        run_command(a, f"fill {x - 5} {y - 1} {z - 5} {x + 5} {y - 1} {z + 5} water")
        setblock(a, (x, y - 1, z), "stone")
        ball = _sulfur(a, (x + 0.5, y + 1.0, z + 0.5), block if falls else "packed_ice", f"Size:1,Tags:[ball],{NO_SPEED}")
        step_game(a, 25)
        if not falls:
            assert _entity_tag(a, BALL, "OnGround") == "1b"
            assert not any(tag_of_block(a, p, "frosted_ice") for p in pool)
            a.ignore |= {"section_blocks_update", "light_update"}
            _use_on(a, ball, I["kBlueIce"])       # (equipItem: what is new of it is done at once, and with its next tick)
        frozen = {p for p in pool if tag_of_block(a, p, "frosted_ice")}
        _sulfur_gone(a)
        return frozen

    round_it = {p for p in pool if (p[0] - x) ** 2 + (p[2] - z) ** 2 < 9} - {(x, y - 1, z)}
    assert cube("blue_ice") == round_it
    given = cube("blue_ice", falls=False)
    assert given == round_it, (given - round_it, round_it - given)
    assert cube("packed_ice") == set()
    run_command(a, "gamerule mob_griefing false")
    assert cube("blue_ice") == set()


@test()
def items_no_mob_freezes_water_where_mobs_may_not_grief(srv: Server):
    """ReplaceDisk.apply: "if (entity instanceof Mob && !getGameRules().get(MOB_GRIEFING)) return": the boots of a husk that comes down by a
    pool make ice of it, and none where the rule is off."""
    a = _sulfur_start(srv)
    x, y, z = int(SPAWN[0]) + 8, int(SPAWN[1]), int(SPAWN[2])
    pool = [(x + dx, y - 1, z + dz) for dx in range(-3, 4) for dz in range(-3, 4) if dx or dz]
    boots = 'equipment:{feet:{id:"minecraft:diamond_boots",components:{"minecraft:enchantments":{"minecraft:frost_walker":1}}}}'
    for rule, freezes in (("true", True), ("false", False)):
        run_command(a, f"gamerule mob_griefing {rule}")
        run_command(a, f"fill {x - 4} {y - 1} {z - 4} {x + 4} {y - 1} {z + 4} water")
        setblock(a, (x, y - 1, z), "stone")
        run_command(a, f"summon husk {x + 0.5} {y + 1} {z + 0.5} {{{NO_SPEED},{boots}}}")
        step_game(a, 15)
        assert any(tag_of_block(a, p, "frosted_ice") for p in pool) == freezes, rule
        _sulfur_gone(a)


@test()
def loot_of_a_pack_asks_for_no_more_than_its_type_gives(srv: Server):
    """VanillaRegistries.validateLootData (26.4): a chest's table whose count goes by the fortune of a tool refuses the packs at a /reload,
    and what there was stays; a chest's that asks for a tool in a condition is taken, and gives nothing of what hangs on it."""
    a = wet_start(srv)
    x, y, z = (int(v) for v in SPAWN)
    ores = {"type": "minecraft:apply_bonus", "enchantment": "minecraft:fortune", "formula": "minecraft:ore_drops"}

    def chest(*pools: dict) -> dict:
        return {"type": "minecraft:chest", "pools": [{"rolls": 1, "entries": [{"type": "minecraft:item", "name": "minecraft:coal", **more}]} for more in pools]}
    _loot_pack(a, srv, {"my/loot_table/chest.json": chest({}, {"condition": {"type": "minecraft:match_tool"}},
                                                          {"modifier": {**ores, "condition": {"type": "minecraft:killed_by_player"}}})})
    assert _loot(a, f"loot spawn {x} {y} {z} loot my:chest").startswith("success."), "two of coal: the condition holds for nobody"
    run_command(a, "tick step 2", 6)
    assert sum(e.data[mc.ITEM_DATA["kItem"]][1][1] for e in items_of(a, "kCoal")) == 2, a.entities
    _loot_pack(a, srv, {"my/loot_table/chest.json": chest({"modifier": ores})}, taken=False)
    assert "my:chest" in srv.read_log() and "minecraft:tool" in srv.read_log()
    assert _loot(a, f"loot spawn {x} {y} {z} loot my:chest").startswith("success.")


@test()
def items_a_kept_stack_loses_no_more_than_is_wrong_in_it(srv: Server):
    """TagValueInput.read: "error.partialValue()". A potion in a chest with an effect of nothing among two that are, a line of lore that is none, a
    name whose colour is no colour, a tag of an entity that is a number: each is gone, and nothing beside it. What `/give` is told is
    right as a whole or refused."""
    a = wet_start(srv)
    x, y, z = (int(v) for v in SPAWN)
    at = (x + 2, y, z)
    effects = "custom_effects:[{id:speed,duration:200},{id:nothing},{id:haste,duration:100}]"
    setblock(a, at, f'chest{{Items:[{{Slot:0b,id:"minecraft:potion",count:1,components:{{potion_contents:{{{effects}}},lore:["one",5,"two"],'
                    'custom_name:{text:"a",color:"nocolour",bold:1b}}}]}')
    for path, want in (("potion_contents.custom_effects[1].id", '"minecraft:haste"'), ("lore", '["one", "two"]'), ("custom_name.bold", "1b"), ("custom_name.text", '"a"')):
        name, _, rest = path.partition(".")
        got = _entity_tag_of_block(a, "%d %d %d" % at, f'Items[0].components."minecraft:{name}"' + (f".{rest}" if rest else ""))
        assert got == want, (path, got)
    run_command(a, f'summon pig {x + 4} {y} {z} {{NoAI:1b,PersistenceRequired:1b,Tags:["kept",5,"b"]}}')
    tags = _entity_tag(a, "@e[type=pig,limit=1]", "Tags")
    assert sorted(tags.strip("[]").split(", ")) == ['"b"', '"kept"'], tags      # (a set: in no order)
    run_command(a, f'summon area_effect_cloud {x + 4} {y} {z + 3} {{Duration:1000,custom_particle:{{type:"item",item:{{id:"stone",components:{{nothing:1}}}}}}}}')
    assert _entity_tag(a, "@e[type=area_effect_cloud,limit=1]", "custom_particle.item.id") == '"minecraft:stone"'
    (cloud,) = of_type(a, "kAreaEffectCloud")
    shows = a.entities[cloud].data[mc.CLOUD_DATA["kParticle"]][1]
    assert shows == [(mc.PARTICLE["kItem"], (I["kStone"], 1, {}))], shows     # (ItemStackTemplate.STREAM_CODEC: the item, how many, its patch)
    said = run_command(a, f"give @s potion[potion_contents={{{effects}}}]")["said"]
    assert said and all(m.get("translate") != "commands.give.success.single" for m in said), said


@test()
def items_keep_what_a_pack_that_is_gone_did_not_bring():
    """A chest, a sign and a player's own things name a pack's dialog and its enchantment; the pack is taken away, and the world is opened again. A click
    that opened the dialog is gone, and what lay under the mouse has its enchantment no more: the book has all its pages, the lore its lines,
    the sign its four, the name its letters, the modifiers are both there (Style's fields are optional, and TagValueInput keeps the rest)."""
    click = '{text:"b",click_event:{action:"show_dialog",dialog:"x:mine"}}'
    mouse = '{text:"b",hover_event:{action:"show_item",id:"stone",components:{enchantments:{"x:haste":1,sharpness:1}}}}'
    rows = (("written_book_content", f'{{title:"t",author:"a",pages:["one",{click},"three"]}}', "written_book_content\".pages", ('raw: "one"', 'raw: "b"', 'raw: "three"')),
            ("lore", f'["one",{click},{mouse}]', 'lore"', ('"one"', '"b"', '"minecraft:sharpness": 1')), ("custom_name", click, 'custom_name"', ('"b"',)),
            ("attribute_modifiers", f'[{{type:armor,id:a,amount:1,operation:add_value,display:{{type:override,value:{click}}}}},{{type:luck,id:b,amount:1,operation:add_value}}]',
             'attribute_modifiers"', ('"minecraft:a"', '"minecraft:b"', 'value: "b"')),
            ("sign_text_front", f'{{messages:["a","b","c",{click}]}}', 'sign_text_front".messages', ('["a", "b", "c", "b"]',)))
    x, y, z = (int(v) for v in SPAWN)
    with _PacksWorld() as w:
        _packs_write(w.path, "p", {"x/dialog/mine.json": json.dumps({"type": "notice", "title": "Mine"}),
                                   "x/enchantment/haste.json": json.dumps(GROUND_THREE["x/enchantment/haste.json"])})
        a = _packs_op(w.start())
        items = ",".join(f'{{Slot:{i}b,id:"minecraft:stone",count:1,components:{{{name}:{value}}}}}' for i, (name, value, _, _) in enumerate(rows))
        setblock(a, (x + 2, y, z), f"chest{{Items:[{items}]}}")
        setblock(a, (x + 2, y, z + 2), f'oak_sign{{front_text:{{messages:["a","b","c",{click}]}}}}')
        run_command(a, f"give @s stone[lore=[\"one\",{click}]]")

        def look(gone: bool) -> None:
            for i, (name, _, path, words) in enumerate(rows):
                got = _entity_tag_of_block(a, f"{x + 2} {y} {z}", f'Items[{i}].components."minecraft:{path}')
                assert all(word in got for word in words) or not gone, (name, got)
                assert ("x:" in got) != gone, (name, got)
            got = _entity_tag_of_block(a, f"{x + 2} {y} {z + 2}", "front_text.messages")
            assert got == '["a", "b", "c", "b"]' if gone else "x:mine" in got, got
            got = _entity_tag(a, "@s", 'Inventory[0].components."minecraft:lore"')
            assert got == '["one", "b"]' if gone else "x:mine" in got, got
        look(False)
        w.stop()
        shutil.rmtree(os.path.join(w.path, "datapacks", "p"))
        a = _packs_op(w.start())
        look(True)
