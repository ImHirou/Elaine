# SPDX-License-Identifier: GPL-3.0-or-later
# The piglin and the piglin brute (server/mobs/mob_piglins.cpp, behaviors_piglins.cpp).
#
# Those that are to stand have no speed (SAFE: nor do they become zombified piglins), and whoever they are to let be wears golden
# boots. What one knows of who is about it knows after SETTLED ticks: its own sensor reads the list that another makes.

PIGLIN_SHOWS = mc._constants("entities.hpp", "piglin")      # kBaby, kIsChargingCrossbow, kIsDancing
# What a gold ingot is worth (loot_table/gameplay/piglin_bartering.json): each thing with the least and the most of it.
PIGLINS_GIVE = {"kEnchantedBook": (1, 1), "kIronBoots": (1, 1), "kPotion": (1, 1), "kSplashPotion": (1, 1), "kIronNugget": (10, 36),
                "kEnderPearl": (2, 4), "kDriedGhast": (1, 1), "kString": (3, 9), "kQuartz": (5, 12), "kObsidian": (1, 1), "kCryingObsidian": (1, 3),
                "kFireCharge": (1, 1), "kLeather": (2, 4), "kSoulSand": (2, 8), "kNetherBrick": (2, 8), "kSpectralArrow": (6, 12),
                "kGravel": (8, 16), "kBlackstone": (8, 16)}
CROSSBOW_IN_HAND = ',equipment:{mainhand:{id:"minecraft:crossbow"}}'
GOLDEN_SWORD_IN_HAND = ',equipment:{mainhand:{id:"minecraft:golden_sword"}}'


def _piglins_start(srv: Server, mode: str = "survival") -> Client:
    """An operator who is told what a Brain holds, in a game that stands still, by night - with golden boots on."""
    a = brain_start(srv)
    give(a, 8, I["kGoldenBoots"])
    if mode != "creative":
        change_mode(a, f"gamemode {mode}")
    return a


def _piglin(a: Client, x: float, z: float, more: str = "", kind: str = "piglin"):
    """One that stands there, and is none of the zombified outside the nether either."""
    return _mob(a, "kPiglin" if kind == "piglin" else "kPiglinBrute", f"summon {kind} {x} {SPAWN[1]} {z} {{{SAFE}{more}}}")


def _piglin_is_at(a: Client, e) -> set:
    return set(_brain(a, e)["activities"])


def _piglins_gone(a: Client) -> None:
    """Nobody is there but the players, nor what anybody left."""
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)
    run_command(a, "kill @e[type=!player]")
    step_game(a, 1)


def _piglin_shows(e, what: str) -> bool:
    return e.data.get(PIGLIN_SHOWS[what], (0, False))[1]


def _piglin_heard_since(a: Client, mark: int, sound: str) -> int:
    return [s[0] for s in a.sounds[mark:]].count(mc.SOUND[sound])


@test()
def test_piglins_give_something_for_gold(srv: Server):
    """PiglinAi.mobInteract: a grown piglin takes a gold ingot out of a hand and admires it, heard and seen to hold it in its other
    hand; one more it leaves meanwhile. In the 120th tick it throws one thing of its table, a little from under its eyes, to a block
    above where who it sees stands (stopHoldingOffHandItem, throwItems, BehaviorUtils.throwItem). One that anything alive but another
    piglin hits before that gives nothing for it - and if that was a player it is angry, and takes no other for twenty seconds. A young
    one takes none."""
    a = brain_start(srv)
    x, y, z = SPAWN
    give(a, 8, I["kGoldenBoots"])
    give(a, 36, I["kGoldIngot"], 9)
    hold(a, 0)
    change_mode(a, "gamemode survival")
    left = lambda: _count_of(a, 36)     # noqa: E731
    piglin, young = _piglin(a, x + 3, z, ',Tags:["p"]'), _piglin(a, x - 3, z, ",IsBaby:1b")
    step_game(a, SETTLED)
    assert _piglin_is_at(a, piglin) == {"core", "idle"} and _memories(a, piglin)["nearest_player_holding_wanted_item"] == "Alice", _brain(a, piglin)
    _use_on(a, young, None)
    assert left() == 9

    mark = len(a.sounds)
    _use_on(a, piglin, None)
    step_game(a, 1)
    assert piglin.equipment.get(OFFHAND) == plain("kGoldIngot") and left() == 8, (piglin.equipment, left())
    assert _piglin_is_at(a, piglin) == {"core", "admire_item"} and _memories(a, piglin)["admiring_item"] == "true (ttl)", _brain(a, piglin)
    assert _piglin_heard_since(a, mark, "kEntityPiglinAdmiringItem") == 1, a.sounds[mark:]
    _use_on(a, piglin, None)
    assert left() == 8
    # (ADMIRING_ITEM is there for 119 ticks, and gone in the one behind them - from which it has the time, and not from the second.)
    step_game(a, 118)
    assert piglin.equipment.get(OFFHAND) == plain("kGoldIngot") and not of_type(a, "kItem"), (piglin.equipment, _brain(a, piglin))
    log = len(a.entity_log)
    step_game(a, 1)
    (given,) = of_type(a, "kItem").values()
    names = {v: k for k, v in I.items()}
    item, count = given.data[D_ITEM][1][:2]
    least, most = PIGLINS_GIVE[names[item]]
    assert least <= count <= most, (names[item], count)
    assert any(name == "swing_animation" and eid == piglin.id and what[0] == 1 for name, eid, what in a.entity_log[log:]), a.entity_log[log:]
    # From 1.79 - 0.3 above its feet; three blocks west and one up, a vector of 3.1623, at 0.3 a tick.
    assert all(abs(p - q) < 1e-3 for p, q in zip(given.spawned[0], (x + 3, y + 1.49, z))), given.spawned
    assert all(abs(p - q) < 1e-3 for p, q in zip(given.spawned[1], (-0.2846, 0.09487, 0.0))), given.spawned
    step_game(a, 1)
    assert OFFHAND not in piglin.equipment and _piglin_is_at(a, piglin) == {"core", "idle"}, (piglin.equipment, _brain(a, piglin))

    # ---- hurt while it admires: by a zombie, and that is over, with nothing given, but it takes the next one at once; another piglin's
    # blow is nothing to it, nor is a fall, which is nobody's (Piglin.hurtServer, PiglinAi.wasHurtBy)
    for who, ends in (("zombie", True), ("piglin", False), (None, False)):
        _piglins_gone(a)
        piglin = _piglin(a, x + 3, z, ',Tags:["p"]')
        if who:
            _mob(a, "k" + who.capitalize(), f'summon {who} {x + 3} {y} {z + 5} {{NoAI:1b,Tags:["other"]}}')
        step_game(a, SETTLED)
        had = left()
        _use_on(a, piglin, None)
        step_game(a, 5)
        assert piglin.equipment.get(OFFHAND) == plain("kGoldIngot") and left() == had - 1
        by = "mob_attack by @e[tag=other,limit=1]" if who else "fall"
        assert said_one(a, f"damage @e[tag=p,limit=1] 1 minecraft:{by}")["translate"] == "commands.damage.success"
        step_game(a, 1)
        memory = _memories(a, piglin)
        assert (OFFHAND not in piglin.equipment) == ends and not of_type(a, "kItem"), (who, piglin.equipment, of_type(a, "kItem"))
        assert (memory["admiring_item"], memory["admiring_disabled"]) == ("-" if ends else "true (ttl)", "-"), (who, memory)
        _use_on(a, piglin, None)
        assert left() == had - (2 if ends else 1), (who, left())

    # ---- by a player: it takes no other for twenty seconds, and as long as it is after them it takes up nothing either
    _piglins_gone(a)
    piglin = _piglin(a, x + 3, z, ',Tags:["p"]')
    step_game(a, SETTLED)
    had = left()
    _use_on(a, piglin, None)
    step_game(a, 5)
    assert piglin.equipment.get(OFFHAND) == plain("kGoldIngot") and left() == had - 1
    assert said_one(a, "damage @e[tag=p,limit=1] 1 minecraft:player_attack by Alice")["translate"] == "commands.damage.success"
    step_game(a, 1)
    memory = _memories(a, piglin)
    assert OFFHAND not in piglin.equipment and not of_type(a, "kItem"), (piglin.equipment, of_type(a, "kItem"))
    assert (memory["admiring_item"], memory["admiring_disabled"], memory["angry_at"]) == ("-", "true (ttl)", "Alice (ttl)"), memory
    # (It was at admiring in this tick yet: who it is angry at is looked for by one that is idle, in the next.)
    step_game(a, 1)
    assert _piglin_is_at(a, piglin) == {"core", "fight"} and _memories(a, piglin)["attack_target"] == "Alice", _brain(a, piglin)
    _use_on(a, piglin, None)
    run_command(a, f'summon item {x + 3.8} {y} {z} {{Item:{{id:"minecraft:gold_nugget",count:3}}}}')
    step_game(a, 3)
    assert left() == had - 1 and OFFHAND not in piglin.equipment
    assert [e.data[D_ITEM][1] for e in of_type(a, "kItem").values()] == [plain("kGoldNugget", 3)], of_type(a, "kItem")


@test()
def test_piglins_take_up_what_they_like(srv: Server):
    """PiglinAi.pickUpItem, wantsToPickup: of ingots that lie by it a piglin takes one into its other hand and leaves the rest while it
    has it; of nuggets all there are, into the pocket nobody sees; of pork one, which it eats, and none for ten seconds; and what is
    of gold and can be worn it puts on once it has admired it - for good, and to be dropped whole. For a crossbow it gives up a golden
    sword, for an iron sword nothing. A stone, a soul torch, and - a young one - leather it leaves; and everything while the rule
    mob_griefing is off."""
    a = brain_start(srv)
    x, y, z = SPAWN[0] + 5, SPAWN[1], SPAWN[2]

    def lay(item: str, count: int, dz: float):
        """So many, eight tenths of a block east of who stands there: within the block it reaches to its sides."""
        return _mob(a, "kItem", f'summon item {x + 0.8} {y} {z + dz} {{Item:{{id:"minecraft:{item}",count:{count}}}}}')

    of = lambda tag, path: _entity_tag(a, f"@e[tag={tag},limit=1]", path)       # noqa: E731

    def taken(mark: int, e) -> list:
        """(the item, how many) of each time it took something. (What the first gives for its ingot, Alice may take.)"""
        return [(eid, what[1]) for name, eid, what in a.entity_log[mark:] if name == "take_item_entity" and what[0] == e.id]

    # (What the third gives up for something better is gone: its chance is nought.)
    one, two, three = (_piglin(a, x, z + dz, f'{GOLDEN_SWORD_IN_HAND},Tags:["{tag}"]{more}')
                       for tag, dz, more in (("one", 0, ""), ("two", 5, ""), ("three", -5, ",drop_chances:{mainhand:0.0f}")))
    young = _piglin(a, x + 6, z, ',IsBaby:1b,Tags:["young"]')
    step_game(a, 2)

    ingots, mark = lay("gold_ingot", 3, 0), len(a.entity_log)
    step_game(a, 1)
    assert taken(mark, one) == [(ingots.id, 1)], a.entity_log[mark:]
    step_game(a, 5)
    assert one.equipment.get(OFFHAND) == plain("kGoldIngot") and _entity_tag(a, "@e[type=item,limit=1]", "Item.count") == "2"
    assert taken(mark, one) == [(ingots.id, 1)] and _memories(a, one)["admiring_item"] == "true (ttl)", _memories(a, one)
    # (An ingot is no reason to stay for good, as what it wears is below: Piglin.holdInOffHand.)
    assert of("one", "PersistenceRequired") == "0b"
    run_command(a, "kill @e[type=item]")

    nuggets, mark = lay("gold_nugget", 5, 5), len(a.entity_log)
    step_game(a, 1)
    assert taken(mark, two) == [(nuggets.id, 5)] and nuggets.id not in a.entities, a.entity_log[mark:]
    assert (of("two", "Inventory[0].id"), of("two", "Inventory[0].count")) == ('"minecraft:gold_nugget"', "5")
    # (putInInventory throws what it had no room for, though that is nothing: its arm goes.)
    assert any(name == "swing_animation" and eid == two.id and what[0] == 1 for name, eid, what in a.entity_log[mark:]), a.entity_log[mark:]
    step_game(a, 1)
    assert OFFHAND not in two.equipment and not of_type(a, "kItem")

    pork, mark = lay("porkchop", 2, 5), len(a.entity_log)
    step_game(a, 1)
    assert taken(mark, two) == [(pork.id, 1)], a.entity_log[mark:]
    assert _until(a, lambda: len(taken(mark, two)) > 1, 205) == 201     # (ATE_RECENTLY, 200 ticks: gone in the one behind them)
    assert "porkchop" not in of("two", "Inventory")

    helmet = lay("golden_helmet", 1, -5)
    step_game(a, 2)
    assert three.equipment.get(OFFHAND) == plain("kGoldenHelmet") and HEAD not in three.equipment and helmet.id not in a.entities
    assert _until(a, lambda: three.equipment.get(HEAD) == plain("kGoldenHelmet"), 125) is not None, three.equipment
    assert OFFHAND not in three.equipment
    assert (of("three", "drop_chances.head"), of("three", "PersistenceRequired")) == ("2.0f", "1b")

    # A crossbow it would rather have than its sword (PIGLIN_PREFERRED_WEAPONS), and an iron sword it would not.
    run_command(a, "kill @e[type=item]")
    crossbow = lay("crossbow", 1, -5)
    step_game(a, 2)
    assert three.equipment == {MAINHAND: plain("kCrossbow"), HEAD: plain("kGoldenHelmet")} and crossbow.id not in a.entities, three.equipment

    left = [lay("stone", 1, -5).id, lay("soul_torch", 1, -5).id, lay("iron_sword", 1, -5).id]
    leather = _mob(a, "kItem", f'summon item {young.pos[0] + 0.8} {y} {z} {{Item:{{id:"minecraft:leather"}}}}')
    step_game(a, 10)
    assert set(of_type(a, "kItem")) == {*left, leather.id}, of_type(a, "kItem")
    # While the rule mob_griefing is off nobody takes anything, nor wants to (Piglin.wantsToPickUp: its sensor asks that too).
    run_command(a, "kill @e[type=item]")
    run_command(a, "gamerule minecraft:mob_griefing false")
    nuggets, mark = lay("gold_nugget", 3, 5), len(a.entity_log)
    step_game(a, 21)
    assert _memories(a, two)["nearest_visible_wanted_item"] == "-" and not taken(mark, two), (_memories(a, two), a.entity_log[mark:])
    run_command(a, "gamerule minecraft:mob_griefing true")
    step_game(a, 1)
    assert taken(mark, two) == [(nuggets.id, 3)], a.entity_log[mark:]
    # (What each carries, as whoever is told of brains reads it: SimpleContainer.toString.)
    assert _brain(a, two)["inventory"] == "[8 minecraft:gold_nugget]" and _brain(a, one)["inventory"] == "", (_brain(a, two), _brain(a, one))


@test()
def test_piglins_let_be_who_wears_gold(srv: Server):
    """PiglinSpecificSensor, PiglinAi.findNearestValidAttackTarget: a grown piglin is after a player who wears no gold, is heard and
    has its arms up; one with golden boots on it lets be. A young one is after nobody."""
    a = _piglins_start(srv)
    x, y, z = SPAWN
    piglin, young = _piglin(a, x + 6, z), _piglin(a, x + 6, z + 4, ",IsBaby:1b")
    step_game(a, SETTLED)
    memory = _memories(a, piglin)
    assert memory["nearest_visible_player"] == "Alice" and memory["nearest_targetable_player_not_wearing_gold"] == "-", memory
    assert _piglin_is_at(a, piglin) == {"core", "idle"} and memory["attack_target"] == "-", _brain(a, piglin)
    # Of who holds some it is heard to be jealous. (What it says now and then it says eighty ticks behind the last at the soonest, and
    # from there on with a chance of a thousandth more each tick: not once in two hundred is e to the minus twenty.)
    run_command(a, "give @s gold_ingot")
    mark = len(a.sounds)
    assert _until(a, lambda: _piglin_heard_since(a, mark, "kEntityPiglinJealous"), 300) is not None, _brain(a, piglin)
    run_command(a, "clear @s gold_ingot")
    mark = len(a.sounds)
    run_command(a, "clear @s golden_boots")
    assert _until(a, lambda: _memories(a, piglin)["attack_target"] != "-", 21) is not None, _brain(a, piglin)
    assert _memories(a, piglin)["attack_target"] == "Alice" and _piglin_is_at(a, piglin) == {"core", "fight"}, _brain(a, piglin)
    assert _piglin_heard_since(a, mark, "kEntityPiglinAngry") == 1, a.sounds[mark:]
    assert piglin.data[mc.MOB_DATA["kMobFlags"]][1] & 4, piglin.data
    step_game(a, 21)
    assert _memories(a, young)["attack_target"] == "-" and _piglin_is_at(a, young) == {"core", "idle"}, _brain(a, young)


@test()
def test_piglins_see_less_of_who_wears_their_head(srv: Server):
    """LivingEntity.getVisibilityPercent: who wears a piglin's head is seen from half as far by a piglin - from eight blocks and not from
    sixteen - and by a brute, from six and not from twelve. (Asked at ten blocks and at five: how far they look is one number for
    all of them, whoever looked last - Sensor's conditions are static - so where the two would differ either may be so.)"""
    a = brain_start(srv)
    x, y, z = SPAWN
    give(a, 5, I["kPiglinHead"])
    change_mode(a, "gamemode survival")
    them = [_piglin(a, x + 10, z), _piglin(a, x, z + 10, kind="piglin_brute")]
    near = _piglin(a, x - 5, z)
    step_game(a, SETTLED)
    after = lambda e: _memories(a, e)["attack_target"]      # noqa: E731
    assert [after(e) for e in them] == ["-", "-"] and after(near) == "Alice", [_memories(a, e) for e in (*them, near)]
    run_command(a, "clear @s piglin_head")
    assert _until(a, lambda: all(after(e) == "Alice" for e in them), 41) is not None, [_memories(a, e) for e in them]


PIGLINS_GUARD = (9, -60, 11)


def _piglins_on_guard(a: Client) -> tuple:
    """Three who guard what is at PIGLINS_GUARD: one that sees her, one behind a wall, one more than sixteen blocks off. She wears gold,
    has a sword in her second place, and breaks anything at once. `at_ease()`: they, made anew; `angry(them)`: who of them is so a tick
    later; `opened(what)`: it did open, and is shut; `breaks(cart)`."""
    give(a, 8, I["kGoldenBoots"])
    give(a, 37, I["kDiamondSword"])
    change_mode(a, "gamemode survival")
    # (On the ground, where her client says she is: off it she digs a fifth as fast, and gold is 1000/5/3/100.)
    a.send("move_player_status_only", b"\x01")
    run_command(a, "attribute @s minecraft:block_break_speed base set 1000")
    run_command(a, "fill 14 -60 1 14 -56 6 stone")                                  # between her and the second
    # (A player's box is six tenths wide: sixteen from it is 24.8, and the third is behind that.)
    PLACES = {"sees": (15.5, 8.5), "behind a wall": (16.5, 3.5), "far off": (26.5, 8.5)}

    def at_ease() -> dict:
        """The three of them, new, and with their sensors' first turn over."""
        _piglins_gone(a)
        them = {who: _piglin(a, *place) for who, place in PLACES.items()}
        step_game(a, 21)
        assert all(_piglin_is_at(a, e) == {"core", "idle"} for e in them.values()), [_brain(a, e) for e in them.values()]
        return them

    def angry(them: dict) -> set:
        step_game(a, 1)
        return {who for who, e in them.items() if _memories(a, e)["angry_at"] == "Alice (ttl)"}

    def opened(what: str) -> None:
        assert a.window is not None, f"{what} did not open"
        close_window(a)
        collect(a)      # (a barrel is seen to shut)

    def breaks(cart) -> None:
        hold(a, 1)
        settle(a, ticks=20)         # (until she strikes with all her strength: seven points, and a cart bears four)
        a.send("attack", varint(cart.id))
        a.send("punch")
        collect(a)
        hold(a, 0)
        assert cart.id not in a.entities

    return at_ease, angry, opened, breaks


@test()
def test_piglins_guard_their_gold(srv: Server):
    """PiglinAi.angerNearbyPiglins: who opens a chest of any kind, a barrel, a shulker box, a cart or a boat with a chest in it has every
    piglin after them that is at ease within sixteen blocks and sees it, gold or no gold; who breaks one, or a block of gold, those
    that do not see it, too (Block.playerWillDestroy: #guarded_by_piglins) - and who breaks a cart that holds something, a hopper's
    too, those that see it. A hopper, a furnace, a stone they do not mind."""
    a = brain_start(srv)
    at_ease, angry, opened, breaks = _piglins_on_guard(a)
    at, seq, y = PIGLINS_GUARD, iter(range(100, 200)), SPAWN[1]

    for block in ("chest", "trapped_chest", "barrel", "ender_chest", "shulker_box", "copper_chest"):
        setblock(a, at, "air")
        setblock(a, at, block)
        them = at_ease()
        click(a, at, 1, seq=next(seq))
        collect(a)
        opened(block)
        assert angry(them) == {"sees"}, (block, [_memories(a, e) for e in them.values()])
    for block in ("gold_block", "nether_gold_ore", "chest"):
        setblock(a, at, "air")
        setblock(a, at, block)
        them = at_ease()
        dig(a, at, next(seq))
        assert collect(a).get(at) == AIR, block
        assert angry(them) == {"sees", "behind a wall"}, (block, [_memories(a, e) for e in them.values()])

    for kind, name, minds in (("chest_minecart", "kChestMinecart", True), ("hopper_minecart", "kHopperMinecart", False)):
        them = at_ease()
        cart = _mob(a, name, f"summon {kind} 9.5 {y} 11.5")
        a.send("interact", mc.interact(cart.id))
        collect(a)
        opened(kind)
        assert angry(them) == ({"sees"} if minds else set()), (kind, [_memories(a, e) for e in them.values()])
        them = at_ease()
        breaks(_mob(a, name, f"summon {kind} 9.5 {y} 11.5"))
        assert angry(them) == {"sees"}, (kind, [_memories(a, e) for e in them.values()])
    them = at_ease()
    boat = _mob(a, "kOakChestBoat", f"summon oak_chest_boat 9.5 {y} 11.5")
    _board(a, boat.id, sneaks=True)
    opened("a boat")
    assert angry(them) == {"sees"}, [_memories(a, e) for e in them.values()]

    them = at_ease()
    for block in ("hopper", "furnace", "crafting_table"):
        setblock(a, at, block)
        click(a, at, 1, seq=next(seq))
        collect(a)
        opened(block)
        assert angry(them) == set(), (block, [_memories(a, e) for e in them.values()])
    setblock(a, at, "stone")
    dig(a, at, next(seq))
    assert collect(a).get(at) == AIR and angry(them) == set()


@test()
def test_piglins_mind_only_who_takes_from_them(srv: Server):
    """PiglinAi.angerNearbyPiglins: only one that is at ease minds it (isIdle) - who has an ingot to admire lets a chest beside it be opened
    -, and only of somebody it may be angry at: not of who is in creative mode, nor of who only looks in; a cart that is broken
    they mind as well while the rule entity_drops is off (chestVehicleDestroyed asks no rule). What is locked, and does not open, they mind, and so they
    do the chest of the boat somebody sits in (AbstractChestBoat.openCustomInventoryScreen), but not that one gets in."""
    a = brain_start(srv)
    at_ease, angry, opened, breaks = _piglins_on_guard(a)
    at, seq, y = PIGLINS_GUARD, iter(range(100, 200)), SPAWN[1]

    def opens(block: str) -> None:
        setblock(a, at, "air")
        setblock(a, at, block)
        click(a, at, 1, seq=next(seq))
        collect(a)

    them = at_ease()
    run_command(a, f'summon item 16.3 {y} 8.5 {{Item:{{id:"minecraft:gold_ingot"}}}}')
    step_game(a, 2)
    assert _piglin_is_at(a, them["sees"]) == {"core", "admire_item"}, _brain(a, them["sees"])
    opens("chest")
    opened("a chest")
    assert angry(them) == set(), [_memories(a, e) for e in them.values()]

    for block in ("chest", "barrel", "shulker_box"):
        them = at_ease()
        opens(block + '{lock:{items:"stick"}}')
        assert a.window is None and angry(them) == {"sees"}, (block, a.window, [_memories(a, e) for e in them.values()])

    them = at_ease()
    run_command(a, "gamerule minecraft:entity_drops false")
    breaks(_mob(a, "kChestMinecart", f"summon chest_minecart 9.5 {y} 11.5"))
    assert angry(them) == {"sees"}, [_memories(a, e) for e in them.values()]
    run_command(a, "gamerule minecraft:entity_drops true")

    for mode in ("creative", "spectator"):
        change_mode(a, f"gamemode {mode}")
        them = at_ease()
        opens("chest")
        opened("a chest")
        cart = _mob(a, "kChestMinecart", f"summon chest_minecart 9.5 {y} 11.5")
        a.send("interact", mc.interact(cart.id))
        collect(a)
        opened("a cart")
        if mode == "creative":
            dig(a, at, next(seq))
            assert collect(a).get(at) == AIR
        assert angry(them) == set(), (mode, [_memories(a, e) for e in them.values()])
    change_mode(a, "gamemode survival")

    setblock(a, at, "air")
    them = at_ease()
    boat = _mob(a, "kOakChestBoat", f"summon oak_chest_boat 9.5 {y} 11.5")
    _board(a, boat.id)
    assert angry(them) == set(), [_memories(a, e) for e in them.values()]
    a.send("player_command", varint(a.entity_id) + varint(OPEN_INVENTORY) + varint(0))
    collect(a)
    opened("the boat she sits in")
    assert angry(them) == {"sees"}, [_memories(a, e) for e in them.values()]


@test()
def test_piglins_are_angry_by_the_rules(srv: Server):
    """PiglinAi.maybeRetaliate, setAngerTarget: whom a player hits is after that one; with the rule universal_anger, after whichever player it
    sees nearest, and the others of its kind after the nearest each of them sees. One who has died it is angry at for as long as the
    rule forgive_dead_players is off (StopBeingAngryIfTargetDead)."""
    a, b = srv.client(), srv.client()
    for c, name in ((a, "Alice"), (b, "Bob")):
        join(c, name)
        c.send("player_loaded")
        settle(c)
    make_op(srv, a, "Alice")
    for c in (a, b):
        collect(c)
        give(c, 8, I["kGoldenBoots"])
        settle(c)
    a.send("debug_subscription_request", mc.debug_subscription_request("kBrains"))
    for line in ("tick freeze", "difficulty normal", "time set 18000", "gamemode survival Bob"):
        run_command(a, line)
    change_mode(a, "gamemode survival")
    x, y, z = SPAWN
    run_command(a, f"tp @s {x - 5} {y} {z}")

    def hit_by_alice() -> list:
        """Two that see both of them, Bob nearer; the first is hit: whom each is angry at then."""
        _piglins_gone(a)
        them = [_piglin(a, x + 4, z + dz, f',Tags:["p{dz}"]') for dz in (0, 3)]
        step_game(a, SETTLED)
        assert said_one(a, "damage @e[tag=p0,limit=1] 1 minecraft:player_attack by Alice")["translate"] == "commands.damage.success"
        step_game(a, 1)
        return [(_memories(a, e)["angry_at"], _memories(a, e)["universal_anger"]) for e in them]

    told = hit_by_alice()
    assert told == [("Alice (ttl)", "-")] * 2, told
    run_command(a, "gamerule minecraft:universal_anger true")
    told = hit_by_alice()
    assert told == [("Bob (ttl)", "true (ttl)")] * 2, told
    run_command(a, "gamerule minecraft:universal_anger false")

    run_command(a, "gamerule minecraft:forgive_dead_players false")
    _piglins_gone(a)
    piglin = _piglin(a, x + 4, z, ',Tags:["p"]')
    step_game(a, SETTLED)
    run_command(a, "damage @e[tag=p,limit=1] 1 minecraft:player_attack by Bob")
    step_game(a, 1)
    assert _memories(a, piglin)["angry_at"] == "Bob (ttl)", _memories(a, piglin)
    run_command(a, "kill Bob")
    step_game(a, 2)
    memory = _memories(a, piglin)
    assert memory["angry_at"] == "Bob (ttl)" and memory["attack_target"] == "-", memory
    run_command(a, "gamerule minecraft:forgive_dead_players true")
    step_game(a, 1)
    assert _memories(a, piglin)["angry_at"] == "-", _memories(a, piglin)


def _piglins_dance_at(time: int) -> bool:
    """PiglinAi.wantsToDance, by the game's time: "RandomSource.createThreadLocalInstance(level.getGameTime()).nextFloat() < 0.1f" -
    java.util.Random's first float of that seed."""
    seed = ((time ^ 0x5DEECE66D) & (1 << 48) - 1) * 0x5DEECE66D + 0xB & (1 << 48) - 1
    return (seed >> 24) * 2.0 ** -24 < f32(0.1)


@test()
def test_piglins_hunt_and_feast(srv: Server):
    """StartHuntingHoglin: a grown piglin that has not hunted for a while is after a grown hoglin it sees, and so are the grown ones about
    it (broadcastAngerTarget); no young one is. Whom they were after is dead: they are at the place for fifteen seconds, heard, and
    angry no more (StartCelebratingIfTargetDead) - and dance there, all of them, where the game's time has it so (wantsToDance).
    A tag says of one that it does not hunt, and of a hoglin that it is not hunted; and nobody does who sees one that has of late."""
    a = brain_start(srv)
    x, y, z = SPAWN[0] + 5, SPAWN[1], SPAWN[2]

    def hunts() -> tuple:
        """Two that hunt, a young one, and whom they are after: five blocks off, and nobody can go there."""
        _piglins_gone(a)
        them = [_piglin(a, x, z), _piglin(a, x, z + 3), _piglin(a, x, z - 3, ",IsBaby:1b")]
        hoglin = _mob(a, "kHoglin", f'summon hoglin {x + 5} {y} {z} {{{SAFE},Tags:["h"]}}')
        mark = len(a.sounds)
        after = lambda: [_memories(a, e)["attack_target"] for e in them]        # noqa: E731
        assert _until(a, lambda: "-" not in after()[:2], SETTLED + 2) is not None, [_memories(a, e) for e in them]
        assert after()[0] == after()[1] and after()[2] == "-", after()
        for e in them[:2]:
            memory = _memories(a, e)
            assert memory["hunted_recently"] == "true (ttl)" and memory["angry_at"] == after()[0] + " (ttl)", memory
            assert _piglin_is_at(a, e) == {"core", "fight"}, _brain(a, e)
        assert _memories(a, them[2])["hunted_recently"] == "-"
        assert _piglin_heard_since(a, mark, "kEntityPiglinAngry") == 2, a.sounds[mark:]
        return them, hoglin

    def feasts(dance: bool) -> list:
        them, hoglin = hunts()
        assert _piglins_dance_at(_game_time(a) + 1) == dance, _game_time(a)
        mark = len(a.sounds)
        run_command(a, "damage @e[tag=h,limit=1] 1000 minecraft:generic")
        step_game(a, 1)
        for e in them[:2]:
            memory = _memories(a, e)
            assert _place(a, e, "celebrate_location") == tuple(math.floor(v) for v in hoglin.pos), memory
            assert (memory["attack_target"], memory["angry_at"], memory["dancing"]) == ("-", "-", "true (ttl)" if dance else "-"), memory
            assert _piglin_is_at(a, e) == {"core", "celebrate"} and _piglin_shows(e, "kIsDancing") == dance, (_brain(a, e), e.data)
        assert _piglin_heard_since(a, mark, "kEntityPiglinCelebrate") == 2, a.sounds[mark:]
        return them

    feasts(False)
    # (The time of a world that is new is no time to dance before its 4096th tick: from the 4608th they do, for six hundred.)
    _piglins_gone(a)
    sprint(srv, a, 4700 - _game_time(a))
    them = feasts(True)
    step_game(a, 300)
    assert [_piglin_shows(e, "kIsDancing") for e in them] == [True, True, False]
    step_game(a, 1)
    assert not any(_piglin_shows(e, "kIsDancing") for e in them) and _piglin_is_at(a, them[0]) == {"core", "idle"}, _brain(a, them[0])

    # ---- one that does not hunt, one that is not to be hunted, and one that sees another who has hunted of late: then neither does
    HUNTED = ',Brain:{memories:{"minecraft:hunted_recently":{value:1b,ttl:100000L}}}'
    for piglins, hoglins in (((",CannotHunt:1b",), ""), (("",), ",CannotBeHunted:1b"), (("", HUNTED), "")):
        _piglins_gone(a)
        them = [_piglin(a, x, z + 3 * i, more) for i, more in enumerate(piglins)]
        _mob(a, "kHoglin", f"summon hoglin {x + 5} {y} {z} {{{SAFE}{hoglins}}}")
        step_game(a, SETTLED + 2)
        for e in them:
            memory = _memories(a, e)
            assert memory["visible_adult_hoglin_count"] == "1" and (memory["angry_at"], memory["attack_target"]) == ("-", "-"), memory
        assert _memories(a, them[0])["hunted_recently"] == "-"

    # ---- who kills one with its own hand has hunted, whatever it did that for (RememberIfHoglinWasKilled): here it was hit
    _piglins_gone(a)
    piglin = _piglin(a, x, z, GOLDEN_SWORD_IN_HAND + ',CannotHunt:1b,Tags:["p"]')
    hoglin = _mob(a, "kHoglin", f'summon hoglin {x + 1.5} {y} {z} {{NoAI:1b,Health:1f,Tags:["h"]}}')
    step_game(a, SETTLED)
    run_command(a, "damage @e[tag=p,limit=1] 1 minecraft:mob_attack by @e[tag=h,limit=1]")
    step_game(a, 1)
    assert _memories(a, piglin)["hunted_recently"] == "-" and _memories(a, piglin)["angry_at"] != "-", _memories(a, piglin)
    # (The blow has knocked it out of its reach: two blocks, at 0.26 a tick.)
    run_command(a, "attribute @e[tag=p,limit=1] minecraft:movement_speed base reset")
    assert _until(a, lambda: _memories(a, piglin)["hunted_recently"] == "true (ttl)", 40) is not None, _memories(a, piglin)
    assert a.damage_events[-1][:4] == (hoglin.id, mc.DAMAGE_TYPE["minecraft:mob_attack"], piglin.id, piglin.id), a.damage_events[-1]


@test()
def test_piglins_keep_away_from_some(srv: Server):
    """What a piglin flees from: a zombified piglin it is within six blocks of, heard, until that one is not to be seen any more
    (avoidZombified, wantsToStopFleeing); a young one also from a wither skeleton (babyAvoidNemesis), after which a grown one is.
    And it keeps away from a soul campfire that burns, not from one that is out (PiglinSpecificSensor.isValidRepellent)."""
    a = brain_start(srv)
    x, y, z = SPAWN[0] + 8, SPAWN[1], SPAWN[2]
    _mob(a, "kZombifiedPiglin", f"summon zombified_piglin {x} {y} {z} {{NoAI:1b}}")
    near, far = _piglin(a, x + 4, z), _piglin(a, x - 7, z)
    mark = len(a.sounds)
    step_game(a, SETTLED)
    assert _memories(a, far)["nearest_visible_zombified"] == _memories(a, near)["nearest_visible_zombified"] != "-", _memories(a, far)
    assert _piglin_is_at(a, near) == {"core", "avoid"} and _memories(a, near)["avoid_target"].endswith(" (ttl)"), _brain(a, near)
    assert _piglin_is_at(a, far) == {"core", "idle"} and _memories(a, far)["avoid_target"] == "-", _brain(a, far)
    assert _piglin_heard_since(a, mark, "kEntityPiglinRetreat") >= 1, a.sounds[mark:]
    # (It flees for five seconds at the least, of which it has had two: that it is at ease within the turns of two sensors is that it
    # has seen that there is nobody.)
    run_command(a, "kill @e[type=zombified_piglin]")
    assert _until(a, lambda: _piglin_is_at(a, near) == {"core", "idle"}, 42) is not None, _brain(a, near)

    # Nor is one that is near them after anybody, which the other is (findNearestValidAttackTarget begins with isNearZombified).
    _piglins_gone(a)
    _mob(a, "kZombifiedPiglin", f"summon zombified_piglin {x} {y} {z} {{NoAI:1b}}")
    near, far = _piglin(a, x + 4, z), _piglin(a, x, z - 7)
    change_mode(a, "gamemode survival")
    step_game(a, SETTLED + 2)
    for e, attacks, does in ((near, "-", "avoid"), (far, "Alice", "fight")):
        memory = _memories(a, e)
        assert memory["nearest_targetable_player_not_wearing_gold"] == "Alice" and memory["attack_target"] == attacks, memory
        assert _piglin_is_at(a, e) == {"core", does}, _brain(a, e)
    change_mode(a, "gamemode creative")

    _piglins_gone(a)
    _mob(a, "kWitherSkeleton", f"summon wither_skeleton {x} {y} {z} {{NoAI:1b}}")
    grown, young = _piglin(a, x + 5, z), _piglin(a, x - 5, z, ",IsBaby:1b")
    step_game(a, SETTLED)
    assert _piglin_is_at(a, grown) == {"core", "fight"} and _memories(a, grown)["avoid_target"] == "-", _brain(a, grown)
    assert _piglin_is_at(a, young) == {"core", "avoid"} and _memories(a, young)["attack_target"] == "-", _brain(a, young)

    _piglins_gone(a)
    fire = (math.floor(x) + 3, math.floor(y), math.floor(z))
    setblock(a, fire, "soul_campfire[lit=false]")
    one = _piglin(a, x, z, ',Tags:["one"]')
    step_game(a, 21)
    assert _place(a, one, "nearest_repellent") is None, _memories(a, one)
    setblock(a, fire, "soul_campfire[lit=true]")
    step_game(a, 20)
    assert _place(a, one, "nearest_repellent") == fire, _memories(a, one)
    # (It goes eight blocks from it; a stroll it had chosen before is over within 250 ticks: MoveToTargetSink.)
    run_command(a, "attribute @e[tag=one,limit=1] minecraft:movement_speed base reset")
    assert _until(a, lambda: _flat_distance(one, fire[0] + 0.5, fire[2] + 0.5) > 7.0, 400) is not None, (one.pos, _memories(a, one))


@test()
def test_piglins_flee_when_hoglins_are_more(srv: Server):
    """PiglinAi.wasHurtBy: a piglin that a hoglin hurts flees from it, heard, with every piglin it sees, where it sees more hoglins than
    piglins and itself (hoglinsOutnumberPiglins, broadcastRetreat) - and does not hunt for a while; of as many they are not afraid."""
    a = brain_start(srv)
    x, y, z = SPAWN[0] + 6, SPAWN[1], SPAWN[2]

    def hurt_beside(hoglins: int) -> tuple:
        """Two, of whom neither hunts of its own accord, beside so many hoglins, one of which hurts the first; how many are heard to flee."""
        _piglins_gone(a)
        them = [_piglin(a, x, z + dz, f',CannotHunt:1b,Tags:["p{dz}"]') for dz in (0, 3)]
        for i in range(hoglins):
            _mob(a, "kHoglin", f'summon hoglin {x + 6} {y} {z - 3 + 3 * i} {{{SAFE},Tags:["h{i}"]}}')
        step_game(a, SETTLED)
        assert _memories(a, them[0])["visible_adult_hoglin_count"] == str(hoglins), _memories(a, them[0])
        mark = len(a.sounds)
        run_command(a, "damage @e[tag=p0,limit=1] 1 minecraft:mob_attack by @e[tag=h0,limit=1]")
        step_game(a, 1)
        return them, _piglin_heard_since(a, mark, "kEntityPiglinRetreat")

    # Two hoglins, and two piglins: "hoglinCount > piglinCount + 1" is not so.
    them, heard = hurt_beside(2)
    assert _piglin_is_at(a, them[0]) == {"core", "fight"} and _memories(a, them[0])["avoid_target"] == "-" and heard == 0, _brain(a, them[0])
    them, heard = hurt_beside(3)
    assert heard == 2, heard
    for e in them:
        memory = _memories(a, e)
        assert _piglin_is_at(a, e) == {"core", "avoid"} and memory["avoid_target"].endswith(" (ttl)"), _brain(a, e)
        assert (memory["hunted_recently"], memory["attack_target"], memory["angry_at"]) == ("true (ttl)", "-", "-"), memory
    # They are fewer: as soon as it has seen that, it is at ease (piglinsEqualOrOutnumberHoglins). It flees for five seconds at the least.
    run_command(a, "kill @e[tag=h2]")
    assert _until(a, lambda: _piglin_is_at(a, them[0]) == {"core", "idle"}, 42) is not None, _brain(a, them[0])


@test()
def test_piglins_a_young_one_that_is_hit_flees(srv: Server):
    """PiglinAi.wasHurtBy, of a young one: it flees from whoever hit it for five seconds, heard, and is angry at nobody; the grown ones that
    are about it are, though that one wears gold (broadcastAngerTarget)."""
    a = _piglins_start(srv)
    x, y, z = SPAWN
    young, grown = _piglin(a, x + 5, z, ',IsBaby:1b,Tags:["young"]'), _piglin(a, x + 5, z + 4)
    step_game(a, SETTLED)
    mark = len(a.sounds)
    run_command(a, "damage @e[tag=young,limit=1] 1 minecraft:player_attack by Alice")
    step_game(a, 1)
    memory = _memories(a, young)
    assert _piglin_is_at(a, young) == {"core", "avoid"} and memory["avoid_target"] == "Alice (ttl)", _brain(a, young)
    assert (memory["angry_at"], memory["attack_target"]) == ("-", "-") and _piglin_heard_since(a, mark, "kEntityPiglinRetreat") == 1, memory
    assert _memories(a, grown)["angry_at"] == "Alice (ttl)" and _piglin_is_at(a, grown) == {"core", "fight"}, _brain(a, grown)
    # (BABY_FLEE_DURATION_AFTER_GETTING_HIT, a hundred ticks: this one, and ninety-nine; gone in the one behind them.)
    assert _until(a, lambda: _piglin_is_at(a, young) == {"core", "idle"}, 105) == 100, _brain(a, young)


@test()
def test_piglins_come_for_gold_that_lies_there(srv: Server):
    """GoToWantedItem of a piglin's brain: gold that it sees within nine blocks it goes to, and takes; and gives something for it, as for what
    it got out of a hand."""
    a = brain_start(srv)
    x, y, z = SPAWN
    piglin = _mob(a, "kPiglin", f"summon piglin {x + 10} {y} {z} {{OnGround:1b,IsImmuneToZombification:1b}}")
    step_game(a, 2)
    ingot = _mob(a, "kItem", f'summon item {x + 4} {y} {z} {{Item:{{id:"minecraft:gold_ingot"}}}}')
    took = lambda: any(name == "take_item_entity" and eid == ingot.id and what[0] == piglin.id for name, eid, what in a.entity_log)      # noqa: E731
    # Twenty ticks at the most until it sees it, in which it may have strolled two blocks away (0.095 a tick: 0.21 squared, by 0.98, by
    # 1/(1 - 0.546)); then eight at the most, at 0.26 a tick (0.35 squared): thirty more, and some to turn.
    assert _until(a, took, 60) is not None, (piglin.pos, _brain(a, piglin))
    step_game(a, 1)             # (what it holds is told in the tick behind that one)
    assert piglin.equipment.get(OFFHAND) == plain("kGoldIngot") and not of_type(a, "kItem"), (piglin.equipment, of_type(a, "kItem"))
    # It took it behind its brain's tick: it remembers that for a hundred and nineteen, this one with them, and gives in the one behind.
    assert _until(a, lambda: of_type(a, "kItem"), 125) == 119, _brain(a, piglin)


@test()
def test_piglins_young_ones_ride_young_hoglins(srv: Server):
    """babySometimesRideBabyHoglin, Mount: a young piglin that sees a young hoglin wants to ride it after ten to forty seconds, gets on
    when it is a block from it, and off as soon as it is hurt (DismountOrSkipMounting: wantsToStopRiding)."""
    a = brain_start(srv)
    x, y, z = SPAWN[0] + 4, SPAWN[1], SPAWN[2]
    hoglin = _mob(a, "kHoglin", f"summon hoglin {x} {y} {z} {{{SAFE},Age:-24000}}")
    young = _piglin(a, x + 0.8, z, ',IsBaby:1b,Tags:["young"]')
    grown = _piglin(a, x - 3, z, ",CannotHunt:1b")
    # (Its sensor's first turn, up to eight hundred ticks from it on, and as long as it takes to give up a stroll it has no speed for:
    # Mount asks that there is no WALK_TARGET, and MoveToTargetSink holds on to one for two hundred and fifty.)
    for _ in range(60):
        step_game(a, 20)
        if hoglin.passengers:
            break
    assert hoglin.passengers == [young.id], (_brain(a, young), hoglin.passengers)
    assert _piglin_is_at(a, young) == {"core", "ride"} and _memories(a, young)["ride_target"].endswith(" (ttl)"), _brain(a, young)
    assert _memories(a, grown)["ride_target"] == "-", _memories(a, grown)
    run_command(a, "damage @e[tag=young,limit=1] 1 minecraft:generic")
    assert _until(a, lambda: not hoglin.passengers, 22) is not None, _brain(a, young)      # (HURT_BY is its sensor's: once in twenty ticks)
    assert _memories(a, young)["ride_target"] == "-", _memories(a, young)


@test()
def test_piglins_become_zombified_outside_the_nether(srv: Server):
    """AbstractPiglin.customServerAiStep: outside the nether one counts, and with its 301st tick it is a zombified piglin where it stood,
    heard: with its name and all it holds and wears, picking up what it finds, sick for ten seconds; what it carried lies there. A
    young one is a young one, a brute one like any other. One that is immune counts nothing, one that does not think stands still, and
    in peace nobody becomes one."""
    a = brain_start(srv)
    x, y, z = SPAWN[0] + 4, SPAWN[1], SPAWN[2]
    THEIRS = ',CustomName:"Gus",equipment:{mainhand:{id:"minecraft:golden_sword"},feet:{id:"minecraft:golden_boots"}}' \
             ',Inventory:[{id:"minecraft:gold_nugget",count:7}]'
    turns = lambda kind, tag, dz, more, time=290: _mob(a, kind, f"summon {_item_id(kind)} {x} {y} {z + dz} "        # noqa: E731
                                                       f'{{{NO_SPEED},OnGround:1b,TimeInOverworld:{time},Tags:["{tag}"]{more}}}')
    turns("kPiglin", "grown", 0, THEIRS)
    turns("kPiglin", "young", 4, ",IsBaby:1b")
    turns("kPiglinBrute", "brute", -4, ',equipment:{mainhand:{id:"minecraft:golden_axe"}}')
    stay = {turns("kPiglin", "immune", 8, ",IsImmuneToZombification:1b").id, turns("kPiglin", "still", -8, ",NoAI:1b").id}
    counted = lambda *tags: [_entity_tag(a, f"@e[tag={tag},limit=1]", "TimeInOverworld") for tag in tags]       # noqa: E731
    step_game(a, 10)
    assert counted("grown", "young", "brute", "immune", "still") == ["300", "300", "300", "0", "290"]
    assert not of_type(a, "kZombifiedPiglin")
    mark = len(a.sounds)
    step_game(a, 1)
    assert set(of_type(a, "kPiglin")) == stay and not of_type(a, "kPiglinBrute"), a.entities
    made = {round(e.pos[2] - z): e for e in of_type(a, "kZombifiedPiglin").values()}
    assert set(made) == {0, 4, -4} and all(e.pos[0] == x for e in made.values()), [e.pos for e in made.values()]
    assert _piglin_heard_since(a, mark, "kEntityPiglinConvertedToZombified") == 2, a.sounds[mark:]
    assert _piglin_heard_since(a, mark, "kEntityPiglinBruteConvertedToZombified") == 1, a.sounds[mark:]
    kept = lambda tag, path: _entity_tag(a, f"@e[tag={tag},limit=1]", path)     # noqa: E731
    assert [kept("grown", key) for key in ("CustomName", "equipment.mainhand.id", "equipment.feet.id", "CanPickUpLoot", "IsBaby")] == \
        ['"Gus"', '"minecraft:golden_sword"', '"minecraft:golden_boots"', "1b", "0b"]
    # (It is as it was made: its first tick is the next.)
    assert (kept("grown", "active_effects[0].id"), kept("grown", "active_effects[0].duration")) == ('"minecraft:nausea"', "200")
    assert kept("brute", "equipment.mainhand.id") == '"minecraft:golden_axe"'
    assert kept("young", "IsBaby") == "1b" and made[4].data[mc.ZOMBIE_DATA["kBaby"]] == (mc.SERIALIZER["kBoolean"], True), made[4].data
    (nuggets,) = items_of(a, "kGoldNugget")
    assert nuggets.data[D_ITEM][1] == plain("kGoldNugget", 7) and len(of_type(a, "kItem")) == 1, of_type(a, "kItem")

    _piglins_gone(a)
    run_command(a, "difficulty peaceful")
    calm = turns("kPiglin", "calm", 0, "", 299)
    mark = len(a.sounds)
    step_game(a, 4)
    assert set(of_type(a, "kPiglin")) == {calm.id} and not of_type(a, "kZombifiedPiglin") and counted("calm") == ["303"], a.entities
    assert _piglin_heard_since(a, mark, "kEntityPiglinConvertedToZombified") == 0, a.sounds[mark:]


@test()
def test_piglins_go_to_the_nether_and_come_back(srv: Server):
    """One that turns is safe as soon as it is in the nether: there it counts from nought (AbstractPiglin.customServerAiStep), and what it
    holds, carries, is called and remembers has come with it. Home again it counts anew."""
    a, b = brain_start(srv), srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    settle(a, b)
    b.order, mark = [], len(a.chat)
    a.send("chat_command", mc.mc_str("execute in minecraft:the_nether run tp Bob 8.5 70 8.5"))
    crossed(b, said=False)
    pass_ticks((a, b), lambda _: a.said(mark))
    for line in ("fill 4 69 4 12 69 12 stone", "fill 4 70 4 12 73 12 air"):
        reaches(a, f"execute in minecraft:the_nether run {line}", (b,))
    x, y, z = SPAWN
    piglin = _mob(a, "kPiglin", f'summon piglin {x + 3} {y} {z} {{{NO_SPEED},OnGround:1b,TimeInOverworld:290,CannotHunt:1b,CustomName:"Gus",Tags:["p"],'
                                'equipment:{mainhand:{id:"minecraft:crossbow"},head:{id:"minecraft:golden_helmet"}},'
                                'Inventory:[{id:"minecraft:gold_nugget",count:7},{id:"minecraft:clock",count:1}],'
                                'Brain:{memories:{"minecraft:hunted_recently":{value:1b,ttl:900L}}}}')

    def told(path: str, where: str) -> str:
        (said,) = reaches(a, f"execute in minecraft:{where} run data get entity @e[tag=p,limit=1] {path}", (b,))
        return shown(said["with"][-1])

    HAS = ("CustomName", "CannotHunt", "equipment", "Inventory", "PersistenceRequired")
    LEFT = 'Brain.memories."minecraft:hunted_recently".ttl'
    step_game(a, 5)
    before = [told(path, "overworld") for path in HAS]
    assert before[0] == '"Gus"' and "clock" in before[3] and told("TimeInOverworld", "overworld") == "295", (before, told("TimeInOverworld", "overworld"))
    reaches(a, "execute in minecraft:the_nether run tp @e[tag=p] 10.5 70 8.5", (b,))
    pass_ticks((a, b), lambda _: of_type(b, "kPiglin") and piglin.id not in a.entities)
    step_game(a, 20)                        # (six ticks more at home, and it is another)
    settle(a, b)
    assert len(of_type(b, "kPiglin")) == 1 and not of_type(b, "kZombifiedPiglin"), b.entities
    assert [told(path, "the_nether") for path in HAS] == before and told("TimeInOverworld", "the_nether") == "0"
    assert told(LEFT, "the_nether") == "875L", told(LEFT, "the_nether")
    reaches(a, f"execute in minecraft:overworld run tp @e[tag=p] {x + 3} {y} {z}", (b,))
    pass_ticks((a, b), lambda _: of_type(a, "kPiglin") and not of_type(b, "kPiglin"))
    step_game(a, 3)
    assert [told(path, "overworld") for path in HAS] == before and told("TimeInOverworld", "overworld") == "3", told("TimeInOverworld", "overworld")


@test()
def test_piglins_come_armed(srv: Server):
    """Piglin.finalizeSpawn, by an egg: one in five is young, and holds and wears nothing; the others have a crossbow, a golden sword or a
    golden spear, and here and there a piece of golden armour in its place. None hunts for the first half a minute to two minutes. A
    brute has its golden axe, and remembers where it was made. An egg used on one of its kind makes a young piglin, a fifth faster than
    a grown one, and no brute."""
    a = brain_start(srv)
    x, y, z = SPAWN
    made = _brood(a, "piglin", "", 60, 20000)
    young = [e for e in made if _piglin_shows(e, "kBaby")]
    grown = [e for e in made if not _piglin_shows(e, "kBaby")]
    assert 1 <= len(young) <= 40 and not any(e.equipment for e in young), (len(young), [e.equipment for e in young])       # (never, else)
    held = {e.equipment[MAINHAND][0] for e in grown}
    assert {I["kCrossbow"], I["kGoldenSword"]} <= held <= {I["kCrossbow"], I["kGoldenSword"], I["kGoldenSpear"]}, held
    GOLDEN = {HEAD: I["kGoldenHelmet"], CHEST: I["kGoldenChestplate"], LEGS: I["kGoldenLeggings"], FEET: I["kGoldenBoots"]}
    worn = [(slot, stack[0]) for e in grown for slot, stack in e.equipment.items() if slot != MAINHAND]
    assert all(GOLDEN.get(slot) == item for slot, item in worn), worn
    said = _ask_all(a, [f'data get entity {_dashed(e)} Brain.memories."minecraft:hunted_recently".ttl' for e in made])
    waits = [int(shown(m["with"][-1]).rstrip("L")) for m in said]
    assert all(600 <= wait <= 2400 for wait in waits) and len(set(waits)) > 10, waits

    brutes = _brood(a, "piglin_brute", "", 4, 20100)
    assert all(e.equipment == {MAINHAND: plain("kGoldenAxe")} for e in brutes), [e.equipment for e in brutes]
    said = _ask_all(a, [f'data get entity {_dashed(e)} Brain.memories."minecraft:home".value.pos' for e in brutes])
    assert [shown(m["with"][-1]) for m in said] == ["[I; %d, %d, %d]" % tuple(math.floor(v) for v in e.pos) for e in brutes], said

    _piglins_gone(a)
    mother, brute = _piglin(a, x + 2, z), _piglin(a, x - 2, z, kind="piglin_brute")
    _use_on(a, mother, I["kPiglinSpawnEgg"])
    (child,) = [e for e in of_type(a, "kPiglin").values() if e.id != mother.id]
    assert _piglin_shows(child, "kBaby") and child.pos == mother.pos and not child.equipment, (child.data, child.pos)
    assert abs(_attribute(a, [child], "movement_speed get")[0] - 0.35 * 1.2) < 1e-6
    _use_on(a, brute, I["kPiglinBruteSpawnEgg"])
    assert list(of_type(a, "kPiglinBrute")) == [brute.id], of_type(a, "kPiglinBrute")


@test()
def test_piglins_leave_all_they_carry(srv: Server):
    """Piglin.dropCustomDeathLoot: what one had in its pocket lies where it died - a young one's too - unless the rule mob_drops is off."""
    a = brain_start(srv)
    x, y, z = SPAWN
    CARRIED = ',Inventory:[{id:"minecraft:gold_nugget",count:7},{id:"minecraft:porkchop",count:2}],Tags:["p"]'
    for more, rule, leaves in (("", "true", {("kGoldNugget", 7), ("kPorkchop", 2)}), (",IsBaby:1b", "true", {("kGoldNugget", 7), ("kPorkchop", 2)}),
                               ("", "false", set())):
        _piglins_gone(a)
        if rule == "false":
            run_command(a, "gamerule minecraft:mob_drops false")
        _piglin(a, x + 3, z, CARRIED + more)
        step_game(a, 2)
        run_command(a, "damage @e[tag=p,limit=1] 1000 minecraft:generic")
        settle(a)
        names = {v: k for k, v in I.items()}
        lie = {(names[e.data[D_ITEM][1][0]], e.data[D_ITEM][1][1]) for e in of_type(a, "kItem").values()}
        assert lie == leaves, (more, rule, lie)


@test()
def test_piglins_give_up_what_they_cannot_reach(srv: Server):
    """StartAdmiringItemIfSeen, StopAdmiringIfTiredOfTryingToReachItem, StopAdmiringIfItemTooFarAway: gold a piglin sees and does not come to -
    this one stands four blocks off - it is about for ten seconds, and then for ten more no more; and one that is gone it lets be."""
    a = brain_start(srv)
    x, y, z = SPAWN[0] + 4, SPAWN[1], SPAWN[2]
    piglin = _piglin(a, x, z)
    step_game(a, 2)
    mark = len(a.sounds)
    run_command(a, f'summon item {x + 4} {y} {z} {{Item:{{id:"minecraft:gold_ingot"}}}}')
    about_it = lambda: "admire_item" in _piglin_is_at(a, piglin)        # noqa: E731
    assert _until(a, about_it, 21) is not None, _brain(a, piglin)
    assert _piglin_heard_since(a, mark, "kEntityPiglinAdmiringItem") == 1 and _memories(a, piglin)["nearest_visible_wanted_item"] != "-", _memories(a, piglin)
    # It counts from nought in the tick behind this one, and has had enough where it finds more than two hundred: in the 203rd. (That it
    # is about it is a memory of 119 ticks, made anew in the tick it is gone in.)
    assert _until(a, lambda: not about_it(), 210) == 203, _memories(a, piglin)
    memory = _memories(a, piglin)
    assert (memory["admiring_item"], memory["disable_walk_to_admire_item"], memory["time_trying_to_reach_admire_item"]) == ("-", "true (ttl)", "-"), memory
    assert _until(a, about_it, 210) == 201, _memories(a, piglin)
    run_command(a, "kill @e[type=item]")
    assert _until(a, lambda: not about_it(), 21) is not None, _memories(a, piglin)


@test()
def test_piglins_come_through_a_door(srv: Server):
    """AbstractPiglin.applyOpenDoorsAbility, InteractWithDoor, MeleeAttack: a piglin that a player hit comes after them, gold or no gold, by a
    door that is shut, and hits with its golden sword: eight, five of its own and three of the sword's, of which golden boots
    keep off a hundred and twenty-fifth (CombatRules.getDamageAfterAbsorb: of an armour of one at least a fifth counts, of 25)."""
    a = brain_start(srv)
    x, y, z = SPAWN
    give(a, 8, I["kGoldenBoots"])
    change_mode(a, "gamemode survival")
    for walls in ("12 -60 3 20 -57 3", "12 -60 13 20 -57 13", "20 -60 3 20 -57 13", "12 -60 3 12 -57 13"):
        run_command(a, f"fill {walls} stone")
    door = (12, -60, 8)
    setblock(a, (12, -59, 8), "air")
    setblock(a, door, "oak_door[half=lower,facing=west]")
    setblock(a, (12, -59, 8), "oak_door[half=upper,facing=west]")
    piglin = _mob(a, "kPiglin", f'summon piglin {x + 8} {y} {z} {{OnGround:1b,IsImmuneToZombification:1b,Tags:["p"]{GOLDEN_SWORD_IN_HAND}}}')
    step_game(a, 3)
    run_command(a, "damage @e[tag=p,limit=1] 1 minecraft:player_attack by Alice")
    whole, moved = a.health, []
    for _ in range(200):
        moved += [pos for pos in step_game(a, 1) if pos == door]
        if a.health < whole:
            break
    assert moved and piglin.pos[0] < door[0], (piglin.pos, _brain(a, piglin))
    assert abs(whole - a.health - 8.0 * (1.0 - 0.2 / 25.0)) < 1e-4, (whole, a.health)
    assert a.damage_events[-1][:4] == (a.entity_id, mc.DAMAGE_TYPE["minecraft:mob_attack"], piglin.id, piglin.id), a.damage_events[-1]


@test()
def test_piglins_run_you_down_with_a_spear(srv: Server):
    """SpearApproach, SpearAttack in a piglin's brain: one with a golden spear hits nobody with it (canUseNonMeleeWeapon: what is a
    KINETIC_WEAPON): it holds it out, runs at whom it is after and hurts them by that, and is on past them."""
    a = brain_start(srv)
    x, y, z = SPAWN
    change_mode(a, "gamemode survival")
    piglin = _mob(a, "kPiglin", f'summon piglin {x + 9} {y} {z} {{OnGround:1b,IsImmuneToZombification:1b,'
                  'equipment:{mainhand:{id:"minecraft:golden_spear"}}}')
    holds_out = lambda: piglin.data.get(mc.DATA["kLivingEntityFlags"], (0, 0))[1] & 1       # noqa: E731
    # (By the 42nd tick, if it has not strolled further than ten blocks from her in the first forty: then it comes as near first.)
    assert _until(a, holds_out, SETTLED + 30) is not None, _brain(a, piglin)
    whole = a.health
    assert _until(a, lambda: a.health < whole, 120) is not None, (piglin.pos, _brain(a, piglin))
    assert a.damage_events[-1][:4] == (a.entity_id, mc.DAMAGE_TYPE["minecraft:spear"], piglin.id, piglin.id), a.damage_events[-1]
    assert _until(a, lambda: _flat_distance(piglin, x, z) > 4.0, 80) is not None and holds_out(), piglin.pos


@test()
def test_piglins_brutes_go_home(srv: Server):
    """StrollToPoi, StrollAroundPoi (PiglinBruteAi.createIdleMovementBehaviors): a brute goes back to where it was made - HOME, a tag's here -
    from wherever it is. Four that start side by side, each with its home twelve blocks off to another side: all of them come to it.
    (Two in five of what such a one may be about next. By a simulation of its strolls - not by watching one - half of them are there
    after some two hundred ticks and three of three hundred thousand are not after three thousand; who only strolls passes by there
    three times in ten, and four of four once in some hundred and fifty runs.)"""
    a = brain_start(srv)
    x, y, z = (math.floor(v) for v in SPAWN)
    homes = [(x + 14, z), (x - 14, z), (x, z + 14), (x, z - 14)]
    brutes = []
    for hx, hz in homes:
        home = f'"minecraft:home":{{value:{{dimension:"minecraft:overworld",pos:[I;{hx},{y},{hz}]}}}}'
        at = (x + 0.5 + (hx - x) / 7, y, z + 0.5 + (hz - z) / 7)
        brutes.append(_mob(a, "kPiglinBrute", "summon piglin_brute %s %s %s {OnGround:1b,IsImmuneToZombification:1b,Brain:{memories:{%s}}}" % (*at, home)))
    there: set = set()
    for _ in range(300):
        step_game(a, 10)
        there |= {i for i, (e, (hx, hz)) in enumerate(zip(brutes, homes)) if _flat_distance(e, hx + 0.5, hz + 0.5) < 3.0}
        if len(there) == 4:
            break
    assert there == {0, 1, 2, 3}, [(e.pos, home) for e, home in zip(brutes, homes)]


@test()
def test_piglins_shoot_and_step_back(srv: Server):
    """CrossbowAttack, BackUpIfTooClose: a piglin with a crossbow is seen to load it, and shoots at whom it is after from where it stands;
    from who is within five blocks it steps back meanwhile."""
    a = brain_start(srv)
    x, y, z = SPAWN
    change_mode(a, "gamemode survival")
    archer = _piglin(a, x + 6, z, CROSSBOW_IN_HAND)
    loads = lambda: _piglin_shows(archer, "kIsChargingCrossbow")        # noqa: E731
    assert _until(a, loads, SETTLED + 3) is not None, _brain(a, archer)
    assert _until(a, lambda: not loads(), 28) is not None, _brain(a, archer)        # (CrossbowItem.getChargeDuration: 25)
    mark = len(a.sounds)
    assert _until(a, lambda: of_type(a, "kArrow"), 45) is not None, _brain(a, archer)        # ("20 + random.nextInt(20)")
    (arrow,) = of_type(a, "kArrow").values()
    assert arrow.object_data == archer.id and arrow.spawned[1][0] < -1.0, (arrow.object_data, arrow.spawned)
    assert _piglin_heard_since(a, mark, "kItemCrossbowShoot") == 1, a.sounds[mark:]

    _piglins_gone(a)
    run_command(a, "effect give @s instant_health 1 4")
    shy = _piglin(a, x + 3, z, CROSSBOW_IN_HAND + ',Tags:["shy"]')
    assert _until(a, lambda: _memories(a, shy)["attack_target"] == "Alice", SETTLED) is not None, _brain(a, shy)
    assert _flat_distance(shy, x, z) < 3.1, shy.pos
    run_command(a, "attribute @e[tag=shy,limit=1] minecraft:movement_speed base reset")
    assert _until(a, lambda: _flat_distance(shy, x, z) > 4.7, 120) is not None, (shy.pos, _brain(a, shy))


@test()
def test_piglins_a_brute_is_not_bought(srv: Server):
    """PiglinBruteAi: a brute is after any player it sees, in gold or not, heard angry, and tells every grown piglin about it when a player hits
    it - who are after them then, gold or no gold -, and nobody when a piglin does (wasHurtBy). A gold ingot it neither takes out of a
    hand nor up; a golden axe it does (PiglinBrute.wantsToPickUp)."""
    a = brain_start(srv)
    x, y, z = SPAWN
    give(a, 8, I["kGoldenBoots"])
    give(a, 36, I["kGoldIngot"], 2)
    hold(a, 0)
    brute = _piglin(a, x + 3, z, ',Tags:["b"]', kind="piglin_brute")
    step_game(a, SETTLED)
    for item in ("gold_ingot", "golden_axe"):
        run_command(a, f'summon item {x + 3} {y} {z} {{Item:{{id:"minecraft:{item}"}}}}')
    step_game(a, 3)
    assert brute.equipment == {MAINHAND: plain("kGoldenAxe")} and [e.data[D_ITEM][1] for e in of_type(a, "kItem").values()] == [plain("kGoldIngot")], \
        (brute.equipment, of_type(a, "kItem"))
    run_command(a, "kill @e[type=item]")
    # (The piglin comes now, and not before: one that saw the ingot admires it until it looks about it again, however angry.)
    piglin = _piglin(a, x + 3, z + 4, ',Tags:["p"]')
    step_game(a, SETTLED)
    _use_on(a, brute, None)
    step_game(a, 1)
    assert OFFHAND not in brute.equipment
    run_command(a, "damage @e[tag=b,limit=1] 1 minecraft:mob_attack by @e[tag=p,limit=1]")
    step_game(a, 1)
    assert _memories(a, brute)["angry_at"] == "-" and _piglin_is_at(a, brute) == {"core", "idle"}, _brain(a, brute)

    mark = len(a.sounds)
    change_mode(a, "gamemode survival")
    assert _count_of(a, 36) == 2
    assert _until(a, lambda: _memories(a, brute)["attack_target"] == "Alice", 21) is not None, _brain(a, brute)
    assert _piglin_is_at(a, brute) == {"core", "fight"} and _piglin_heard_since(a, mark, "kEntityPiglinBruteAngry") >= 1, (_brain(a, brute), a.sounds[mark:])
    assert _memories(a, piglin)["attack_target"] == "-", _memories(a, piglin)
    settle(a, ticks=12)         # (a blow in the ten ticks behind the last hurts nobody)
    step_game(a, 11)
    run_command(a, "damage @e[tag=b,limit=1] 1 minecraft:player_attack by Alice")
    step_game(a, 1)
    assert _memories(a, piglin)["angry_at"] == "Alice (ttl)" and _piglin_is_at(a, piglin) == {"core", "fight"}, _brain(a, piglin)
