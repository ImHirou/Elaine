# SPDX-License-Identifier: GPL-3.0-or-later
# What a stack does because it says so itself, whatever its item is (item/patched.hpp): eaten, worn, mined with. What a client may
# send of each component and what comes back is tests/unit/patched_test.cpp's, and tools/vanilla/component_probe.py's; the same
# steps are compared with a vanilla server by tools/vanilla/record_steps/components.py.


def _bob_gets(a: Client, b: Client, what: str, slot: int = 0) -> tuple:
    """`/item replace` puts it into that slot of Bob's hotbar, which he then has in his hand: the stack as his client has it."""
    b.send("set_carried_item", struct.pack(">h", slot))
    run_command(a, f"item replace entity Bob hotbar.{slot} with {what}")
    settle(a, b)
    assert b.slots[36 + slot], what
    return b.slots[36 + slot]


def _meals(c: Client, eid: int, since: int = 0) -> int:
    """How often it was told that it is done using something (entity event 9)."""
    return log_of(c, eid, since).count(("entity_event", 9))


@test(gamemode="survival")
def components_a_stone_is_eaten(srv: Server):
    """`consumable`, `food` and `use_remainder` of a stack's own. In no time: a stone that takes none is gone as it is clicked with -
    Bob is fed, heard by the others with a sound that nobody has registered and as far as that says, has the effects in their order, and is not
    told that he finished anything; there is a bowl for each, beside the rest of the stones or where the last was. Over time: a
    diamond that takes ten ticks is drunk (heard as a draught is), and by who is full only if it may always be. A stone that is
    clicked against a block is placed. What throws itself is thrown, whatever it says of being eaten."""
    a, b, ida, idb = hurt_start(srv)
    a.ignore = b.ignore = {"block_changed_ack", "block_update", "section_blocks_update", "light_update"}
    BURP, EAT = mc.SOUND["kEntityPlayerBurp"], mc.SOUND["kEntityGenericEat"]
    run_command(a, "effect give Bob hunger 30 255")
    for _ in range(300):
        if b.food is not None and b.food <= 10:
            break
        settle(a, b, ticks=2)
    run_command(a, "effect clear Bob")
    settle(a, b)
    hungry = b.food
    held = _bob_gets(a, b, "stone[consumable={consume_seconds:0,sound:{sound_id:'my:gulp',range:8},on_consume_effects:[{type:apply_effects,"
                           "effects:[{id:speed,duration:200},{id:poison,duration:200}]},{type:remove_effects,effects:poison},"
                           "{type:play_sound,sound:'entity.pig.ambient'}]},food={nutrition:3,saturation:0.5},use_remainder={id:bowl}] 2")
    assert held[2]["kFood"] == (3, 0.5, False) and held[2]["kUseRemainder"] == (I["kBowl"], 1, {}), held
    assert held[2]["kConsumable"][2] == ("my:gulp", 8.0) and [e[0] for e in held[2]["kConsumable"][4]] == [
        "apply_effects", "remove_effects", "play_sound"], held
    mark, heard_a, heard_b = len(b.entity_log), len(a.sounds), len(b.sounds)
    use(b, 1, 0.0, 0.0)
    settle(a, b)
    assert b.food == hungry + 3 and _meals(b, idb, mark) == 0, (hungry, b.food)
    assert b.slots[36] == (held[0], 1, held[2]) and [s for s in b.slots if s and s[0] == I["kBowl"]] == [plain("kBowl")], b.slots
    # The others hear his last bite, the one that food is, and behind it the burp; he nothing of all that from the server. (The
    # effect's sound everybody hears.)
    gulp = ("my:gulp", 8.0)
    assert [s[:2] for s in a.sounds[heard_a:]] == [(gulp, 7), (gulp, 7), (BURP, 7)] and a.ambient_sounds, a.sounds[heard_a:]
    assert b.sounds[heard_b:] == [] and b.ambient_sounds, b.sounds[heard_b:]
    active = said_one(a, "data get entity Bob active_effects")["with"][1]
    assert "minecraft:speed" in str(active) and "minecraft:poison" not in str(active), active
    use(b, 2, 0.0, 0.0)                                     # the last: its bowl is where it was
    settle(a, b)
    assert b.slots[36] == plain("kBowl") and server_menu(b)[36] == plain("kBowl"), b.slots[36]
    # ---- over time, and by who is full
    run_command(a, "effect give Bob saturation 1 10")
    settle(a, b, ticks=8)
    assert b.food == 20
    for always, eaten in ((False, 0), (True, 1)):
        _bob_gets(a, b, f"diamond[consumable={{consume_seconds:0.5,animation:drink,sound:'entity.generic.eat'}},food={{nutrition:1,saturation:1,can_always_eat:{str(always).lower()}}}]")
        mark, heard = len(b.entity_log), len(a.sounds)
        use(b, 3, 0.0, 0.0)
        settle(a, b, ticks=20)
        assert _meals(b, idb, mark) == eaten and (b.slots[36] is None) == bool(eaten), (always, b.slots[36])
        # (Heard four ticks from its end and at the end, half as loud as a bite, and once more as food.)
        assert [(s[0], s[3]) for s in a.sounds[heard:] if s[0] == EAT] == ([(EAT, 0.5)] * 2 + [(EAT, 1.0)]) * eaten or not eaten, a.sounds[heard:]
    # ---- a block is placed where it can be, and eaten where there is none
    _bob_gets(a, b, "stone[consumable={consume_seconds:0}] 2")
    x, y, z = int(SPAWN[0]) + 3, int(SPAWN[1]), int(SPAWN[2])
    click(b, (x, y - 1, z), 1, seq=4)
    settle(a, b)
    assert said_one(a, f"execute if block {x} {y} {z} stone") == tr("commands.execute.conditional.pass"), "it is placed"
    assert b.slots[36][1] == 1
    # ---- a snowball is thrown
    _bob_gets(a, b, "snowball[consumable={consume_seconds:0}] 2")
    run_command(a, "tick freeze")
    before = set(a.entities)
    use(b, 5, 0.0, 0.0)
    settle(a, b)
    assert [a.entities[e].type for e in set(a.entities) - before] == [mc.ENTITY_TYPE["kSnowball"]], a.entities
    run_command(a, "tick unfreeze")
    assert b.slots[36][:2] == (I["kSnowball"], 1), b.slots[36]


@test(gamemode="survival")
def components_a_stone_is_worn(srv: Server):
    """`equippable` of a stack's own. A right click puts a stone on Bob's head, heard as it says it is, and on his body, where an animal
    wears its armor - a player has that slot too; and does not where the stack says it is not swapped (it is eaten then, or held up: here
    nothing), or is made for a pig. A cow is given a stick to wear, which shears take off again. What hits him wears what he wears, but
    where that says no. A dispenser puts a stone on him, and drops one that is not dispensable. A helmet that says it is no helmet stays in the hand."""
    a, b, ida, idb = hurt_start(srv)
    a.ignore = b.ignore = {"block_changed_ack", "block_update", "section_blocks_update", "light_update"}
    HEAD, CHEST, BODY = mc.EQUIPMENT_SLOT["kHead"], mc.EQUIPMENT_SLOT["kChest"], mc.EQUIPMENT_SLOT["kBody"]
    bob = a.entities[idb]
    seq = [10]

    def click_with(what: str) -> tuple:
        """The stack, and what Alice heard as he clicked with it."""
        held = _bob_gets(a, b, what)
        mark = len(a.sounds)
        seq[0] += 1
        use(b, seq[0], 0.0, 0.0)
        settle(a, b)
        return held, [s[:2] for s in a.sounds[mark:]]

    held, heard = click_with("stone[equippable={slot:head,equip_sound:{sound_id:'my:clink'},asset_id:'my:look'}]")
    assert held[2]["kEquippable"][:3] == (4, ("my:clink", None), "my:look"), held
    assert bob.equipment.get(HEAD) == held and b.slots[5] == held and b.slots[36] is None, (bob.equipment, b.slots[5])
    assert heard == [("my:clink", 7)], heard
    held, heard = click_with("dirt[equippable={slot:body}]")             # (what names no sound is put on in silence: 26.4)
    assert bob.equipment.get(BODY) == held and b.slots[36] is None and heard == [], (bob.equipment, heard)
    for what in ("stick[equippable={slot:chest,swappable:false}]", "stick[equippable={slot:chest,allowed_entities:pig}]", "iron_chestplate[!equippable]",
                 "saddle"):
        held, heard = click_with(what)
        assert CHEST not in bob.equipment and b.slots[36] == held and heard == [], (what, bob.equipment, heard)
    # ---- what hits its wearer wears it: a quarter of the hit, one at the least
    for says, worn in ((True, 2), (False, 0)):
        run_command(a, f"item replace entity Bob armor.chest with stick[equippable={{slot:chest,damage_on_hurt:{str(says).lower()}}},max_stack_size=1,max_damage=50,damage=0]")
        run_command(a, "effect give Bob instant_health 1 4")
        run_command(a, "damage Bob 8 minecraft:mob_attack")
        settle(a, b)
        assert b.slots[6][2].get("kDamage", 0) == worn, (says, b.slots[6])
    run_command(a, "item replace entity Bob armor.chest with air")
    # ---- on a cow, and off again
    x, y, z = SPAWN[0] + 3, SPAWN[1], SPAWN[2] + 2
    run_command(a, f"summon cow {x} {y} {z} {{NoAI:1b,Tags:[c]}}")
    settle(a, b)
    (cow,) = [e for e in a.entities.values() if e.type == mc.ENTITY_TYPE["kCow"]]
    held = _bob_gets(a, b, "stick[equippable={slot:head,equip_on_interact:true,can_be_sheared:true,shearing_sound:'entity.pig.ambient',allowed_entities:cow}] 3")
    b.send("interact", mc.interact(cow.id, 0))
    settle(a, b)
    assert cow.equipment == {HEAD: (held[0], 1, held[2])} and b.slots[36][1] == 2, (cow.equipment, b.slots[36])
    b.send("interact", mc.interact(cow.id, 0))              # it has one on
    settle(a, b)
    assert b.slots[36][1] == 2
    _bob_gets(a, b, "shears")
    b.send("interact", mc.interact(cow.id, 0))
    settle(a, b)
    assert cow.equipment == {} and b.slots[36] == (I["kShears"], 1, {"kDamage": 1}), (cow.equipment, b.slots[36])
    # ---- out of a dispenser
    run_command(a, "clear Bob")
    bx, by, bz = int(SPAWN[0]) + 4, int(SPAWN[1]), int(SPAWN[2])
    b.send("move_player_pos", struct.pack(">dddB", bx - 0.5, by, bz + 0.5, 1))
    # (What a dispenser does with a stack is `dispense_behavior`, and a stone's own knows nothing of wearing: 26.4.)
    for says, does, worn in (("false", "equipment", False), ("true", "default", False), ("true", "equipment", True)):
        run_command(a, f'setblock {bx} {by} {bz} dispenser[facing=west]{{Items:[{{Slot:0b,id:"minecraft:stone",count:1,components:{{'
                       f'equippable:{{slot:"head",dispensable:{says}}},dispense_behavior:"{does}"}}}}]}}')
        run_command(a, f"setblock {bx} {by + 1} {bz} redstone_block")
        settle(a, b, ticks=10)
        assert (HEAD in bob.equipment) == worn, (says, does, bob.equipment)
        run_command(a, f"fill {bx} {by} {bz} {bx} {by + 1} {bz} air")
        run_command(a, "kill @e[type=item]")
        run_command(a, "clear Bob")
        settle(a, b)


@test(gamemode="survival")
def components_a_stick_mines(srv: Server):
    """`tool` of a stack's own. A stick that says so has a stone gone at once, which drops, and is worn by two; one whose first rule says the
    stone does not drop has it gone and nothing falls - whatever a second rule says -; the blocks may be a tag's. One that is not fast
    enough leaves it standing. In creative mode one that breaks nothing there breaks nothing, and its holder is shown the block again."""
    a, b, ida, idb = hurt_start(srv)
    a.ignore = b.ignore = {"block_changed_ack", "block_update", "section_blocks_update", "light_update"}
    x, y, z = int(SPAWN[0]) + 3, int(SPAWN[1]), int(SPAWN[2])
    seq = [50]

    def mines(block: str, tool: str) -> tuple:
        """Is it gone, what fell, and how worn is the stick, once he has begun."""
        run_command(a, f"setblock {x} {y} {z} {block}")
        _bob_gets(a, b, f"stick[tool={{{tool}}},max_stack_size=1,max_damage=10,damage=0]")
        seq[0] += 1
        dig(b, (x, y, z), seq=seq[0])
        collect(b)
        settle(a)
        gone = said_one(a, f"execute if block {x} {y} {z} air") == tr("commands.execute.conditional.pass")
        fell = [e.data[D_ITEM][1][0] for e in of_type(a, "kItem").values()]
        run_command(a, "kill @e[type=item]")
        collect(b)
        return gone, fell, b.slots[36] and b.slots[36][2].get("kDamage", 0)
    assert mines("stone", "rules:[{blocks:stone,speed:1000,correct_for_drops:true}],damage_per_block:2") == (True, [I["kCobblestone"]], 2)
    assert mines("stone", "rules:[{blocks:stone,correct_for_drops:false},{blocks:'#mineable/pickaxe',speed:1000,correct_for_drops:true}]") == (True, [], 1)
    assert mines("iron_block", "rules:[{blocks:'#mineable/pickaxe',speed:1000,correct_for_drops:true}]") == (True, [I["kIronBlock"]], 1)
    assert mines("stone", "rules:[{blocks:dirt,speed:1000}],default_mining_speed:2") == (False, [], 0)
    dig(b, (x, y, z), seq=99, action=1)
    a.send("chat_command", mc.mc_str("gamemode creative Bob"))
    hears(4, a, b)
    assert mines("stone", "rules:[],default_mining_speed:1000,can_destroy_blocks_in_creative:false")[0] is False
    assert mines("stone", "rules:[]")[0] is True


@test(gamemode="survival")
def components_what_burns_and_what_does_not(srv: Server):
    """`damage_resistant` of a stack's own, on the ground and on somebody. Of three stones in a fire the one that resists fire lies there
    when the others are gone; so does a stone that a command puts in the place of one that burns; netherite that says it resists
    nothing burns. A stick that resists explosions is left by one. And what Bob wears that resists a kind of damage is not worn by it."""
    a, b, ida, idb = hurt_start(srv)
    a.ignore = b.ignore = {"block_changed_ack", "block_update", "section_blocks_update", "light_update"}
    x, y, z = int(SPAWN[0]) + 6, int(SPAWN[1]), int(SPAWN[2])
    lies = lambda: sorted(e.data[D_ITEM][1][0] for e in of_type(a, "kItem").values())     # noqa: E731
    run_command(a, f"setblock {x} {y - 1} {z} netherrack")

    def drop_into(*stacks: tuple) -> None:
        for i, (item, says) in enumerate(stacks):
            run_command(a, f'summon item {x + 0.5} {y} {z + 0.5} {{Tags:["i{i}"],PickupDelay:32767,Item:{{id:"minecraft:{item}",count:1,components:{{{says}}}}}}}')
    drop_into(("stone", ""), ("diamond", 'damage_resistant:{types:"#minecraft:is_fire"}'), ("netherite_ingot", '"!damage_resistant":{}'), ("netherite_scrap", ""),
              ("stick", ""))
    run_command(a, "item replace entity @e[tag=i4] contents with emerald[damage_resistant={types:[in_fire,on_fire]}]")
    settle(a)
    assert lies() == sorted([I["kStone"], I["kDiamond"], I["kNetheriteIngot"], I["kNetheriteScrap"], I["kEmerald"]]), lies()
    run_command(a, f"setblock {x} {y} {z} fire")
    settle(a, ticks=60)
    assert lies() == sorted([I["kDiamond"], I["kNetheriteScrap"], I["kEmerald"]]), lies()
    run_command(a, f"setblock {x} {y} {z} air")
    run_command(a, "kill @e[type=item]")
    # Each kind of damage by itself. Lava leaves what resists it alone, and nothing burns away while it lies in it (Entity.baseTick:
    # "remainingFireTicks % 20 == 0 && !isInLava()") - but it has caught fire, and out of the lava only what resists that as well is left.
    drop_into(("coal", 'damage_resistant:{types:["lava","on_fire"]}'), ("dirt", 'damage_resistant:{types:"lava"}'))
    settle(a)
    run_command(a, f"setblock {x} {y} {z} lava")
    settle(a, ticks=60)
    assert lies() == sorted([I["kCoal"], I["kDirt"]]), lies()
    run_command(a, f"fill {x - 8} {y} {z - 8} {x + 8} {y + 2} {z + 8} air replace lava")
    settle(a, ticks=140)
    assert lies() == [I["kCoal"]], lies()
    run_command(a, "kill @e[type=item]")
    drop_into(("stick", 'damage_resistant:{types:"#minecraft:is_explosion"}'), ("stone", ""))
    settle(a)
    run_command(a, f"summon tnt {x + 1.5} {y} {z + 0.5} {{fuse:1}}", ticks=8)
    assert I["kStick"] in lies() and I["kStone"] not in lies(), lies()         # (and what it blew out of the ground)
    # ---- on somebody
    for says, worn in (("cactus", 0), ("fall", 1)):
        run_command(a, f"item replace entity Bob armor.chest with stick[equippable={{slot:chest}},damage_resistant={{types:{says}}},max_stack_size=1,max_damage=50,damage=0]")
        run_command(a, "damage Bob 2 minecraft:cactus")
        settle(a, b, ticks=12)
        assert b.slots[6][2].get("kDamage", 0) == worn, (says, b.slots[6])


@test(gamemode="survival")
def components_what_is_used_is_waited_for(srv: Server):
    """`use_cooldown` of a stack's own, behind every use that is over as it is done. A stone that is had at once has its group wait - its
    client is told of the group by its name, for how long, and when it is over -, and another item of the same group is not used till
    then; a group that goes by an item's name is that item's: a pearl waits for a stick. A snowball that is thrown waits as long as it says, one
    that is worn too, and what was taken away of a pearl lets it be thrown at once."""
    a, b, ida, idb = hurt_start(srv)
    a.ignore = b.ignore = {"block_changed_ack", "block_update", "section_blocks_update", "light_update", "player_position"}
    seq = [70]

    def uses(what: str | None = None, slot: int = 0) -> int:
        """He uses what he is given there, or has: how many fewer there are."""
        if what:
            _bob_gets(a, b, what, slot)
        else:
            b.send("set_carried_item", struct.pack(">h", slot))
        had = b.slots[36 + slot][1]
        seq[0] += 1
        use(b, seq[0], 0.0, -90.0)
        settle(a, b, ticks=2)
        return had - (b.slots[36 + slot][1] if b.slots[36 + slot] else 0)
    had_at_once = "consumable={consume_seconds:0}"
    assert uses(f"stone[{had_at_once},use_cooldown={{seconds:2,cooldown_group:'my:group'}}] 5") == 1
    assert b.cooldowns == [("my:group", 40)], b.cooldowns
    assert uses() == 0 and uses(f"dirt[{had_at_once},use_cooldown={{seconds:1,cooldown_group:'my:group'}}] 5", 1) == 0, "of the same group"
    assert uses(f"dirt[{had_at_once}] 5", 2) == 1, "of none"
    for _ in range(60):
        if len(b.cooldowns) == 2:
            break
        settle(a, b, ticks=1)
    assert b.cooldowns[1:] == [("my:group", 0)], b.cooldowns
    assert uses(slot=1) == 1 and b.cooldowns[2:] == [("my:group", 20)], b.cooldowns
    # ---- the group of an item
    mark = len(b.cooldowns)
    assert uses(f"stick[{had_at_once},use_cooldown={{seconds:60,cooldown_group:ender_pearl}}] 5", 3) == 1
    assert b.cooldowns[mark:][-1] == ("minecraft:ender_pearl", 1200) and uses("ender_pearl 4", 4) == 0, b.cooldowns
    # ---- thrown, and worn
    assert uses("snowball[use_cooldown={seconds:60}] 4", 5) == 1 and b.cooldowns[-1] == ("minecraft:snowball", 1200), b.cooldowns
    assert uses(slot=5) == 0 and uses("snowball 4", 6) == 0, "every snowball waits"
    _bob_gets(a, b, "diamond[equippable={slot:head},use_cooldown={seconds:60}]", 7)
    use(b, 200, 0.0, -90.0)
    settle(a, b)
    assert b.slots[5] and b.cooldowns[-1] == ("minecraft:diamond", 1200), (b.slots[5], b.cooldowns)
    told = len(b.cooldowns)
    assert uses("wind_charge[!use_cooldown] 4", 8) == 1 and uses(slot=8) == 1 and len(b.cooldowns) == told, b.cooldowns


@test(gamemode="survival")
def components_a_stick_is_a_weapon(srv: Server):
    """`weapon` of a stack's own: a stick that says so is worn by four with every hit and gone with the third, where one that says nothing is
    not worn at all, and neither is an axe that is no weapon. One that disables blocking puts Alice's shield down for as long as it says."""
    stick = "stick[weapon={item_damage_per_attack:4%s},max_stack_size=1,max_damage=10,damage=0]"
    a, b, ida, idb, pig = fight_start(srv, stick % "", "stick[max_stack_size=1,max_damage=10,damage=0]", "iron_axe[!weapon]", stick % ",disable_blocking_for_seconds:2")
    for slot, worn in ((0, (4, 8, None)), (1, (0, 0)), (2, (0,))):
        for now in worn:
            again(srv, a, b, slot)
            was = a.entities[pig].data[D_HEALTH][1]
            strike(srv, a, b, pig)
            assert a.entities[pig].data[D_HEALTH][1] < was, (slot, now)
            held = b.slots[36 + slot]
            assert (held and held[2].get("kDamage", 0)) == now, (slot, now, held)
    # ---- a shield, that Alice holds up looking at him
    run_command(a, "give Alice shield")
    hold(b, 3)
    b.send("move_player_rot", struct.pack(">ffB", 90.0, 0.0, 1))
    use(a, 1, -90.0, 0.0)
    collect(a)
    settle(a, b, ticks=30)
    strike(srv, a, b, ida)
    assert a.health == 20.0 and a.cooldowns == [("minecraft:shield", 40)], (a.health, a.cooldowns)


@test(gamemode="survival")
def components_a_stick_pricks(srv: Server):
    """`damage_type` of a stack's own: what a hit with it is told as, dealt by whoever hit, and what keeps it off - a pig that fire does not
    hurt is not hurt by a stick of fire, and is by a plain one."""
    a, b, ida, idb, pig = fight_start(srv, "stick[damage_type=cactus]", "stick[damage_type=in_fire]", "stick")
    T = mc.DAMAGE_TYPE
    for slot, told in ((0, "minecraft:cactus"), (1, "minecraft:in_fire"), (2, "minecraft:player_attack")):
        again(srv, a, b, slot)
        strike(srv, a, b, pig)
        assert a.damage_events[-1] == (pig, T[told], idb, idb, None), (slot, a.damage_events[-1])
    run_command(a, "effect give @e[type=pig] fire_resistance 100")
    for slot, hits in ((1, 0), (2, 1)):
        again(srv, a, b, slot)
        mark = len(a.damage_events)
        strike(srv, a, b, pig)
        assert len(a.damage_events) - mark == hits, (slot, a.damage_events[mark:])


@test(gamemode="survival")
def components_a_stick_reaches_far(srv: Server):
    """`attack_range` of a stack's own. A pig ten blocks off is hit with a stick that reaches twenty and with no other - nor with that one by who
    is in creative mode, for whom it says five; one that reaches nothing nearer than five blocks does not hit what stands before Bob. A
    spear that says ten stabs what is eight blocks off."""
    a, b, ida, idb, pig = fight_start(srv, "stick[attack_range={max_reach:20}]", "stick", "stick[attack_range={min_reach:5,max_reach:20}]",
                                      "iron_spear[attack_range={max_reach:10}]", "iron_spear")

    def hit(slot: int, off: float, stab: bool = False) -> bool:
        srv.console("tp @e[type=pig] {} {} {}".format(SPAWN[0] + 2, SPAWN[1], SPAWN[2] + off))
        hold(b, slot)
        b.send("move_player_rot", struct.pack(">ffB", 0.0, math.degrees(math.atan2(1.17, off)), 1))
        settle(a, b, ticks=30)
        mark = len(a.damage_events)
        if stab:
            b.send("player_action", varint(9) + mc.pack_block_pos(0, 0, 0) + b"\x00" + varint(0))
            settle(a, b, ticks=4)
        else:
            strike(srv, a, b, pig)
        return len(a.damage_events) > mark
    assert hit(0, 10.0) and not hit(1, 10.0)
    assert hit(0, 1.5) and hit(1, 1.5) and not hit(2, 1.5) and hit(2, 10.0)
    assert hit(3, 8.0, True) and not hit(4, 8.0, True)
    a.send("chat_command", mc.mc_str("gamemode creative Bob"))
    hears(4, a, b)
    assert not hit(0, 10.0) and hit(0, 7.0)


@test(gamemode="survival")
def components_a_stick_stabs(srv: Server):
    """`piercing_weapon` of a stack's own. A stick that says so stabs, two pigs at once, and is heard as it says by the others, with the sound of a
    hit for everybody; one that throws nobody back - with a kind of damage that does not throw by itself, a spear's - leaves the pig where
    it was. It does not hit as a hand does, and a spear that is no such weapon does."""
    a, b, ida, idb, pig = fight_start(srv, "stick[piercing_weapon={sound:{sound_id:'my:swish'},hit_sound:'item.shield.block'}]",
                                      "stick[piercing_weapon={deals_knockback:false},damage_type=spear]", "iron_spear[!piercing_weapon,!minimum_attack_charge,!attack_range]")
    behind = _mob(a, "kPig", "summon pig {} {} {} {{NoAI:1b,Tags:[side]}}".format(SPAWN[0] + 2, SPAWN[1], SPAWN[2] + 2.9)).id     # (clear of the other, or they push each other)

    def stab(slot: int) -> list:
        again(srv, a, b, slot)
        mark = len(a.damage_events)
        b.send("player_action", varint(9) + mc.pack_block_pos(0, 0, 0) + b"\x00" + varint(0))
        settle(a, b, ticks=4)
        return sorted(e[0] for e in a.damage_events[mark:])
    b.send("move_player_rot", struct.pack(">ffB", 0.0, 25.0, 1))
    heard = (len(a.sounds), len(b.sounds))
    assert stab(0) == sorted((pig, behind)), a.damage_events
    HIT = mc.SOUND["kItemShieldBlock"]
    assert [s[0] for s in a.sounds[heard[0]:] if s[1] == 7] == [HIT, "my:swish"], a.sounds[heard[0]:]
    assert [s[0] for s in b.sounds[heard[1]:] if s[1] == 7] == [HIT], b.sounds[heard[1]:]
    again(srv, a, b, 0)
    mark = len(a.damage_events)
    strike(srv, a, b, pig)
    assert len(a.damage_events) == mark, "a stab has a packet of its own"
    stab(1)
    assert abs(a.entities[pig].pos[2] - PIG_AT[2]) < 0.01, "not thrown"
    again(srv, a, b, 2)
    strike(srv, a, b, pig)
    assert a.damage_events[-1][0] == pig and stab(2) == [], a.damage_events


@test(gamemode="survival")
def components_a_stick_is_held_out(srv: Server):
    """`kinetic_weapon` of a stack's own. A stick that says so is held up, heard as it says, and from its fourth tick on touches what Bob comes at:
    by three points for every block a second. One that asks for more speed than he has does nothing; a spear that is none is not held up."""
    a, b, ida, idb, pig = fight_start(srv, "stick[kinetic_weapon={delay_ticks:4,damage_conditions:{max_duration_ticks:1000},damage_multiplier:3,sound:{sound_id:'my:hum'}}]",
                                      "stick[kinetic_weapon={damage_conditions:{max_duration_ticks:1000,min_speed:50}}]", "iron_spear[!kinetic_weapon]")
    at = (SPAWN[0] + 2, SPAWN[1], SPAWN[2])
    FLAGS, BYTE = mc.DATA["kLivingEntityFlags"], mc.SERIALIZER["kByte"]

    def comes_on(slot: int) -> tuple:
        """He raises it, and comes half a block nearer in one tick - ten blocks a second, nine and a third of them along his look at the pig: is it
        up, and what the pig lost."""
        again(srv, a, b, slot)
        srv.console("tp @e[type=pig] {} {} {}".format(at[0], at[1], at[2] + 3.0))
        b.send("use_item", varint(0) + varint(1) + struct.pack(">ff", 0.0, -60.0))     # (looking away: it asks for no speed, and would prick the pig as he stands)
        collect(b)
        settle(a, b, ticks=20)
        up, was = a.entities[idb].data[FLAGS], a.entities[pig].data[D_HEALTH][1]
        b.send("move_player_pos_rot", struct.pack(">dddffB", at[0], at[1], at[2] + 0.5, 0.0, 21.3, 1))
        settle(a, b, ticks=2)
        b.send("client_tick_end")
        settle(a, b, ticks=4)
        lost = was - a.entities[pig].data[D_HEALTH][1]
        b.send("player_action", varint(6) + mc.pack_block_pos(0, 0, 0) + b"\x00" + varint(0))
        b.send("move_player_pos", struct.pack(">dddB", *at, 1))
        settle(a, b, ticks=4)
        b.send("client_tick_end")
        return up == (BYTE, 1), lost
    heard = len(a.sounds)
    first = comes_on(0)
    assert first == (True, 1.0 + 27.0), (first, a.damage_events)
    assert "my:hum" in [s[0] for s in a.sounds[heard:]], a.sounds[heard:]
    assert comes_on(1) == (True, 0.0)
    assert comes_on(2) == (False, 0.0)


@test(gamemode="survival")
def components_a_stick_is_held_up(srv: Server):
    """`blocks_attacks` of a stack's own. A stick that says so is held up; of what comes from anywhere it takes half, and no fall; it is heard as it
    says, and worn as it says. What goes by it does; one that takes ten seconds to be up takes nothing yet; a shield that is none is not
    held up. An apple that says so keeps off while it is eaten."""
    a, b, ida, idb = hurt_start(srv)
    FLAGS, BYTE = mc.DATA["kLivingEntityFlags"], mc.SERIALIZER["kByte"]
    half = "damage_reductions:[{horizontal_blocking_angle:180,base:0,factor:0.5},{type:fall,horizontal_blocking_angle:180,base:0,factor:0.5}]"
    seq = iter(range(1, 100))

    def takes(what: str, *hits: tuple) -> tuple:
        """He holds it up, and is hit: is it up, what each took of him, how worn it is."""
        b.send("player_action", varint(6) + mc.pack_block_pos(0, 0, 0) + b"\x00" + varint(0))
        _bob_gets(a, b, what)
        run_command(a, "effect give Bob instant_health 1 10 true")
        use(b, next(seq), 0.0, 0.0)
        collect(b)
        settle(a, b, ticks=24)
        lost = []
        for amount, kind in hits:
            was = b.health
            run_command(a, f"damage Bob {amount} minecraft:{kind}")
            settle(a, b, ticks=24)
            lost.append(round(was - b.health, 3))
        return a.entities[idb].data[FLAGS] == (BYTE, 1), lost, b.slots[36] and b.slots[36][2].get("kDamage", 0)
    worn = "max_stack_size=1,max_damage=50,damage=0"
    heard = len(a.sounds)
    assert takes(f"stick[blocks_attacks={{{half},item_damage:{{threshold:1,base:1,factor:2}},block_sound:{{sound_id:'my:clang'}},bypassed_by:magic}},{worn}]",
                 (4, "generic"), (4, "fall"), (1, "generic"), (4, "magic")) == (True, [2.0, 0.0, 0.5, 4.0], 5 + 9)
    assert [s[0] for s in a.sounds[heard:]].count("my:clang") == 3, a.sounds[heard:]
    # What breaks by the hit keeps it off, and is not heard to: the hit is told as any other.
    heard, told = len(a.sounds), len(a.damage_events)
    assert takes(f"stick[blocks_attacks={{{half},item_damage:{{threshold:0,base:100,factor:0}},block_sound:{{sound_id:'my:clang'}}}},{worn}]", (4, "generic"))[1:] == ([2.0], None)
    assert "my:clang" not in [s[0] for s in a.sounds[heard:]] and len(a.damage_events) == told + 1, a.sounds[heard:]
    assert takes(f"stick[blocks_attacks={{block_delay_seconds:10,{half}}},{worn}]", (4, "generic")) == (True, [4.0], 0)
    assert takes("shield[!blocks_attacks]", (4, "generic")) == (False, [4.0], 0)
    assert takes(f"apple[blocks_attacks={{{half}}},consumable={{consume_seconds:100}},food={{nutrition:1,saturation:1,can_always_eat:true}}]", (4, "generic")) == (True, [2.0], 0)


@test(gamemode="survival")
def components_a_stone_saves(srv: Server):
    """`death_protection` of a stack's own: whoever has a stone that says so in a hand - the off hand too - does not die of what would kill him,
    has the effects it says and one stone less; a totem that says it protects from nothing lets him die."""
    a, b, ida, idb = hurt_start(srv)
    saves = "stone[death_protection={death_effects:[{type:apply_effects,effects:[{id:speed,duration:200}]}]}]"
    _bob_gets(a, b, f"{saves} 2")
    mark = len(a.entity_log)
    run_command(a, "damage Bob 100")
    settle(a, b)
    assert b.health == 1.0 and b.slots[36][1] == 1 and list(b.effects[idb]) == [mc.EFFECT["kSpeed"]], (b.health, b.slots[36], b.effects)
    assert ("entity_event", idb, 35) in [e[:3] for e in a.entity_log[mark:]]
    settle(a, b, ticks=24)
    run_command(a, "item replace entity Bob weapon.mainhand with totem_of_undying[!death_protection]")
    run_command(a, f"item replace entity Bob weapon.offhand with {saves}")
    run_command(a, "damage Bob 100")
    settle(a, b, ticks=24)
    assert b.health == 1.0 and b.slots[45] is None and b.slots[36][0] == I["kTotemOfUndying"], (b.health, b.slots[36], b.slots[45])
    run_command(a, "damage Bob 100")
    settle(a, b)
    assert b.health == 0.0, b.health


@test()
def components_a_stick_is_mended(srv: Server):
    """`repairable` of a stack's own, on an anvil: a stick that says so is mended with dirt, a quarter of its hundred for each - and not with
    iron, which mends a sword that says nothing, and no more one that says dirt does."""
    a, put, hit, hold = block_start(srv)
    put((10, -60, 8), "anvil")

    def mended(what: str, by: str) -> int | None:
        """How worn it would be behind the anvil; None: nothing comes of it."""
        run_command(a, f"item replace entity @s hotbar.1 with {what}")
        run_command(a, f"item replace entity @s hotbar.2 with {by} 3")
        hit.seq += 1
        a.send("set_carried_item", struct.pack(">h", 8))
        click(a, (10, -60, 8), 1, hit.seq)
        collect(a)
        menu_click(a, 31, 0, QUICK_MOVE)
        menu_click(a, 32, 0, QUICK_MOVE)
        settle(a)
        got = a.window["slots"][2]
        close_window(a)
        settle(a)
        run_command(a, "clear @s")
        return got and got[2].get("kDamage", 0)
    stick = "stick[repairable={items:dirt},max_stack_size=1,max_damage=100,damage=90]"
    assert mended(stick, "dirt") == 15 and mended(stick, "iron_ingot") is None
    assert mended("iron_sword[damage=249]", "iron_ingot") == 249 - 3 * 62
    assert mended("iron_sword[damage=249,repairable={items:'#dirt'}]", "iron_ingot") is None
    assert mended("iron_sword[damage=249,repairable={items:'#dirt'}]", "coarse_dirt") == 249 - 3 * 62


@test(gamemode="survival")
def components_a_hat_hides_from_zombies(srv: Server):
    """`mob_visibility` of a stack's own, on the head: a zombie eight blocks off does not come for whoever wears a stick that hides him from
    zombies, and does for one that hides him from skeletons - or that he has in his hand and not on his head."""
    a, b, ida, idb = hurt_start(srv)
    a.send("chat_command", mc.mc_str("gamemode creative Alice"))
    hears(4, a, b)
    run_command(a, "time set midnight")
    run_command(a, "difficulty easy")

    def comes(slot: str, of: str, worn: str = "head", ticks: int = 60) -> bool:
        """Does it raise its arms for Bob within three seconds? (It looks for somebody one time in five: who waits for a yes waits longer.)"""
        run_command(a, "clear Bob")
        run_command(a, f"item replace entity Bob {slot} with stick[equippable={{slot:{worn}}},mob_visibility={{targeting_entity_types:{of},visibility:0}}]")
        zombie = _mob(a, "kZombie", f"summon zombie {SPAWN[0] + 2} {SPAWN[1]} {SPAWN[2] + 8} {{attributes:[{NO_SPEED_ATTRIBUTE}]}}")
        up = False
        for _ in range(ticks):
            if up:
                break
            settle(a, b, ticks=1)
            up = bool(zombie.data.get(mc.MOB_DATA["kMobFlags"], (0, 0))[1] & 4)
        run_command(a, "kill @e[type=zombie]")
        settle(a, b, ticks=22)
        return up
    assert not comes("armor.head", "zombie") and not comes("armor.chest", "zombie", "chest")
    assert comes("armor.head", "skeleton", ticks=600) and comes("weapon.mainhand", "zombie", ticks=600)


@test()
def components_a_quiet_apple(srv: Server):
    """`use_effects` of a stack's own: who begins to eat an apple is heard by what listens - not with one that says it is quiet, nor with one that
    has no such component; a spear that says nothing is quiet, and one that says so is not."""
    a, put, hit, hold, told = ears_start(srv)
    change_mode(a, "gamemode survival @s")
    EVENT = "ItemInteractStart"
    put((8, -60, 13), "sculk_sensor")                      # (where nothing listens nobody is asked)

    def heard(what: str) -> bool:
        a.send("player_action", varint(6) + mc.pack_block_pos(0, 0, 0) + b"\x00" + varint(0))
        run_command(a, f"item replace entity @s hotbar.0 with {what}")
        a.send("set_carried_item", struct.pack(">h", 0))
        settle(a)
        told()
        hit.seq += 1
        use(a, hit.seq, 0.0, -90.0)
        step_game(a, 2)
        return EVENT in [event[0] for event in told()]
    apple = "apple[food={nutrition:1,saturation:1,can_always_eat:true}%s]"
    assert heard(apple % "") and not heard(apple % ",use_effects={interact_vibrations:false}") and not heard(apple % ",!use_effects")
    assert not heard("iron_spear") and heard("iron_spear[use_effects={}]")
    # ---- bone meal, once it has grown something - and has some left
    put((9, -60, 10), "farmland")

    def feeds(what: str) -> bool:
        put((9, -59, 10), "wheat")
        run_command(a, f"item replace entity @s hotbar.0 with {what}")
        settle(a)
        told()
        hit((9, -59, 10))
        return "ItemInteractFinish" in [event[0] for event in told()]
    assert feeds("bone_meal 3") and not feeds("bone_meal 3[use_effects={interact_vibrations:false}]".replace(" 3[", "[") + " 3") and not feeds("bone_meal")


@test(gamemode="survival")
def components_the_arm_goes_as_the_stack_says(srv: Server):
    """`attack_animation` and `interact_animation` of a stack's own: Alice sees Bob's arm stab for twenty ticks when he punches with a stick that says
    so, and go as another says when he throws it, puts it on, places it or shears with it. A hit right behind a use is a weak one, as
    one behind a hit is."""
    a, b, ida, idb, pig = fight_start(srv, "stick[attack_animation={type:stab,duration:20}]")
    x, y, z = int(SPAWN[0]) + 2, int(SPAWN[1]), int(SPAWN[2])
    seq = iter(range(1, 100))
    a.ignore = b.ignore = {"block_changed_ack", "block_update", "section_blocks_update", "light_update"}

    def sees(do) -> list:
        settle(a, b, ticks=30)
        mark = len(a.entity_log)
        do()
        settle(a, b, ticks=3)
        return [e[2] for e in a.entity_log[mark:] if e[:2] == ("swing_animation", idb)]
    own = "interact_animation={type:stab,duration:9}"
    hold(b, 0)
    assert sees(lambda: b.send("punch")) == [(0, 2, 20)]
    for what, do in ((f"snowball[{own}]", lambda: use(b, next(seq), 90.0, 0.0)), (f"leather_helmet[{own}]", lambda: use(b, next(seq), 90.0, 0.0)),
                     (f"stone[{own}]", lambda: click(b, (x - 2, y - 1, z + 3), 1, seq=next(seq)))):
        _bob_gets(a, b, what, 1)
        assert sees(do) == [(0, 2, 9)], what
    _bob_gets(a, b, "stone", 1)
    assert sees(lambda: click(b, (x - 2, y - 1, z + 4), 1, seq=next(seq))) == [(0, 1, 6)]
    # ---- of the last one that is put down nothing is left: the hand goes as an empty one
    _bob_gets(a, b, "torch[interact_animation={type:stab,duration:20}]", 1)
    assert sees(lambda: click(b, (x + 2, y - 1, z - 1), 1, seq=next(seq))) == [(0, 2, 20)] and b.slots[37] is None, b.slots[37]
    run_command(a, f"setblock {x + 2} {y} {z - 2} lever[face=floor]")
    assert sees(lambda: click(b, (x + 2, y, z - 2), 1, seq=next(seq))) == [(0, 1, 6)]
    # ---- the arm has to rest behind a use
    lost = []
    for first in (None, lambda: click(b, (x - 2, y - 1, z + 5), 1, seq=next(seq))):
        _bob_gets(a, b, "stone[attribute_modifiers=[{type:attack_damage,amount:9,operation:add_value,id:x,slot:mainhand}]]", 2)
        again(srv, a, b)
        was = a.entities[pig].data[D_HEALTH][1]
        if first:
            first()
        b.send_together(("attack", varint(pig)), ("punch",))
        settle(a, b, ticks=4)
        lost.append(was - a.entities[pig].data[D_HEALTH][1])
    assert lost[0] == 10.0 and 0 < lost[1] < 5.0, lost


@test(gamemode="survival")
def components_a_stone_is_compost(srv: Server):
    """`compostable` of a stack's own: a stone that says three layers is three, one that says none is used up for nothing, one whose number is
    called what nobody is called neither; by the name of the jar's own number the first is always one. Seeds that are none are not taken."""
    a, b, ida, idb = hurt_start(srv)
    x, y, z = int(SPAWN[0]) + 3, int(SPAWN[1]), int(SPAWN[2])
    seq = iter(range(1, 100))
    a.ignore = b.ignore = {"block_changed_ack", "block_update", "section_blocks_update", "light_update"}

    def level(what: str, before: int = 0) -> tuple:
        """How full it is once he has put one in, and how many he has left."""
        run_command(a, f"setblock {x} {y} {z} composter[level={before}]")
        _bob_gets(a, b, f"{what} 5")
        click(b, (x, y, z), 1, seq=next(seq))
        settle(a, b)
        now = next(n for n in range(9) if said_one(a, f"execute if block {x} {y} {z} composter[level={n}]") == tr("commands.execute.conditional.pass"))
        run_command(a, f"setblock {x} {y} {z} air")
        run_command(a, f"setblock {x} {y + 1} {z} air")
        return now, b.slots[36][1]
    assert level("stone[compostable={layers:3}]") == (3, 4) and level("stone[compostable={layers:3}]", 2) == (5, 4)
    assert level("stone[compostable={layers:0}]", 2) == (2, 4) and level("stone[compostable={layers:'my:number'}]", 2) == (2, 4)
    assert level("stone[compostable={layers:'compostable/low'}]") == (1, 4) and level("stone[compostable={layers:'compostable/always_add_one'}]", 4) == (5, 4)
    assert level("wheat_seeds[!compostable]", 2) == (2, 5)
    assert level("stone[compostable={layers:2147483647}]", 1) == (0, 4), "as Java adds"


@test()
def components_a_stone_burns(srv: Server):
    """`cooking_fuel` of a stack's own, in a furnace: a stone that burns for forty ticks and cooks ten times as fast has two potatoes baked with the
    first, one by the name of coal's number burns as coal does, and coal that is none is no fuel - a shift-click puts it nowhere."""
    a, put, hit, hold = block_start(srv)
    at = (10, -60, 8)

    def lit(fuel: str, ticks: int) -> str:
        """What the furnace says of itself so many ticks behind the first: the fuel that is left, what burns yet, how much is done."""
        put(at, "air")
        put(at, f'furnace{{Items:[{{Slot:0b,id:"minecraft:potato",count:9}},{{Slot:1b,id:"minecraft:{fuel.split("[")[0]}",count:5,components:{{{fuel.split("[")[1]}}}}}]}}')
        settle(a, ticks=ticks)
        return plain_text(said_one(a, "data get block {} {} {}".format(*at))["with"][-1])
    first = lit("stone[cooking_fuel:{burn_time:40,speed_multiplier:10f}", 50)
    assert "baked_potato" in first and "lit_total_time: 40" in first, first
    second = lit("stone[cooking_fuel:{burn_time:\"cooking/time_coal\",speed_multiplier:1f}", 5)
    assert "1600" in second, second
    third = lit("coal[\"!cooking_fuel\":{}", 5)
    assert "1600" not in third and "count" in third, third
    # ---- the menu: where a shift-click puts it
    put(at, "air")
    put(at, "furnace")
    run_command(a, "item replace entity @s hotbar.1 with diamond[cooking_fuel={burn_time:40,speed_multiplier:1}] 3")
    run_command(a, "item replace entity @s hotbar.2 with coal[!cooking_fuel] 3")
    a.send("set_carried_item", struct.pack(">h", 8))
    hit.seq += 1
    click(a, at, 1, hit.seq)
    collect(a)
    for slot in (31, 32):
        menu_click(a, slot, 0, QUICK_MOVE)
    settle(a)
    assert a.window["slots"][1][:2] == (I["kDiamond"], 3), a.window["slots"][:3]


@test()
def components_a_stone_brews(srv: Server):
    """`brewing_fuel` of a stack's own: a stone that is good for three brews, forty times as fast, has the first potion done in ten ticks and two left;
    by the name of the jar's number it is good for twenty. Blaze powder that is none is not burnt."""
    a, put, hit, hold = block_start(srv)
    at = (10, -60, 8)

    def stand(item: str, comps: str, ticks: int) -> str:
        put(at, "air")
        put(at, f'brewing_stand{{Items:[{{Slot:0b,id:"minecraft:potion",count:1,components:{{potion_contents:{{potion:"water"}}}}}},{{Slot:3b,id:"minecraft:nether_wart",count:4}},'
                f'{{Slot:4b,id:"minecraft:{item}",count:5,components:{{{comps}}}}}]}}')
        settle(a, ticks=ticks)
        return plain_text(said_one(a, "data get block {} {} {}".format(*at))["with"][-1])
    first = stand("stone", "brewing_fuel:{uses:3,speed_multiplier:40f}", 14)
    assert "awkward" in first and stand_fuel(a, at) == 2, first
    stand("stone", 'brewing_fuel:{uses:"brewing/uses_default",speed_multiplier:1f}', 4)
    assert stand_fuel(a, at) == 19
    stand("blaze_powder", '"!brewing_fuel":{}', 4)
    assert stand_fuel(a, at) == 0


def stand_fuel(a: Client, at: tuple) -> int:
    """`/data get block ... Fuel`: the brews that are left of what burns in a brewing stand."""
    return int(plain_text(said_one(a, "data get block {} {} {} Fuel".format(*at))["with"][-1]).rstrip("bsL"))


@test(gamemode="survival")
def components_an_adventurer_may_where_his_stack_says(srv: Server):
    """`can_break` and `can_place_on` of a stack's own: in adventure mode Bob breaks the stone that his pickaxe names and no dirt, a log that lies
    the way it says and no other; he puts a torch on what it names and on nothing else, empties a bucket over it, and lights TNT with what
    may break it. In survival nobody asks."""
    a, b, ida, idb = hurt_start(srv)
    a.ignore = b.ignore = {"block_changed_ack", "block_update", "section_blocks_update", "light_update"}
    x, y, z = int(SPAWN[0]) + 3, int(SPAWN[1]), int(SPAWN[2])
    seq = iter(range(1, 200))
    a.send("chat_command", mc.mc_str("gamemode adventure Bob"))
    hears(4, a, b)

    def is_there(block: str, at: tuple) -> bool:
        return said_one(a, "execute if block {} {} {} {}".format(*at, block)) == tr("commands.execute.conditional.pass")

    def breaks(block: str, tool: str) -> bool:
        run_command(a, f"setblock {x} {y} {z} {block}")
        _bob_gets(a, b, f"{tool}")
        dig(b, (x, y, z), seq=next(seq))
        settle(a, b, ticks=4)
        gone = is_there("air", (x, y, z))
        dig(b, (x, y, z), seq=next(seq), action=1)
        run_command(a, f"setblock {x} {y} {z} air")
        run_command(a, "kill @e[type=item]")
        return gone
    fast = "tool={rules:[],default_mining_speed:10000}"
    assert breaks("stone", f"stick[{fast},can_break={{blocks:stone}}]") and not breaks("dirt", f"stick[{fast},can_break={{blocks:stone}}]")
    assert not breaks("stone", f"stick[{fast}]") and not breaks("stone", f"stick[{fast},can_place_on={{blocks:stone}}]")
    log = f"stick[{fast},can_break=[{{blocks:dirt}},{{blocks:'#logs',state:{{axis:x}}}}]]"
    assert breaks("oak_log[axis=x]", log) and not breaks("oak_log[axis=y]", log) and breaks("dirt", log)

    def puts(what: str, on: str, block: str, look: bool = False) -> bool:
        run_command(a, f"setblock {x} {y - 1} {z} {on}")
        _bob_gets(a, b, what)
        if look:
            run_command(a, f"tp Bob {x + 0.5} {y + 1} {z + 0.5} 0 90")
            hears(2, a, b)
            use(b, next(seq), 0.0, 90.0)
        else:
            click(b, (x, y - 1, z), 1, seq=next(seq))
        settle(a, b, ticks=3)
        there = is_there(block, (x, y, z))
        run_command(a, f"setblock {x} {y} {z} air")
        run_command(a, f"setblock {x} {y - 1} {z} grass_block")
        return there
    torch = "torch[can_place_on={blocks:gold_block}]"
    assert puts(torch, "gold_block", "torch") and not puts(torch, "stone", "torch") and not puts("torch", "gold_block", "torch")
    lit = "flint_and_steel[can_place_on={blocks:gold_block},can_break={blocks:tnt}]"
    run_command(a, "gamerule tnt_explodes true")
    for tool, gone in (("flint_and_steel[can_place_on={blocks:tnt}]", False), (lit, True)):
        run_command(a, f"setblock {x} {y} {z + 3} tnt")
        _bob_gets(a, b, tool)
        click(b, (x, y, z + 3), 1, seq=next(seq))
        settle(a, b, ticks=3)
        assert is_there("air", (x, y, z + 3)) == gone, tool
        run_command(a, "kill @e[type=tnt]")
        run_command(a, f"setblock {x} {y} {z + 3} air")
    bucket = "water_bucket[can_place_on={blocks:gold_block}]"
    assert puts(bucket, "gold_block", "water", True) and not puts(bucket, "stone", "water", True)
    a.send("chat_command", mc.mc_str("gamemode survival Bob"))
    hears(4, a, b)
    assert puts("torch", "stone", "torch")


@test(gamemode="survival")
def components_a_stick_strips(srv: Server):
    """`block_transformer` of a stack's own: a stick with an axe's strips a log and wears by it, one with a hoe's tills the ground, a stone with a
    shovel's is placed where it can be; an axe that has none strips nothing."""
    a, b, ida, idb = hurt_start(srv)
    x, y, z = int(SPAWN[0]) + 3, int(SPAWN[1]), int(SPAWN[2])
    seq = iter(range(1, 100))
    a.ignore = b.ignore = {"block_changed_ack", "block_update", "section_blocks_update", "light_update"}

    def makes(what: str, block: str, into: str) -> tuple:
        run_command(a, f"setblock {x} {y} {z} {block}")
        _bob_gets(a, b, what)
        click(b, (x, y, z), 1, seq=next(seq))
        settle(a, b)
        there = said_one(a, f"execute if block {x} {y} {z} {into}") == tr("commands.execute.conditional.pass")
        run_command(a, f"setblock {x} {y} {z} air")
        run_command(a, f"setblock {x} {y + 1} {z} air")
        return there, b.slots[36] and b.slots[36][2].get("kDamage", 0)
    worn = "max_stack_size=1,max_damage=10,damage=0"
    assert makes(f"stick[block_transformer=axe,{worn}]", "oak_log[axis=x]", "stripped_oak_log[axis=x]") == (True, 1)
    assert makes(f"stick[block_transformer=hoe,{worn}]", "dirt", "farmland") == (True, 1)
    assert makes(f"stick[block_transformer=hoe,{worn}]", "oak_log", "oak_log") == (True, 0)
    assert makes("iron_axe[!block_transformer]", "oak_log", "oak_log") == (True, 0)


@test()
def components_a_predicate_names_what_has_no_codec(srv: Server):
    """A creative client puts a stone in its hand that can break what has an `additional_trade_cost` - a component without a Codec -, clicks on it so
    that its components are hashed, and has it read as a tag: the server is there, and the tag has none of it."""
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    C = mc.COMPONENT
    asks = varint(1) + b"\x00\x00\x00" + varint(2) + varint(C["kAdditionalTradeCost"]) + varint(2147483647) + varint(C["kUnbreakable"]) + varint(0)
    a.send("set_creative_mode_slot", struct.pack(">h", 36) + mc.item_stack(I["kStone"], 1, {"kCanBreak": asks}))
    settle(a)
    # Taken up: the client says what it has on its cursor then, each component by its hash - a wrong one here, so what it has is told anew.
    menu_click(a, 36, 0, PICKUP, carried=(I["kStone"], 1, {"kCanBreak": b"\x00\x00\x00\x00"}))
    settle(a)
    assert a.cursor and a.cursor[0] == I["kStone"], a.cursor
    menu_click(a, 36, 0, PICKUP)
    settle(a)
    told = plain_text(said_one(a, "data get entity @s Inventory")["with"][-1])
    assert "can_break" in told and "unbreakable" in told and "trade_cost" not in told, told
    assert run_command(a, "time query gametime")["said"], "the server is there"


@test()
def components_what_is_eaten_without_end_is_paid_for(srv: Server):
    """In creative mode nothing is used up, and what takes a twentieth of a second is had with every tick. A stack whose bite is sixty-four
    sounds, heard everywhere: Bob hears so many of them, and a few more with every tick, not all. A stack of a hundred thousand letters: Alice has it a dozen
    times, and then as often as so much may be copied (Game::kCopiedPerTick); what she cannot have she is not told that she has had."""
    a, b = srv.client(), srv.client()
    join(a, "Alice")
    join(b, "Bob")
    a.expect("player_info_update")
    a.ignore = b.ignore = {"block_changed_ack"}
    for c in (a, b):
        c.send("player_loaded")
    settle(a, b)
    make_op(srv, a, "Alice")
    text = lambda s: varint(len(s)) + s.encode()
    said = lambda name: varint(0) + text(name) + b"\x01" + struct.pack(">f", 1e30)

    def eats(own: str, name: str, times: int, bites: int) -> tuple:
        """What Bob hears of such a bite, begun so many times; how often Alice is told that she has had one; and the ticks that took."""
        value = struct.pack(">f", 0.05) + varint(1) + b"\x01" + said(own) + b"\x00" + varint(times) + (varint(4) + said(name)) * times
        a.send("set_creative_mode_slot", struct.pack(">h", 36) + mc.item_stack(I["kStone"], 1, {"kConsumable": value}))
        settle(a, b)
        now = lambda: int(said_one(a, "time query gametime")["with"][-1])
        heard, mark, began = len(b.sounds), len(a.entity_log), now()
        for seq in range(bites):
            use(a, seq + 1, 0.0, 0.0)
            settle(a, b)
        return [s[0] for s in b.sounds[heard:]].count((name, struct.unpack(">f", struct.pack(">f", 1e30))[0])), _meals(a, a.entity_id, mark), now() - began + 1

    loud = "a:" + "x" * 198
    heard, had, ticks = eats("a:b", loud, 64, 30)
    assert had == 30, had
    weight = 1 + len(loud) // 32
    assert 1024 // weight - 64 <= heard <= (1024 + 32 * ticks) // weight + 2, (heard, ticks)
    settle(a, b, ticks=40)
    long = "a:" + "y" * 29998
    heard, had, ticks = eats("a:" + "z" * 29998, long, 2, 40)
    often = 16 * 90000
    assert (16 << 20) // often <= had <= ((16 << 20) + (128 << 10) * ticks) // often + 2 and heard > 0, (had, heard, ticks)


@test(gamemode="survival")
def components_a_mob_uses_what_its_stack_says(srv: Server):
    """What a mob holds does what its components say. A zombie with two stones that save has two lives more. A skeleton is hurt by half
    while it draws a bow whose `blocks_attacks` says so, and that is heard. The fox that eats a stone has a bowl in its mouth."""
    a, b, ida, idb = hurt_start(srv)
    a.ignore = b.ignore = {"block_changed_ack", "block_update", "section_blocks_update", "light_update"}
    a.send("chat_command", mc.mc_str("gamemode creative Alice"))
    hears(4, a, b)
    run_command(a, "time set midnight")
    run_command(a, "difficulty easy")
    x, y, z = int(SPAWN[0]) + 2, int(SPAWN[1]), int(SPAWN[2])
    health = lambda of: float(plain_text(said_one(a, f"data get entity @e[type={of},limit=1] Health")["with"][-1]).rstrip("f"))
    holds = "equipment:{mainhand:{id:%s,count:%d,components:{%s}}}"
    _mob(a, "kZombie", f"summon zombie {x} {y} {z + 9} {{NoAI:1b,{holds % ('stone', 2, 'death_protection:{}')}}}")
    for _ in range(2):
        run_command(a, "damage @e[type=zombie,limit=1] 100")
        assert health("zombie") == 1.0
        settle(a, b, ticks=22)
    run_command(a, "damage @e[type=zombie,limit=1] 100")
    settle(a, b, ticks=24)
    assert not of_type(a, "kZombie")
    # ---- the bow
    # (From wherever it comes: where its head is as it draws goes by draws.)
    bow = 'blocks_attacks:{block_sound:"item.shield.block",damage_reductions:[{horizontal_blocking_angle:180f,base:0f,factor:0.5f}]}'
    skeleton = _mob(a, "kSkeleton", f"summon skeleton {x} {y} {z + 6} {{attributes:[{NO_SPEED_ATTRIBUTE}],{holds % ('bow', 1, bow)}}}")
    for _ in range(400):
        if skeleton.data.get(mc.DATA["kLivingEntityFlags"], (0, 0))[1] & 1:
            break
        settle(a, b, ticks=1)
    else:
        raise AssertionError("it never draws")
    run_command(a, "tick freeze")
    heard = len(a.sounds)
    run_command(a, "damage @e[type=skeleton,limit=1] 5 mob_attack by Bob")
    assert health("skeleton") == 17.5 and [s[0] for s in a.sounds[heard:]].count(mc.SOUND["kItemShieldBlock"]) == 1, (health("skeleton"), a.sounds[heard:])
    run_command(a, "tick unfreeze")
    run_command(a, "kill @e[type=skeleton]")
    # ---- the fox
    _mob(a, "kFox", f"summon fox {x} {y} {z + 9} {{{holds % ('stone', 1, 'food:{nutrition:1,saturation:1},consumable:{consume_seconds:0.05},use_remainder:{id:bowl}')}}}")
    for _ in range(40):
        settle(a, b, ticks=30)
        mouth = plain_text(said_one(a, "data get entity @e[type=fox,limit=1] equipment.mainhand")["with"][-1])
        if "bowl" in mouth and "stone" not in mouth:
            return
    raise AssertionError(mouth)


@test(gamemode="survival")
def components_what_an_adventurer_shoots_and_hatches(srv: Server):
    """`can_break` of an arrow that an adventurer shot: a burning one lights the TNT it names, any the chorus flower it names, and no other does.
    `can_place_on` of a spawn egg and of a bucket with a fish."""
    a, b, ida, idb = hurt_start(srv)
    a.ignore = b.ignore = {"block_changed_ack", "block_update", "section_blocks_update", "light_update"}
    x, y, z = int(SPAWN[0]) + 3, int(SPAWN[1]), int(SPAWN[2])
    seq = iter(range(1, 200))
    a.send("chat_command", mc.mc_str("gamemode adventure Bob"))
    hears(4, a, b)
    run_command(a, "gamerule tnt_explodes true")
    bob = "[I;%d,%d,%d,%d]" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid("Bob").replace("-", "")))

    def breaks(block: str, names: str) -> bool:
        run_command(a, f"setblock {x} {y - 1} {z + 4} end_stone")
        run_command(a, f"setblock {x} {y} {z + 4} {block}")
        run_command(a, f"summon arrow {x + 0.5} {y + 0.5} {z + 2.2} {{Owner:{bob},Fire:200s,Motion:[0d,0d,1.5d],item:{{id:arrow,count:1,components:{{{names}}}}}}}")
        settle(a, b, ticks=6)
        gone = said_one(a, f"execute if block {x} {y} {z + 4} air") == tr("commands.execute.conditional.pass")
        for kind in ("arrow", "tnt", "item"):
            run_command(a, f"kill @e[type={kind}]")
        run_command(a, f"setblock {x} {y} {z + 4} air")
        return gone
    assert breaks("tnt", "can_break:{blocks:tnt}") and not breaks("tnt", "can_break:{blocks:stone}") and not breaks("tnt", "")
    assert breaks("chorus_flower", "can_break:{blocks:chorus_flower}") and not breaks("chorus_flower", "can_break:{blocks:tnt}")

    def hatches(kind: str, what: str, on: str, look: bool = False) -> bool:
        run_command(a, f"setblock {x} {y - 1} {z} {on}")
        _bob_gets(a, b, what)
        if look:
            run_command(a, f"tp Bob {x + 0.5} {y + 1} {z + 0.5} 0 90")
            hears(2, a, b)
            use(b, next(seq), 0.0, 90.0)
        else:
            click(b, (x, y - 1, z), 1, seq=next(seq))
        settle(a, b, ticks=3)
        there = bool(of_type(a, kind))
        run_command(a, f"kill @e[type={kind[1:].lower()}]")
        settle(a, b, ticks=24)
        run_command(a, f"setblock {x} {y} {z} air")
        return there
    for kind, what, look in (("kPig", "pig_spawn_egg", False), ("kCod", "cod_bucket", True)):
        named = what + "[can_place_on={blocks:gold_block}]"
        assert hatches(kind, named, "gold_block", look) and not hatches(kind, named, "stone", look) and not hatches(kind, what, "gold_block", look), kind


@test(gamemode="survival")
def components_what_else_takes_them(srv: Server):
    """`use_remainder` of what is placed as a block, and of what an animal is fed; `brewing_fuel` of what a hopper puts in; a
    `turtle_helmet` that is worn on the feet gives breath."""
    a, b, ida, idb = hurt_start(srv)
    a.ignore = b.ignore = {"block_changed_ack", "block_update", "section_blocks_update", "light_update"}
    x, y, z = int(SPAWN[0]) + 3, int(SPAWN[1]), int(SPAWN[2])
    _bob_gets(a, b, "stone[use_remainder={id:bowl}] 2")
    click(b, (x, y - 1, z), 1, seq=1)
    settle(a, b)
    assert b.slots[36][:2] == (I["kStone"], 1) and [s for s in b.slots if s and s[0] == I["kBowl"]] == [plain("kBowl")], b.slots
    click(b, (x, y - 1, z + 1), 1, seq=2)
    settle(a, b)
    assert b.slots[36] == plain("kBowl"), b.slots[36]
    run_command(a, "clear Bob")
    pig = _mob(a, "kPig", f"summon pig {x} {y} {z + 2} {{NoAI:1b}}")
    _bob_gets(a, b, "carrot[use_remainder={id:bowl}]")
    b.send("interact", mc.interact(pig.id))
    settle(a, b)
    assert b.slots[36] == plain("kBowl"), b.slots[36]
    # ---- through a hopper (a composter is no container of one here yet)
    stand = (x + 3, y, z + 3)
    run_command(a, "setblock {} {} {} brewing_stand".format(*stand))
    run_command(a, "setblock {} {} {} hopper[facing=south]{{Items:[{{Slot:0b,id:stone,count:1,components:{{brewing_fuel:{{uses:3,speed_multiplier:1f}}}}}}]}}".format(stand[0], y, z + 2))
    settle(a, b, ticks=12)
    assert stand_fuel(a, stand) == 3
    # ---- on the feet
    for slot, breath in (("head", False), ("feet", True)):
        run_command(a, f"item replace entity Bob armor.feet with turtle_helmet[equippable={{slot:{slot}}}]")
        settle(a, b, ticks=3)
        assert (mc.EFFECT["kWaterBreathing"] in b.effects.get(idb, {})) == breath, (slot, b.effects)
