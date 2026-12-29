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
def test_drowned_is_brought_no_trident_back(srv: Server):
    """A trident with loyalty that a drowned threw comes back to it as to a player, and is gone where it arrives (ThrownTrident.tick: "if
    (!(currentOwner instanceof Player) && position().distanceTo(currentOwner.getEyePosition()) < currentOwner.getBbWidth() + 1) discard()"):
    nothing lies about, and the drowned has what it had. One that is intangible is so once: the first that is thrown is theirs who have
    everything, and takes that off the stack in the hand (AbstractArrow's constructor); the second is nobody's."""
    a = monster_start(srv)
    x, y, z = SPAWN
    change_mode(a, "gamemode survival")
    run_command(a, "effect give @s resistance 1000 4 true")
    held = 'equipment:{{mainhand:{{id:"minecraft:trident",count:1,components:{{{}}}}}}}'
    _drowned(a, x + 8, y, z, NO_SPEED, held.format('"minecraft:enchantments":{"minecraft:loyalty":3}'), _hurt_by("Alice"), 'Tags:["d"]')
    assert _until(a, lambda: of_type(a, "kTrident"), 60) == 41
    # (Nine blocks there at 1.6 a tick, or five ticks in a block; and back ever faster, by 0.15 a tick. One that missed her comes from
    # further off: by then the next is thrown.)
    (first,) = of_type(a, "kTrident")
    back = _until(a, lambda: first not in a.entities, 120)
    assert back is not None and back > 6 and not of_type(a, "kItem"), back
    assert "loyalty" in _entity_tag(a, "@e[tag=d,limit=1]", "equipment.mainhand")
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)

    _drowned(a, x + 8, y, z, NO_SPEED, held.format('"minecraft:intangible_projectile":{}'), _hurt_by("Alice"), 'Tags:["e"]')
    pickups = []
    for _ in range(2):
        before = set(of_type(a, "kTrident"))
        assert _until(a, lambda: set(of_type(a, "kTrident")) - before, 60) is not None      # noqa: B023
        (made,) = set(of_type(a, "kTrident")) - before
        pickups.append(_entity_tag(a, _dashed(a.entities[made]), "pickup"))
    assert pickups == ["2b", "0b"], pickups
    assert "intangible" not in _entity_tag(a, "@e[tag=e,limit=1]", "equipment.mainhand")


@test()
def test_drowned_minds_who_is_on_land_by_night_alone(srv: Server):
    """Drowned.okTarget: by day it goes for nobody who is not in water, whoever hurt it; for who is it does. By night it goes for
    anybody."""
    a = monster_start(srv, night=False)
    x, y, z = SPAWN
    change_mode(a, "gamemode survival")
    run_command(a, "effect give @s resistance 1000 4 true")
    # (Nineteen blocks off: DrownedGoToWaterGoal, which would go before it, looks no further than ten, and what is put there flows seven.)
    one = _drowned(a, x + 19, y, z, NO_SPEED, HAT, _hurt_by("Alice"))
    ran = _ran(a, one, 80)
    assert "DrownedAttackGoal" not in ran, ran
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
    """DrownedSwimUpGoal: where no day is, one that is more than two blocks under the level of the sea - the nether's is 32 - swims from
    place to place, lifted a little all the while (DrownedMoveControl: 0.002 a tick), and is seen to swim (Drowned.updateSwimming: the shared
    flag). The places are drawn eight below it as well as eight above (getPosTowards goes by the way across alone): each of four rises and
    sinks by blocks, and that none has been twelve up within twelve hundred ticks is one time in thousands. A zombie beside them stands on
    the ground."""
    a = monster_start(srv)
    cross_over(a, "execute in minecraft:the_nether run tp @s 8.5 12 8.5")
    run_command(a, "fill 7 11 7 9 11 9 stone")
    run_command(a, "fill 12 9 3 20 30 13 glass")
    run_command(a, "fill 13 10 4 19 29 12 water")
    a.send("debug_subscription_request", mc.debug_subscription_request("kGoalSelectors"))
    settle(a)
    zombie = _mob(a, "kZombie", f"summon zombie 14.5 10 6.5 {{{NO_SPEED}}}")
    shoal = [_drowned(a, 16.5, 10 + 3 * (i % 2), 6.5 + 4 * (i // 2)) for i in range(4)]
    seen = lambda e: bool(e.data.get(D_FLAGS, (0, 0))[1] & SWIMMING_FLAG)       # noqa: E731
    swam, ran = set(), set()

    def is_up() -> bool:
        swam.update(i for i, e in enumerate(shoal) if seen(e))
        ran.update(*(_running(a, e) for e in shoal))
        return any(e.pos[1] > 22.0 for e in shoal)

    assert _until(a, is_up, 1200) is not None, [e.pos for e in shoal]
    assert "DrownedSwimUpGoal" in ran and swam == {0, 1, 2, 3}, (ran, swam)
    assert zombie.pos[1] < 10.1 and not seen(zombie), (zombie.pos, zombie.data)


@test()
def test_drowned_is_what_a_zombie_becomes_under_water(srv: Server):
    """Zombie.drowningTracker: six hundred ticks with its eyes in water, three hundred of shaking (shown), and it is a drowned
    where it stood, heard (level event 1040): with what it held, its name, the doors it breaks, what it takes up, young if it was. A zombie
    villager and a drowned never count (convertsInWater) and have no such count in their tags, nor does one that does not think."""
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
    # (Zombie.addAdditionalSaveData: "if (this.convertsInWater()) this.drowningTracker.addAdditionalSaveData(output)".)
    assert run_command(a, "data get entity @e[tag=v,limit=1] InWaterTime")["said"] == [failure(tr("arguments.nbtpath.nothing_found", "InWaterTime"))]
    assert not shaking(villager)[0]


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
    """Drowned.checkDrownedSpawnRules: by night in the water of a river, with water under it - and nobody else comes there. (Nine chunks, in
    each three tries a tick: one column in two is of the river, one height in five is in it over water, one draw of the biome's list in six
    is a drowned, a fifteenth of those come, in a dark that is dark enough three times in ten: once in a hundred ticks or so, and never none
    in four thousand.) None of a river comes riding: there are many of them (finalizeSpawn: MORE_FREQUENT_DROWNED_SPAWNS)."""
    world = flat_world_of("river")
    srv = None
    try:
        srv = Server(EXE, world=world, spawn_mobs="true", view_distance=4, difficulty="normal")
        a = srv.client()
        join(a, "Alice", view=4)        # (who is shown a mob as far off as she sees: sixty-four blocks)
        a.send("player_loaded")
        settle(a)
        make_op(srv, a, "Alice")
        assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
        run_command(a, "gamerule spawn_mobs false")
        for _ in range(3):              # (a big slime that is killed is some small ones)
            run_command(a, "kill @e[type=!player]")
            step_game(a, 24)
        run_command(a, "time set 18000")
        # Glass, on which nobody comes, and in it a river two deep.
        assert run_command(a, "fill -64 -61 -64 79 -61 79 glass")["said"] == [tr("commands.fill.success", 144 * 144)]
        assert run_command(a, "fill 40 -62 -64 47 -61 79 water")["said"] == [tr("commands.fill.success", 8 * 2 * 144)]
        run_command(a, "gamerule spawn_mobs true")
        assert _until_by(a, lambda: of_type(a, "kDrowned"), 4000, 20), "no drowned in four thousand ticks"
        names = {v: k for k, v in mc.ENTITY_TYPE.items()}
        monsters = {names[e.type] for e in a.entities.values()} & {*MONSTERS_THAT_SPAWN, "kDrowned", "kWitch", "kSlime", "kZombieNautilus"}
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


def _in_biome(name: str):
    """What `rewrite_chunk` makes of a chunk: the same, all of it of this biome (world/chunk_io.hpp: behind the blocks of each section a
    u16 and the bits of a block's place in a palette: none, where all of it has the one)."""
    biome = mc.load_registry("worldgen_biome").index(f"minecraft:{name}")

    def change(raw: bytes) -> bytes:
        assert raw[0] == CHUNK_VERSION, raw[0]
        out, at = bytearray(raw[:14]), 14       # (version, flags, u16 data version, i32 x and z, how many sections, and of light)
        for _ in range(raw[12]):
            bits = raw[at]
            blocks = 3 if bits == 0 else 1 + 8192 if bits == 16 else 3 + 2 * struct.unpack_from("<H", raw, at + 1)[0] + 512 * bits
            out += raw[at:at + blocks] + struct.pack("<HB", biome, 0)
            at += blocks
            bits = raw[at + 2]
            at += 3 if bits == 0 else 5 + 8192 if bits == 16 else 5 + 2 * struct.unpack_from("<H", raw, at + 3)[0] + 512 * bits
        return bytes(out) + raw[at:]
    return change


@test()
def test_drowned_comes_riding():
    """Drowned.finalizeSpawn: one that comes by itself with a trident sits one time in two on a zombie nautilus - where drowned are few, and
    grown. (Where they are few they come deep down alone, and more often than one in a hundred only in caves of dripstone: so a nether of
    nothing, whose sea is at 32, is given that biome while the server is away, and a floor of glass with water on it. Of seventy-four chunks,
    half the heights and every darkness: one in some three ticks, and one in thirty-two of them rides. None in three thousand: never.)"""
    world = tempfile.mkdtemp(prefix="world-riders-")
    srv = None
    try:
        def opened(**settings) -> Client:
            nonlocal srv
            srv = Server(EXE, world=world, difficulty="normal", view_distance=4, **settings)
            c = srv.client()
            join(c, "Alice", view=4)
            c.send("player_loaded")
            settle(c)
            make_op(srv, c, "Alice")
            assert run_command(c, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
            return c

        def closed() -> None:
            nonlocal srv
            assert srv.stop() == 0, srv.read_log()
            os.unlink(srv.log.name)
            srv = None

        a = opened()
        cross_over(a, "execute in minecraft:the_nether run tp @s 8.5 8 8.5", view=4)
        for y in range(5):          # (a basin: nothing of it flows)
            assert run_command(a, f"fill -64 {y} -64 79 {y} 79 glass")["said"] == [tr("commands.fill.success", 144 * 144)]
            if y:
                assert run_command(a, f"fill -63 {y} -63 78 {y} 78 water")["said"] == [tr("commands.fill.success", 142 * 142)]
        closed()
        for cx in range(-4, 5):
            for cz in range(-4, 5):
                rewrite_chunk(world, cx, cz, _in_biome("dripstone_caves"), dimension="the_nether")

        a = opened(spawn_mobs="true")
        came = {}
        for _ in range(30):
            step_game(a, 100)
            for e in of_type(a, "kDrowned").values():
                came[e.uuid] = e
            if mounts := [e for e in of_type(a, "kZombieNautilus").values() if e.passengers]:
                break
            run_command(a, "kill @e[type=!player]")     # (seventy is the most there may be)
            step_game(a, 22)
            run_command(a, "kill @e[type=!player]")
        assert mounts, f"none of {len(came)} came riding"
        for e in mounts:
            (rider,) = (a.entities[i] for i in e.passengers)
            assert rider.type == mc.ENTITY_TYPE["kDrowned"] and rider.equipment[MAINHAND][0] == I["kTrident"], (rider.type, rider.equipment)
            assert mc.ZOMBIE_DATA["kBaby"] not in rider.data, rider.data
        sit = {i for e in mounts for i in e.passengers}
        assert any(e.id not in sit for e in came.values()), "they all ride"
        closed()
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


@test()
def test_drowned_zombie_villager_is_cured_faster_among_bars(srv: Server):
    """ZombieVillager.getConversionProgress: one tick in a hundred is worth more by the iron bars and beds within four blocks, each by a
    draw. (Of twelve hundred ticks that is none one time in a hundred and fifty thousand.) One with nothing about it counts them one by
    one - and a young one is heard twice as high as a grown one (getVoicePitch), where any other young one is by half."""
    a = monster_start(srv)
    x, y, z = (math.floor(v) for v in SPAWN)
    run_command(a, f"fill {x + 4} {y} {z - 1} {x + 6} {y + 2} {z - 1} iron_bars")
    run_command(a, f"fill {x + 4} {y} {z + 1} {x + 6} {y + 2} {z + 1} iron_bars")
    for tag, dx, more in (("among", 5.5, ""), ("alone", 13.5, ",IsBaby:1b")):
        _mob(a, "kZombieVillager", f'summon zombie_villager {x + dx} {y} {z + 0.5} {{NoAI:1b,Tags:["{tag}"],ConversionTime:5000{more}}}')
    step_game(a, 1200)
    left = {tag: int(_entity_tag(a, f"@e[tag={tag},limit=1]", "ConversionTime")) for tag in ("among", "alone")}
    assert left["alone"] == 3800 and 3000 < left["among"] < 3800, left
    for tag, middle in (("among", 1.0), ("alone", 2.0)):
        a.sounds.clear()
        run_command(a, f"damage @e[tag={tag},limit=1] 1 minecraft:generic")
        ((_, pitch),) = _hears_of(a, "kEntityZombieVillagerHurt")
        assert middle - 0.2 <= pitch <= middle + 0.2, (tag, pitch)
