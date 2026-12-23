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
    assert blast["radius"] == 3.0 and any(state == AIR for state in changed.values()), (blast, changed)


@test()
def ghasts_die_of_a_fireball_sent_back(srv: Server):
    """No fire hurts a ghast, and so no fireball that is nobody's; one that a player has sent back is a thousand points to it
    (Ghast.isReflectedFireball), and it leaves a music disc for it. One whose tag says that nothing hurts it is not hurt by that either."""
    a = wet_start(srv)
    run_command(a, "difficulty normal")
    x, y, z = SPAWN
    G, HERS = "@e[type=ghast,limit=1]", f",LeftOwner:1b,Owner:{_uuid_tag('Alice')}"

    def hit(more: str, ball_is: str) -> tuple:
        """A ghast that a fireball flies into: how it is, and what was said of it."""
        ghast = _mob(a, "kGhast", f"summon ghast {x + 7} {y + 2} {z + 4} {{{GHAST_HANGS}{more}}}")
        step_game(a, 2)
        ball = _charge(a, (x + 2, y + 4.2, z + 4), "1.0d,0.0d,0.0d", ball_is, kind="fireball")
        mark = len(a.entity_log)
        _flown_out(a, ball.id)
        settle(a)
        return _entity_tag(a, G, "Health"), [what for name, what in log_of(a, ghast.id, mark) if name == "entity_event"]

    def none_left() -> None:
        run_command(a, "kill @e[type=ghast]")
        step_game(a, 22)
        run_command(a, "kill @e[type=item]")
        assert not of_type(a, "kGhast") and not items_of(a, "kMusicDiscTears")

    assert hit("", "") == ("10.0f", [])
    none_left()
    assert hit(",Invulnerable:1b", HERS) == ("10.0f", [])
    none_left()
    assert hit("", HERS) == ("0.0f", [3])       # EntityEvent.DEATH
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
    says(b, x + 1.5, y + 1.0, z)
    assert math.dist(seen.pos, to) < 1e-3, seen.pos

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
    says so at once to who sees it (STAYS_STILL, an entity_position_sync); a pig stands on it as on a block
    (HappyGhast.canBeCollidedWith). Ten ticks after the player has gone it is none any more: the pig falls. Of a spectator, and of who sits on another
    happy ghast, it takes no notice."""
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
    step_game(a, 25)
    assert still() and _ghast_is_at(a, G) == at, (_ghast_is_at(a, G), at)
    assert float(_entity_tag(a, G, "Rotation[0]").rstrip("f")) % 90.0 == 0.0, _entity_tag(a, G, "Rotation[0]")
    assert _entity_tag(a, "@e[tag=p,limit=1]", "OnGround") == "1b", pig.pos
    assert abs(_ghast_is_at(a, "@e[tag=p,limit=1]")[1] - (at[1] + 4.0)) < 1e-9, pig.pos

    run_command(a, f"tp @s {SPAWN[0]} {SPAWN[1]} {SPAWN[2]}")
    step_game(a, 9)
    assert still() and _ghast_is_at(a, G) == at
    step_game(a, 1)
    assert not still()
    step_game(a, 10)
    assert _ghast_is_at(a, "@e[tag=p,limit=1]")[1] < at[1] + 3.9, pig.pos

    # ---- she sits on one, over the other.
    run_command(a, "kill @e[tag=p]")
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
    young = _mob(a, "kHappyGhast", f'summon happy_ghast {x + 9} {y + 1} {z} {{Age:-24000,Tags:["y"]}}')
    GOALS = mc.DEBUG_SUBSCRIPTION["kGoalSelectors"]
    step_game(a, 25)
    told = _brain(a, young)
    assert told["activities"] == ["core", "idle"] and not a.debug_values.get((young.id, GOALS)), (told, a.debug_values)
    assert young.data[mc.AGEABLE_DATA["kBaby"]] == (BOOL, True)
    # (To within two blocks of where its walk leads, her eyes: "followRange.minInclusive() - 1".)
    near = lambda: math.dist(young.pos, (x, y + 1.62, z)) < 4.0          # noqa: E731
    assert _until_by(a, near, 400, 5), (young.pos, _brain(a, young))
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
