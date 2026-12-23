# SPDX-License-Identifier: GPL-3.0-or-later
# The breeze (server/mobs/mob_breeze.cpp). What a vanilla server shows of the same: tools/vanilla/mob_steps/breeze.py.

BREEZES = mc.DEBUG_SUBSCRIPTION["kBreezes"]
# One that jumps as far as a tag says and no further: it follows for twelve blocks, which leaves it one angle of its five.
BREEZE_SHORT = NO_SPEED[:-1] + ',{id:"minecraft:follow_range",base:12d}]'
# ...and one that no burst of wind throws, its own neither.
BREEZE_FIRM = NO_SPEED[:-1] + ',{id:"minecraft:explosion_knockback_resistance",base:1d}]'
BREEZE_HEARD = {mc.SOUND["kEntityBreeze" + name]: name for name in ("Jump", "Land", "Inhale", "Shoot", "Slide", "Deflect")}


def _breeze_start(srv: Server) -> Client:
    """brain_start, and told what a breeze says of itself (`breezes`: DebugBreezeInfo)."""
    a = brain_start(srv)
    a.send("debug_subscription_request", mc.debug_subscription_request("kBrains", "kBreezes"))
    settle(a)
    return a


def _breeze(a: Client, x: float, y: float, z: float, more: str = "", speed: bool = False):
    return _mob(a, "kBreeze", f'summon breeze {x} {y} {z} {{OnGround:1b{"" if speed else "," + NO_SPEED}{"," + more if more else ""}}}')


def _breeze_holds(**memories) -> str:
    """The tag of a Brain with these memories: a value, or (a value, the ticks it has)."""
    held = {key: what if isinstance(what, tuple) else (what, None) for key, what in memories.items()}
    return "Brain:{memories:{%s}}" % ",".join(
        f'"minecraft:{key}":{{value:{value}{"" if ttl is None else f",ttl:{ttl}L"}}}' for key, (value, ttl) in held.items())


def _breeze_pose(e) -> str:
    at = e.data.get(D_POSE, (POSE_T, mc.POSE["kStanding"]))[1]
    return next(name[1:] for name, value in mc.POSE.items() if value == at)


def _breeze_heard(a: Client, mark: int) -> list:
    return [BREEZE_HEARD[s[0]] for s in a.sounds[mark:] if s[0] in BREEZE_HEARD]


@test(gamemode="survival")
def breeze_jumps_and_shoots(srv: Server):
    """A breeze after a player (LongJump, Shoot): it breathes in for ten ticks where it stands, its face to where it will jump; it
    is off with the velocity of the one angle its follow range leaves it, and nothing slows it on the way; it comes down, is
    heard, and takes aim; fifteen ticks later a charge of wind of its own flies at the player from its middle; and it rests. An
    operator who asks is told whom it is after and where it jumps to (DebugBreezeInfo)."""
    a = _breeze_start(srv)
    x, y, z = SPAWN[0] + 7, SPAWN[1], SPAWN[2]
    S = mc.SOUND
    # Four blocks west of the block it stands in and five south. It follows for twelve blocks: 0.058333334f * 12 is seven tenths of a
    # block a tick, and of its five angles only forty degrees are as slow (tests/unit/mobs/breeze_test.cpp).
    to = (math.floor(x) - 4, math.floor(y), math.floor(z) + 5)
    breeze = _mob(a, "kBreeze", f'summon breeze {x} {y} {z} {{OnGround:1b,{BREEZE_SHORT},{_breeze_holds(breeze_jump_target="[I;%d,%d,%d]" % to)}}}')
    ONE = "@e[type=breeze,limit=1]"
    where = lambda: tuple(_number(a, ONE, f"Pos[{i}]") for i in range(3))   # noqa: E731
    voices = len(a.entity_sounds)
    # (Its sensor's first turn is drawn, and so is whether it strolls before that: it glides for forty-one ticks at most, and is to
    # shoot for sixty then, which it does not with a place to jump to.)
    assert _until(a, lambda: _breeze_pose(breeze) == "Inhaling", 110) is not None, _brain(a, breeze)
    assert a.debug_values[(breeze.id, BREEZES)] == {"target": a.entity_id, "jump": to}, a.debug_values
    assert [s[:3] for s in a.entity_sounds[voices:] if s[0] == S["kEntityBreezeCharge"]] == [(S["kEntityBreezeCharge"], 5, breeze.id)], a.entity_sounds
    memory = _memories(a, breeze)
    assert (memory["attack_target"], memory["breeze_jump_inhaling"], memory["breeze_shoot"]) == ("Alice", "INSTANCE (ttl)", "-"), memory
    assert _place(a, breeze, "breeze_jump_target") == to and _brain(a, breeze)["activities"] == ["core", "fight"], _brain(a, breeze)
    assert abs(_number(a, ONE, "Rotation[0]") - (math.degrees(math.atan2(5, -4)) - 90)) < 0.1      # (all of it, at once: lookAt)
    # ---- what has ten ticks to live is there for ten: ten more like that, and in the eleventh it is in the air.
    mark = len(a.sounds)
    step_game(a, 10)
    assert _breeze_pose(breeze) == "Inhaling" and where() == (x, y, z) and _breeze_heard(a, mark) == [], (breeze.data, where())
    # From where it stands to half a block short of the middle of that block's bottom: r = sqrt(41) - 0.5 on the level; its speed is
    # sqrt(r * g / sin(80 degrees)), and nineteen twentieths of that (LongJumpUtil.calculateJumpVectorForAngle).
    far, g = math.sqrt(41), 0.08
    speed = math.sqrt((far - 0.5) * g / math.sin(math.radians(80))) * 0.95
    along, up = speed * math.cos(math.radians(40)), speed * math.sin(math.radians(40))
    for n in range(1, 12):      # (n * up - 0.04 * n * (n - 1) is less than nothing from n = 12 on: there it comes down)
        step_game(a, 1)
        want = (x - n * along * 4 / far, y + n * up - g * n * (n - 1) / 2, z + n * along * 5 / far)
        assert all(abs(got - w) < 1e-5 for got, w in zip(where(), want)), (n, where(), want)
        assert _breeze_pose(breeze) == "LongJumping", (n, breeze.data)
    assert _breeze_heard(a, mark) == ["Jump"], a.sounds[mark:]
    step_game(a, 1)
    assert where()[1] == y and _breeze_pose(breeze) == "LongJumping", (where(), breeze.data)
    # ---- it knows of that in the tick behind; a jump and a shot each wait for their turn: ten ticks, a hundred.
    step_game(a, 1)
    assert _breeze_pose(breeze) == "Standing" and _breeze_heard(a, mark) == ["Jump", "Land"], (breeze.data, a.sounds[mark:])
    memory = _memories(a, breeze)
    assert memory["breeze_jump_cooldown"] == memory["breeze_shoot"] == "INSTANCE (ttl)", memory
    # ...the jump is over in the next, with its target; and then it aims.
    step_game(a, 1)
    assert a.debug_values[(breeze.id, BREEZES)] == {"target": a.entity_id, "jump": None} and _breeze_pose(breeze) == "Standing"
    step_game(a, 1)
    assert _breeze_pose(breeze) == "Shooting" and _breeze_heard(a, mark) == ["Jump", "Land", "Inhale"], (breeze.data, a.sounds[mark:])
    assert _memories(a, breeze)["breeze_shoot_charging"] == "INSTANCE (ttl)" and not of_type(a, "kBreezeWindCharge")
    # (Ten ticks to live, set two ticks ago: there for eight more. The next jump waits for that - and for the shot.)
    step_game(a, 8)
    assert _memories(a, breeze)["breeze_jump_cooldown"] == "INSTANCE (ttl)", _brain(a, breeze)
    step_game(a, 1)
    assert _memories(a, breeze)["breeze_jump_cooldown"] == "-", _brain(a, breeze)
    step_game(a, 6)
    assert not of_type(a, "kBreezeWindCharge")
    bx, by, bz = where()
    step_game(a, 1)
    (charge,) = of_type(a, "kBreezeWindCharge").values()
    assert charge.object_data == breeze.id, charge.object_data      # (whose it is)
    # getFiringYPosition: half of its 1.77 up, and three tenths of a block; at three tenths of the player's 1.8, 0.7 of a block a tick;
    # on normal "5 - difficulty * 4" is -3, and a draw is off by up to 0.0172275 times that to either side, before it is scaled.
    from_y = by + f32(1.77) / 2 + 0.3
    assert all(abs(got - want) < 1e-5 for got, want in zip(charge.spawned[0], (bx, from_y, bz))), (charge.spawned, (bx, from_y, bz))
    way = (SPAWN[0] - bx, SPAWN[1] + 0.3 * f32(1.8) - from_y, SPAWN[2] - bz)
    length = math.sqrt(sum(v * v for v in way))
    assert all(abs(got - 0.7 * v / length) < 0.7 * 3 * 0.0172275 + 1e-3 for got, v in zip(charge.spawned[1], way)), (charge.spawned, way)
    (shot,) = [s for s in a.sounds[mark:] if s[0] == S["kEntityBreezeShoot"]]
    assert shot[1] == 5 and shot[3] == 1.5, shot
    # ---- twenty ticks of it, and the one behind them: it stands again, and does not shoot twice.
    step_game(a, 4)
    assert _breeze_pose(breeze) == "Shooting", breeze.data
    step_game(a, 1)
    memory = _memories(a, breeze)
    assert _breeze_pose(breeze) == "Standing" and (memory["breeze_shoot"], memory["breeze_shoot_cooldown"]) == ("-", "INSTANCE (ttl)"), memory
    assert _breeze_heard(a, mark).count("Shoot") == 1


@test(gamemode="survival")
def breeze_wants_room_to_jump(srv: Server):
    """LongJump.canRun: with anything but air or water in the four blocks over it a breeze does not jump, nor out of honey, nor at
    whom is within four blocks of it. It glides meanwhile (Slide: SLIDING, heard) and shoots when that is over. With the roof gone it
    jumps, wherever its draw has it."""
    a = _breeze_start(srv)
    x, y, z = SPAWN[0] + 8, SPAWN[1], SPAWN[2]
    bx, by, bz = math.floor(x), math.floor(y), math.floor(z)
    roof = f"fill {bx - 1} {by + 4} {bz - 1} {bx + 1} {by + 4} {bz + 1} "        # (the fourth over it: the last that is asked)
    run_command(a, roof + "stone")
    breeze = _breeze(a, x, y, z)

    def poses(ticks: int, last: str = "") -> list:
        """The poses it was in, one after another - up to `last`."""
        out = [_breeze_pose(breeze)]
        for _ in range(ticks):
            if out[-1] == last:
                break
            step_game(a, 1)
            if (now := _breeze_pose(breeze)) != out[-1]:
                out.append(now)
        return out

    mark = len(a.sounds)
    # (Its sensor's turn: twenty ticks at most. A glide that gets nowhere is over within forty-one - a stroll it chose before it
    # knew of her is one as well -, a shot in twenty-one.)
    seen = poses(100)
    assert seen[:4] == ["Standing", "Sliding", "Standing", "Shooting"] and not {"Inhaling", "LongJumping"} & set(seen), seen
    assert _breeze_heard(a, mark)[:3] == ["Slide", "Inhale", "Shoot"], a.sounds[mark:]
    run_command(a, roof + "air")
    assert _until(a, lambda: _breeze_pose(breeze) == "Inhaling", 100) is not None, (_brain(a, breeze), breeze.data)
    run_command(a, "kill @e[type=breeze]")
    step_game(a, 22)

    # ---- on honey: it is in it (15 sixteenths of a block high), and stays.
    run_command(a, f"setblock {bx} {by} {bz} honey_block")
    breeze = _breeze(a, x, y + 0.9375, z)
    seen = poses(100)
    assert "Shooting" in seen and not {"Inhaling", "LongJumping"} & set(seen), seen
    run_command(a, "kill @e[type=breeze]")
    run_command(a, f"setblock {bx} {by} {bz} air")
    step_game(a, 22)

    # ---- three blocks from her: too near. What it does first is to glide. (Its shot throws itself, there: no further than that.)
    breeze = _breeze(a, SPAWN[0] + 3, y, z)
    assert (seen := poses(70, "Shooting")) == ["Standing", "Sliding", "Standing", "Shooting"], seen


@test(gamemode="survival")
def breeze_jumps_out_of_water(srv: Server):
    """LongJump in water that is shallow to a breeze - no deeper than its eyes are high (getFluidJumpThreshold: 1.3452; to any other
    mob it is, from 0.4 on): it keeps in mind that it is on its way out (breeze_leaving_water), so that the water it is in yet in the
    tick behind does not end its jump. In water that is deeper it is stuck, and shoots."""
    a = _breeze_start(srv)
    x, y, z = SPAWN[0] + 7, SPAWN[1], SPAWN[2]
    bx, by, bz = math.floor(x), math.floor(y), math.floor(z)
    run_command(a, f"fill {bx - 1} {by - 1} {bz - 1} {bx + 1} {by - 1} {bz + 1} water")
    # A block up, five west and two south: of its angles only fifty-five degrees are slow enough for seven tenths of a block a tick
    # (r = sqrt(29) - 0.5: 0.6968; at sixty 0.7153, at forty 0.7245). On its way up, 0.6968 * 0.95 * sin(55 degrees) = 0.542 in the
    # first tick, it is under the surface yet when it is asked again.
    held = _breeze_holds(breeze_jump_target=f"[I;{bx - 5},{by},{bz + 2}]")
    breeze = _mob(a, "kBreeze", f"summon breeze {x} {y - 1} {z} {{OnGround:1b,{BREEZE_SHORT},{held}}}")
    ONE = "@e[type=breeze,limit=1]"
    assert _until(a, lambda: _breeze_pose(breeze) == "Inhaling", 110) is not None, _brain(a, breeze)
    assert abs(_number(a, ONE, "Pos[1]") - (y - 1)) < 1e-6, "it stands on the bottom, and does not swim"
    step_game(a, 11)
    assert _breeze_pose(breeze) == "LongJumping" and _memories(a, breeze)["breeze_leaving_water"] == "INSTANCE", _brain(a, breeze)
    assert _number(a, ONE, "Pos[1]") < y - 0.2, "its feet are out of the water"
    step_game(a, 1)
    assert _breeze_pose(breeze) == "LongJumping", _brain(a, breeze)
    assert _until(a, lambda: _breeze_pose(breeze) == "Standing", 40) is not None, breeze.data
    run_command(a, "kill @e[type=breeze]")
    # ---- three deep, and a stone over the middle that keeps it under (at the top it is, now and then, in no more than it can jump
    # from): 1.66 of water over its feet. It sees her over the edge, two and a half blocks off, where what it shoots bursts: that would
    # throw it out from under the stone.
    run_command(a, f"fill {bx - 2} {by - 3} {bz - 2} {bx + 2} {by - 1} {bz + 2} water")
    run_command(a, f"setblock {bx} {by} {bz} stone")
    step_game(a, 2)
    breeze = _mob(a, "kBreeze", f"summon breeze {x} {y - 2} {z} {{{BREEZE_FIRM}}}")
    seen = set()
    for _ in range(100):
        step_game(a, 1)
        seen.add(_breeze_pose(breeze))
    assert "Shooting" in seen and not {"Inhaling", "LongJumping"} & seen, seen


@test(gamemode="survival")
def breeze_glides_away(srv: Server):
    """Slide, BreezeAi.SlideToTargetSink: with a player within four blocks a breeze goes over the ground to a place further from them
    than it is, at six tenths of its speed; where it stops it takes aim at once - the shot it is to make has sixty ticks."""
    a = _breeze_start(srv)
    x, y, z = SPAWN
    where = lambda: (_number(a, one, "Pos[0]"), _number(a, one, "Pos[2]"))      # noqa: E731
    # Two times in three one that knows of nobody yet has chosen a stroll, which it glides as well: that one is let go, and so is one
    # whose place is the block beside it, where it does not go. (Thirty in a row: two in a hundred thousand.)
    for n in range(30):
        one = f"@e[tag=g{n},limit=1]"
        breeze = _breeze(a, x + 2, y, z, f'Tags:["g{n}"]')
        assert _until(a, lambda: _memories(a, breeze)["attack_target"] == "Alice", 21) is not None, _brain(a, breeze)
        memory = _memories(a, breeze)
        if (memory["walk_target"], memory["breeze_shoot"]) == ("-", "-"):
            assert _until(a, lambda: _memories(a, breeze)["walk_target"] != "-", 3) is not None, _brain(a, breeze)
            to = _place(a, breeze, "walk_target")
            if abs(to[0] - math.floor(x + 2)) + abs(to[1] - math.floor(y)) + abs(to[2] - math.floor(z)) > 1:
                break
        run_command(a, f"kill {one}")
    else:
        raise AssertionError("each of thirty strolled")
    assert where() == (x + 2, z) and math.hypot(to[0] + 0.5 - x, to[2] + 0.5 - z) > 2.0, (where(), to)
    mark = len(a.sounds)
    step_game(a, 1)
    assert _breeze_pose(breeze) == "Sliding" and _breeze_heard(a, mark) == ["Slide"], (breeze.data, a.sounds[mark:])
    assert _place(a, breeze, "walk_target") == to and _brain(a, breeze)["activities"] == ["core", "idle"], _brain(a, breeze)
    run_command(a, f"attribute {one} minecraft:movement_speed base reset")
    off = lambda: math.hypot(where()[0] - to[0] - 0.5, where()[1] - to[2] - 0.5)        # noqa: E731
    began = off()
    assert _until(a, lambda: _breeze_pose(breeze) != "Sliding", 41) is not None, breeze.data
    # (It is there within a block, or its time is up on the way: twenty ticks at the least, of three tenths of a block.)
    assert _breeze_pose(breeze) == "Standing" and (off() < 2.0 or off() < began - 3.0), (breeze.data, began, off())
    assert _memories(a, breeze)["breeze_shoot"] == "INSTANCE (ttl)" and _brain(a, breeze)["activities"] == ["core", "fight"], _brain(a, breeze)
    step_game(a, 1)
    assert _breeze_pose(breeze) == "Shooting" and _breeze_heard(a, mark) == ["Slide", "Inhale"], (breeze.data, a.sounds[mark:])


@test(gamemode="survival")
def breeze_shoots_from_where_it_sits(srv: Server):
    """ShootWhenStuck: a breeze that sits on somebody, or that levitates, does not jump; it shoots, again and again: twenty-one ticks
    for a shot, eleven until the next begins."""
    a = _breeze_start(srv)
    x, y, z = SPAWN
    for how in ("on a pig", "in the air"):
        if how == "on a pig":
            breeze = _mob(a, "kBreeze", f'summon pig {x + 8} {y} {z} {{NoAI:1b,Passengers:[{{id:"minecraft:breeze",{NO_SPEED}}}]}}')
        else:       # (it rises by a twentieth of a block a tick: six blocks up in the end, and ten from her)
            breeze = _breeze(a, x + 8, y, z)
            run_command(a, "effect give @e[type=breeze,limit=1] minecraft:levitation 1000 0")
        made, known, seen = [], set(of_type(a, "kBreezeWindCharge")), set()
        for tick in range(1, 130):
            step_game(a, 1)
            seen.add(_breeze_pose(breeze))
            new = set(of_type(a, "kBreezeWindCharge")) - known
            known |= new
            made += [tick] * len(new)
        # (Its sensor looks within twenty ticks. What it strolls until then - from its second tick on, for its first is its FIGHT's: it
        # glides from the third for forty-one at most, and gets nowhere - leaves it to shoot in the 45th; else it is stuck in the tick
        # behind its sensor's. Sixteen to aim: the first by the 61st, and two behind it.)
        assert not {"Inhaling", "LongJumping"} & seen and len(made) >= 3 and made[0] <= 61, (how, seen, made)
        assert {b - a_ for a_, b in zip(made, made[1:])} == {32}, (how, made)
        run_command(a, "kill @e[type=!player]")
        step_game(a, 22)


@test(gamemode="survival")
def breeze_is_hurt_and_lifted(srv: Server):
    """LongJump of one that somebody hurt while it breathed in: it waits for two ticks before it may jump again, where the others wait for
    ten (JUMP_COOLDOWN_WHEN_HURT_TICKS). With a jump boost it is off as fast along the ground, and faster up by what of its way is up
    (calculateOptimalJumpVector: "velocity.normalize().y * getJumpBoostPower()")."""
    a = _breeze_start(srv)
    x, y, z = SPAWN[0] + 7, SPAWN[1], SPAWN[2]
    to = (math.floor(x) - 4, math.floor(y), math.floor(z) + 5)      # (forty degrees, as in breeze_jumps_and_shoots)
    breeze = _mob(a, "kBreeze", f'summon breeze {x} {y} {z} {{OnGround:1b,{BREEZE_SHORT},{_breeze_holds(breeze_jump_target="[I;%d,%d,%d]" % to)}}}')
    ONE = "@e[type=breeze,limit=1]"
    run_command(a, f"effect give {ONE} minecraft:jump_boost 1000 1")
    assert _until(a, lambda: _breeze_pose(breeze) == "Inhaling", 110) is not None, _brain(a, breeze)
    # (Its HURT_BY is a sensor's, which looks every twenty ticks for what hurt it within forty: it is there from the twentieth at the
    # latest to the fortieth at the soonest, and it comes down in the 25th.)
    assert said_one(a, f"damage {ONE} 1 minecraft:generic")["translate"] == "commands.damage.success"
    step_game(a, 11)
    speed = math.sqrt((math.sqrt(41) - 0.5) * 0.08 / math.sin(math.radians(80))) * 0.95
    up, along = math.sin(math.radians(40)), math.cos(math.radians(40))
    want = (x - speed * along * 4 / math.sqrt(41), y + speed * up + up * 0.2, z + speed * along * 5 / math.sqrt(41))     # (two times a tenth)
    got = tuple(_number(a, ONE, f"Pos[{i}]") for i in range(3))
    assert all(abs(g - w) < 1e-5 for g, w in zip(got, want)), (got, want)
    # n * 0.551422 - 0.04 * n * (n - 1) is less than nothing from n = 15 on; and it knows of that in the tick behind.
    assert _until(a, lambda: _breeze_pose(breeze) == "Standing", 20) == 15, breeze.data
    waits = []
    for _ in range(4):
        memory = _memories(a, breeze)
        waits.append(memory["breeze_jump_cooldown"] != "-")
        assert memory["hurt_by"] != "-", memory
        step_game(a, 1)
    assert waits == [True, True, True, False], waits


@test(gamemode="survival")
def breeze_loses_whom_it_is_after(srv: Server):
    """Whom a breeze may not attack where they are - here: whom it does not see any more - it is after for a hundred ticks yet
    (Sensor.rememberPositives), and not one longer. Whom it would jump at and who is further off than it follows it lets be at once
    (LongJump.canRun); and from sixteen blocks on it forgets that it was to shoot (Shoot.checkExtraStartConditions)."""
    a = _breeze_start(srv)
    x, y, z = SPAWN
    ONE = "@e[type=breeze,limit=1]"
    after = lambda: _memories(a, breeze)["attack_target"] == "Alice" and "fight" in _brain(a, breeze)["activities"]    # noqa: E731
    # ---- a wall. (It rests from its jumps and its shots for good, and so it glides no more either: Slide asks for the first as well.)
    rests = _breeze_holds(breeze_jump_cooldown="{}", breeze_shoot_cooldown="{}")
    breeze = _breeze(a, x + 8, y, z, rests)
    assert _until(a, after, 70) is not None, _brain(a, breeze)
    step_game(a, 5)
    assert after(), _brain(a, breeze)
    wall = f"fill {math.floor(x) + 4} -60 0 {math.floor(x) + 4} -54 16 "
    run_command(a, wall + "stone")
    # Its last look but one had the count at a hundred, "decrementAndGet() >= 0" holds for a hundred looks: in the next it is over.
    assert _until(a, lambda: _memories(a, breeze)["attack_target"] == "-", 110) == 101, _brain(a, breeze)
    assert _memories(a, breeze)["nearest_attackable"] == "-" and _brain(a, breeze)["activities"] == ["core", "idle"], _brain(a, breeze)
    run_command(a, "kill @e[type=breeze]")
    run_command(a, wall + "air")
    step_game(a, 22)
    # ---- fourteen blocks off, of one that follows for twelve. (Under a roof it does not jump until then. It asks when it has no glide and
    # no shot before it: within forty-four ticks and twenty-one - where it does not see them for that alone it would take a hundred.)
    bx = math.floor(x) + 8
    run_command(a, f"fill {bx - 1} -56 7 {bx + 1} -56 9 stone")
    breeze = _mob(a, "kBreeze", f"summon breeze {x + 8} {y} {z} {{OnGround:1b,{BREEZE_SHORT}}}")
    assert _until(a, after, 70) is not None, _brain(a, breeze)
    run_command(a, f"tp {ONE} {x + 14} {y} {z}")
    seen = set()
    for _ in range(70):
        step_game(a, 1)
        seen.add(_breeze_pose(breeze))
        if _memories(a, breeze)["attack_target"] == "-":
            break
    assert _memories(a, breeze)["attack_target"] == "-" and not {"Inhaling", "LongJumping"} & seen, (seen, _brain(a, breeze))
    run_command(a, "kill @e[type=breeze]")
    step_game(a, 22)
    # ---- eighteen blocks off, of one that follows for twenty-four and is to shoot, for good
    breeze = _breeze(a, x + 18, y, z, _breeze_holds(breeze_shoot="{}", breeze_jump_cooldown="{}"))
    step_game(a, 1)
    assert _memories(a, breeze)["breeze_shoot"] == "INSTANCE", _brain(a, breeze)
    assert _until(a, after, 70) is not None, _brain(a, breeze)
    step_game(a, 1)
    assert after() and _memories(a, breeze)["breeze_shoot"] == "-" and _breeze_pose(breeze) == "Standing", _brain(a, breeze)


@test()
def breeze_attacks_players_and_golems(srv: Server):
    """Breeze.canAttack: whoever is no player and no iron golem it lets be, though they stand beside it - and whoever hits it, if it
    is none of the two; and a player in creative mode (BreezeAttackEntitySensor). No breeze can hurt another
    (Breeze.isInvulnerableTo)."""
    a = _breeze_start(srv)
    x, y, z = SPAWN[0] + 6, SPAWN[1], SPAWN[2]
    for kind, dz in (("cow", 3), ("villager", -3), ("snow_golem", 5), ("zombie", -5)):
        run_command(a, f'summon {kind} {x} {y} {z + dz} {{NoAI:1b,Tags:["{kind}"]}}')
    breeze = _breeze(a, x, y, z, 'Tags:["one"]')
    other = _mob(a, "kBreeze", f'summon breeze {x + 6} {y} {z} {{NoAI:1b,Tags:["other"]}}')
    step_game(a, SETTLED)
    memory = _memories(a, breeze)
    assert memory["nearest_attackable"] == memory["attack_target"] == "-" and memory["visible_mobs"].count(",") >= 5, memory
    assert a.debug_values[(breeze.id, BREEZES)] == {"target": None, "jump": None}, a.debug_values
    assert _brain(a, breeze)["activities"] == ["core", "idle"], _brain(a, breeze)
    # ---- a blow from a zombie hurts it, and it is after nobody; one from its like does nothing.
    whole = _number(a, "@e[tag=one,limit=1]", "Health")
    said = lambda by: said_one(a, f"damage @e[tag=one,limit=1] 2 minecraft:mob_attack by @e[tag={by},limit=1]")   # noqa: E731
    assert said("other") == failure(tr("commands.damage.invulnerable")) and _number(a, "@e[tag=one,limit=1]", "Health") == whole
    assert said("zombie")["translate"] == "commands.damage.success" and _number(a, "@e[tag=one,limit=1]", "Health") == whole - 2
    assert _until(a, lambda: _memories(a, breeze)["hurt_by"] != "-", 20) is not None, _brain(a, breeze)
    step_game(a, 3)
    assert _memories(a, breeze)["attack_target"] == "-", _brain(a, breeze)
    # ---- an iron golem it is after when its sensor next looks.
    run_command(a, f"summon iron_golem {x + 5} {y} {z + 2} {{NoAI:1b}}")
    (golem,) = of_type(a, "kIronGolem").values()
    assert _until(a, lambda: a.debug_values[(breeze.id, BREEZES)]["target"] == golem.id, 22) is not None, a.debug_values
    assert other.id in a.entities


@test()
def breeze_lands_and_is_not_hurt(srv: Server):
    """Breeze.causeFallDamage: what falls for more than three blocks is heard to land, and nothing hurts it (#fall_damage_immune);
    on slime as well, which has the fall of it do nothing (SlimeBlock.fallOn: a modifier of nought), on its own feet or on a pig. Two
    blocks nobody hears."""
    a = _breeze_start(srv)
    x, y, z = SPAWN[0] + 5, SPAWN[1], SPAWN[2]
    bx, by, bz = math.floor(x), math.floor(y), math.floor(z)

    def falls(blocks: float, on: str = "") -> int:
        """How often it is heard to land by when it has come down - and whole it is. `on`: a pig that falls with it."""
        if on:
            breeze = _mob(a, "kBreeze", f'summon {on} {x} {y + blocks} {z} {{{NO_SPEED},Passengers:[{{id:"minecraft:breeze",{NO_SPEED}}}]}}')
        else:
            breeze = _breeze(a, x, y + blocks, z)
        mark = len(a.sounds)
        for _ in range(30):
            step_game(a, 1)
            if _entity_tag(a, f"@e[type={on or 'breeze'},limit=1]", "OnGround") == "1b":
                break
        else:
            raise AssertionError("it never came down")
        # (On slime it is up again with the next tick, and down once more.)
        times = _breeze_heard(a, mark).count("Land")
        assert _number(a, "@e[type=breeze,limit=1]", "Health") == 30.0
        assert breeze.id in a.entities
        run_command(a, "kill @e[type=!player]")
        step_game(a, 22)
        return times

    assert falls(5) == 1
    assert falls(2) == 0
    run_command(a, f"fill {bx - 1} {by - 1} {bz - 1} {bx + 1} {by - 1} {bz + 1} slime_block")
    assert falls(5) == 1
    # ...and who sits on somebody falls as far as they do (Entity.propagateFallToPassengers), on slime too.
    assert falls(5, on="pig") == 1


@test()
def breeze_turns_back_what_flies(srv: Server):
    """Breeze.deflection: an arrow that meets a breeze is turned about at half its speed, and heard with the breeze (a sound of the
    entity's: Level.playSound(null, entity, ...)); a charge of wind is not, and bursts."""
    a = _breeze_start(srv)
    x, y, z = SPAWN[0] + 6, SPAWN[1], SPAWN[2]
    breeze = _mob(a, "kBreeze", f"summon breeze {x} {y} {z} {{NoAI:1b}}")
    DEFLECT = mc.SOUND["kEntityBreezeDeflect"]
    voices = len(a.entity_sounds)
    run_command(a, f"summon arrow {x - 1.5} {y + 1} {z} {{Motion:[1.0d,0.0d,0.0d],NoGravity:1b}}")
    assert _until(a, lambda: any(s[0] == DEFLECT for s in a.entity_sounds[voices:]), 4) is not None, a.entity_sounds[voices:]
    assert [s for s in a.entity_sounds[voices:] if s[0] == DEFLECT] == [(DEFLECT, 5, breeze.id, 1.0, 1.0)], a.entity_sounds[voices:]
    assert _number(a, "@e[type=arrow,limit=1]", "Motion[0]") < -0.45
    assert _number(a, "@e[type=breeze,limit=1]", "Health") == 30.0
    run_command(a, "kill @e[type=arrow]")
    voices, bursts = len(a.entity_sounds), len(a.explosions)
    charge = _charge(a, (x - 1.5, y + 1, z), "0.5d,0.0d,0.0d")
    assert _until(a, lambda: charge.id not in a.entities, 6) is not None
    assert len(a.explosions) == bursts + 1 and not [s for s in a.entity_sounds[voices:] if s[0] == DEFLECT], a.entity_sounds[voices:]


@test()
def breeze_is_kept():
    """What a breeze has in mind is there when the server starts again: where it was to jump, that it was to shoot and for how long
    yet, that it is on its way out of water."""
    world = tempfile.mkdtemp(prefix="world-breeze-")
    srv = None
    x, y, z = SPAWN[0] + 4, SPAWN[1], SPAWN[2]
    held = {"breeze_jump_target": '[I;12,-60,20]', "breeze_shoot": ("{}", 77), "breeze_jump_cooldown": ("{}", 5), "breeze_leaving_water": "{}"}
    try:
        for again in (False, True):
            srv = Server(EXE, world=world)
            a = wet_start(srv)
            if not again:
                run_command(a, "difficulty normal")
                _mob(a, "kBreeze", f"summon breeze {x} {y} {z} {{NoAI:1b,PersistenceRequired:1b,{_breeze_holds(**held)}}}")
            at = "@e[type=breeze,limit=1]"
            assert _entity_tag(a, at, 'Brain.memories."minecraft:breeze_jump_target".value') == "[I; 12, -60, 20]"
            assert _entity_tag(a, at, 'Brain.memories."minecraft:breeze_shoot".ttl') == "77L"       # (NoAI: nothing counts it down)
            assert _entity_tag(a, at, 'Brain.memories."minecraft:breeze_jump_cooldown".ttl') == "5L"
            assert _entity_tag(a, at, 'Brain.memories."minecraft:breeze_leaving_water"') == "{value: {}}"
            assert _has_no(a, at, 'Brain.memories."minecraft:breeze_shoot_cooldown"')
            assert srv.stop() == 0, srv.read_log()
            os.unlink(srv.log.name)
            srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)
