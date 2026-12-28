# SPDX-License-Identifier: GPL-3.0-or-later
# The wither (src/server/mobs/mob_wither.cpp, wither_skulls.cpp): how it comes, its three heads, its skulls, what does not hurt it,
# what it breaks, its bar, and the rose of whom it killed. That a hand and a dispenser build one, and none in peace, is in run.py: the
# third skull of heads_and_banners, a_dispenser_gives_a_golem_and_a_wither_their_heads.

WITHER_DATA = mc._constants("entities.hpp", "wither_boss")      # ...of a wither: whom each head is after (kTargetA ..), how long it gathers (kIdInv)
WITHER_SKULL_DATA = mc._constants("entities.hpp", "wither_skull")       # ...of its skull: WITHER_SKULL_DATA["kDangerous"], a blue one
WITHER_HEADS = [WITHER_DATA[key] for key in ("kTargetA", "kTargetB", "kTargetC")]
# One that goes nowhere: it falls, and flies towards whom its middle head is after, and does nothing else by itself.
WITHER_STILL = 'attributes:[{id:"minecraft:movement_speed",base:0d},{id:"minecraft:flying_speed",base:0d}]'
# Who takes a few skulls, and stays where it is.
WITHER_BUTT = ('attributes:[{id:"minecraft:movement_speed",base:0d},{id:"minecraft:max_health",base:1000d},'
               '{id:"minecraft:explosion_knockback_resistance",base:1d},{id:"minecraft:knockback_resistance",base:1d}],Health:1000f')
WITHER_KILLS = "minecraft:wither_skull by"


def _wither_shows(e, accessor: int) -> int:
    return e.data.get(accessor, (0, 0))[1]


def _wither_health(a: Client, e) -> float:
    settle(a)
    return e.data.get(D_HEALTH, (0, 300.0))[1]      # (all of a wither's is not told: it is made with that)


def _wither_shots(a: Client, mark: int) -> list:
    """The skulls that were made since."""
    made = [a.entities.get(eid) for packet, eid, _ in a.entity_log[mark:] if packet == "add_entity"]
    return [e for e in made if e is not None and e.type == mc.ENTITY_TYPE["kWitherSkull"]]


def _wither_hurts(a: Client, e, what: str) -> bool:
    """`/damage` of it: whether it was hurt."""
    said = said_one(a, f"damage {_dashed(e)} {what}")
    if said == failure(tr("commands.damage.invulnerable")):
        return False
    assert said.get("translate") == "commands.damage.success", said
    return True


@test()
def wither_gathers_its_strength_and_blows_up(srv: Server):
    """One that was built has a third of its health and two hundred and twenty ticks (WitherBoss.makeInvulnerable) in which it does
    nothing (WitherDoNothingGoal), nothing hurts it but what goes by every invulnerability, it mends by ten every tenth tick and its
    bar fills; with the last of them it blows up by seven where its eyes are, and everybody hears it (level event 1023, a global
    one). From then on its bar is its health. An operator is told its goals as registerGoals adds them."""
    a = monster_start(srv)
    y = -60
    gun, trigger = (27, y + 2, 12), (27, y + 2, 13)
    for at in ((28, y, 12), (28, y + 1, 11), (28, y + 1, 12), (28, y + 1, 13)):
        setblock(a, at, "soul_sand")
    for z in (11, 13):
        setblock(a, (28, y + 2, z), "wither_skeleton_skull")
    setblock(a, gun, 'dispenser[facing=east]{Items:[{Slot:0b,id:"minecraft:wither_skeleton_skull",count:1}]}')
    setblock(a, trigger, "redstone_block")
    step_game(a, 6)
    settle(a)
    (w,) = of_type(a, "kWither").values()
    left = _wither_shows(w, WITHER_DATA["kIdInv"])
    had = 220 - left        # (how many ticks it has had: the dispenser's was the fourth)
    assert 1 <= had <= 3 and w.data[D_HEALTH][1] == 100.0, w.data
    (told,) = bars_of(a)
    assert told["name"].get("translate") == "entity.minecraft.wither", told
    assert (told["color"], told["overlay"], told["flags"]) == ("purple", "progress", 1), told
    assert abs(told["progress"] - had / 220) < 1e-6, (told, had)
    assert _goals_told(a, w) == [(0, "WitherDoNothingGoal"), (2, "RangedAttackGoal"), (5, "WaterAvoidingRandomFlyingGoal"),
                                 (6, "LookAtPlayerGoal"), (7, "RandomLookAroundGoal")], _goals_told(a, w)
    assert _running(a, w) == ["WitherDoNothingGoal"], _running(a, w)

    assert not _wither_hurts(a, w, "10 minecraft:mob_attack") and not _wither_hurts(a, w, "10 minecraft:mob_attack by @s")
    assert _wither_hurts(a, w, "10 minecraft:out_of_world")         # (#bypasses_invulnerability)
    assert _wither_health(a, w) == 90.0
    step_game(a, 219 - had)
    # (Its 10th, 20th, ... 210th tick.)
    assert _wither_shows(w, WITHER_DATA["kIdInv"]) == 1 and _wither_health(a, w) == 300.0, w.data
    assert abs(bars_of(a)[0]["progress"] - 219 / 220) < 1e-6 and not a.explosions, (a.bars, a.explosions)
    assert _running(a, w) == ["WitherDoNothingGoal"] and not [e for e in a.level_events if e[0] == 1023]
    changes = step_game(a, 1)
    settle(a)
    (blast,) = a.explosions
    assert blast["radius"] == 7.0 and math.dist(blast["center"], (28.5, y + 3.5 * 0.85, 12.5)) < 1e-5, blast
    assert [e for e in a.level_events if e[0] == 1023] == [(1023, (28, y, 12), 0, True)], a.level_events
    assert changes.get((28, y - 1, 12)) == AIR, changes
    assert _wither_shows(w, WITHER_DATA["kIdInv"]) == 0 and _wither_health(a, w) == 300.0, w.data      # (its own blast does not hurt it)
    step_game(a, 1)
    settle(a)
    assert bars_of(a)[0]["progress"] == 1.0 and "WitherDoNothingGoal" not in _running(a, w), (a.bars, _running(a, w))
    assert _wither_hurts(a, w, "10 minecraft:mob_attack")


@test()
def wither_has_somebody_for_each_head(srv: Server):
    """Its middle head is after whom its goals are, the two others each after somebody of their own (WitherBoss.customServerAiStep:
    DATA_TARGET_A, _B, _C) - never one of the undead, however near, nor who is in creative mode. The middle one shoots on its goal's
    forty-first tick, the others ten to nineteen ticks after they found somebody and forty to fifty-nine after that: a skull each
    time, out of that head - over it, or 1.3 blocks to a side and lower -, the wither's, heard (level event 1024), at the middle of
    whom it is after at a tenth of a block a tick. It rises till it is five blocks over them. Whom a skull hit is hurt and withers.
    When they are dead every head lets go of them."""
    a = monster_start(srv)
    x, y, z = SPAWN
    _mob(a, "kZombie", f"summon zombie {x + 14} {y} {z + 3} {{{NO_SPEED}}}")
    cow = _mob(a, "kCow", f"summon cow {x + 20} {y} {z} {{{WITHER_BUTT}}}")
    w = _mob(a, "kWither", f"summon wither {x + 12} {y} {z}")
    who = _dashed(w)
    assert [_wither_shows(w, head) for head in WITHER_HEADS] == [0, 0, 0], w.data
    step_game(a, 1)
    settle(a)
    assert [_wither_shows(w, head) for head in WITHER_HEADS] == [cow.id] * 3, (w.data, cow.id)
    a.level_events.clear()
    middle, sides, height = [], [], y
    for tick in range(2, 61):
        # (A skull leaves before the wither goes on: from where it was when its last tick was over.)
        was = [float(v.strip(" d")) for v in _entity_tag(a, who, "Pos").strip("[]").split(",")]
        mark = len(a.entity_log)
        step_game(a, 1)
        settle(a, ticks=2)
        for skull in _wither_shots(a, mark):
            (px, py, pz), way = skull.spawned
            out, up = math.hypot(px - was[0], pz - was[2]), py - was[1]
            if out < 1e-6 and abs(up - 3.0) < 1e-6:
                middle.append(tick)
            else:
                assert abs(out - 1.3) < 1e-3 and abs(up - 2.2) < 1e-5, (tick, out, up)
                sides.append(tick)
            assert skull.object_data == w.id and abs(math.hypot(*way) - 0.1) < 0.002, (skull.object_data, way)
            to = [cow.pos[0] - px, cow.pos[1] + 0.65 - py, cow.pos[2] - pz]       # (a cow's eyes are 1.3 up)
            along = sum(p * q for p, q in zip(way, to)) / math.hypot(*way) / math.hypot(*to)
            assert along > 0.98, (tick, way, to)
        height = max(height, was[1])
    assert middle == [41], (middle, sides)
    assert len([tick for tick in sides if tick <= 50]) == 2 and all(11 <= tick <= 20 for tick in sides if tick <= 50), sides
    assert [e[0] for e in a.level_events if e[0] == 1024] == [1024] * (len(middle) + len(sides)), (a.level_events, middle, sides)
    assert height > y + 4, height
    # (Eight points of a hit, and more of the blast; on normal it is Wither II for ten seconds, and again with the next.)
    assert _wither_health(a, cow) <= 1000 - 8 and {blast["radius"] for blast in a.explosions} == {1.0}, (cow.data, a.explosions)
    assert _many(a, "cow", '{active_effects:[{id:"minecraft:wither",amplifier:1b}]}') == 1
    run_command(a, "kill @e[type=cow]")
    step_game(a, 62)        # (no head waits longer than fifty-nine ticks to look again)
    settle(a)
    assert [_wither_shows(w, head) for head in WITHER_HEADS] == [0, 0, 0], w.data


@test()
def wither_that_finds_nobody_shoots_blue_skulls(srv: Server):
    """On normal and on hard each of its two heads that has looked for somebody sixteen times and found nobody shoots a blue skull
    somewhere ("idleHeadUpdates[i - 1]++ > 15"), and every hit counts as three of them. On easy it shoots none, whatever hits it."""
    a = monster_start(srv)
    x, y, z = SPAWN
    w = _mob(a, "kWither", f"summon wither {x + 10} {y} {z} {{{WITHER_STILL}}}")

    def shot_in(ticks: int) -> list:
        """Six hits - all but the first within its cooldown, and they count -, and the skulls of so many ticks."""
        for _ in range(6):
            run_command(a, f"damage {_dashed(w)} 1", ticks=1)
        mark, out = len(a.entity_log), []
        for _ in range(ticks):
            step_game(a, 1)
            out += _wither_shots(a, mark)
            mark = len(a.entity_log)
        return out

    skulls = shot_in(20)
    assert len(skulls) == 2, len(skulls)
    for skull in skulls:
        assert skull.object_data == w.id and skull.data == {WITHER_SKULL_DATA["kDangerous"]: (mc.SERIALIZER["kBoolean"], True)}, skull.data
    run_command(a, "difficulty easy")
    assert not shot_in(40)
    run_command(a, "difficulty normal")
    assert len(shot_in(20)) == 2


@test()
def wither_skull_blows_up_where_it_hits(srv: Server):
    """A skull blows up by one at what it hits (WitherSkull.onHit). A black one's blast leaves obsidian and stone; to a blue one's
    nothing resists by more than 0.8 (getBlockExplosionResistance) but what is immune: bedrock. A client is told which is blue, and
    that neither burns. Nobody's, it hurts by magic whom it hits, who withers for ten seconds on normal and forty on hard, and not
    at all on easy."""
    a = monster_start(srv)
    y = -60

    def goes(block: str, blue: bool) -> bool:
        at = (16, y + 5, 8)
        setblock(a, at, block)
        a.explosions.clear()
        skull = _mob(a, "kWitherSkull", f"summon wither_skull 14.5 {y + 5.35} 8.5 {{Motion:[0.5d,0d,0d],dangerous:{int(blue)}b}}")
        assert _entity_tag(a, _dashed(skull), "dangerous") == f"{int(blue)}b"
        changes = step_game(a, 8)
        settle(a)
        assert skull.id not in a.entities and [blast["radius"] for blast in a.explosions] == [1.0], a.explosions
        assert skull.data == ({WITHER_SKULL_DATA["kDangerous"]: (mc.SERIALIZER["kBoolean"], True)} if blue else {}), skull.data
        run_command(a, "kill @e[type=item]")
        return changes.get(at) == AIR

    assert [goes(block, False) for block in ("obsidian", "stone", "bedrock")] == [False, False, False]
    assert [goes(block, True) for block in ("obsidian", "stone", "bedrock")] == [True, True, False]

    for difficulty, lasts in (("easy", 0), ("normal", 200), ("hard", 800)):
        run_command(a, f"difficulty {difficulty}")
        cow = _mob(a, "kCow", f"summon cow 24.5 {y} 8.5 {{{WITHER_BUTT}}}")
        _mob(a, "kWitherSkull", f"summon wither_skull 22.5 {y + 0.7} 8.5 {{Motion:[0.5d,0d,0d]}}")
        step_game(a, 5)
        settle(a)
        assert not of_type(a, "kWitherSkull") and _wither_health(a, cow) <= 995.0, (difficulty, cow.data)
        withers = _many(a, "cow", '{active_effects:[{id:"minecraft:wither",amplifier:1b}]}')
        assert withers == (1 if lasts else 0), (difficulty, withers)
        if lasts:
            left = int(_entity_tag(a, _dashed(cow), "active_effects[0].duration"))
            assert lasts - 5 <= left <= lasts, (difficulty, left)
        run_command(a, "kill @e[type=cow]")
        step_game(a, 22)


@test()
def wither_breaks_what_is_about_it_a_second_after_a_hit(srv: Server):
    """Twenty ticks after a hit it breaks every block to its sides and up to over its heads ("destroyBlocksTick"), and they drop -
    but what is #wither_immune, and what is further off, over that or under it -, heard once (level event 1022). It mends by one
    every twentieth tick, and its bar with it."""
    a = monster_start(srv)
    y = -60
    w = _mob(a, "kWither", f"summon wither 16.5 {y} 8.5 {{{WITHER_STILL},Health:100f}}")
    goes = [((17, y, 8), "obsidian"), ((15, y + 3, 9), "stone"), ((16, y, 7), "chest")]
    stays = [((15, y, 8), "bedrock"), ((18, y, 8), "stone"), ((16, y + 4, 8), "stone")]
    for at, block in goes + stays:
        setblock(a, at, block)
    assert _wither_hurts(a, w, "1")
    a.level_events.clear()
    changes = step_game(a, 19)
    assert not changes and not of_type(a, "kItem"), changes
    changes = step_game(a, 1)
    settle(a)
    assert changes == {at: AIR for at, _ in goes}, changes
    assert [e for e in a.level_events if e[0] == 1022] == [(1022, (16, y, 8), 0, False)], a.level_events
    assert len(items_of(a, "kObsidian")) == len(items_of(a, "kChest")) == 1, of_type(a, "kItem")
    assert _wither_health(a, w) == 100.0        # (99, and one)
    assert not step_game(a, 40)
    assert _wither_health(a, w) == 102.0 and bars_of(a)[0]["progress"] == f32(102 / 300), (w.data, a.bars)


@test()
def wither_is_not_hurt_by_everything(srv: Server):
    """What does not hurt it (WitherBoss.hurtServer): drowning, another wither, any of its friends - the undead -; and, once it has
    half its health or less, an arrow, a trident, a player's wind charge - a snowball does, and a breeze's charge. No effect takes
    hold of it (addEffect)."""
    a = monster_start(srv)
    x, y, z = SPAWN
    run_command(a, "difficulty easy")       # (where it does not shoot at nobody for all these hits)
    zombie = _mob(a, "kZombie", f"summon zombie {x - 6} {y} {z} {{NoAI:1b}}")
    other = _mob(a, "kWither", f"summon wither {x - 6} {y} {z + 6} {{NoAI:1b}}")
    w = _mob(a, "kWither", f"summon wither {x + 10} {y} {z} {{{WITHER_STILL}}}")
    assert not _wither_hurts(a, w, "5 minecraft:drown")
    assert not _wither_hurts(a, w, f"5 minecraft:mob_attack by {_dashed(zombie)}")
    assert not _wither_hurts(a, w, f"5 minecraft:mob_attack by {_dashed(other)}")
    assert _wither_hurts(a, w, "5 minecraft:mob_attack by @s")
    assert said_one(a, f"effect give {_dashed(w)} minecraft:slowness 10") == failure(tr("commands.effect.give.failed.single", 1, entity_name(w, "entity.minecraft.wither", "minecraft:wither")))
    step_game(a, 21)

    def by(kind: str, how: str) -> bool:
        """Whether it is hurt by one of these, which hangs in the air far over it."""
        run_command(a, f'summon {kind} {x - 6} {y + 12} {z} {{NoGravity:1b,Tags:["it"]}}')
        hurt = _wither_hurts(a, w, f"6 minecraft:{how} by @e[tag=it,limit=1]")
        run_command(a, "kill @e[tag=it]")
        step_game(a, 21)        # (its cooldown is over)
        return hurt

    kinds = (("arrow", "arrow"), ("trident", "trident"), ("wind_charge", "wind_charge"), ("breeze_wind_charge", "wind_charge"),
             ("snowball", "thrown"))
    assert [by(*kind) for kind in kinds] == [True] * 5
    run_command(a, f"kill {_dashed(w)}")
    step_game(a, 22)
    w = _mob(a, "kWither", f"summon wither {x + 10} {y} {z} {{{WITHER_STILL},Health:140f}}")
    assert [by(*kind) for kind in kinds] == [False, False, False, True, True]


@test()
def wither_leaves_a_rose_where_it_killed(srv: Server):
    """Who is killed by a wither leaves a rose (LivingEntity.createWitherRose): a block where it stood, where one can grow and there
    is nothing but air, else one to be picked up. None of whom a player had hit, whose kill it is then (getKillCredit), and none of
    whom another killed. A player leaves one as well (ServerPlayer.die)."""
    a = monster_start(srv)
    x, y, z = (math.floor(v) for v in SPAWN)
    w = _mob(a, "kWither", f"summon wither {x + 14.5} {y} {z + 0.5} {{NoAI:1b}}")
    ROSE = mc.BLOCK["kWitherRose"]

    def dies(dx: int, by=w, before: str = "") -> tuple:
        """A cow so far from Alice, killed by that: what stands where it was, and how many roses lie about."""
        at = (x + dx, y, z)
        cow = _mob(a, "kCow", f"summon cow {at[0] + 0.5} {at[1]} {at[2] + 0.5} {{{NO_SPEED}}}")
        if before:
            assert said_one(a, f"damage {_dashed(cow)} {before}")["translate"] == "commands.damage.success"
        got = run_command(a, f"damage {_dashed(cow)} 1000 {WITHER_KILLS} {_dashed(by)}")
        assert got["said"][0]["translate"] == "commands.damage.success", got["said"]
        settle(a)
        roses = len(items_of(a, "kWitherRose"))
        run_command(a, "kill @e[type=item]")
        step_game(a, 22)
        return got["blocks"].get(at), roses

    assert dies(4) == (ROSE, 0)
    setblock(a, (x + 5, y - 1, z), "stone")         # (it grows on no stone)
    assert dies(5) == (None, 1)
    setblock(a, (x + 6, y, z), "short_grass")       # (and in no other plant's place)
    assert dies(6) == (None, 1)
    assert dies(7, before="1 minecraft:player_attack by @s") == (None, 0)
    pig = _mob(a, "kPig", f"summon pig {x + 0.5} {y} {z + 6.5} {{NoAI:1b}}")
    assert dies(8, by=pig) == (None, 0)
    change_mode(a, "gamemode survival")
    got = run_command(a, f"damage @s 1000 {WITHER_KILLS} {_dashed(w)}")
    assert a.health == 0 and got["blocks"].get((x, y, z)) == ROSE, (a.health, got["blocks"])


@test()
def wither_has_a_bar_for_who_sees_it(srv: Server):
    """Its bar is on the screen of everybody who sees it, and of nobody else (startSeenByPlayer, stopSeenByPlayer): it comes with it
    and goes as it is out of sight, as it is taken away - at the end of its dying - and as either goes to another dimension; and
    has its name, whichever it is given (setCustomName). It dies and leaves a star that lies there twice as long as another item. A
    game that becomes peaceful has none, and no star either (checkDespawn)."""
    a = monster_start(srv)
    b = srv.client()
    join(b, "Bob", view=3)
    a.expect("player_info_update")
    b.send("player_loaded")
    settle(a, b)
    x, y, z = SPAWN
    # Three chunks off: in Bob's view, and not in Alice's.
    run_command(a, f'summon wither {x + 40} {y} {z} {{{WITHER_STILL},CustomName:"Wilma"}}')
    settle(a, b)
    assert [plain_text(told["name"]) for told in bars_of(b)] == ["Wilma"] and not a.bar_log, (a.bars, b.bars)
    run_command(a, f"tp @e[type=wither] {x + 2} {y} {z}")
    settle(a, b)
    assert [plain_text(told["name"]) for told in bars_of(a)] == ["Wilma"] and a.bars.keys() == b.bars.keys(), (a.bars, b.bars)
    assert len(b.bar_log) == 1, b.bar_log
    (w,) = of_type(a, "kWither").values()
    a.send("set_creative_mode_slot", struct.pack(">h", 36) + mc.item_stack(I["kNameTag"], 1, {"kCustomName": mc.nbt("Wanda")}))
    _use_on(a, w, None)
    settle(a, b)
    assert [plain_text(told["name"]) for told in bars_of(a) + bars_of(b)] == ["Wanda"] * 2, (a.bars, b.bars)
    run_command(a, f"tp @e[type=wither] {x + 40} {y} {z}")
    settle(a, b)
    assert not a.bars and len(b.bars) == 1, (a.bars, b.bars)

    run_command(a, f"tp @e[type=wither] {x + 10} {y} {z}")
    settle(a, b)
    (w,) = of_type(a, "kWither").values()
    run_command(a, "kill @e[type=wither]")
    settle(a, b)
    (star,) = items_of(a, "kNetherStar")
    assert _entity_tag(a, _dashed(star), "Age") == "-6000s"
    step_game(a, 19)
    settle(a, b)
    assert len(a.bars) == len(b.bars) == 1 and w.id in a.entities, (a.bars, b.bars)
    step_game(a, 1)
    settle(a, b)
    assert not a.bars and not b.bars and w.id not in a.entities, (a.bars, b.bars)

    # Through a dimension, with its strength half gathered: gone here, and there for who comes after it. And who goes and leaves it
    # there has its bar no more.
    _mob(a, "kWither", f"summon wither {x + 10} {y} {z} {{{WITHER_STILL},Invul:200}}")
    assert len(a.bars) == 1
    reaches(a, "execute in minecraft:the_nether run tp @e[type=wither] 12.5 70 8.5", (b,))
    pass_ticks((a, b), lambda _: not of_type(a, "kWither"))
    settle(a, b)
    assert not a.bars and not b.bars, (a.bars, b.bars)
    cross_over(a, "execute in minecraft:the_nether run tp @s 8.5 70 8.5")
    pass_ticks((a,), lambda _: of_type(a, "kWither"))
    settle(a)
    (w,) = of_type(a, "kWither").values()
    assert _wither_shows(w, WITHER_DATA["kIdInv"]) == 200 and len(a.bars) == 1, (w.data, a.bars)
    cross_over(a, "execute in minecraft:overworld run tp @s 8.5 -60 8.5")
    settle(a, b)
    assert not a.bars and not a.bars.keys() & b.bars.keys(), (a.bars, b.bars)

    w = _mob(a, "kWither", f"summon wither {x + 10} {y} {z} {{{WITHER_STILL}}}")
    run_command(a, "difficulty peaceful")
    step_game(a, 1)
    settle(a, b)
    assert w.id not in a.entities and not a.bars and not b.bars and len(items_of(a, "kNetherStar")) == 1, (a.bars, a.entities)


@test()
def wither_goes_through_no_portal(srv: Server):
    """A cow in a nether portal is gone with its next tick; a wither is there still (WitherBoss.canUsePortal: false)."""
    a = monster_start(srv)
    y = -60
    run_command(a, f"fill 20 {y - 1} 12 27 {y + 5} 12 obsidian")
    run_command(a, f"fill 21 {y} 12 26 {y + 4} 12 nether_portal")
    # (While it gathers its strength it shoots at no cow.)
    w = _mob(a, "kWither", f"summon wither 22.5 {y} 12.5 {{{WITHER_STILL},Invul:20000}}")
    run_command(a, f"summon cow 25.5 {y} 12.5 {{{NO_SPEED}}}")
    for _ in range(100):
        step_game(a, 1)
        pass_ticks((a,), lambda _: True)
        if not of_type(a, "kCow"):
            break
    else:
        raise AssertionError("the cow is there still")
    step_game(a, 5)
    settle(a)
    assert w.id in a.entities and len(a.bars) == 1, (a.entities, a.bars)


@test()
def wither_goes_by_the_rules(srv: Server):
    """Without the game rule mob_griefing it breaks nothing about it, neither its own blast nor a blue skull's takes a block, and whom
    it kills leaves a rose to be picked up and none that stands; without mob_drops it leaves no star."""
    a = monster_start(srv)
    y = -60
    for rule in ("mob_griefing", "mob_drops"):
        assert said_one(a, f"gamerule minecraft:{rule} false") == tr("commands.gamerule.set", rule, "false")
    glass = (17, y, 8)
    setblock(a, glass, "glass")
    w = _mob(a, "kWither", f"summon wither 16.5 {y} 8.5 {{{WITHER_STILL}}}")
    assert _wither_hurts(a, w, "1")
    a.level_events.clear()
    assert not step_game(a, 21) and not [e for e in a.level_events if e[0] == 1022], a.level_events
    # (Its own blast: the last tick of its strength.)
    other = _mob(a, "kWither", f"summon wither 24.5 {y} 8.5 {{{WITHER_STILL},Invul:1}}")
    a.explosions.clear()
    assert not step_game(a, 1)
    settle(a)
    assert [blast["radius"] for blast in a.explosions] == [7.0], a.explosions
    _mob(a, "kWitherSkull", f"summon wither_skull 15.5 {y + 0.5} 12.5 {{Motion:[0d,0d,-0.5d],dangerous:1b}}")
    setblock(a, (15, y, 10), "glass")
    a.explosions.clear()
    assert not step_game(a, 8) and [blast["radius"] for blast in a.explosions] == [1.0], a.explosions
    cow = _mob(a, "kCow", f"summon cow 12.5 {y} 12.5 {{NoAI:1b}}")
    got = run_command(a, f"damage {_dashed(cow)} 1000 {WITHER_KILLS} {_dashed(w)}")
    settle(a)
    assert (12, y, 12) not in got["blocks"] and len(items_of(a, "kWitherRose")) == 1, (got["blocks"], of_type(a, "kItem"))
    run_command(a, f"kill {_dashed(other)}")
    settle(a)
    assert not items_of(a, "kNetherStar"), of_type(a, "kItem")


@test()
def wither_is_after_players_too(srv: Server):
    """A player in survival is prey to all three heads, and to none once they are in creative mode. (LIVING_ENTITY_SELECTOR, canAttack.)"""
    a = monster_start(srv)
    x, y, z = SPAWN
    run_command(a, "effect give @s resistance 1000 4 true")
    change_mode(a, "gamemode survival")
    w = _mob(a, "kWither", f"summon wither {x + 10} {y} {z} {{{WITHER_STILL}}}")
    step_game(a, 1)
    settle(a)
    assert [_wither_shows(w, head) for head in WITHER_HEADS] == [a.entity_id] * 3, (w.data, a.entity_id)
    change_mode(a, "gamemode creative")
    mark = len(a.entity_log)
    step_game(a, 20)        # (each looks again by then)
    settle(a)
    assert [_wither_shows(w, head) for head in WITHER_HEADS] == [0, 0, 0], w.data
    assert not _wither_shots(a, mark)


@test()
def wither_mends_by_whom_its_skull_kills(srv: Server):
    """A skull of a wither's hurts by eight points whom it hits (WitherSkull.onHitEntity). Who dies of it mends the wither by five;
    who lives does not, and what it wears against being hit - thorns, at a level that never fails - hurts the wither."""
    a = monster_start(srv)
    y = -60
    w = _mob(a, "kWither", f"summon wither 30.5 {y} 24.5 {{NoAI:1b,Health:200f}}")
    ints = struct.unpack(">iiii", bytes.fromhex(w.uuid))

    def shot_at(kind: str, tag: str) -> float:
        """Its health once a skull of its has hit one of these."""
        name = "k" + kind.capitalize()
        victim = _mob(a, name, f"summon {kind} 20.5 {y} 8.5 {{NoAI:1b,{tag}}}")
        _mob(a, "kWitherSkull", f"summon wither_skull 18.5 {y + 0.7} 8.5 {{Motion:[0.5d,0d,0d],Owner:[I;%d,%d,%d,%d]}}" % ints)
        step_game(a, 5)
        assert not of_type(a, "kWitherSkull"), a.entities
        health = _wither_health(a, w)
        hit = [e for e in a.damage_events if e[0] == victim.id]
        assert hit and hit[0][1:4] == (mc.DAMAGE_TYPE["minecraft:wither_skull"], w.id, hit[0][3]), hit
        run_command(a, f"kill @e[type={kind}]")
        step_game(a, 22)
        return health

    assert shot_at("cow", "Health:8f") == 205.0
    tough = 'attributes:[{id:"minecraft:max_health",base:1000d}],Health:1000f'
    assert shot_at("cow", tough) == 205.0
    thorns = 'equipment:{chest:{id:"minecraft:iron_chestplate",components:{"minecraft:enchantments":{"minecraft:thorns":7}}}}'
    assert 199.0 <= shot_at("vindicator", f"{tough},{thorns}") < 205.0


@test()
def wither_breaks_a_nest_and_its_bees_come_out(srv: Server):
    """What a wither breaks is broken by somebody (Level.destroyBlock(pos, true, this)): the bees of a nest come out ahead of it
    (BeehiveBlock.getDrops: "entity instanceof WitherBoss"), and layers of snow leave their snowballs, which they do for nobody else than
    who broke them. And its own blast is no business of its own: it is not thrown by it, and nobody is told that it was
    (ServerExplosion.hurtEntities: getEntities(source, ..))."""
    a = monster_start(srv)
    y = -60
    w = _mob(a, "kWither", f"summon wither 16.5 {y} 8.5 {{{WITHER_STILL}}}")
    bee = '{entity_data:{id:"minecraft:bee",NoAI:1b},ticks_in_hive:0,min_ticks_in_hive:100000}'
    setblock(a, (17, y, 8), f"bee_nest[facing=east]{{bees:[{bee},{bee}]}}")
    setblock(a, (15, y, 8), "snow[layers=3]")
    assert _wither_hurts(a, w, "1")
    changes = step_game(a, 20)
    settle(a)
    assert changes.get((17, y, 8)) == changes.get((15, y, 8)) == AIR, changes        # (and the grass under the snow is no longer `snowy`)
    assert len(of_type(a, "kBee")) == 2 and not items_of(a, "kBeeNest"), (of_type(a, "kBee"), of_type(a, "kItem"))
    assert sum(e.data[D_ITEM][1][1] for e in items_of(a, "kSnowball")) == 3, of_type(a, "kItem")
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)

    w = _mob(a, "kWither", f"summon wither 24.5 {y} 8.5 {{{WITHER_STILL},Invul:3}}")
    step_game(a, 2)
    mark = len(a.entity_log)
    a.explosions.clear()
    step_game(a, 1)
    settle(a)
    assert len(a.explosions) == 1 and ("set_entity_motion", w.id) not in [e[:2] for e in a.entity_log[mark:]], a.entity_log[mark:]
