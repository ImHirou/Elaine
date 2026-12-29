# SPDX-License-Identifier: GPL-3.0-or-later
# The ghast and the happy ghast (src/server/mobs/mob_ghast.cpp, mob_happy_ghast.cpp).

GHAST_DATA, HAPPY_DATA = mc._constants("entities.hpp", "ghast"), mc._constants("entities.hpp", "happy_ghast")
# One that nothing pushes: "travel.normalize().scale(getAttributeValue(FLYING_SPEED) * 5.0 / 3.0)" (GhastMoveControl). It hangs where it is.
GHAST_HANGS = 'attributes:[{id:"minecraft:flying_speed",base:0d}]'
GHAST_HARNESS = 'equipment:{body:{id:"minecraft:red_harness"}}'
GHAST_WARNS, GHAST_SHOOTS = 1015, 1016      # LevelEvent.SOUND_GHAST_WARNING, SOUND_GHAST_FIREBALL
GHAST_GOGGLES = tuple(mc.SOUND_IDS[f"entity.happy_ghast.harness_goggles_{way}"] for way in ("down", "up"))


def _ghast_shows(e, what: str) -> bool:
    return e.data.get(HAPPY_DATA[what], (BOOL, False))[1]


def _ghast_is_at(a: Client, selector: str) -> tuple:
    return tuple(float(_entity_tag(a, selector, f"Pos[{i}]").rstrip("d")) for i in range(3))


def _ghast_clicked(c: Client, e) -> list:
    """The right button on it with nothing in the hand, and where that put who clicked: nowhere, or - of who gets on - on its seat
    (ServerPlayer.startRiding)."""
    where: list = []
    hold(c, 1)
    c.send("interact", mc.interact(e.id))
    collect(c, ticks=4, teleports=where)
    return [tp["pos"] for tp in where]


def _ghastling_room(a: Client) -> None:
    """A room of glass, fourteen blocks by five and three high, with SPAWN at one end: wherever in it a ghastling is, it sees who else is there. In the open its
    first walk takes it up to ten blocks any way (RandomStroll.fly) before it follows anybody: a sensor has its first turn in one of twenty ticks that is
    drawn (Sensor.randomlyDelayStart). That may be out of sight, and then it comes back when it happens to."""
    said = run_command(a, "fill 7 -61 6 22 -57 12 glass hollow")["said"]
    assert [m["translate"] for m in said] == ["commands.fill.success"], said


def _ghast_goal_runs(a: Client, e, goal: str) -> bool:
    return any(runs for _, runs, name in a.debug_values[(e.id, mc.DEBUG_SUBSCRIPTION["kGoalSelectors"])] if name == goal)


@test()
def ghasts_shoot_at_who_is_as_high_as_they_are(srv: Server):
    """A ghast is after a player it sees who is no more than four blocks higher or lower than it is - and has not everything (its
    NearestAttackableTargetGoal). It is heard as it begins (event 1015), opens its mouth a tick later, and ten ticks behind the
    first shoots (event 1016) and shuts it (GhastShootFireballGoal); fifty ticks on it begins again. The fireball comes out of its
    mouth - four blocks before it, half a block over its middle - towards the middle of the player, is the ghast's, and blows up as
    wide as the ghast's tag says (ExplosionPower)."""
    a = wet_start(srv)
    run_command(a, "difficulty normal")
    x, y, z = SPAWN
    G, BALL = "@e[type=ghast,limit=1]", "@e[type=fireball,limit=1]"
    ghast = _mob(a, "kGhast", f"summon ghast {x + 16} {y + 4} {z} {{{GHAST_HANGS},ExplosionPower:3b,Rotation:[90f,0f]}}")
    heard = lambda what: [e for e in a.level_events if e[0] == what]            # noqa: E731
    charging = lambda: ghast.data.get(GHAST_DATA["kIsCharging"], (BOOL, False))[1]      # noqa: E731
    step_game(a, 60)
    assert not a.level_events, "at a creative player"
    # ---- five blocks over her, and then four.
    change_mode(a, "gamemode survival")
    run_command(a, f"tp {G} {x + 16} {y + 5} {z} 90 0")
    step_game(a, 60)
    assert not a.level_events, "at who is five blocks lower"
    run_command(a, f"tp {G} {x + 16} {y + 4} {z} 90 0")
    # (It looks for somebody in one of five of its selector's ticks: "nextInt(reducedTickDelay(10))".)
    assert _until(a, lambda: heard(GHAST_WARNS), 200) is not None
    at = (math.floor(x + 16), math.floor(y + 4), math.floor(z))
    assert a.level_events == [(GHAST_WARNS, at, 0, False)] and not charging(), (a.level_events, ghast.data)
    step_game(a, 1)
    assert charging()
    step_game(a, 8)
    assert charging() and not heard(GHAST_SHOOTS) and not of_type(a, "kFireball")
    step_game(a, 1)
    assert a.level_events[1:] == [(GHAST_SHOOTS, at, 0, False)] and not charging(), (a.level_events, ghast.data)
    (ball,) = of_type(a, "kFireball").values()
    mouth = (x + 12, y + 4 + 2.0 + 0.5, z)          # (four blocks high: getY(0.5) is two over its feet)
    assert math.dist(ball.spawned[0], mouth) < 1e-3, ball.spawned
    way = (-12.0, (y + f32(1.8) / 2) - mouth[1], 0.0)       # (to her getY(0.5))
    want = tuple(0.1 * v / math.hypot(*way) for v in way)
    assert math.dist(ball.spawned[1], want) < 1e-3, (ball.spawned, want)
    assert _entity_tag(a, BALL, "Owner") == _entity_tag(a, G, "UUID") and _entity_tag(a, BALL, "ExplosionPower") == "3b"
    assert math.dist(_ghast_is_at(a, G), (x + 16, y + 4, z)) == 0.0

    # ---- the next: "chargeTime = -40", and at a wall that has come between them.
    run_command(a, "kill @e[type=fireball]")
    step_game(a, 49)
    assert len(heard(GHAST_WARNS)) == 1, a.level_events
    step_game(a, 1)
    assert len(heard(GHAST_WARNS)) == 2, a.level_events
    step_game(a, 10)
    (ball,) = of_type(a, "kFireball").values()
    wx, wy, wz = math.floor(x) + 7, math.floor(y), math.floor(z)
    run_command(a, f"fill {wx} {wy} {wz - 3} {wx} {wy + 7} {wz + 3} stone")
    booms = len(a.explosions)
    changed = _flown_out(a, ball.id, 40)
    settle(a)
    (blast,) = a.explosions[booms:]
    # (Of what it breaks one place in three burns at once, and it may have broken a single stone: ServerExplosion.createFire.)
    broken = [changed[at] for at in ((wx, wy + up, wz + side) for up in range(8) for side in range(-3, 4)) if at in changed]
    assert blast["radius"] == 3.0 and broken and all(state == AIR or is_fire(state) for state in broken), (blast, changed)


@test()
def ghasts_die_of_a_fireball_sent_back(srv: Server):
    """No fire hurts a ghast, and so no fireball that is nobody's; one that a player has sent back is a thousand points to it
    (Ghast.isReflectedFireball), and it leaves a music disc for it. One whose tag says that nothing hurts it is not hurt by that either."""
    a = wet_start(srv)
    run_command(a, "difficulty normal")
    x, y, z = SPAWN
    HERS = f",LeftOwner:1b,Owner:{_uuid_tag('Alice')}"

    def hit(more: str, ball_is: str) -> tuple:
        """A ghast that a fireball flies into: how it is, and what was said of it. (As its client knows it: `@e` finds nobody who is dying, and of
        one that has all its health there is nothing to tell.)"""
        ghast = _mob(a, "kGhast", f"summon ghast {x + 7} {y + 2} {z + 4} {{{GHAST_HANGS}{more}}}")
        step_game(a, 2)
        ball = _charge(a, (x + 2, y + 4.2, z + 4), "1.0d,0.0d,0.0d", ball_is, kind="fireball")
        mark = len(a.entity_log)
        _flown_out(a, ball.id)
        settle(a)
        return ghast.data.get(D_HEALTH, (0, 10.0))[1], [what for name, what in log_of(a, ghast.id, mark) if name == "entity_event"]

    def none_left() -> None:
        run_command(a, "kill @e[type=ghast]")
        step_game(a, 22)
        run_command(a, "kill @e[type=item]")
        assert not of_type(a, "kGhast") and not items_of(a, "kMusicDiscTears")

    assert hit("", "") == (10.0, [])
    none_left()
    assert hit(",Invulnerable:1b", HERS) == (10.0, [])
    none_left()
    assert hit("", HERS) == (0.0, [3])       # EntityEvent.DEATH
    assert len(items_of(a, "kMusicDiscTears")) == 1


@test()
def ghasts_happy_one_is_flown_by_its_first_rider(srv: Server):
    """A happy ghast that wears nothing takes nobody on; one that a harness was put on takes who clicks it, and one more
    (HappyGhast.mobInteract), and who sits in front says where it goes - nobody else. As the first gets on its goggles go down, as
    the last gets off up. Who crouches gets off, onto its back: it stays where it is for that one, whoever sits in front now
    (STAYS_STILL), and goes again ten ticks after nobody stands there any more."""
    a = wet_start(srv)
    (b,) = _joined_by(srv, a, "Bob")
    x, y, z = SPAWN[0] + 5, SPAWN[1], SPAWN[2]
    ghast = _mob(a, "kHappyGhast", f"summon happy_ghast {x} {y} {z} {{{GHAST_HANGS},Rotation:[0f,0f]}}")
    step_game(a, 2)
    _sees(b)
    seen = b.entities[ghast.id]
    goggles = lambda: [s[0] for s in b.sounds if s[0] in GHAST_GOGGLES]        # noqa: E731
    DOWN, UP = GHAST_GOGGLES
    _ghast_clicked(a, ghast)
    assert a.rides() is None and not goggles()
    # ---- its harness, and she and he on it.
    _use_on(a, ghast, I["kRedHarness"])
    step_game(a, 1)
    assert ghast.equipment == {mc.EQUIPMENT_SLOT["kBody"]: plain("kRedHarness")} and a.rides() is None, ghast.equipment
    _ghast_clicked(a, ghast)
    assert a.rides() == ghast.id and not _ghast_shows(ghast, "kStaysStill")
    _sees(b)
    assert goggles() == [DOWN], b.sounds
    _ghast_clicked(b, seen)
    _sees(a, b)
    assert ghast.passengers == seen.passengers == [a.entity_id, b.entity_id] and goggles() == [DOWN], (seen.passengers, b.sounds)

    # ---- flown: up, and on, by her and not by him.
    def says(who: Client, *to: float) -> None:
        who.send("move_vehicle", mc.move_vehicle(*to, 0.0, 0.0, False))
        _sees(a, b)

    for to in ((x, y + 0.5, z), (x + 0.5, y + 1.0, z)):
        says(a, *to)
        assert math.dist(seen.pos, to) < 1e-3, seen.pos
    says(b, x + 2.0, y + 1.0, z)        # (further off than a block: he is told where it is, and that at once)
    assert math.dist(seen.pos, to) < 1e-3 and math.dist(b.vehicle_moves[-1][:3], to) < 1e-3, (seen.pos, b.vehicle_moves)

    # ---- she gets off: she is on it, and he - in front now - steers it nowhere.
    where = _gets_off(a, b)
    assert a.rides() is None and math.dist(where, (to[0], to[1] + 4.0, to[2])) < 1e-3, where
    _sees(a, b)
    assert ghast.passengers == [b.entity_id] and goggles() == [DOWN]
    collect(a, ticks=20)                            # (longer than the ten ticks that a rider who gets off is given)
    _sees(b)
    assert _ghast_shows(ghast, "kStaysStill") and _ghast_shows(seen, "kStaysStill")
    says(b, x + 1.5, y + 1.0, z)
    assert math.dist(ghast.pos, to) < 1e-3, ghast.pos
    # ---- ...until nobody stands on it. (What carries a player ticks in a game that stands, too. It is more than sixty ticks old by
    # now: STILL_TIMEOUT_ON_LOAD_GRACE_PERIOD.)
    run_command(a, f"tp @s {SPAWN[0]} {SPAWN[1]} {SPAWN[2]}")
    until(a, lambda _: not _ghast_shows(ghast, "kStaysStill"), ticks=200)
    _sees(b)
    says(b, x + 1.0, y + 1.0, z)
    assert math.dist(ghast.pos, (x + 1.0, y + 1.0, z)) < 1e-3, ghast.pos
    _gets_off(b, a)
    _sees(b)
    assert b.rides() is None and goggles() == [DOWN, UP], b.sounds


@test()
def ghasts_happy_one_carries_four(srv: Server):
    """Four sit on a happy ghast and no fifth (HappyGhast.canAddPassenger): before, to the right of, behind and to the left of its
    middle, in the order they came - but a player comes ahead of who is none (Entity.addPassenger)."""
    a = wet_start(srv)
    (b,) = _joined_by(srv, a, "Bob")
    x, y, z = SPAWN[0] + 5, SPAWN[1], SPAWN[2]
    hens = ",".join([_one("chicken")] * 3)
    ghast = _mob(a, "kHappyGhast", f"summon happy_ghast {x} {y} {z} {{{GHAST_HANGS},{GHAST_HARNESS},Rotation:[0f,0f],Passengers:[{hens}]}}")
    three = list(ghast.passengers)
    assert len(three) == 3, three
    # (Its first seat: 1.7 ahead of its middle and four blocks up, where a player's own point - 0.6 over the feet - comes to be.)
    (seat,) = _ghast_clicked(a, ghast)
    assert ghast.passengers == [a.entity_id, *three] and math.dist(seat, (x, y + 4.0 - 0.6, z + 1.7)) < 1e-4, (ghast.passengers, seat)
    _sees(b)
    seen = b.entities[ghast.id]
    assert _ghast_clicked(b, seen) == [] and b.rides() is None and seen.passengers == [a.entity_id, *three], seen.passengers
    run_command(a, "kill @e[type=chicken,limit=1]")
    step_game(a, 21)
    _sees(b)
    two = seen.passengers[1:]
    assert len(two) == 2 and set(two) < set(three), seen.passengers
    (seat,) = _ghast_clicked(b, seen)
    assert seen.passengers == [a.entity_id, *two, b.entity_id] and math.dist(seat, (x + 1.7, y + 4.0 - 0.6, z)) < 1e-4, (seen.passengers, seat)


@test()
def ghasts_happy_one_is_dressed_by_a_dispenser(srv: Server):
    """A dispenser puts a harness on a grown happy ghast that has none on, whether it may pick things up or not
    (HappyGhast.canDispenserEquipIntoSlot), and throws it out before one that has, and before a ghastling (canUseSlot)."""
    a = wet_start(srv)
    y = math.floor(SPAWN[1])
    gun, trigger, body = (12, y, 12), (12, y, 13), mc.EQUIPMENT_SLOT["kBody"]
    # (Before it is the block at x 13: a grown one's side is a tenth in it, a ghastling is inside it.)
    for place, more, worn, thrown in ((15.1, "", "kBlueHarness", 0), (15.1, f",{GHAST_HARNESS}", "kRedHarness", 1), (13.5, ",Age:-24000", None, 1)):
        ghast = _mob(a, "kHappyGhast", f"summon happy_ghast {place} {y} 12.5 {{NoAI:1b{more}}}")
        setblock(a, gun, 'dispenser[facing=east]{Items:[{Slot:0b,id:"minecraft:blue_harness",count:1}]}')
        setblock(a, trigger, "redstone_block")
        step_game(a, 5)
        settle(a)
        assert ghast.equipment == ({body: plain(worn)} if worn else {}) and len(items_of(a, "kBlueHarness")) == thrown, (more, ghast.equipment)
        setblock(a, trigger, "air")
        setblock(a, gun, "air")
        run_command(a, "kill @e[type=!player]")
        step_game(a, 22)
        run_command(a, "kill @e[type=item]")    # (what it wore: put on by a dispenser it is left for certain)
        step_game(a, 1)


@test()
def ghasts_happy_one_holds_still_for_who_stands_on_it(srv: Server):
    """A happy ghast that a player is on - or as good as: over it - is where it is and no further, squared up with the blocks, and
    says so at once to who sees it (STAYS_STILL, an entity_position_sync); a pig stands on it as on a block, a boat and an item too
    (HappyGhast.canBeCollidedWith). Ten ticks after the player has gone it is none any more, and the pig and the item fall (the boat stands on it all the
    same: walls_at_times_let_go_of_all_but_a_boat_and_a_cart). Of a spectator, and of who sits on another happy ghast, it takes no notice."""
    a = wet_start(srv)
    x, y, z = SPAWN[0] + 6, SPAWN[1] + 3, SPAWN[2]
    G = '@e[tag=g,limit=1]'
    ghast = _mob(a, "kHappyGhast", f'summon happy_ghast {x} {y} {z} {{Rotation:[30f,0f],Tags:["g"]}}')
    still = lambda: _ghast_shows(ghast, "kStaysStill")          # noqa: E731
    step_game(a, 62)                                # (for its first sixty ticks it counts nothing down)
    assert not still()

    def over_it() -> None:
        gx, gy, gz = _ghast_is_at(a, G)
        run_command(a, f"tp @s {gx} {gy + 4.5} {gz}")

    change_mode(a, "gamemode spectator")
    over_it()
    step_game(a, 1)
    assert not still(), "for a spectator"
    change_mode(a, "gamemode creative")
    over_it()
    mark = len(a.entity_log)
    step_game(a, 1)
    told = log_of(a, ghast.id, mark)
    assert still() and ("entity_position_sync", (0, _ghast_is_at(a, G))) in told, told
    at = _ghast_is_at(a, G)
    pig = _mob(a, "kPig", f'summon pig {at[0]} {at[1] + 7} {at[2] + 1} {{{NO_SPEED},Tags:["p"]}}')
    run_command(a, f"summon oak_boat {at[0]} {at[1] + 6} {at[2] - 1.9}")
    # (Out of her reach: she hangs over where its middle was, half a block from there or less, picks up what is within 1.42 of her, and is
    # a wall to a boat: AbstractBoat.canVehicleCollide. One that came down beside her by less would rest on her back.)
    run_command(a, f'summon item {at[0] + 1.9} {at[1] + 6} {at[2] + 1.9} {{Item:{{id:"minecraft:stone",count:1}},PickupDelay:32767s,Motion:[0d,0d,0d]}}')
    high = lambda *who: [_ghast_is_at(a, f"@e[{one},limit=1]")[1] - at[1] for one in who]      # noqa: E731
    step_game(a, 25)
    assert still() and _ghast_is_at(a, G) == at, (_ghast_is_at(a, G), at)
    assert float(_entity_tag(a, G, "Rotation[0]").rstrip("f")) % 90.0 == 0.0, _entity_tag(a, G, "Rotation[0]")
    assert _entity_tag(a, "@e[tag=p,limit=1]", "OnGround") == "1b", pig.pos
    stood = high("tag=p", "type=oak_boat", "type=item")
    assert all(abs(h - 4.0) < 1e-9 for h in stood), stood

    run_command(a, f"tp @s {SPAWN[0]} {SPAWN[1]} {SPAWN[2]}")
    step_game(a, 9)
    assert still() and _ghast_is_at(a, G) == at
    step_game(a, 1)
    assert not still()
    step_game(a, 10)
    fell = high("tag=p", "type=item")
    assert all(h < 3.9 for h in fell), fell

    # ---- she sits on one, over the other.
    run_command(a, "kill @e[type=!player,type=!happy_ghast]")
    mount = _mob(a, "kHappyGhast", f'summon happy_ghast {x} {y + 30} {z} {{{GHAST_HANGS},Tags:["m"]}}')
    gx, gy, gz = _ghast_is_at(a, G)
    run_command(a, "ride @s mount @e[tag=m,limit=1]")
    assert a.rides() == mount.id
    run_command(a, f"tp @e[tag=m,limit=1] {gx} {gy + 4.5} {gz}")
    step_game(a, 2)
    assert not still() and a.rides() == mount.id


@test()
def ghasts_happy_one_mends_in_the_clouds(srv: Server):
    """A happy ghast that is hurt gets a point of health back every second in the clouds - from 192.33 to four blocks over that, any of
    it (Entity.isInClouds) - and where it rains; elsewhere it does not, in two seconds."""
    a = wet_start(srv)
    x, y, z = SPAWN
    for tag, high in (("in", 189), ("over", 197), ("low", math.floor(y) + 1)):
        run_command(a, f'summon happy_ghast {x + 6} {high} {z} {{{GHAST_HANGS},Health:5f,Tags:["{tag}"]}}')
    health = lambda: [_entity_tag(a, f"@e[tag={tag},limit=1]", "Health") for tag in ("in", "over", "low")]      # noqa: E731
    step_game(a, 40)
    assert health() == ["7.0f", "5.0f", "5.0f"], health()
    # A hundredth more a tick, and it rains from a fifth on (Level.isRaining): fifteen ticks on, in their sixtieth, it does not yet.
    step_game(a, 5)
    run_command(a, "weather rain 1d")
    step_game(a, 15)
    assert health() == ["8.0f", "5.0f", "5.0f"], health()
    step_game(a, 20)
    assert health() == ["9.0f", "6.0f", "6.0f"], health()


@test()
def ghasts_happy_one_has_a_home(srv: Server):
    """HappyGhast.checkRestriction: it is at home where it is as it first asks - for 64 blocks about, and for 32 one that wears something or
    is young -, until it is sixteen blocks further off than that; then, there."""
    a = wet_start(srv)
    x, y, z = SPAWN[0] + 6, SPAWN[1], SPAWN[2]

    def home(tag: str) -> tuple:
        return _entity_tag(a, f"@e[tag={tag},limit=1]", "home_pos"), _entity_tag(a, f"@e[tag={tag},limit=1]", "home_radius")

    for tag, more in (("free", ""), ("worn", f",{GHAST_HARNESS}"), ("young", ",Age:-24000,NoAI:1b")):
        run_command(a, f'summon happy_ghast {x} {y} {z} {{{GHAST_HANGS},Tags:["{tag}"]{more}}}')
    at = "[I; %d, %d, %d]" % (math.floor(x), math.floor(y), math.floor(z))
    step_game(a, 1)
    assert home("free") == (at, "64") and home("worn") == (at, "32"), (home("free"), home("worn"))
    # (NoAI: customServerAiStep is not run, whoever it is.)
    assert _has_no(a, "@e[tag=young,limit=1]", "home_radius")
    run_command(a, "kill @e[tag=young]")
    run_command(a, f'summon happy_ghast {x} {y} {z} {{{GHAST_HANGS},Tags:["child"],Age:-24000}}')
    step_game(a, 1)
    assert home("child") == (at, "32"), home("child")
    # ---- 79 blocks up it is at home where it was, 80 up not: "distSqr(pos) < square(64 + 16)".
    for up, where in ((79, at), (80, "[I; %d, %d, %d]" % (math.floor(x), math.floor(y) + 80, math.floor(z)))):
        run_command(a, f"tp @e[tag=free,limit=1] {x} {y + up} {z}")
        step_game(a, 1)
        assert home("free") == (where, "64"), (up, home("free"))


@test()
def ghasts_happy_one_shows_that_four_leads_hang_from_it(srv: Server):
    """HappyGhast.notifyLeashHolder: one that leads what four leads hold - a camel - is shown so (IS_LEASH_HOLDER), and for five ticks more once it
    leads it no longer; one that leads a cow is not."""
    a = wet_start(srv)
    x, y, z = SPAWN[0] + 5, SPAWN[1], SPAWN[2]
    ghast = _mob(a, "kHappyGhast", f"summon happy_ghast {x} {y + 1} {z} {{{GHAST_HANGS},UUID:[I;7,7,7,7]}}")
    LED = f"{NO_SPEED},leash:{{UUID:[I;7,7,7,7]}}"
    cow = _mob(a, "kCow", f"summon cow {x} {y} {z + 5} {{{LED}}}")
    step_game(a, 5)
    assert cow.leash_holder == ghast.id and not _ghast_shows(ghast, "kIsLeashHolder")
    camel = _mob(a, "kCamel", f"summon camel {x} {y} {z - 5} {{{LED}}}")
    step_game(a, 5)
    assert camel.leash_holder == ghast.id and _ghast_shows(ghast, "kIsLeashHolder")
    # (It was made before the camel and has its tick before it: five are left as the last one ends in which the camel says so.)
    run_command(a, "kill @e[type=camel]")
    step_game(a, 4)
    assert _ghast_shows(ghast, "kIsLeashHolder")
    step_game(a, 1)
    assert not _ghast_shows(ghast, "kIsLeashHolder")


@test()
def ghasts_happy_one_comes_for_a_harness(srv: Server):
    """TemptGoal.ForNonPathfinders: whoever holds a harness or a snowball is followed by a happy ghast, to seven blocks; one that has its harness
    on follows a snowball alone."""
    a = monster_start(srv)
    x, y, z = SPAWN
    free = _mob(a, "kHappyGhast", f"summon happy_ghast {x + 8} {y + 2} {z} {{{GHAST_HANGS}}}")
    worn = _mob(a, "kHappyGhast", f"summon happy_ghast {x - 8} {y + 2} {z} {{{GHAST_HANGS},{GHAST_HARNESS}}}")
    follows = lambda: tuple(_ghast_goal_runs(a, e, "ForNonPathfinders") for e in (free, worn))      # noqa: E731
    step_game(a, 4)
    assert follows() == (False, False)
    give(a, 36, I["kBlueHarness"])
    hold(a, 0)
    step_game(a, 4)
    assert follows() == (True, False)
    give(a, 36, I["kSnowball"])
    step_game(a, 4)
    assert follows() == (True, True)
    run_command(a, "kill @e[type=happy_ghast]")
    step_game(a, 1)
    comes = _mob(a, "kHappyGhast", f"summon happy_ghast {x + 14} {y + 1} {z} {{}}")
    # (A push of 0.083 every four ticks or so, of which 0.91 is left a tick: two or three tenths of a block a tick, for eight blocks.)
    assert _until_by(a, lambda: math.dist(comes.pos, SPAWN) < 7.5, 400, 10), comes.pos
    step_game(a, 60)
    assert math.dist(comes.pos, SPAWN) < 10.0, comes.pos


@test()
def ghasts_young_one_follows_and_grows_up(srv: Server):
    """A ghastling thinks with a Brain (HappyGhastAi) and has no goals: it follows a player, and one with a snowball the more, whom it knows as
    the one that tempts it; a snowball it is fed makes it older by a tenth of what it lacks. One that grows up has goals, and forgets all it remembered
    (HappyGhast.adultGhastSetup)."""
    a = brain_start(srv)
    x, y, z = SPAWN
    _ghastling_room(a)
    young = _mob(a, "kHappyGhast", f'summon happy_ghast {x + 9} {y + 1} {z} {{Age:-24000,Tags:["y"]}}')
    GOALS = mc.DEBUG_SUBSCRIPTION["kGoalSelectors"]
    step_game(a, 25)
    told = _brain(a, young)
    assert told["activities"] == ["core", "idle"] and not a.debug_values.get((young.id, GOALS)), (told, a.debug_values)
    assert young.data[mc.AGEABLE_DATA["kBaby"]] == (BOOL, True)
    # (To within two blocks of where its walk leads, her eyes: "followRange.minInclusive() - 1". It may have strolled off first, for 250 ticks at the most
    # - MoveToTargetSink -, and then has ten blocks to go, at a twentieth of a block a tick.)
    near = lambda: math.dist(young.pos, (x, y + 1.62, z)) < 4.0          # noqa: E731
    assert _until_by(a, near, 600, 5), (young.pos, _brain(a, young))
    give(a, 36, I["kSnowball"])
    hold(a, 0)
    # (TemptingSensor looks every twenty ticks.)
    assert _until(a, lambda: _memories(a, young)["tempting_player"] == "Alice", 21) is not None, _memories(a, young)
    age = lambda: int(_entity_tag(a, "@e[tag=y,limit=1]", "Age"))       # noqa: E731
    assert _until_by(a, near, 200, 5), young.pos
    before = age()
    _use_on(a, young, None)
    # ageUp(getSpeedUpSecondsWhenFeeding(-age), true): "(int) ((float) (ticksUntilAdult / 20) * 0.1f)" seconds
    assert age() == before + 20 * int(f32(f32(-before // 20) * f32(0.1))), (before, age())
    run_command(a, "kill @e[tag=y]")

    run_command(a, "fill 7 -60 6 22 -57 12 air")        # (a grown one is four blocks high and wide)
    grows = _mob(a, "kHappyGhast", f'summon happy_ghast {x + 8} {y + 1} {z} {{Age:-30,Tags:["g"]}}')
    step_game(a, 25)
    assert any(value != "-" for value in _memories(a, grows).values()) and grows.data[mc.AGEABLE_DATA["kBaby"]] == (BOOL, True)
    step_game(a, 6)
    assert grows.data[mc.AGEABLE_DATA["kBaby"]] == (BOOL, False), grows.data
    assert [name for _, _, name in a.debug_values[(grows.id, GOALS)]] == ["HappyGhastFloatGoal", "ForNonPathfinders", "RandomFloatAroundGoal"]
    assert set(_memories(a, grows).values()) == {"-"}, _memories(a, grows)


@test()
def ghasts_young_one_breathes_water(srv: Server):
    """HappyGhast.canBreatheUnderwater: a ghastling loses no air under water; a grown one does, a point a tick."""
    a = wet_start(srv)
    x, y, z = math.floor(SPAWN[0]) + 3, math.floor(SPAWN[1]), math.floor(SPAWN[2])
    run_command(a, f"fill {x} {y} {z} {x + 8} {y + 8} {z + 8} glass")
    run_command(a, f"fill {x + 1} {y + 1} {z + 1} {x + 7} {y + 7} {z + 7} water")
    for tag, more in (("young", ",Age:-24000"), ("grown", "")):
        run_command(a, f'summon happy_ghast {x + 4.5} {y + 1} {z + 4.5} {{NoAI:1b,Tags:["{tag}"]{more}}}')
    step_game(a, 40)
    air = {tag: _entity_tag(a, f"@e[tag={tag},limit=1]", "Air") for tag in ("young", "grown")}
    assert air == {"young": "300s", "grown": "260s"}, air


@test(chunk_unload_seconds=1)
def ghasts_are_kept(srv: Server):
    """What a ghast and a happy ghast say of themselves in their tags - ExplosionPower; still_timeout, what it wears - comes back with their
    chunk, and is shown as it was: that it stays where it is."""
    a = wet_start(srv)
    x, y, z = SPAWN[0] + 5, SPAWN[1] + 1, SPAWN[2]
    asked = {"@e[type=ghast,limit=1]": ("ExplosionPower", "Pos[1]"),
             "@e[type=happy_ghast,limit=1]": ("still_timeout", "equipment.body.id", "Age", "Pos[1]")}
    run_command(a, f"summon ghast {x} {y} {z} {{{GHAST_HANGS},ExplosionPower:-7b}}")
    happy = _mob(a, "kHappyGhast", f"summon happy_ghast {x} {y} {z + 6} {{{GHAST_HANGS},{GHAST_HARNESS},still_timeout:500}}")
    settle(a)
    assert _ghast_shows(happy, "kStaysStill")
    before = {who: [_entity_tag(a, who, path) for path in paths] for who, paths in asked.items()}
    assert before["@e[type=ghast,limit=1]"][0] == "-7b" and before["@e[type=happy_ghast,limit=1]"][:2] == ["500", '"minecraft:red_harness"'], before
    run_command(a, f"tp @s 1000.5 {y} {z}")
    a.sync_chunks(2, (62, 0))
    until(a, lambda _: run_command(a, "data get entity @e[type=ghast,limit=1] Pos")["said"][0].get("translate")
          != "commands.data.entity.query", ticks=1000)
    run_command(a, f"tp @s {SPAWN[0]} {SPAWN[1]} {SPAWN[2]}")
    a.sync_chunks(2, (0, 0))
    until(a, lambda _: all(of_type(a, kind) for kind in ("kGhast", "kHappyGhast")), ticks=1000)
    assert {who: [_entity_tag(a, who, path) for path in paths] for who, paths in asked.items()} == before
    (back,) = of_type(a, "kHappyGhast").values()
    assert _ghast_shows(back, "kStaysStill") and back.equipment == {mc.EQUIPMENT_SLOT["kBody"]: plain("kRedHarness")}, (back.data, back.equipment)


@test()
def ghasts_lose_behind_a_wall_what_they_had_of_a_shot(srv: Server):
    """GhastShootFireballGoal.tick: of the twenty ticks that a ghast takes for a shot one is lost with every tick in which it does not see whom it is
    after. It is heard in the tenth; four behind a wall, and with the fourth behind those it is heard again, and ten later shoots."""
    a = wet_start(srv)
    run_command(a, "difficulty normal")
    x, y, z = SPAWN
    _mob(a, "kGhast", f"summon ghast {x + 16} {y + 4} {z} {{{GHAST_HANGS},ExplosionPower:0b,Rotation:[90f,0f]}}")
    change_mode(a, "gamemode survival")
    heard = lambda: [e[0] for e in a.level_events]           # noqa: E731
    assert _until(a, lambda: heard() == [GHAST_WARNS], 200) is not None, a.level_events
    wx, wy, wz = math.floor(x) + 7, math.floor(y), math.floor(z)
    wall = f"fill {wx} {wy} {wz - 3} {wx} {wy + 7} {wz + 3}"
    run_command(a, f"{wall} stone")
    step_game(a, 4)
    run_command(a, f"{wall} air")
    step_game(a, 3)
    assert heard() == [GHAST_WARNS], a.level_events
    step_game(a, 1)
    assert heard() == [GHAST_WARNS] * 2, a.level_events
    step_game(a, 9)
    assert heard() == [GHAST_WARNS] * 2 and not of_type(a, "kFireball"), a.level_events
    step_game(a, 1)
    assert heard() == [GHAST_WARNS, GHAST_WARNS, GHAST_SHOOTS] and of_type(a, "kFireball"), a.level_events


@test()
def ghasts_happy_one_is_left_by_who_quits(srv: Server):
    """PlayerList.remove: who quits gets off what they ride (stopRiding), as anybody does. A happy ghast that Bob flew holds still then, and says so
    and where it is, whoever sits behind him; ten ticks on it goes where she says. Of Carol, who sits on it alone, it is heard that the goggles go up - and
    it goes with her."""
    a = wet_start(srv)
    b, c = _joined_by(srv, a, "Bob", "Carol")
    x, y, z = SPAWN[0] + 5, SPAWN[1], SPAWN[2]
    ghast = _mob(a, "kHappyGhast", f"summon happy_ghast {x} {y} {z} {{{GHAST_HANGS},{GHAST_HARNESS},Rotation:[0f,0f]}}")
    step_game(a, 62)                                # (for its first sixty ticks it counts nothing down)
    _sees(b, c)
    for who in (b, c):
        _ghast_clicked(who, who.entities[ghast.id])
    _sees(a, b, c)
    assert ghast.passengers == [b.entity_id, c.entity_id], ghast.passengers
    to = (x, y + 0.5, z)
    b.send("move_vehicle", mc.move_vehicle(*to, 0.0, 0.0, False))
    _sees(b, a, c)
    assert math.dist(ghast.pos, to) < 1e-3 and not _ghast_shows(ghast, "kStaysStill"), ghast.pos
    mark, STILL = len(a.entity_log), HAPPY_DATA["kStaysStill"]
    b.close()
    pass_ticks((a, c), lambda _: b.entity_id not in a.entities)
    _sees(a, c)
    told = log_of(a, ghast.id, mark)
    assert [what[STILL][1] for name, what in told if name == "set_entity_data" and STILL in what][:1] == [True], told
    assert ("entity_position_sync", (0, to)) in told and ghast.passengers == [c.entity_id], (told, ghast.passengers)
    # (What carries a player ticks in a game that stands, too.)
    pass_ticks((a, c), lambda _: not _ghast_shows(ghast, "kStaysStill"))
    _sees(c)
    c.send("move_vehicle", mc.move_vehicle(x, y + 1.0, z, 0.0, 0.0, False))
    _sees(c, a)
    assert math.dist(ghast.pos, (x, y + 1.0, z)) < 1e-3, ghast.pos

    # ---- she alone
    del a.sounds[:]
    c.close()
    pass_ticks((a,), lambda _: ghast.id not in a.entities)
    assert [s[0] for s in a.sounds if s[0] in GHAST_GOGGLES] == [GHAST_GOGGLES[1]], a.sounds


@test()
def ghasts_happy_one_lets_nothing_lie_in_it(srv: Server):
    """ItemEntity.tick: an item that a wall has come over looks for a way out of it (noPhysics, moveTowardsClosestSpace), and one that lies at rest is no
    exception. A grown happy ghast is such a wall from when it comes to stay - as its tag says, or as who rode it gets off -; while it is ridden
    and does not, it is none to an item."""
    a = wet_start(srv)
    (b,) = _joined_by(srv, a, "Bob")
    x, y, z = SPAWN[0] + 8, SPAWN[1], SPAWN[2]
    is_at = lambda: _ghast_is_at(a, "@e[type=item,limit=1]")        # noqa: E731

    def lies() -> tuple:
        """An item at rest where the next one comes, and nothing else."""
        run_command(a, "kill @e[type=!player]")
        step_game(a, 22)
        run_command(a, "kill @e[type=item]")
        run_command(a, f'summon item {x + 0.25} {y} {z} {{Item:{{id:"minecraft:stone",count:1}},PickupDelay:32767s,Motion:[0d,0d,0d]}}')
        step_game(a, 60)
        return is_at()

    lay = lies()
    step_game(a, 10)
    assert is_at() == lay
    run_command(a, f"summon happy_ghast {x} {y} {z} {{{GHAST_HANGS},still_timeout:500}}")
    step_game(a, 5)
    assert is_at() != lay, lay

    lay = lies()
    ghast = _mob(a, "kHappyGhast", f"summon happy_ghast {x} {y} {z} {{{GHAST_HANGS},{GHAST_HARNESS}}}")
    step_game(a, 1)
    _sees(b)
    _ghast_clicked(b, b.entities[ghast.id])
    step_game(a, 10)
    assert b.rides() == ghast.id and is_at() == lay, (is_at(), lay)
    _gets_off(b, a)
    step_game(a, 5)
    assert is_at() != lay, lay


@test()
def ghasts_happy_one_that_is_ridden_is_in_the_way_of_another(srv: Server):
    """HappyGhast.canBeCollidedWith(other): while somebody sits on it a happy ghast is a wall to another one - who flies against it is put back and told where
    that is (handleMoveVehicle). One that nobody rides, and that does not hold still, is gone through."""
    a = wet_start(srv)
    (b,) = _joined_by(srv, a, "Bob")
    x, y, z = SPAWN[0] + 5, SPAWN[1], SPAWN[2]
    hers, his = (_mob(a, "kHappyGhast", f"summon happy_ghast {x} {y} {z + dz} {{{GHAST_HANGS},{GHAST_HARNESS},Rotation:[0f,0f]}}") for dz in (0, 4.5))
    step_game(a, 2)
    _sees(b)
    seen = b.entities[hers.id]
    _ghast_clicked(a, hers)
    _sees(b)

    def says(to: float) -> list:
        """What she is told of where she says it is: nothing, if it is there."""
        mark = len(a.vehicle_moves)
        a.send("move_vehicle", mc.move_vehicle(x, y, to, 0.0, 0.0, False))
        _sees(a, b)
        return [m[:3] for m in a.vehicle_moves[mark:]]

    assert says(z + 1.0) == [] and math.dist(seen.pos, (x, y, z + 1.0)) < 1e-3, (a.vehicle_moves, seen.pos)
    assert says(z) == [] and math.dist(seen.pos, (x, y, z)) < 1e-3, (a.vehicle_moves, seen.pos)
    _ghast_clicked(b, b.entities[his.id])
    _sees(a)
    assert b.rides() == his.id and a.rides() == hers.id, (a.rides(), b.rides())
    assert says(z + 1.0) == [(x, y, z)] and math.dist(seen.pos, (x, y, z)) < 1e-3, (a.vehicle_moves, seen.pos)
    assert says(z + 0.25) == [] and math.dist(seen.pos, (x, y, z + 0.25)) < 1e-3, (a.vehicle_moves, seen.pos)


@test()
def ghasts_happy_one_goes_with_two_to_another_dimension(srv: Server):
    """Entity.teleportCrossDimension: who sat on it sits on it there, in the order they sat - "for (newPassenger : newPassengers)
    newPassenger.startRiding(newEntity, true, false)" -, so who flew it flies it, and nobody else."""
    a = wet_start(srv)
    (b,) = _joined_by(srv, a, "Bob")
    x, y, z = SPAWN[0] + 5, SPAWN[1], SPAWN[2]
    ghast = _mob(a, "kHappyGhast", f"summon happy_ghast {x} {y} {z} {{{GHAST_HANGS},{GHAST_HARNESS},Rotation:[0f,0f]}}")
    step_game(a, 1)
    _sees(b)
    _ghast_clicked(a, ghast)
    _sees(b)
    _ghast_clicked(b, b.entities[ghast.id])
    _sees(a)
    assert ghast.passengers == [a.entity_id, b.entity_id], ghast.passengers
    uuid = ghast.uuid
    a.order, b.order = [], []
    a.send("chat_command", mc.mc_str("execute in minecraft:the_nether run tp @e[type=happy_ghast,limit=1] 40.5 90 37.5"))
    crossed(a, rides=True)
    crossed(b, said=False, rides=True)
    pass_ticks((a, b), lambda _: a.rides() is not None and b.rides() is not None)
    _sees(a, b)
    for who in (a, b):
        there = who.entities[who.rides()]
        assert there.uuid == uuid and there.passengers == [a.entity_id, b.entity_id], (there.uuid, there.passengers)
    seen = b.entities[b.rides()]
    for who, up, to in ((a, 0.5, 0.5), (b, 2.0, 0.5)):
        who.send("move_vehicle", mc.move_vehicle(40.5, 90.0 + up, 37.5, 0.0, 0.0, False))
        _sees(a, b)
        assert math.dist(seen.pos, (40.5, 90.0 + to, 37.5)) < 1e-3, (up, seen.pos)


@test()
def ghasts_happy_one_mends_in_the_snow():
    """HappyGhast.continuousHeal asks whether anything falls there (precipitationAt), not whether that is rain: snow mends it too, a point a second -
    but not under a roof."""
    world = flat_world_of("snowy_plains")
    srv = None
    try:
        srv = Server(EXE, world=world)
        a = wet_start(srv)
        x, y, z = SPAWN
        fx, fy, fz = math.floor(x), math.floor(y), math.floor(z)
        run_command(a, f"fill {fx + 12} {fy + 8} {fz - 3} {fx + 18} {fy + 8} {fz + 3} stone")
        run_command(a, "weather rain 1d")
        step_game(a, 25)                            # (a hundredth more a tick, and it falls from a fifth on)
        for tag, dx in (("open", 6), ("roofed", 15)):
            run_command(a, f'summon happy_ghast {x + dx} {y + 1} {z} {{{GHAST_HANGS},Health:5f,Tags:["{tag}"]}}')
        step_game(a, 40)
        health = {tag: _entity_tag(a, f"@e[tag={tag},limit=1]", "Health") for tag in ("open", "roofed")}
        assert health == {"open": "7.0f", "roofed": "5.0f"}, health
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def ghasts_young_one_follows_the_grown_and_friendly(srv: Server):
    """HappyGhastAi: where there is no player a ghastling follows the nearest grown mob it sees of #followable_friendly_mobs (AdultSensorAnyType, BabyFollowAdult):
    a cow, and neither a calf nor a turtle. One that is hurt flies about in a panic for a while (AnimalPanic), twice as fast."""
    a = brain_start(srv)
    change_mode(a, "gamemode spectator")            # (who looks on is nobody to follow: PlayerSensor)
    x, y, z = SPAWN
    _ghastling_room(a)
    young = _mob(a, "kHappyGhast", f'summon happy_ghast {x + 9} {y + 1} {z} {{Age:-24000,Tags:["y"]}}')
    for kind, more in (("cow", ",Age:-24000"), ("turtle", "")):
        run_command(a, f"summon {kind} {x + 12} {y} {z + 2} {{{NO_SPEED}{more}}}")
    adult = lambda: _memories(a, young)["nearest_visible_adult"]            # noqa: E731
    step_game(a, 45)
    assert adult() == "-", _memories(a, young)
    run_command(a, f"summon cow {x} {y} {z} {{{NO_SPEED}}}")
    # (Two sensors, each with a turn every twenty ticks: this one goes through whom the other saw.)
    assert _until(a, lambda: adult() != "-", 41) is not None, _memories(a, young)
    # (To within two blocks of where its walk leads, the cow's eyes - once the stroll that it is on is over: as above.)
    assert _until_by(a, lambda: math.dist(young.pos, (x, y + 1.3, z)) < 4.0, 600, 5), (young.pos, _brain(a, young))
    assert "panic" not in _brain(a, young)["activities"]
    run_command(a, "damage @e[tag=y,limit=1] 1 minecraft:cactus")
    # (HurtBySensor looks every twenty ticks; a panic is a hundred to a hundred and twenty long.)
    assert _until(a, lambda: "panic" in _brain(a, young)["activities"], 21) is not None, _brain(a, young)
    assert _until_by(a, lambda: "panic" not in _brain(a, young)["activities"], 130, 5), _brain(a, young)


@test()
def ghasts_happy_one_is_heard_seldom_while_it_is_ridden_or_hurt(srv: Server):
    """Mob.baseTick: a draw in a thousand against a count that goes up from minus its class's interval - 120 of a happy ghast, six times that while
    somebody sits on it (getAmbientSoundInterval). And it begins anew with every hurt (Mob.playHurtSound): one that is hurt every hundred ticks is heard for
    that alone."""
    a = wet_start(srv)
    x, y, z = SPAWN
    AMBIENT, HURT = (mc.SOUND_IDS[f"entity.happy_ghast.{what}"] for what in ("ambient", "hurt"))
    ghasts = {}
    for tag, dx, more in (("alone", 6, ""), ("ridden", 12, f",Passengers:[{_one('chicken')}]"), ("hurt", 18, "")):
        ghasts[tag] = _mob(a, "kHappyGhast", f'summon happy_ghast {x + dx} {y} {z} {{{GHAST_HANGS},Tags:["{tag}"]{more}}}')
    del a.sounds[:], a.ambient_sounds[:]
    for _ in range(8):
        run_command(a, "damage @e[tag=hurt,limit=1] 1 minecraft:generic")
        step_game(a, 100)
    heard = lambda sound: {tag: sum(s[0] == sound and abs(s[2][0] - e.pos[0]) < 1.0 for s in a.sounds + a.ambient_sounds)       # noqa: E731
                           for tag, e in ghasts.items()}
    assert heard(HURT) == {"alone": 0, "ridden": 0, "hurt": 8}, heard(HURT)
    # (Two are never closer together than the interval; forty ticks more it takes as a rule. In eight hundred: five, or one, or two.)
    found = heard(AMBIENT)
    assert found["hurt"] == 0 and 1 <= found["ridden"] <= 2 and 3 <= found["alone"] <= 7, found
