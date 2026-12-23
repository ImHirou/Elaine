# SPDX-License-Identifier: GPL-3.0-or-later
# The illagers that cast spells (src/server/mobs/mob_evoker.cpp, mob_illusioner.cpp) and an evoker's fangs (evoker_fangs.cpp).

ILLAGERS_SPELL = mc._constants("entities.hpp", "spellcaster_illager")["kSpellCasting"]
SPELL_SUMMONS, SPELL_FANGS, SPELL_WOLOLO, SPELL_DISAPPEARS, SPELL_BLINDS = 1, 2, 3, 4, 5      # SpellcasterIllager.IllagerSpell, by id
EVENT_FANGS = 4      # EntityEvent.START_ATTACKING, which an evoker's fangs come out with


def _illagers_spell(e) -> int:
    return e.data.get(ILLAGERS_SPELL, (0, 0))[1]


def _illagers_until(a: Client, ticks: int, done, why) -> int:
    """Steps the game, a tick at a time, until `done()`; how many ticks that took."""
    for tick in range(1, ticks + 1):
        step_game(a, 1)
        if done():
            return tick
    raise AssertionError(why() if callable(why) else why)


def _illagers_eight_vexes(a: Client, x: float, y: float, z: float) -> None:
    """Eight about it that do nothing: "random.nextInt(8) + 1 > vexes" is never so, and it calls no more."""
    for i in range(8):
        assert said_one(a, f"summon vex {x} {y + 6} {z + i} {{NoAI:1b}}")["translate"] == "commands.summon.success"


def _illagers_ints(e) -> str:
    return "[I;%d,%d,%d,%d]" % struct.unpack(">iiii", bytes.fromhex(e.uuid))


def _illagers_health(a: Client, tag: str) -> float:
    return float(_entity_tag(a, f"@e[tag={tag},limit=1]", "Health").rstrip("f"))


@test()
def test_illagers_an_evoker_casts_fangs_in_a_line(srv: Server):
    """EvokerAttackSpellGoal, of whom it is after more than three blocks off: it is seen and heard to begin, stands, and at its
    tenth look, the first counted, sixteen fangs are in the ground in a line to them and past them, a block and a quarter apart. They
    come out one tick after the other, bite who stands there for six in their eighth tick of that, and are gone. (A spell that no
    evoker cast would leave her all her health.)"""
    a = monster_start(srv)
    x, y, z = SPAWN
    _illagers_eight_vexes(a, x + 7, y, z)
    evoker = _mob(a, "kEvoker", f"summon evoker {x + 7} {y} {z} {{{NO_SPEED},{_hurt_by('Alice')}}}")
    change_mode(a, "gamemode survival")
    had, heard = a.health, len(a.sounds)
    _illagers_until(a, 12, lambda: _illagers_spell(evoker) != 0, "it cast nothing")
    assert _illagers_spell(evoker) == SPELL_FANGS, _illagers_spell(evoker)
    assert [s[0] for s in a.sounds[heard:]].count(mc.SOUND["kEntityEvokerPrepareAttack"]) == 1, a.sounds[heard:]
    assert "EvokerAttackSpellGoal" in _running(a, evoker)
    took = _illagers_until(a, 22, lambda: of_type(a, "kEvokerFangs"), "no fangs")
    # (Eighteen - and seventeen where the spell began in its first tick, in which every mob looks, and its id has it look in even ones.)
    assert took in (17, 18), took
    assert mc.SOUND["kEntityEvokerCastSpell"] in [s[0] for s in a.sounds[heard:]]
    fangs = sorted(of_type(a, "kEvokerFangs").values(), key=lambda e: -e.pos[0])
    assert len(fangs) == 16, len(fangs)
    for i, e in enumerate(fangs):
        assert abs(e.pos[0] - (x + 7 - 1.25 * (i + 1))) < 0.01 and e.pos[1] == y and abs(e.pos[2] - z) < 0.01, (i, e.pos)
    mark = len(a.entity_log)
    step_game(a, 16)
    came = [eid for name, eid, what in a.entity_log[mark:] if name == "entity_event" and what == EVENT_FANGS]
    assert came == [e.id for e in fangs], (came, [e.id for e in fangs])      # (each a tick behind the last)
    step_game(a, 3)
    assert a.health == had - 6.0, (had, a.health)
    step_game(a, 25)
    assert not of_type(a, "kEvokerFangs")


@test()
def test_illagers_an_evoker_casts_two_rings_about_itself(srv: Server):
    """...and of whom it is after within three blocks, thirteen: five a block and a half about it, eight a block further out."""
    a = monster_start(srv)
    x, y, z = SPAWN
    _illagers_eight_vexes(a, x + 2, y, z)
    evoker = _mob(a, "kEvoker", f"summon evoker {x + 2} {y} {z} {{{NO_SPEED},{_hurt_by('Alice')}}}")
    change_mode(a, "gamemode survival")
    _illagers_until(a, 12, lambda: _illagers_spell(evoker) == SPELL_FANGS, "it cast nothing")
    _illagers_until(a, 22, lambda: of_type(a, "kEvokerFangs"), "no fangs")
    off = sorted(round(math.hypot(e.pos[0] - evoker.pos[0], e.pos[2] - evoker.pos[2]), 2) for e in of_type(a, "kEvokerFangs").values())
    assert off == [1.5] * 5 + [2.5] * 8, off


@test()
def test_illagers_fangs_stand_on_what_there_is(srv: Server):
    """createSpellEntity: they come up through the first floor from a block over the higher of the two down - on a slab as high as it
    is, and where there is no floor to a block under the lower none come."""
    a = monster_start(srv)
    x, y, z = SPAWN
    ex = x + 7
    # Under the third of the line a slab lies, under the fourth and the fifth the ground is gone.
    at = [math.floor(ex - 1.25 * (i + 1)) for i in range(16)]
    run_command(a, f"setblock {at[2]} {math.floor(y)} {math.floor(z)} smooth_stone_slab")
    run_command(a, f"fill {at[4]} {math.floor(y) - 1} {math.floor(z)} {at[3]} {math.floor(y) - 4} {math.floor(z)} air")
    gone = [i for i in range(16) if at[4] <= at[i] <= at[3]]
    _illagers_eight_vexes(a, ex, y, z)
    evoker = _mob(a, "kEvoker", f"summon evoker {ex} {y} {z} {{{NO_SPEED},{_hurt_by('Alice')}}}")
    change_mode(a, "gamemode survival")
    _illagers_until(a, 12, lambda: _illagers_spell(evoker) == SPELL_FANGS, "it cast nothing")
    _illagers_until(a, 22, lambda: of_type(a, "kEvokerFangs"), "no fangs")
    got = {round((ex - e.pos[0]) / 1.25) - 1: e.pos[1] for e in of_type(a, "kEvokerFangs").values()}
    want = {i: y + 0.5 if at[i] == at[2] else y for i in range(16) if i not in gone}
    assert got == want, (got, want)


@test()
def test_illagers_fangs_spare_their_owners_side(srv: Server):
    """EvokerFangs.dealDamageTo: whose they are is not bitten, nor who is of that one's side - an illager, a vex that it called -; who
    is of no side is, for six, and nothing that nothing hurts. Fangs that are nobody's bite them all."""
    a = monster_start(srv)
    x, y, z = SPAWN
    at = f"{x + 5} {y} {z}"
    owner = _mob(a, "kEvoker", f"summon evoker {at} {{NoAI:1b,Tags:[owner]}}")
    for kind, tag, more in (("vindicator", "friend", ""), ("vex", "called", f",owner:{_illagers_ints(owner)}"), ("vex", "wild", ""),
                            ("cow", "cow", ""), ("cow", "safe", ",Invulnerable:1b"), ("witch", "witch", "")):
        run_command(a, f"summon {kind} {at} {{NoAI:1b,Tags:[{tag}]{more}}}")
    tags = ("owner", "friend", "called", "wild", "cow", "safe", "witch")
    before = {tag: _illagers_health(a, tag) for tag in tags}
    fangs = _mob(a, "kEvokerFangs", f"summon evoker_fangs {at} {{Warmup:4,Owner:{_illagers_ints(owner)}}}")
    assert _entity_tag(a, "@e[type=evoker_fangs,limit=1]", "Owner").replace(" ", "") == _illagers_ints(owner)
    mark = len(a.entity_log)
    step_game(a, 4)
    assert _entity_tag(a, "@e[type=evoker_fangs,limit=1]", "Warmup") == "0"
    assert not [n for n, eid, _ in a.entity_log[mark:] if eid == fangs.id and n == "entity_event"]
    step_game(a, 1)
    assert ("entity_event", fangs.id, EVENT_FANGS) in a.entity_log[mark:]
    step_game(a, 6)
    assert {tag: _illagers_health(a, tag) for tag in tags} == before, "it bites in its eighth tick"
    step_game(a, 1)
    lost = {tag: before[tag] - _illagers_health(a, tag) for tag in tags}
    # (A witch takes 85 of a hundred less of magic: LivingEntity's #witch_resistant_to, Witch.getDamageAfterMagicAbsorb.)
    witch = lost.pop("witch")
    assert lost == {"owner": 0, "friend": 0, "called": 0, "wild": 6, "cow": 6, "safe": 0}, lost
    assert 0 < witch <= 6, witch
    step_game(a, 14)
    assert fangs.id in a.entities
    step_game(a, 1)
    assert fangs.id not in a.entities, "it is there for twenty-two ticks"
    # Nobody's: twenty ticks later nobody's hurt keeps off another.
    step_game(a, 10)
    before = {tag: _illagers_health(a, tag) for tag in tags}
    run_command(a, f"summon evoker_fangs {at}")
    step_game(a, 9)
    lost = {tag: before[tag] - _illagers_health(a, tag) for tag in tags if tag not in ("witch", "cow")}
    assert lost == {"owner": 6, "friend": 6, "called": 6, "wild": 6, "safe": 0}, lost


@test()
def test_illagers_fangs_are_hurt_by_nothing(srv: Server):
    """EvokerFangs.hurtServer: nothing."""
    a = monster_start(srv)
    x, y, z = SPAWN
    fangs = _mob(a, "kEvokerFangs", f"summon evoker_fangs {x + 5} {y} {z} {{Warmup:1000}}")
    assert said_one(a, "damage @e[type=evoker_fangs,limit=1] 100 out_of_world") == failure(tr("commands.damage.invulnerable"))
    step_game(a, 5)
    assert fangs.id in a.entities and fangs.pos == (x + 5, y, z)


@test(chunk_unload_seconds=1)
def test_illagers_fangs_are_kept_wherever_they_go(srv: Server):
    """Fangs that are in the ground still know how long that is for and whose they are (EvokerFangs' `Warmup` and `Owner`): when their
    chunk has left the world and is back, in another dimension and home again, where /tp puts them, where a piston pushes them. And
    /kill takes them."""
    a = wet_start(srv)
    x, y, z = SPAWN
    fx = math.floor(x) + 2.5
    said = lambda key: reaches(a, f"data get entity @e[type=evoker_fangs,limit=1] {key}")[0]      # noqa: E731
    tag = lambda key: shown(said(key)["with"][-1]).replace(" ", "")                              # noqa: E731
    keeps = lambda: (int(tag("Warmup")), tag("Owner"), tag("Rotation"))                          # noqa: E731
    _mob(a, "kEvokerFangs", f"summon evoker_fangs {fx} {y} {z} {{Warmup:1000,Owner:[I;1,2,3,4],Rotation:[90f,0f]}}")
    step_game(a, 3)
    was = keeps()
    assert was == (997, "[I;1,2,3,4]", "[90.0f,0.0f]"), was

    # Their chunk goes, and is back.
    run_command(a, f"tp @s 1000.5 {y} {z}")
    a.sync_chunks(2, (62, 0))
    until(a, lambda _: said("Warmup").get("translate") != "commands.data.entity.query", ticks=1000)
    run_command(a, f"tp @s {x} {y} {z}")
    a.sync_chunks(2, (0, 0))
    until(a, lambda _: of_type(a, "kEvokerFangs"), ticks=1000)
    assert keeps() == was, (keeps(), was)

    # They go to the nether, and home.
    for where, to in (("the_nether", (10.5, 70.0, 8.5)), ("overworld", (fx, y, z))):
        reaches(a, f"execute in minecraft:{where} run tp @e[type=evoker_fangs] %s %s %s" % to)
        cross_over(a, f"execute in minecraft:{where} run tp @s %s %s %s" % (to[0] - 2, to[1], to[2]))
        a.send("player_loaded")
        pass_ticks((a,), lambda _: of_type(a, "kEvokerFangs"))
        assert keeps() == was, (where, keeps(), was)
        (fangs,) = of_type(a, "kEvokerFangs").values()
        assert tuple(fangs.pos) == to, (where, fangs.pos)

    # A command moves them, and a piston: they are pushed out of the block its head comes into, and are a quarter of one wide to a side.
    run_command(a, f"tp @e[type=evoker_fangs] {fx} {y} {z + 3}")
    settle(a)
    assert tuple(fangs.pos) == (fx, y, z + 3), fangs.pos
    bx, by, bz = math.floor(fx), math.floor(y), math.floor(z) + 3
    run_command(a, f"setblock {bx - 1} {by} {bz} piston[facing=east]")
    run_command(a, f"setblock {bx - 2} {by} {bz} redstone_block")
    step_game(a, 6)
    pushed = float(tag("Pos[0]").rstrip("d")) - fx
    assert 0.75 <= pushed < 0.8 and keeps() == (was[0] - 6, *was[1:]), (pushed, keeps(), was)
    assert said_one(a, "kill @e[type=evoker_fangs]")["translate"] == "commands.kill.success.single"
    settle(a)
    assert not of_type(a, "kEvokerFangs")


@test()
def test_illagers_an_evoker_calls_three_vexes(srv: Server):
    """EvokerSummonSpellGoal, of one with no vex about: three of them a block over it and up to two to the sides, each with a sword of
    iron, its evoker for an owner, the block it came in for the one it keeps to, and half a minute to two to live - and each of them
    charges at whom their owner is after."""
    a = monster_start(srv)
    x, y, z = SPAWN
    evoker = _mob(a, "kEvoker", f"summon evoker {x + 6} {y} {z} {{{NO_SPEED},{_hurt_by('Alice')}}}")
    change_mode(a, "gamemode survival")
    run_command(a, "effect give Alice resistance infinite 4 true")      # (all three come for her)
    heard = len(a.sounds)
    _illagers_until(a, 12, lambda: _illagers_spell(evoker) != 0, "it cast nothing")
    assert _illagers_spell(evoker) == SPELL_SUMMONS, _illagers_spell(evoker)
    assert mc.SOUND["kEntityEvokerPrepareSummon"] in [s[0] for s in a.sounds[heard:]]
    assert int(_entity_tag(a, "@e[type=evoker,limit=1]", "SpellTicks")) in (99, 100)
    _illagers_until(a, 22, lambda: of_type(a, "kVex"), "no vexes")
    vexes = of_type(a, "kVex")
    assert len(vexes) == 3 and mc.SOUND["kEntityEvokerCastSpell"] in [s[0] for s in a.sounds[heard:]]
    bx, by, bz = (math.floor(v) for v in evoker.pos)
    for e in vexes.values():
        assert e.equipment[MAINHAND][0] == I["kIronSword"], e.equipment
        one = _dashed(e)
        bound = [int(v) for v in re.findall(r"-?\d+", _entity_tag(a, one, "bound_pos").replace("[I;", ""))]
        assert abs(bound[0] - bx) <= 2 and bound[1] == by + 1 and abs(bound[2] - bz) <= 2, (bound, evoker.pos)
        assert _entity_tag(a, one, "owner").replace(" ", "") == _illagers_ints(evoker)
        assert 20 * 30 - 1 <= int(_entity_tag(a, one, "life_ticks")) <= 20 * 119, _entity_tag(a, one, "life_ticks")
        assert _entity_tag(a, one, "drop_chances").replace(" ", "") == "{mainhand:0.0f}"
    # Its hands go down as the hundred ticks of the spell are over (whatever else it casts then).
    charged = set()

    def over(done) -> bool:
        charged.update(e.id for e in vexes.values() if "VexChargeAttackGoal" in _running(a, e))
        return done()

    left = _illagers_until(a, 100, lambda: over(lambda: _illagers_spell(evoker) != SPELL_SUMMONS), "it casts for good")
    assert left >= 70, left
    # (A draw of one in four, every other tick that it is not on its way somewhere - and else, by the same, it is for fifty ticks or
    # so: one in fourteen thousand has not in seven hundred.)
    _illagers_until(a, 700, lambda: over(lambda: charged == set(vexes)),
                    lambda: [(e.id in charged, e.id in a.entities, e.pos, _running(a, e)) for e in vexes.values()])


@test()
def test_illagers_an_evoker_dyes_a_blue_sheep(srv: Server):
    """EvokerWololoSpellGoal, of one that is after nobody: a blue sheep that it sees is red at the twentieth look of its
    spell, thirty-eight ticks after the first; one of another
    colour, or that a wall hides, stays as it is, and so does every one where the rule mob_griefing is off."""
    a = monster_start(srv)
    x, y, z = SPAWN
    evoker = _mob(a, "kEvoker", f"summon evoker {x + 6} {y} {z} {{{NO_SPEED}}}")
    white = _mob(a, "kSheep", f"summon sheep {x + 6} {y} {z + 3} {{NoAI:1b,Color:0b}}")
    run_command(a, f"fill {math.floor(x) + 2} {math.floor(y)} {math.floor(z) - 6} {math.floor(x) + 10} {math.floor(y) + 3} {math.floor(z) - 6} stone")
    hidden = _mob(a, "kSheep", f"summon sheep {x + 6} {y} {z - 8} {{NoAI:1b,Color:11b}}")
    step_game(a, 30)
    assert _illagers_spell(evoker) == 0, _illagers_spell(evoker)
    heard = len(a.sounds)
    run_command(a, "gamerule minecraft:mob_griefing false")
    blue = _mob(a, "kSheep", f"summon sheep {x + 6} {y} {z + 5} {{NoAI:1b,Color:11b}}")
    step_game(a, 30)
    assert _illagers_spell(evoker) == 0, "it dyes though mobs may change nothing"
    run_command(a, "gamerule minecraft:mob_griefing true")
    _illagers_until(a, 3, lambda: _illagers_spell(evoker) == SPELL_WOLOLO, "it does not see the sheep")
    assert mc.SOUND["kEntityEvokerPrepareWololo"] in [s[0] for s in a.sounds[heard:]]
    wool = lambda e: e.data[mc.SHEEP_DATA["kWool"]][1]
    took = _illagers_until(a, 42, lambda: wool(blue) != 11, "it stayed blue")
    assert wool(blue) == 14 and took == 38, (wool(blue), took)
    assert white.data.get(mc.SHEEP_DATA["kWool"], (0, 0))[1] == 0 and wool(hidden) == 11
    _illagers_until(a, 24, lambda: _illagers_spell(evoker) == 0, "it casts for good")


@test()
def test_illagers_an_evoker_spares_a_villagers_child(srv: Server):
    """AbstractIllager.canAttack: a villager's child is nobody to an evoker; a grown one it goes for."""
    a = monster_start(srv)
    x, y, z = SPAWN
    evoker = _mob(a, "kEvoker", f"summon evoker {x + 6} {y} {z} {{{NO_SPEED}}}")
    run_command(a, f"summon villager {x + 6} {y} {z + 5} {{NoAI:1b,Age:-9000}}")
    step_game(a, 100)
    assert _illagers_spell(evoker) == 0, _illagers_spell(evoker)
    run_command(a, f"summon villager {x + 6} {y} {z + 6} {{NoAI:1b}}")
    # (One look in five, every other tick: none of a hundred once in five thousand million.)
    _illagers_until(a, 200, lambda: _illagers_spell(evoker) == SPELL_SUMMONS, "it lets a grown one be")


@test()
def test_illagers_an_illusioner_vanishes_blinds_and_shoots(srv: Server):
    """An illusioner has a bow, and against whom it is after three things: it is invisible for a minute (IllusionerMirrorSpellGoal);
    whom it is after is blind for twenty seconds, once, where the game is hard (IllusionerBlindnessSpellGoal: isHarderThan(2.0f)); and
    it draws and shoots (RangedBowAttackGoal)."""
    a = monster_start(srv)
    run_command(a, "difficulty hard")
    x, y, z = SPAWN
    illusioner = _mob(a, "kIllusioner", f"summon illusioner {x + 8} {y} {z}")
    assert illusioner.equipment[MAINHAND][:2] == (I["kBow"], 1), illusioner.equipment
    run_command(a, "kill @e[type=illusioner]")
    step_game(a, 22)
    illusioner = _mob(a, "kIllusioner", f"summon illusioner {x + 8} {y} {z} {{{NO_SPEED},equipment:{{mainhand:{{id:bow}}}},"
                                        f"{_hurt_by('Alice')}}}")
    change_mode(a, "gamemode survival")
    run_command(a, "effect give Alice resistance infinite 4 true")
    heard = len(a.sounds)
    _illagers_until(a, 12, lambda: _illagers_spell(illusioner) == SPELL_DISAPPEARS, "it does not vanish")
    invisible = lambda: bool(illusioner.data.get(mc.DATA["kSharedFlags"], (0, 0))[1] & 0x20)
    assert not invisible()
    _illagers_until(a, 22, invisible, "it is seen still")
    assert _entity_tag(a, "@e[type=illusioner,limit=1]", "active_effects[0].id") == '"minecraft:invisibility"'
    assert 1190 <= int(_entity_tag(a, "@e[type=illusioner,limit=1]", "active_effects[0].duration")) <= 1200
    blind = lambda: mc.EFFECT["kBlindness"] in a.effects.get(a.entity_id, {})
    assert not blind()
    _illagers_until(a, 60, lambda: _illagers_spell(illusioner) == SPELL_BLINDS, "it blinds nobody")
    _illagers_until(a, 22, blind, "she sees")
    assert 390 <= a.effects[a.entity_id][mc.EFFECT["kBlindness"]][1] <= 400, a.effects
    names = [s[0] for s in a.sounds[heard:]]
    assert [names.count(mc.SOUND[f"kEntityIllusioner{n}"]) for n in ("PrepareMirror", "PrepareBlindness", "CastSpell")] == [1, 1, 2], names
    _illagers_until(a, 200, lambda: of_type(a, "kArrow"), "it does not shoot")
    # She is the one it blinded last: it does so no more, though the hundred and eighty ticks are over.
    mark = len(a.sounds)
    step_game(a, 220)
    assert mc.SOUND["kEntityIllusionerPrepareBlindness"] not in [s[0] for s in a.sounds[mark:]]


@test()
def test_illagers_an_illusioner_blinds_nobody_where_it_is_easy(srv: Server):
    """...and on normal, in a world as young as this, the place is not hard enough."""
    a = monster_start(srv)
    x, y, z = SPAWN
    illusioner = _mob(a, "kIllusioner", f"summon illusioner {x + 8} {y} {z} {{{NO_SPEED},{_hurt_by('Alice')}}}")
    change_mode(a, "gamemode survival")
    run_command(a, "effect give Alice resistance infinite 4 true")
    _illagers_until(a, 12, lambda: _illagers_spell(illusioner) == SPELL_DISAPPEARS, "it does not vanish")
    for _ in range(150):
        step_game(a, 1)
        assert _illagers_spell(illusioner) in (0, SPELL_DISAPPEARS), _illagers_spell(illusioner)


@test()
def test_illagers_an_illusioner_blinds_a_player_once_wherever_they_were(srv: Server):
    """lastTargetId is the number of an entity, and a player's stays theirs when they change dimension: Bob, whom it has blinded, goes to
    the nether, comes back, is shot at again, and is not blinded again. When he has left the game and is back he has another, and is."""
    a, b = monster_start(srv), srv.client()
    x, y, z = SPAWN
    join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    settle(a, b)
    for line in ("difficulty hard", "gamemode survival Bob", "effect give Bob resistance infinite 4 true"):
        reaches(a, line, (b,))
    illusioner = _mob(a, "kIllusioner", f"summon illusioner {x + 8} {y} {z} {{{NO_SPEED},equipment:{{mainhand:{{id:bow}}}},"
                                        f"{_hurt_by('Bob')}}}")
    heard = lambda what, mark: mc.SOUND[what] in [s[0] for s in a.sounds[mark:]]      # noqa: E731
    blinds = lambda mark: heard("kEntityIllusionerPrepareBlindness", mark)            # noqa: E731

    def steps(ticks: int, done) -> bool:
        """...ten at a time, and Bob's client takes what it is sent."""
        for _ in range(0, ticks, 10):
            step_game(a, 10)
            pass_ticks((b,), lambda _: True)
            if done():
                return True
        return False

    def goes(where: str) -> None:
        b.order = []
        a.send("chat_command", mc.mc_str(f"execute in minecraft:{where} run tp Bob {x} {y if where == 'overworld' else 70} {z}"))
        crossed(b, said=False)
        b.send("player_loaded")

    assert steps(120, lambda: blinds(0)), "it blinds nobody"
    steps(40, lambda: False)
    goes("the_nether")
    pass_ticks((a, b), lambda _: not of_type(a, "kPlayer"))
    steps(20, lambda: False)
    mark = len(a.sounds)
    goes("overworld")
    pass_ticks((a, b), lambda _: of_type(a, "kPlayer"))
    # (It takes whom it sees for a target by a draw of one in five or so, every other tick.)
    assert steps(600, lambda: heard("kEntitySkeletonShoot", mark)), "it is after him no more"
    steps(220, lambda: False)
    assert not blinds(mark), "he is blinded again"

    b.close()
    srv.wait_log("Bob left the game")
    pass_ticks((a,), lambda _: not of_type(a, "kPlayer"))
    b = srv.client()
    join(b, "Bob")
    b.send("player_loaded")
    pass_ticks((a, b), lambda _: of_type(a, "kPlayer"))
    assert illusioner.id in a.entities and steps(800, lambda: blinds(mark)), "who is new to it is not blinded"
