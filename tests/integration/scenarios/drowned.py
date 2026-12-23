# SPDX-License-Identifier: GPL-3.0-or-later
# The drowned, the zombie that becomes one, and the zombie villager with a mind (server/mobs/mob_drowned.cpp, mob_zombie_villager.cpp,
# mob_monsters.cpp). What either is made with, how it burns and what it keeps with its chunk is in run.py, beside every other zombie's.
HAT = 'equipment:{head:{id:"minecraft:leather_helmet"}}'        # (it keeps the sun off)
D_DROWNS, D_CURED = mc.ZOMBIE_DATA["kDrownedConversion"], mc.ZOMBIE_VILLAGER_DATA["kConverting"]
SWIMMING_FLAG = 0x10        # Entity.FLAG_SWIMMING


def _drowned(a: Client, x: float, y: float, z: float, *more: str):
    return _mob(a, "kDrowned", f"summon drowned {x} {y} {z} {{{','.join(more)}}}")


def _holding(item: str) -> str:
    return f'equipment:{{mainhand:{{id:"minecraft:{item}"}}}}'


def _ran(a: Client, e, ticks: int, done=lambda: False) -> set:
    """What of its goals it is told to run in some of so many ticks - fewer, if `done` says so before."""
    ran = set()
    for _ in range(ticks):
        step_game(a, 1)
        ran.update(_running(a, e))
        if done():
            break
    return ran


@test()
def test_drowned_throws_its_trident(srv: Server):
    """A drowned with a trident in its hand holds it up (DrownedTridentAttackGoal: startUsingItem) and throws one every forty ticks at
    who is within ten blocks (RangedAttackGoal) - it goes on holding it -, heard (entity.drowned.shoot); none of them is anybody's to take
    up. It hurts by eight. One that holds a fishing rod comes and hits (DrownedAttackGoal). An operator is told its goals as its two methods
    add them: no spear, no village."""
    a = monster_start(srv)
    x, y, z = SPAWN
    change_mode(a, "gamemode survival")
    run_command(a, "effect give @s resistance 1000 4 true")
    one = _drowned(a, x + 8, y, z, NO_SPEED, _holding("trident"), _hurt_by("Alice"), 'Tags:["d"]')
    heard, first, thrown, flying, up = len(a.sounds), None, 0, set(), False
    for tick in range(1, 126):
        step_game(a, 1)
        up = up or bool(one.data.get(mc.DATA["kLivingEntityFlags"], (0, 0))[1] & 1)
        now = set(of_type(a, "kTrident"))
        thrown += len(now - flying)
        flying = now
        if thrown and first is None:
            first = tick
    # (attackTime is -1 as the goal begins: its first tick makes that forty - Mth.lerp(.., 40, 40) -, and forty more count it down.)
    assert up and first == 41 and thrown == 3, (up, first, thrown)
    assert len(of_type(a, "kTrident")) == 3, "somebody took one up"
    assert [s[0] for s in a.sounds[heard:]].count(mc.SOUND["kEntityDrownedShoot"]) == 3, a.sounds[heard:]
    assert "DrownedTridentAttackGoal" in _running(a, one) and "DrownedAttackGoal" not in _running(a, one), _running(a, one)
    assert one.data[mc.MOB_DATA["kMobFlags"]][1] & 4, one.data          # (setAggressive)
    assert _entity_tag(a, "@e[tag=d,limit=1]", "equipment.mainhand.id") == '"minecraft:trident"'
    assert _entity_tag(a, "@e[type=trident,limit=1]", "pickup") == "0b"
    assert _entity_tag(a, "@e[type=trident,limit=1]", "Owner") == _entity_tag(a, "@e[tag=d,limit=1]", "UUID")
    told = _goals_told(a, one)
    assert told == [(4, "ZombieAttackTurtleEggGoal"), (8, "LookAtPlayerGoal"), (8, "RandomLookAroundGoal"), (1, "DrownedGoToWaterGoal"),
                    (2, "DrownedTridentAttackGoal"), (2, "DrownedAttackGoal"), (5, "DrownedGoToBeachGoal"), (6, "DrownedSwimUpGoal"),
                    (7, "RandomStrollGoal")], told

    # Eight points of one that hits. (On normal it is off by six degrees at the most: at eight blocks nearly every one does.)
    run_command(a, "effect clear @s")
    assert a.health == 20.0, a.health
    assert _until(a, lambda: a.health < 20.0, 400) is not None, "ten tridents missed"
    assert a.health == 12.0, a.health
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)

    rod = _drowned(a, x + 5, y, z, _holding("fishing_rod"), _hurt_by("Alice"))
    ran = _ran(a, rod, 200, lambda: a.health < 12.0)
    assert a.health == 9.0 and "DrownedAttackGoal" in ran and "DrownedTridentAttackGoal" not in ran, (a.health, ran)


@test()
def test_drowned_minds_who_is_on_land_by_night_alone(srv: Server):
    """Drowned.okTarget: by day it goes for nobody who is not in water, whoever hurt it; for who is it does. By night it goes for
    anybody."""
    a = monster_start(srv, night=False)
    x, y, z = SPAWN
    change_mode(a, "gamemode survival")
    run_command(a, "effect give @s resistance 1000 4 true")
    one = _drowned(a, x + 5, y, z, NO_SPEED, HAT, _hurt_by("Alice"))
    ran = _ran(a, one, 80)
    assert ran and "DrownedAttackGoal" not in ran, ran
    setblock(a, tuple(math.floor(v) for v in SPAWN), "water")
    # (MeleeAttackGoal looks once in twenty ticks.)
    ran = _ran(a, one, 60, lambda: "DrownedAttackGoal" in _running(a, one))
    assert "DrownedAttackGoal" in ran, ran
    run_command(a, "kill @e[type=!player]")
    setblock(a, tuple(math.floor(v) for v in SPAWN), "air")
    step_game(a, 80)                    # (what flowed from it is gone)

    run_command(a, "time set 18000")
    one = _drowned(a, x + 5, y, z, NO_SPEED, _hurt_by("Alice"))
    ran = _ran(a, one, 60, lambda: "DrownedAttackGoal" in _running(a, one))
    assert "DrownedAttackGoal" in ran, ran


@test()
def test_drowned_is_in_water_by_day_and_ashore_by_night(srv: Server):
    """DrownedGoToWaterGoal: by day one that is on land goes to water within ten blocks of it. DrownedGoToBeachGoal: by night one in
    the water goes to a block beside it that has two of air over it."""
    a = monster_start(srv, night=False)
    x, y, z = (math.floor(v) for v in SPAWN)
    # A pool a block deep. (Of the blocks it draws ten from, 20 x 8 x 20 about it, 42 are of this: one look in eight finds one.)
    run_command(a, f"fill {x + 4} {y - 1} {z - 3} {x + 9} {y - 1} {z + 3} water")
    one = _drowned(a, x + 13.5, y, z + 0.5, HAT)
    wet = lambda: x + 4 <= one.pos[0] <= x + 10 and z - 3 <= one.pos[2] <= z + 4 and one.pos[1] < y - 0.5       # noqa: E731
    ran = _ran(a, one, 800, wet)
    assert wet() and "DrownedGoToWaterGoal" in ran, (one.pos, ran)
    ran = _ran(a, one, 60)
    assert "DrownedGoToBeachGoal" not in ran, ran
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)

    # (It looks for a beach with its first look, and then once in two hundred to four hundred ticks: MoveToBlockGoal.nextStartTick.)
    run_command(a, "time set 18000")
    one = _drowned(a, x + 6.5, y - 1, z + 0.5)
    ran = _ran(a, one, 4)
    assert "DrownedGoToBeachGoal" in ran and "DrownedGoToWaterGoal" not in ran, ran
    dry = lambda: one.pos[1] > y - 0.01 and not (x + 4.3 <= one.pos[0] <= x + 9.7 and z - 2.7 <= one.pos[2] <= z + 3.7)     # noqa: E731
    assert _until(a, dry, 200) is not None, one.pos


@test()
def test_drowned_swims_up_by_night(srv: Server):
    """DrownedSwimUpGoal: where no day is, one that is more than two blocks under the level of the sea - the nether's is 32 - swims
    up, from place to place (getPosTowards), and is seen to swim (Drowned.updateSwimming: the shared flag). A zombie beside it stands on
    the ground."""
    a = monster_start(srv)
    cross_over(a, "execute in minecraft:the_nether run tp @s 8.5 12 8.5")
    run_command(a, "fill 7 11 7 9 11 9 stone")
    run_command(a, "fill 12 9 3 20 30 13 glass")
    run_command(a, "fill 13 10 4 19 29 12 water")
    a.send("debug_subscription_request", mc.debug_subscription_request("kGoalSelectors"))
    settle(a)
    one = _drowned(a, 16.5, 10, 8.5)
    zombie = _mob(a, "kZombie", f"summon zombie 14.5 10 6.5 {{{NO_SPEED}}}")
    swam = []

    def is_up() -> bool:
        swam.append(bool(one.data.get(D_FLAGS, (0, 0))[1] & SWIMMING_FLAG))
        return one.pos[1] > 22.0

    ran = _ran(a, one, 600, is_up)
    assert one.pos[1] > 22.0 and "DrownedSwimUpGoal" in ran and any(swam), (one.pos, ran, any(swam))
    assert zombie.pos[1] < 10.1 and not zombie.data.get(D_FLAGS, (0, 0))[1] & SWIMMING_FLAG, (zombie.pos, zombie.data)


@test()
def test_drowned_is_what_a_zombie_becomes_under_water(srv: Server):
    """Zombie.drowningTracker: six hundred ticks with its eyes in water, three hundred of shaking (shown), and it is a drowned
    where it stood, heard (level event 1040): with what it held, its name, the doors it breaks, what it takes up, young if it was. A zombie
    villager and a drowned never count (convertsInWater), nor does one that does not think."""
    a = monster_start(srv)
    x, z = math.floor(SPAWN[0]) + 3, math.floor(SPAWN[2]) - 3
    run_command(a, f"fill {x} -63 {z} {x + 8} -61 {z + 6} water")       # (three deep, on the bedrock)
    sword = _holding("iron_sword")
    zombie = _mob(a, "kZombie", f'summon zombie {x + 1.5} -63 {z + 1.5} {{{NO_SPEED},{sword},InWaterTime:595,Tags:["z"],CustomName:"Ra",'
                  "CanBreakDoors:1b,CanPickUpLoot:1b}")
    young = _mob(a, "kZombie", f"summon zombie {x + 4.5} -63 {z + 1.5} {{{NO_SPEED},InWaterTime:595,IsBaby:1b}}")
    idle = _mob(a, "kZombie", f"summon zombie {x + 7.5} -63 {z + 1.5} {{NoAI:1b,InWaterTime:599}}")
    villager = _mob(a, "kZombieVillager", f'summon zombie_villager {x + 1.5} -63 {z + 4.5} {{{NO_SPEED},InWaterTime:599,Tags:["v"]}}')
    drowned = _drowned(a, x + 4.5, -63, z + 4.5, NO_SPEED, "InWaterTime:599")
    shaking = lambda *those: [e.data.get(D_DROWNS, (0, False))[1] for e in those]       # noqa: E731
    step_game(a, 4)
    assert not any(shaking(zombie, young)) and _entity_tag(a, "@e[tag=z,limit=1]", "InWaterTime") == "599"
    step_game(a, 1)
    assert shaking(zombie, young, idle, villager, drowned) == [True, True, False, False, False]
    assert _entity_tag(a, "@e[tag=z,limit=1]", "DrownedConversionTime") == "300"
    step_game(a, 300)
    assert set(of_type(a, "kZombie")) == {zombie.id, young.id, idle.id} and set(of_type(a, "kDrowned")) == {drowned.id}
    mark = len(a.level_events)
    step_game(a, 1)
    assert set(of_type(a, "kZombie")) == {idle.id} and set(of_type(a, "kZombieVillager")) == {villager.id}
    turned = {e.pos[0]: e for i, e in of_type(a, "kDrowned").items() if i != drowned.id}
    assert set(turned) == {x + 1.5, x + 4.5}, [e.pos for e in turned.values()]
    assert sorted(e[0] for e in a.level_events[mark:]) == [1040, 1040], a.level_events[mark:]
    was, small = turned[x + 1.5], turned[x + 4.5]
    assert was.equipment[MAINHAND][0] == I["kIronSword"], was.equipment
    assert small.data[mc.ZOMBIE_DATA["kBaby"]] == (BOOL, True) and mc.ZOMBIE_DATA["kBaby"] not in was.data, (small.data, was.data)
    assert [_entity_tag(a, "@e[tag=z,limit=1]", key) for key in ("CustomName", "CanBreakDoors", "CanPickUpLoot")] == ['"Ra"', "1b", "1b"]
    # (It has the goal for doors that it had: BreakDoorGoal, behind the others.)
    step_game(a, 3)
    assert _goals_told(a, was)[-1] == (1, "BreakDoorGoal") and _goals_told(a, small)[-1][1] != "BreakDoorGoal", _goals_told(a, was)
    assert _entity_tag(a, "@e[tag=v,limit=1]", "InWaterTime") == "599" and not shaking(villager)[0]


@test()
def test_drowned_keeps_its_shell_and_would_have_a_trident(srv: Server):
    """What a drowned makes of what lies by it: a trident is better than an axe that hits harder (getPreferredWeaponType), nothing is
    better than a nautilus shell in its hand (canReplaceCurrentItem), and a spear it leaves (wantsToPickUp)."""
    a = monster_start(srv)
    x, y, z = SPAWN
    lies = 'Item:{{id:"minecraft:{}",count:1}},PickupDelay:0s'
    has = {}
    for i, (held, found) in enumerate((("netherite_axe", "trident"), ("trident", "netherite_axe"), ("nautilus_shell", "trident"),
                                       ("", "iron_spear"), ("", "iron_sword"))):
        at = (x + 4 + 4 * (i % 3), y, z - 4 + 8 * (i // 3))
        has[held, found] = _drowned(a, *at, NO_SPEED, "CanPickUpLoot:1b", *([_holding(held)] if held else []))
        run_command(a, f"summon item {at[0]} {y} {at[2]} {{{lies.format(found)}}}")
    step_game(a, 5)
    holds = {what: e.equipment.get(MAINHAND, (None,))[0] for what, e in has.items()}
    assert holds == {("netherite_axe", "trident"): I["kTrident"], ("trident", "netherite_axe"): I["kTrident"],
                     ("nautilus_shell", "trident"): I["kNautilusShell"], ("", "iron_spear"): None, ("", "iron_sword"): I["kIronSword"]}, holds


@test()
def test_drowned_comes_by_itself_in_a_river():
    """Drowned.checkDrownedSpawnRules: by night in the water of a river, with water under it - and nobody else comes there. (Five chunks, in
    each three tries a tick: one column in two is of the river, one height in five is in it over water, one draw of the biome's list in six
    is a drowned, a fifteenth of those come, in a dark that is dark enough three times in ten: once in two hundred ticks, and never none in
    four thousand.)"""
    world = flat_world_of("river")
    srv = None
    try:
        srv = Server(EXE, world=world, spawn_mobs="true", view_distance=2, difficulty="normal")
        a = srv.client()
        join(a, "Alice", view=2)
        a.send("player_loaded")
        settle(a)
        make_op(srv, a, "Alice")
        assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
        run_command(a, "gamerule spawn_mobs false")
        run_command(a, "kill @e[type=!player]")
        step_game(a, 24)
        run_command(a, "time set 18000")
        # Glass, on which nobody comes, and in the last ring of the view a river two deep.
        run_command(a, "fill -32 -61 -32 47 -61 47 glass")
        run_command(a, "fill 40 -62 -32 47 -61 47 water")
        run_command(a, "gamerule spawn_mobs true")
        assert _until_by(a, lambda: of_type(a, "kDrowned"), 4000, 20), "no drowned in four thousand ticks"
        names = {v: k for k, v in mc.ENTITY_TYPE.items()}
        monsters = {names[e.type] for e in a.entities.values()} & {*MONSTERS_THAT_SPAWN, "kDrowned", "kWitch", "kSlime"}
        assert monsters == {"kDrowned"}, monsters
        for e in of_type(a, "kDrowned").values():
            assert 39.0 < e.spawned[0][0] < 49.0 and -62.1 < e.spawned[0][1] < -60.0, e.spawned
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def test_drowned_zombie_villager_fights_as_a_zombie(srv: Server):
    """A zombie villager has a zombie's goals, comes and hits as one, three points on normal; and on hard the villager that it
    kills is one of its kind (Zombie.killedEntity)."""
    a = monster_start(srv)
    x, y, z = SPAWN
    change_mode(a, "gamemode survival")
    one = _mob(a, "kZombieVillager", f"summon zombie_villager {x + 5} {y} {z} {{{_hurt_by('Alice')}}}")
    other = _mob(a, "kZombie", f"summon zombie {x + 5} {y} {z + 9} {{{NO_SPEED}}}")
    assert a.health == 20.0, a.health
    ran = _ran(a, one, 200, lambda: a.health < 20.0)
    assert a.health == 17.0 and "ZombieAttackGoal" in ran, (a.health, ran)
    assert _goals_told(a, one) == _goals_told(a, other), (_goals_told(a, one), _goals_told(a, other))
    change_mode(a, "gamemode creative")
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)

    run_command(a, "difficulty hard")
    _mob(a, "kZombieVillager", f"summon zombie_villager {x + 6} {y} {z} {{OnGround:1b}}")
    _mob(a, "kVillager", f"summon villager {x + 8} {y} {z} {{Health:1f,{NO_SPEED}}}")
    assert _until(a, lambda: len(of_type(a, "kZombieVillager")) == 2, 300) is not None and not of_type(a, "kVillager")


@test()
def test_drowned_zombie_villager_waits_for_its_cure(srv: Server):
    """ZombieVillager.removeWhenFarAway: one that is on its way back, or has traded, stays however far everybody is; one that is
    neither is gone at once. What a curse binds to it it cannot leave: the villager carries it (finishConversion), and what it was sure to
    drop lies there."""
    a = monster_start(srv)
    x, y, z = SPAWN
    for i, more in enumerate(("", "Xp:1", "ConversionTime:3000")):
        _mob(a, "kZombieVillager", f'summon zombie_villager {x + 4} {y} {z - 3 + 3 * i} {{{NO_SPEED},Tags:["t{i}"]{"," if more else ""}{more}}}')
    step_game(a, 2)
    assert len(of_type(a, "kZombieVillager")) == 3
    # (Two hundred blocks over them: who is over a hundred and twenty-eight away is gone in its next tick.)
    run_command(a, f"tp @s {x} {y + 200} {z}")
    step_game(a, 2)
    there = [said_one(a, f"data get entity @e[tag=t{i},limit=1] Xp").get("translate") for i in range(3)]
    assert there == [None, "commands.data.entity.query", "commands.data.entity.query"], there
    run_command(a, f"tp @s {x} {y} {z}")
    settle(a)
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)
    run_command(a, "kill @e[type=item]")

    bound = 'head:{id:"minecraft:iron_helmet",count:1,components:{"minecraft:enchantments":{"minecraft:binding_curse":1}}}'
    _mob(a, "kZombieVillager", f'summon zombie_villager {x + 4} {y} {z} {{NoAI:1b,Tags:["c"],ConversionTime:2,equipment:{{{bound},'
         'feet:{id:"minecraft:iron_boots",count:1}},drop_chances:{feet:2.0f,head:2.0f}}')
    step_game(a, 2)
    (cured,) = of_type(a, "kVillager").values()
    assert not cured.equipment and not of_type(a, "kZombieVillager"), cured.equipment
    assert _entity_tag(a, "@e[tag=c,limit=1]", "Inventory[0].id") == '"minecraft:iron_helmet"'
    (boots,) = of_type(a, "kItem").values()
    assert boots.data[mc.ITEM_DATA["kItem"]][1][0] == I["kIronBoots"], boots.data
