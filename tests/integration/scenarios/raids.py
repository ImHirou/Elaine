# SPDX-License-Identifier: GPL-3.0-or-later
# Raids and patrols (docs/conventions/raids.md): what brings a raid, how one goes and how it ends, who is of it, what of it is kept; a
# patrol on its way; a bell that shows who comes. Run in the names of run.py.
#
# A place is a village by a bed that somebody *holds*, and only a villager's mind takes one: _raid_village puts beds there and takes
# their tickets out of poi.bin between two runs of the server. The village lies where nobody's view reaches who stands where players
# join: a raid goes on while the chunk of its centre is there, so one that a scenario writes into raids.bin itself waits until she comes -
# in a game that stands by then, and is stepped.

from contextlib import contextmanager as _raid_manager      # (a name of its own: run.py refuses one that is taken again)

RAID_BED = (136, -60, 8)        # the head of a bed; its foot is south of it
RAID_STATUS = ("ongoing", "victory", "loss", "stopped")
RAID_NAME = tr("event.minecraft.raid")
RAIDERS = ("kVindicator", "kEvoker", "kPillager", "kWitch", "kRavager")
CELEBRATES = mc._constants("entities.hpp", "raider")["kIsCelebrating"]
# Raid.getOminousBannerInstance, as a command writes it.
OMINOUS_BANNER = ('{id:"minecraft:white_banner",count:1,components:{"minecraft:banner_patterns":['
                  + ",".join(f'{{pattern:"minecraft:{pattern}",color:"{color}"}}' for pattern, color in (
                      ("rhombus", "cyan"), ("stripe_bottom", "light_gray"), ("stripe_center", "gray"), ("border", "light_gray"),
                      ("stripe_middle", "black"), ("half_horizontal", "light_gray"), ("circle", "light_gray"), ("border", "black")))
                  + '],"minecraft:tooltip_display":{hidden_components:["minecraft:banner_patterns"]},'
                    '"minecraft:item_name":{translate:"block.minecraft.ominous_banner"},"minecraft:rarity":"uncommon"}}')


def _raid(**what) -> dict:
    """A raid as raids.bin has it: its first wave came, nobody of that is known yet, the next is not due; and in its next tick whoever is
    about is shown its bar."""
    return {"id": 4, "started": True, "active": True, "status": "ongoing", "ticks_active": 19, "omen": 1, "groups": 3, "spawned": 1,
            "cooldown": 0, "post": 0, "health": 24.0, "centre": RAID_BED, "heroes": []} | what


def _raids_written(raids: list) -> bytes:
    """raids.bin (docs/conventions/raids.md, "What is kept"), written out by hand."""
    out = struct.pack(">Bii", 1, max(r["id"] for r in raids), 0) + varint(len(raids))
    for r in raids:
        out += struct.pack(">iBBqBBiiif3i", r["id"], int(r["started"]) | int(r["active"]) << 1, RAID_STATUS.index(r["status"]),
                           r["ticks_active"], r["omen"], r["groups"], r["spawned"], r["cooldown"], r["post"], r["health"], *r["centre"])
        out += varint(len(r["heroes"])) + b"".join(bytes.fromhex(hero) for hero in r["heroes"])
    return out


def _raids_read(data: bytes) -> tuple:
    """...and read: the last number that was given, and the raids."""
    r, raids = mc.Reader(data), []
    assert r.u8() == 1
    last, _ = r.i32(), r.i32()      # (the second: for how many ticks there have been raids)
    for _ in range(r.varint()):
        one = {"id": r.i32()}
        flags = r.u8()
        one |= {"started": bool(flags & 1), "active": bool(flags & 2), "status": RAID_STATUS[r.u8()], "ticks_active": r.i64(),
                "omen": r.u8(), "groups": r.u8(), "spawned": r.i32(), "cooldown": r.i32(), "post": r.i32(), "health": r.f32()}
        one["centre"] = (r.i32(), r.i32(), r.i32())
        one["heroes"] = [r.uuid() for _ in range(r.varint())]
        raids.append(one)
    r.done()
    return last, raids


def _poi_head(r) -> int:
    """The head of poi.bin, of a world that a server of this version has written: the file's version, the data version its numbers are of, and
    how high its lowest section is - which is told (src/world/poi.cpp: Index::put_file_head)."""
    assert (r.u8(), r.i16()) == (3, mc.META["world_version"])
    return r.i8()


class RaidVillage:
    """The world of a village, and the server that runs it: `srv`, from start() to stop()."""

    def __init__(self, world: str, settings: dict):
        self.world, self.settings, self.srv = world, settings, None
        self.files = os.path.join(world, "chunks", "minecraft", "overworld")

    def start(self) -> None:
        self.srv = Server(EXE, world=self.world, **self.settings)

    def stop(self) -> None:
        assert self.srv.stop() == 0, self.srv.read_log()
        os.unlink(self.srv.log.name)
        self.srv = None

    def hold_beds(self, n: int) -> None:
        """Somebody has each of the beds: the one ticket it has is gone (docs/conventions/villages.md; src/world/poi.cpp: Index::write)."""
        path, held = os.path.join(self.files, "poi.bin"), 0
        with open(path, "rb") as f:
            data = bytearray(f.read())
        r = mc.Reader(bytes(data))
        assert _poi_head(r) == -4
        for _ in range(r.varint()):
            r.take(8)                       # its chunk's x and z
            for _ in range(r.u8()):
                r.u8()                      # which section
                for _ in range(r.varint()):
                    at = r.i
                    record = int.from_bytes(r.take(3), "little")    # the place, 12 bits; the type, 5; the tickets that are left
                    assert record >> 17 == 1, hex(record)
                    data[at:at + 3] = (record & 0x1FFFF).to_bytes(3, "little")
                    held += 1
        r.done()
        assert held == n, held
        with open(path, "wb") as f:
            f.write(data)

    def kept(self, dimension: str = "overworld") -> tuple:
        """The last number a raid was given there, and the raids. (Where there never was one is no file: the first is the second.)"""
        path = os.path.join(self.world, "chunks", "minecraft", dimension, "raids.bin")
        if not os.path.exists(path):
            return 1, []
        with open(path, "rb") as f:
            return _raids_read(f.read())


@_raid_manager
def _raid_village(raids: list = (), beds: tuple = (RAID_BED,), **settings):
    """A village of these beds, all of them held, with these raids going on in it, and a server that runs it."""
    world = tempfile.mkdtemp(prefix="world-raid-")
    v = RaidVillage(world, settings)
    try:
        v.start()
        a = wet_start(v.srv)
        _raid_come(a)
        for x, y, z in beds:
            setblock(a, (x, y, z), "red_bed[facing=north,part=head]")
            setblock(a, (x, y, z + 1), "red_bed[facing=north,part=foot]")
        _raid_leave(a)
        v.stop()
        if beds:            # (without a place anybody can hold there is no file of them)
            v.hold_beds(len(beds))
        if raids:
            with open(os.path.join(v.files, "raids.bin"), "wb") as f:
                f.write(_raids_written(raids))
        v.start()
        yield v
        if v.srv:
            v.stop()
    finally:
        if v.srv:
            v.srv.stop()
        shutil.rmtree(world, ignore_errors=True)


def _raid_come(a: Client, x: float = 150.5, z: float = 12.5) -> None:
    """She goes to the village - where no wave comes on top of her: eleven blocks from its first bed and more -, and has every chunk of
    her view there: what a raid asks of them it asks in the tick it is in."""
    run_command(a, f"tp @s {x} -60 {z}", ticks=6)
    a.sync_chunks(2, (int(x) >> 4, int(z) >> 4))


def _raid_leave(a: Client) -> None:
    """...and back to where players join."""
    run_command(a, "tp @s {} {} {}".format(*SPAWN), ticks=6)


def _raid_beds_go(a: Client, bed: tuple) -> None:
    x, y, z = bed
    run_command(a, f"fill {x} {y} {z} {x} {y} {z + 1} air")


def _raid_name(left: int) -> dict:
    """The bar's name while one or two of a wave are left (Raid.tick)."""
    return RAID_NAME | {"extra": [" - ", tr("event.minecraft.raid.raiders_remaining", left)]}


def _raiders(a: Client) -> list:
    return [e for kind in RAIDERS for e in of_type(a, kind).values()]


def _raid_hit(a: Client, e, amount: int) -> None:
    said = said_one(a, f"damage {_by_uuid(e)} {amount} minecraft:player_attack by Alice")
    assert said["translate"] == "commands.damage.success", said


def _told_of_effects(a: Client, mark: int) -> list:
    """What came and went of her effects, in order. (One that goes on is told again every thirty seconds.)"""
    return list(dict.fromkeys((what, effect) for what, _, effect, *_ in a.effect_log[mark:]))


def _effects_by_loop(a: Client, line: str, loops: int) -> list:
    """...and in which of the server's loops, of so many from the command on: the effects of a player have their turn in each, behind what
    it sent."""
    mark, told = len(a.effect_log), []
    run_command(a, line, ticks=1)
    for _ in range(loops):
        told.append([(what, effect) for what, _, effect, *_ in a.effect_log[mark:]])
        mark = len(a.effect_log)
        collect(a, ticks=1)
    return told


def _is_about(value: float, want: float) -> bool:
    return abs(value - want) < 1e-6


@test()
def test_raids_a_bad_omen_brings_one():
    """BadOmenMobEffect: in a village - and not in peace - it is a raid omen of thirty seconds. RaidOmenMobEffect: in its last tick there
    is a raid of what is held within 64 blocks of where the bad omen ended, wherever its holder is by then (Raids.createOrExtendRaid,
    ServerPlayer.raidOmenPosition); one that a command gives comes of no place, and there is none. Whoever is within 96 blocks of it is shown its bar, asked once a
    second (Raid.updatePlayers), and that fills while the first wave is waited for, three hundred ticks. All of it is there when the
    server starts again. Another omen makes it stronger, five at most: then a bad one stays what it is. The first wave is four pillagers,
    and one more and a vindicator by a draw each; the first of them leads. Without the rule `raids` it is over, and none comes of an
    omen."""
    BAD, OMEN = mc.EFFECT["kBadOmen"], mc.EFFECT["kRaidOmen"]
    other = (RAID_BED[0] + 16, RAID_BED[1], RAID_BED[2] + 16)
    with _raid_village(beds=(RAID_BED, other)) as v:
        a = monster_start(v.srv)

        def drinks(amplifier: int) -> list:
            mark = len(a.effect_log)
            run_command(a, f"effect give @s bad_omen 1000 {amplifier}", ticks=6)
            return _told_of_effects(a, mark)

        def omen_ends(amplifier: int) -> None:
            """Its last second is now. (The place it came of is the player's, not the effect's.)"""
            run_command(a, "effect clear @s raid_omen")
            run_command(a, f"effect give @s raid_omen 1 {amplifier}", ticks=26)
            assert a.effect_log[-1] == ("remove", a.entity_id, OMEN), a.effect_log[-3:]

        # Where no village is nothing comes of either.
        assert drinks(1) == [("update", BAD)]
        omen_ends(1)
        step_game(a, 2)
        assert not a.bars

        mark = len(a.effect_log)
        _raid_come(a)
        assert _told_of_effects(a, mark) == [("update", OMEN), ("remove", BAD)], a.effect_log[mark:]
        assert a.effects[a.entity_id][OMEN] == (1, 600, 6), a.effects
        # She is 78 blocks from the nearer bed when it is over, and five sections: in no village, and nothing is held within 64 of her.
        # (And she has left meanwhile: the omen and its place are hers, and kept.)
        run_command(a, "tp @s 230.5 -60 24.5", ticks=6)
        v.stop()
        v.start()
        a = monster_start(v.srv)
        assert OMEN in a.effects[a.entity_id] and _entity_tag(a, "@s", "raid_omen_position") == "[I; 150, -60, 12]", a.effects
        omen_ends(1)
        _raid_come(a)
        assert not a.bars
        mark = len(a.bar_log)
        step_game(a, 1)
        added, moved = bars_told(a, mark)
        assert added == ("add", {"name": RAID_NAME, "progress": 0.0, "color": "red", "overlay": "notched_10", "flags": 0}), added
        assert moved[0] == "progress" and _is_about(moved[1]["progress"], 1 / 300), moved
        step_game(a, 19)
        (bar,) = bars_of(a)
        assert _is_about(bar["progress"], 20 / 300), bar

        # The middle of the two beds is at 144, 16: 92 blocks from there it is seen, 99 from there it is not.
        (b,) = _joined_by(v.srv, a, "Bob")
        for x, seen in ((None, False), (52.5, True), (45.5, False)):
            if x is not None:
                run_command(a, f"tp Bob {x} -60 8.5")
                let(b, lambda: b.chunk_center == (int(x) >> 4, 0))
            step_game(a, 20)
            let(b, lambda: bars_of(b) == (bars_of(a) if seen else []), ticks=20)
        assert [op for op, _, _ in b.bar_log if op != "progress"] == ["add", "remove"], b.bar_log

        _raid_leave(a)
        v.stop()
        assert v.kept() == (2, [_raid(id=2, started=False, ticks_active=80, omen=2, groups=5, spawned=0, cooldown=220, health=0.0,
                                      centre=(144, -60, 16))]), v.kept()
        v.start()
        a = monster_start(v.srv)
        _raid_come(a)
        step_game(a, 1)
        (bar,) = bars_of(a)
        assert bar["name"] == RAID_NAME and _is_about(bar["progress"], 81 / 300), bar

        # Two and five are five; and a raid of five takes no more. (The turn of her effects ends where one of them is new, before the one
        # that brought it is taken off: LivingEntity.tickEffects, which catches its map's exception.)
        told = _effects_by_loop(a, "effect give @s bad_omen 1000 4", 6)
        assert sum(told, []) == [("update", BAD), ("update", OMEN), ("remove", BAD)], told
        came, went = (next(i for i, of in enumerate(told) if one in of) for one in (("update", OMEN), ("remove", BAD)))
        assert went == came + 1, told
        omen_ends(4)
        assert drinks(0) == [("update", BAD)], a.effect_log

        # (By what a command finds: a wave comes from further off than she sees.)
        run_command(a, "tick rate 1000")
        step_game(a, 218)
        assert _many(a, "#minecraft:raiders", "{}") == 0
        step_game(a, 1)
        pillagers = _many(a, "pillager", '{RaidId:2,Wave:1,CanJoinRaid:1b,equipment:{mainhand:{id:"minecraft:crossbow"}}}')
        others = _many(a, "vindicator", "{RaidId:2,Wave:1,CanJoinRaid:1b}")
        assert pillagers in (4, 5) and others in (0, 1) and _many(a, "#minecraft:raiders", "{}") == pillagers + others, (pillagers, others)
        leads = '{PatrolLeader:1b,equipment:{head:{id:"minecraft:white_banner"}}}'
        assert _many(a, "vindicator" if others else "pillager", leads) == _many(a, "#minecraft:raiders", leads) == 1

        # ---- the rule: it is over in its next tick - her bad omen has a village without a raid then -, and none begins.
        mark = len(a.effect_log)
        assert run_command(a, "gamerule minecraft:raids false")["said"] == [tr("commands.gamerule.set", "raids", "false")]
        step_game(a, 1)
        assert not a.bars and a.bar_log[-1][0] == "remove", a.bar_log[-2:]
        settle(a)
        assert _told_of_effects(a, mark) == [("update", OMEN), ("remove", BAD)], a.effect_log[mark:]
        omen_ends(0)
        step_game(a, 2)
        assert not a.bars
        # ---- peace
        run_command(a, "difficulty peaceful")
        assert drinks(0) == [("update", BAD)], a.effect_log
        v.stop()
        assert v.kept() == (2, []), v.kept()


@test()
def test_raids_an_effect_that_brings_others_ends_the_turn_of_all(srv):
    """LivingEntity.tickEffects stops where an effect's tick had others come or go. A wither whose hit a totem takes: all there were are gone,
    three are new, and none of them has had a tick of its time - nor has the fire resistance, which it had before, behind the wither."""
    a = monster_start(srv)
    x, y, z = SPAWN
    IT = "@e[type=vindicator,limit=1]"
    _mob(a, "kVindicator", f'summon vindicator {x + 4} {y} {z} {{NoAI:1b,Health:1f,equipment:{{mainhand:{{id:"minecraft:totem_of_undying",count:1}}}},'
         'active_effects:[{id:"minecraft:wither",duration:100,amplifier:6b},{id:"minecraft:fire_resistance",duration:100}]}')

    def lasts() -> dict:
        return {effect: int(_entity_tag(a, IT, f'active_effects[{{id:"minecraft:{effect}"}}].duration'))
                for effect in ("regeneration", "absorption", "fire_resistance")}

    step_game(a, 1)
    assert _no_tag(a, IT, 'active_effects[{id:"minecraft:wither"}]') and lasts() == {"regeneration": 900, "absorption": 100, "fire_resistance": 800}
    step_game(a, 1)
    assert lasts() == {"regeneration": 899, "absorption": 99, "fire_resistance": 799}


@test()
def test_raids_an_omen_goes_along_to_another_dimension():
    """Where a bad omen became a raid omen is its holder's to know (ServerPlayer.raidOmenPosition), and the raid is at that place of whatever
    dimension the raid omen ends in: in the end, where nobody holds anything about it, that block is its middle. In the nether none can be
    (EnvironmentAttributes.CAN_START_RAID), and the place is forgotten all the same."""
    OMEN = mc.EFFECT["kRaidOmen"]
    with _raid_village() as v:
        a = monster_start(v.srv)
        for dimension in ("the_nether", "the_end"):
            _raid_come(a)
            run_command(a, "effect give @s bad_omen 1000", ticks=6)
            assert _entity_tag(a, "@s", "raid_omen_position") == "[I; 150, -60, 12]"
            # (Far from there: a raid whose chunk is not there waits.)
            cross_over(a, f"execute in minecraft:{dimension} run tp @s -40.5 80 8.5")
            assert OMEN in a.effects[a.entity_id] and _entity_tag(a, "@s", "raid_omen_position") == "[I; 150, -60, 12]", a.effects
            run_command(a, "effect clear @s raid_omen")
            run_command(a, "effect give @s raid_omen 1", ticks=26)
            assert OMEN not in a.effects.get(a.entity_id, {}) and _no_tag(a, "@s", "raid_omen_position"), a.effects
            cross_over(a, "execute in minecraft:overworld run tp @s {} {} {}".format(*SPAWN))
        v.stop()
        there = _raid(id=2, started=False, ticks_active=0, groups=5, spawned=0, cooldown=300, health=0.0, centre=(150, -60, 12))
        assert v.kept("the_end") == (2, [there]), v.kept("the_end")
        assert v.kept("the_nether") == v.kept() == (1, []), (v.kept("the_nether"), v.kept())


@test()
def test_raids_a_wave_comes_and_is_beaten():
    """Raid.tick: when nobody of the last wave is left and its cooldown has run a wave comes, within eleven blocks of the middle by then -
    of the second two vindicators and three pillagers, and one more of either by a draw -, the first with an ominous banner on its head;
    whoever is about hears the horn from there, thirteen blocks from them. They make for the bed (RaiderMoveThroughVillageGoal). The
    bar is what they have left as one is about to be hurt (Raider.hurtServer) or dies, and says how many when that is two or less. Forty
    ticks after the last of them died it is won, and who killed them is a hero for forty minutes; half a minute later its bar goes."""
    HERO = mc.EFFECT["kHeroOfTheVillage"]
    with _raid_village([_raid(ticks_active=15, groups=2, cooldown=5, health=0.0)]) as v:
        a = monster_start(v.srv)
        step_game(a, 10)
        assert not a.bars and not _raiders(a)       # (its chunk is not there: it does not go on)
        _raid_come(a)
        run_command(a, "tick rate 1000")
        step_game(a, 4)
        assert not a.bars and not _raiders(a)
        heard = len(a.sounds)
        step_game(a, 1)
        vindicators, pillagers = (list(of_type(a, kind).values()) for kind in ("kVindicator", "kPillager"))
        raiders = _raiders(a)
        assert len(vindicators) in (2, 3) and len(pillagers) in (3, 4) and len(raiders) == len(vindicators) + len(pillagers), raiders
        # All of them in the middle of one block, and a step away from it at most.
        wave_x, wave_z = (math.floor(raiders[0].pos[i]) + 0.5 for i in (0, 2))
        assert abs(wave_x - 136.5) < 11 and abs(wave_z - 8.5) < 11, (wave_x, wave_z)
        assert all(_flat_distance(e, wave_x, wave_z) < 0.4 for e in raiders), [e.pos for e in raiders]
        assert all(e.equipment[MAINHAND][0] == I["kIronAxe"] for e in vindicators), [e.equipment for e in vindicators]
        lead = [e for e in raiders if e.equipment.get(HEAD, (0,))[0] == I["kWhiteBanner"]]
        assert len(lead) == 1 and lead[0] in vindicators, [e.equipment for e in raiders]
        assert _many(a, "vindicator", "{RaidId:4,Wave:2,CanJoinRaid:1b,PatrolLeader:1b}") == 1
        assert _many(a, "vindicator", "{RaidId:4,Wave:2,CanJoinRaid:1b}") == len(vindicators)
        assert _many(a, "pillager", "{RaidId:4,Wave:2,CanJoinRaid:1b}") == len(pillagers)
        ((_, source, at, volume, pitch),) = [s for s in a.sounds[heard:] if s[0] == mc.SOUND["kEventRaidHorn"]]
        far = math.hypot(wave_x - 150.5, wave_z - 12.5)
        want = (150.5 + 13 * (wave_x - 150.5) / far, -60.0, 12.5 + 13 * (wave_z - 12.5) / far)
        assert (source, volume, pitch) == (6, 64.0, 1.0) and math.dist(at, want) < 0.3, (source, at, want)      # (6: NEUTRAL)
        assert bars_of(a) == [{"name": RAID_NAME, "progress": 1.0, "color": "red", "overlay": "notched_10", "flags": 0}], bars_of(a)

        assert _until(a, lambda: any("RaiderMoveThroughVillageGoal" in _running(a, e) for e in vindicators), 40), "none makes for the bed"
        assert _until(a, lambda: any(_flat_distance(e, 136.5, 8.5) < 2.5 for e in vindicators), 200), [e.pos for e in vindicators]

        # Twenty-four each has. The bar is told of a hit when the next one comes.
        whole, mark = 24.0 * len(raiders), len(a.bar_log)
        _raid_hit(a, raiders[-1], 12)
        step_game(a, 20)
        assert a.bar_log[mark:] == [], a.bar_log[mark:]
        _raid_hit(a, raiders[-1], 1)
        assert [op for op, _ in bars_told(a, mark)] == ["progress"] and _is_about(bars_of(a)[0]["progress"], (whole - 12) / whole), bars_of(a)
        while len(raiders) > 2:
            _raid_hit(a, raiders.pop(), 1000)
        assert _is_about(bars_of(a)[0]["progress"], 48 / whole), bars_of(a)
        step_game(a, 20)
        assert bars_of(a)[0]["name"] == _raid_name(2), bars_of(a)
        while raiders:
            _raid_hit(a, raiders.pop(), 1000)
        assert bars_of(a)[0]["progress"] == 0.0, bars_of(a)

        # (The first of the forty was the tick its last wave came in: who is alive is counted ahead of that.)
        step_game(a, 39)
        assert HERO not in a.effects.get(a.entity_id, {}), a.effects
        step_game(a, 1)
        assert a.effects[a.entity_id][HERO] == (0, 48000, 4), a.effects     # (its icon, and nothing about her)
        step_game(a, 20)
        assert bars_of(a)[0] | {"name": 0} == {"name": 0, "progress": 0.0, "color": "red", "overlay": "notched_10", "flags": 0}, bars_of(a)
        assert bars_of(a)[0]["name"] == tr("event.minecraft.raid.victory.full"), bars_of(a)
        step_game(a, 579)
        assert len(a.bars) == 1
        step_game(a, 1)
        assert not a.bars
        step_game(a, 1)     # (and off the list a tick later)
        v.stop()
        assert v.kept() == (4, []), v.kept()


@test()
def test_raids_the_last_wave_comes_with_its_riders():
    """Raid.spawnGroup, of the seventh wave of a hard raid - in a game that is no longer hard: how many come is by what there is of each
    kind and by the difficulty as it is -: five vindicators, two evokers, two pillagers, a witch and two ravagers, and one more vindicator,
    pillager and witch by a draw each; the first ravager carries another evoker, the second another vindicator. Every one of them is of
    the raid: there however far everybody is, and counted until it dies. With the last of them it is won, for there is no eighth without
    a stronger omen."""
    with _raid_village([_raid(ticks_active=15, groups=7, spawned=6, cooldown=5, health=0.0)]) as v:
        a = monster_start(v.srv)
        _raid_come(a)
        step_game(a, 5)
        come = {kind: list(of_type(a, kind).values()) for kind in RAIDERS}
        n = {kind: len(of) for kind, of in come.items()}
        assert n["kRavager"] == 2 and n["kEvoker"] == 3 and n["kVindicator"] in (6, 7) and n["kPillager"] in (2, 3) and n["kWitch"] in (1, 2), n
        ridden = [[a.entities[rider].type for rider in ravager.passengers] for ravager in come["kRavager"]]
        assert sorted(ridden) == sorted([[mc.ENTITY_TYPE["kEvoker"]], [mc.ENTITY_TYPE["kVindicator"]]]), ridden

        def of_the_raid() -> dict:
            return {kind: _many(a, kind[1:].lower(), "{RaidId:4,Wave:7,CanJoinRaid:1b}") for kind in RAIDERS}

        assert of_the_raid() == n
        run_command(a, "tp @s ~ 110 ~")
        step_game(a, 2)
        assert of_the_raid() == n
        run_command(a, "tp @s ~ -60 ~")
        left = sum(n.values())
        for e in [e for of in come.values() for e in of]:
            assert bars_of(a)[0]["progress"] > 0.0, (left, bars_of(a))
            _raid_hit(a, e, 1000)
            left -= 1
        assert left == 0 and bars_of(a)[0]["progress"] == 0.0, bars_of(a)
        step_game(a, 40)
        assert a.effects[a.entity_id][mc.EFFECT["kHeroOfTheVillage"]] == (0, 48000, 4), a.effects


@test()
def test_raids_a_strong_omen_has_one_wave_more_and_better_weapons():
    """A raid of an omen of five from its fourth wave to its last, which is one more than a hard raid has (Raid.hasBonusWave) - in a game that is
    not hard. Who comes with each is by the table (Raid$RaiderType) and by draws (getPotentialBonusSpawns), and somebody comes on every ravager; one
    of each wave leads. Three in four have a better weapon (getEnchantOdds): an axe is sharper and a crossbow quicker by one, behind the fifth
    wave by two (Vindicator and Pillager.applyRaidBuffs). A wave comes three hundred ticks behind the tick that finds nobody of the last."""
    KINDS = ("vindicator", "evoker", "pillager", "witch", "ravager")
    WAVES = {4: ((1, 2), (0, 0), (4, 5), (3, 3), (0, 0)), 5: ((4, 5), (1, 1), (5, 6), (0, 1), (1, 1)), 6: ((2, 3), (1, 1), (4, 5), (0, 1), (0, 0)),
             7: ((6, 7), (3, 3), (2, 3), (1, 2), (2, 2)), 8: ((6, 8), (3, 3), (2, 3), (1, 2), (2, 3))}
    ANY, LEADS = "#minecraft:raiders", '{PatrolLeader:1b,equipment:{head:{id:"minecraft:white_banner"}}}'
    with _raid_village([_raid(ticks_active=15, omen=5, groups=7, spawned=3, cooldown=5, health=0.0)]) as v:
        a = monster_start(v.srv)
        _raid_come(a)
        run_command(a, "tick rate 1000")

        def armed(kind: str, weapon: str, more: str = "") -> int:
            return _many(a, kind, f'{{equipment:{{mainhand:{{id:"minecraft:{weapon}"{more}}}}}}}')

        better = {"iron_axe": 0, "crossbow": 0}
        step_game(a, 4)
        for wave, share in WAVES.items():
            assert _many(a, ANY, "{}") == 0, wave
            step_game(a, 1)
            n = dict(zip(KINDS, (_many(a, kind, f"{{RaidId:4,Wave:{wave},CanJoinRaid:1b}}") for kind in KINDS)))
            assert all(least <= n[kind] <= most for kind, (least, most) in zip(KINDS, share)), (wave, n)
            assert _many(a, ANY, "{}") == sum(n.values()) and _many(a, ANY, LEADS) == 1, (wave, n)
            for kind, weapon, enchantment in (("vindicator", "iron_axe", "sharpness"), ("pillager", "crossbow", "quick_charge")):
                by = [armed(kind, weapon, f',components:{{"minecraft:enchantments":{{"minecraft:{enchantment}":{level}}}}}') for level in (1, 2)]
                assert armed(kind, weapon) == n[kind] and by[0 if wave > 5 else 1] == 0, (wave, kind, by)
                better[weapon] += sum(by)
            run_command(a, f"kill @e[type={ANY}]")
            step_game(a, 300)
        # (Of thirteen axes and seventeen crossbows at the least.)
        assert all(better.values()), better
        assert bars_of(a)[0]["name"] == tr("event.minecraft.raid.victory.full"), bars_of(a)


@test()
def test_raids_one_that_finds_no_place_or_no_end_is_given_up():
    """Raid.tick: a wave for which there is no place in six goes - it wants ground that a ravager may come up on, and glass is none - has its raid
    stopped; and so has its tick 48000 (RAID_TIMEOUT_TICKS)."""
    other = (RAID_BED[0] + 64, RAID_BED[1], RAID_BED[2])
    with _raid_village([_raid(cooldown=5, health=0.0), _raid(id=5, ticks_active=47979, cooldown=246, health=0.0, centre=other)],
                       beds=(RAID_BED, other)) as v:
        a = monster_start(v.srv)
        _raid_come(a)
        run_command(a, "fill 120 -61 -8 152 -61 24 glass")
        step_game(a, 4)
        (bar,) = bars_of(a)
        assert _is_about(bar["progress"], 299 / 300), bar
        step_game(a, 1)
        assert not a.bars and _many(a, "#minecraft:raiders", "{}") == 0, bars_of(a)
        # (The other has gone on beside it. Its bar is shown when its count is a whole number of seconds.)
        _raid_come(a, 186.5)
        step_game(a, 2)
        (bar,) = bars_of(a)
        assert _is_about(bar["progress"], 61 / 300), bar
        step_game(a, 13)
        assert len(a.bars) == 1
        step_game(a, 1)
        assert not a.bars
        step_game(a, 1)
        v.stop()
        assert v.kept() == (5, []), v.kept()


@test()
def test_raids_of_two_the_nearer_is_seen():
    """ServerLevel.getRaidAt is the nearest of the raids that go on within 96 blocks: who has two about them is shown the bar of that one, as of
    when they were last asked for, once a second (Raid.updatePlayers)."""
    other = (RAID_BED[0] + 80, RAID_BED[1], RAID_BED[2])
    with _raid_village([_raid(cooldown=100, health=0.0), _raid(id=5, cooldown=200, health=0.0, centre=other)], beds=(RAID_BED, other)) as v:
        a = monster_start(v.srv)

        def shows() -> list:
            return [round(bar["progress"] * 300) for bar in bars_of(a)]

        _raid_come(a, 168.5)        # (33 blocks from the first, 48 from the second)
        step_game(a, 1)
        assert shows() == [201], bars_of(a)
        _raid_come(a, 184.5)        # (the other way round)
        step_game(a, 19)
        assert shows() == [220], bars_of(a)
        step_game(a, 1)
        assert shows() == [121], bars_of(a)


@test()
def test_raids_one_that_everybody_has_left_waits():
    """Raid.tick does nothing while nobody has the chunk of its middle (Level.hasChunkAt asks for whose sake it is there, not whether it is gone
    yet): its bar is hidden, neither its count nor its forty minutes run, and it is not given up because no wave finds a place. It goes on
    where it was when somebody comes."""
    with _raid_village([_raid(cooldown=100, health=0.0)]) as v:
        a = monster_start(v.srv)
        run_command(a, "tick rate 1000")
        _raid_come(a)
        step_game(a, 1)
        assert _is_about(bars_of(a)[0]["progress"], 201 / 300), bars_of(a)
        _raid_leave(a)
        step_game(a, 1)
        assert not a.bars
        step_game(a, 150)
        _raid_come(a)
        step_game(a, 1)
        assert _is_about(bars_of(a)[0]["progress"], 202 / 300) and _many(a, "#minecraft:raiders", "{}") == 0, bars_of(a)


@test()
def test_raids_a_wave_is_back_when_its_chunk_is():
    """Who is of a raid is in each raider's tag, not in the raid's: after a restart it has nobody until they are loaded, and counts to its next wave
    meanwhile. With the first that is back - in the wave it was of - the count stands, and goes on from there when that one is dead."""
    with _raid_village([_raid()]) as v:
        a = monster_start(v.srv)
        _raid_come(a, 226.5)
        _mob(a, "kVindicator", f"summon vindicator 241.5 -60 8.5 {{RaidId:4,Wave:1,CanJoinRaid:1b,{NO_SPEED}}}")
        _raid_leave(a)
        v.stop()
        v.start()
        a = monster_start(v.srv)
        of_it = lambda: _many(a, "vindicator", "{RaidId:4,Wave:1}")                                         # noqa: E731
        _raid_come(a)               # (six chunks from the raider, one from the middle of the raid)
        step_game(a, 11)            # (the first of them finds nobody)
        (bar,) = bars_of(a)
        assert of_it() == 0 and bar["name"] == RAID_NAME and _is_about(bar["progress"], 10 / 300), bar
        _raid_come(a, 166.5)
        assert any(collect(a) is not None and of_it() == 1 for _ in range(200)), "it does not come back"
        assert bars_of(a)[0]["progress"] == 1.0, bars_of(a)
        step_game(a, 20)
        (bar,) = bars_of(a)
        assert bar["name"] == _raid_name(1) and bar["progress"] == 1.0, bar
        run_command(a, "kill @e[type=vindicator]")
        step_game(a, 1)
        assert _is_about(bars_of(a)[0]["progress"], 11 / 300), bars_of(a)


@test()
def test_raids_one_that_is_over_is_over_after_a_restart():
    """RaidStatus is kept, for how long it has been celebrated is not: one that was won or lost is that for six hundred ticks more, wherever
    everybody is and whether there is a village or none, and says so to whoever comes, once a second."""
    other = (RAID_BED[0] + 160, RAID_BED[1], RAID_BED[2])
    with _raid_village([_raid(status="victory", spawned=3, post=40), _raid(id=5, status="loss", centre=other)], beds=()) as v:
        a = monster_start(v.srv)
        for x, says in ((150.5, "victory"), (310.5, "defeat")):
            _raid_come(a, x)
            step_game(a, 20)
            assert [bar["name"] for bar in bars_of(a)] == [tr(f"event.minecraft.raid.{says}.full")], bars_of(a)
        run_command(a, "tick rate 1000")
        step_game(a, 600)
        assert not a.bars
        v.stop()
        assert v.kept() == (5, []), v.kept()


@test()
def test_raids_a_raider_in_another_dimension_is_of_none():
    """The number of a raid is its own dimension's: a raider that is sent to the end is of no raid there (Raider.readAdditionalSaveData:
    "getRaids().get(raidId)" is null), and keeps its wave. The raid it left counts it until it looks again, once a second (updateRaiders). Then it has
    nobody - and the next wave comes in that same tick: the three hundred ticks between two begin where one finds nobody ahead of the look, as it
    does when they are killed."""
    with _raid_village([_raid()]) as v:
        a = monster_start(v.srv)
        (b,) = _joined_by(v.srv, a, "Bob")
        b.order = []
        a.send("chat_command", mc.mc_str("execute in minecraft:the_end run tp Bob 8.5 80 8.5"))
        crossed(b, said=False)
        b.send("player_loaded")
        settle(a, b)
        _raid_come(a)
        _mob(a, "kVindicator", "summon vindicator 146.5 -60 6.5 {RaidId:4,Wave:1,CanJoinRaid:1b,NoAI:1b,NoGravity:1b}")
        step_game(a, 1)
        assert bars_of(a)[0]["name"] == _raid_name(1), bars_of(a)
        reaches(a, "execute in minecraft:the_end run tp @e[type=vindicator] 12.5 80 8.5", (b,))
        pass_ticks((a, b), lambda _: of_type(b, "kVindicator") and not of_type(a, "kVindicator"))
        tag = "execute in minecraft:the_end run data get entity @e[type=vindicator,limit=1] "
        raid, wave = (reaches(a, tag + key, (b,))[0] for key in ("RaidId", "Wave"))
        assert not raid.get("translate", "").endswith("query") and wave["translate"].endswith("query") and shown(wave["with"][-1]) == "1", (raid, wave)
        step_game(a, 19)
        assert bars_of(a)[0]["name"] == _raid_name(1), bars_of(a)
        here = "#minecraft:raiders,distance=..300"      # (without which a selector looks in every dimension)
        assert _many(a, here, "{}") == 0
        step_game(a, 1)
        came = _many(a, here, "{RaidId:4,Wave:2}")
        (bar,) = bars_of(a)
        # (The name was made of who there was ahead of the look.)
        assert came > 2 and _many(a, here, "{}") == came and bar["name"] == _raid_name(1) and bar["progress"] == 1.0, (came, bar)
        step_game(a, 20)
        assert bars_of(a)[0]["name"] == RAID_NAME, bars_of(a)


@test()
def test_raids_a_village_without_a_bed_is_lost():
    """Raid.tick: a village that is none any more where the raid's middle is has it move to the nearest section within two that is in one
    (moveRaidCenterToNearbyVillageSection), and is lost where there is none, once a wave has come: who is of the raid holds up its arms
    (RaiderCelebration) until the raid is stopped, six hundred ticks later. Such a one is of a raid still, though none is in the list - its
    tag names none -, and is there however far everybody is (Raider.requiresCustomPersistence), where another goes at once."""
    other = (RAID_BED[0] + 32, RAID_BED[1], RAID_BED[2])
    IT = "@e[type=vindicator,limit=1]"
    with _raid_village([_raid()], beds=(RAID_BED, other)) as v:
        a = monster_start(v.srv)
        _raid_come(a)
        _mob(a, "kVindicator", f'summon vindicator 146.5 -60 6.5 {{RaidId:4,Wave:1,CanJoinRaid:1b,{NO_SPEED},Tags:["it"]}}')
        step_game(a, 1)
        shows = {"name": _raid_name(1), "progress": 1.0, "color": "red", "overlay": "notched_10", "flags": 0}
        assert bars_of(a) == [shows], bars_of(a)
        _raid_beds_go(a, RAID_BED)
        step_game(a, 1)
        assert bars_of(a) == [shows], bars_of(a)
        _raid_leave(a)
        v.stop()
        # From 136 -60 8 the nearest of the sections about the other bed (that at 160: x from 144 on) has its middle at 152 -56 8.
        assert v.kept() == (4, [_raid(ticks_active=21, centre=(152, -56, 8))]), v.kept()

        # It comes back with its chunk, and is of the raid as it was.
        v.start()
        a = monster_start(v.srv)
        _raid_come(a)
        let(a, lambda: of_type(a, "kVindicator"))
        (it,) = of_type(a, "kVindicator").values()
        assert (_entity_tag(a, IT, "RaidId"), _entity_tag(a, IT, "Wave")) == ("4", "1")
        run_command(a, "tick rate 1000")
        assert not it.data.get(CELEBRATES, (None, False))[1], it.data
        _raid_beds_go(a, other)
        step_game(a, 21)        # (in the first of them it is lost, and once a second from then on its bar says so)
        assert bars_of(a) == [shows | {"name": tr("event.minecraft.raid.defeat.full")}], bars_of(a)
        assert it.data[CELEBRATES][1] is True and "RaiderCelebration" in _running(a, it), (it.data, _running(a, it))
        assert _entity_tag(a, IT, "RaidId") == "4"
        step_game(a, 579)
        assert len(a.bars) == 1 and it.data[CELEBRATES][1] is True, (a.bars, it.data)
        step_game(a, 1)
        assert not a.bars
        step_game(a, 4)
        assert it.data[CELEBRATES][1] is False and _no_tag(a, IT, "RaidId"), it.data

        _mob(a, "kVindicator", f'summon vindicator 146.5 -60 2.5 {{CanJoinRaid:0b,{NO_SPEED},Tags:["other"]}}')
        run_command(a, "tp @s ~ 110 ~")
        step_game(a, 2)
        assert [_many(a, "vindicator", f'{{Tags:["{tag}"]}}') for tag in ("it", "other")] == [1, 0]
        v.stop()
        assert v.kept() == (4, []), v.kept()


@test()
def test_raids_who_is_of_one():
    """A raider's `RaidId` puts it in its wave (Raider.readAdditionalSaveData), if there is such a raid; one of none that may join one
    does so within a second where a raid is about it, in the wave that came last (Raider.aiStep), and makes for the village
    (PathfindToRaidGoal). Who is of a raid is there however far everybody is; one of none is gone."""
    with _raid_village([_raid(spawned=2)]) as v:
        a = monster_start(v.srv)
        _raid_come(a, 165.5)
        comes = [_mob(a, "kVindicator", f'summon vindicator {x} -60 8.5 {{{says},Tags:["{tag}"]}}') for tag, x, says in (
            ("of", 160.5, f"RaidId:4,Wave:2,CanJoinRaid:1b,{NO_SPEED}"), ("none", 168.5, f"RaidId:77,Wave:3,CanJoinRaid:0b,{NO_SPEED}"),
            ("comes", 184.5, "CanJoinRaid:1b"))][-1]

        def raid_of(tag: str) -> str | None:
            one = f"@e[tag={tag},limit=1]"
            return None if _no_tag(a, one, "RaidId") else _entity_tag(a, one, "RaidId") + " " + _entity_tag(a, one, "Wave")

        assert [raid_of(tag) for tag in ("of", "none", "comes")] == ["4 2", None, None]
        step_game(a, 1)
        assert bars_of(a)[0]["name"] == _raid_name(1), bars_of(a)
        step_game(a, 20)
        assert [raid_of(tag) for tag in ("of", "none", "comes")] == ["4 2", None, "4 2"]
        # (asked once a second: in the tick it came in, or twenty later)
        assert _until(a, lambda: bars_of(a)[0]["name"] == _raid_name(2), 20) and bars_of(a)[0]["progress"] == 1.0, bars_of(a)
        run_command(a, "tick rate 1000")
        # (Between two walls: a way that leads to the edge of what is loaded about her may end there for good.)
        for wall in (-15, 31):
            run_command(a, f"fill 140 -60 {wall} 190 -57 {wall} barrier")
        assert _until(a, lambda: "PathfindToRaidGoal" in _running(a, comes), 10), _running(a, comes)
        # Until it is in the village, which ends at 160: 24 blocks, by ways of up to fifteen, each within a right angle of the way there.
        assert _until_by(a, lambda: comes.pos[0] < 160.0 and -16.0 <= comes.pos[2] < 32.0, 800, 10), comes.pos
        step_game(a, 4)
        assert "PathfindToRaidGoal" not in _running(a, comes), _running(a, comes)

        run_command(a, "tp @s ~ 110 ~")
        step_game(a, 2)
        assert [_many(a, "vindicator", f'{{Tags:["{tag}"]}}') for tag in ("of", "none", "comes")] == [1, 0, 1]


@test()
def test_raids_the_banner_is_taken_up():
    """Raider$ObtainRaidLeaderBannerGoal and Raider.pickUpItem: a raider whose wave has nobody that leads goes for an ominous banner that
    lies within its twelve blocks, puts it on, leads and patrols from then on. A banner that is only white is nothing to it. And peace ends
    a raid in its next tick (Raid.tick), and takes who is of it."""
    with _raid_village([_raid()]) as v:
        a = monster_start(v.srv)
        _raid_come(a)
        heir = _mob(a, "kVindicator", f"summon vindicator 150.5 -60 4.5 {{RaidId:4,Wave:1,CanJoinRaid:1b,{NO_SPEED}}}")
        one = "@e[type=vindicator,limit=1]"
        run_command(a, 'summon item 153.5 -60 4.5 {PickupDelay:0s,Item:{id:"minecraft:white_banner",count:1}}')
        step_game(a, 20)
        assert "ObtainRaidLeaderBannerGoal" not in _running(a, heir), _running(a, heir)
        run_command(a, f"summon item 154.5 -60 4.5 {{PickupDelay:0s,Item:{OMINOUS_BANNER}}}")
        assert _until(a, lambda: "ObtainRaidLeaderBannerGoal" in _running(a, heir), 6), _running(a, heir)
        assert [_entity_tag(a, one, key) for key in ("PatrolLeader", "Patrolling")] == ["0b", "0b"]
        run_command(a, f"attribute {one} minecraft:movement_speed base set 0.35")
        assert _until(a, lambda: HEAD in heir.equipment, 80), heir.pos
        assert heir.equipment[HEAD][0] == I["kWhiteBanner"], heir.equipment
        assert [_entity_tag(a, one, key) for key in ("PatrolLeader", "Patrolling")] == ["1b", "1b"]
        assert len(items_of(a, "kWhiteBanner")) == 1, items_of(a, "kWhiteBanner")
        assert len(a.bars) == 1
        run_command(a, "difficulty peaceful")
        step_game(a, 1)
        assert not a.bars and not of_type(a, "kVindicator"), (a.bars, of_type(a, "kVindicator"))


@test()
def test_raids_a_captain_leaves_a_bottle():
    """The table of a pillager (RaiderPredicate: "is_captain", and no "has_raid"): one that leads and has the banner on leaves an ominous
    bottle - but not one of a raid, or about which one goes on, and one whose raid was stopped is of none as it dies (Raider.die:
    removeFromRaid)."""
    captain = f'RaidId:4,Wave:1,CanJoinRaid:1b,PatrolLeader:1b,equipment:{{head:{OMINOUS_BANNER}}},{NO_SPEED}'
    with _raid_village([_raid()]) as v:
        a = monster_start(v.srv)
        _raid_come(a)
        for x, says in ((146.5, captain), (148.5, captain), (150.5, captain.replace("PatrolLeader:1b", "PatrolLeader:0b"))):
            _mob(a, "kPillager", f'summon pillager {x} -60 4.5 {{{says},Tags:["p{int(x)}"]}}')
        step_game(a, 1)

        def leaves(tag: str) -> int:
            run_command(a, f"kill @e[tag={tag}]")
            step_game(a, 2)
            return len(items_of(a, "kOminousBottle"))

        assert leaves("p146") == 0
        run_command(a, "gamerule minecraft:raids false")
        step_game(a, 1)
        assert not a.bars and _no_tag(a, "@e[tag=p148,limit=1]", "RaidId")
        assert leaves("p150") == 0
        assert leaves("p148") == 1


@test()
def test_raids_a_witch_heals_her_own():
    """NearestHealableRaiderTargetGoal: a witch of a raid that goes on takes a raider that is none for her target, hurt or whole, once in
    a hundred ticks. Sixty ticks later it is thrown what heals it (Witch.performRangedAttack): healing, if it has four points or less,
    else regeneration - and then she has no target any more. A witch of no raid lets them be."""
    HURT = "@e[type=vindicator,limit=1]"
    with _raid_village([_raid()]) as v:
        a = monster_start(v.srv)
        _raid_come(a)
        run_command(a, "tick rate 1000")
        # (A fence about her, which her eyes are over: of a stroll that she begins with NO_SPEED there is no end, and it stands in the way of
        # her throw. In here it is over at once.)
        run_command(a, "fill 145 -60 3 147 -60 5 oak_fence")
        setblock(a, (146, -60, 4), "air")
        _mob(a, "kVindicator", f"summon vindicator 151.5 -60 4.5 {{RaidId:4,Wave:1,CanJoinRaid:1b,Health:3f,{NO_SPEED}}}")
        _mob(a, "kWitch", f"summon witch 146.5 -60 4.5 {{CanJoinRaid:0b,{NO_SPEED}}}")
        heard = len(a.sounds)
        step_game(a, 200)
        assert mc.SOUND["kEntityWitchThrow"] not in [s[0] for s in a.sounds[heard:]] and _entity_tag(a, HURT, "Health") == "3.0f"
        run_command(a, "kill @e[type=witch]")
        step_game(a, 21)

        witch = _mob(a, "kWitch", f"summon witch 146.5 -60 4.5 {{RaidId:4,Wave:1,CanJoinRaid:1b,{NO_SPEED}}}")

        def throws(ticks: int) -> str:
            assert _until(a, lambda: of_type(a, "kSplashPotion"), ticks), _running(a, witch)
            potion = _entity_tag(a, "@e[type=splash_potion,limit=1]", 'Item.components."minecraft:potion_contents".potion')
            step_game(a, 3)         # (her selector looks every other tick)
            assert "RangedAttackGoal" not in _running(a, witch), _running(a, witch)
            return potion.strip('"')

        # (One look in two, every other tick: none of twenty finds it once in a million. A client is told of no goal that looks for a
        # target; it sees what she does with one.)
        assert _until(a, lambda: "RangedAttackGoal" in _running(a, witch), 40), _running(a, witch)
        # Four points where it breaks, and the fewer the farther from there: one three blocks off, and past four none. So as often as
        # it takes until it has more than four.
        has, within = 3.0, 66
        for _ in range(6):
            assert throws(within) == "minecraft:healing"
            step_game(a, 30)
            had, has = has, float(_entity_tag(a, HURT, "Health").rstrip("f"))
            assert had <= has <= had + 4.0, (had, has)
            if has > 4.0:
                break
            within = 200
        assert has > 4.0, has
        # (And of what lasts there is as much the less: none, where less than a second of it were left.)
        for _ in range(6):
            assert throws(200) == "minecraft:regeneration"
            if _until(a, lambda: not _no_tag(a, HURT, "active_effects"), 30):
                break
        assert _entity_tag(a, HURT, "active_effects[0].id") == '"minecraft:regeneration"'


@test()
def test_raids_a_patrol_goes_its_way(srv):
    """LongDistancePatrolGoal: one that patrols and leads goes towards its target, ten blocks at a time - never straight there: to a place
    beside it, two fifths as far off as it is itself, by an angle that is ninety radians -, and tells whoever patrols within sixteen blocks
    of it where to. One that patrols alone does no longer. Whoever leads and is within ten blocks of the target draws another, within five
    hundred blocks of where it stands."""
    a = monster_start(srv)
    x, y, z = SPAWN
    ground = int(y)
    way = f"[I;{int(x) + 40},{ground},{int(z)}]"
    # (OnGround: one that finds no way - in the air, where a summoned one is until its first tick is over - gives up for ten seconds.)
    lead = _mob(a, "kVindicator", f'summon vindicator {x + 2} {y} {z} {{OnGround:1b,Patrolling:1b,PatrolLeader:1b,patrol_target:{way},Tags:["lead"]}}')
    follows = _mob(a, "kVindicator", f'summon vindicator {x + 2} {y} {z + 4} {{OnGround:1b,Patrolling:1b,Tags:["follows"]}}')
    _mob(a, "kVindicator", f'summon vindicator {x - 22} {y} {z} {{OnGround:1b,Patrolling:1b,patrol_target:{way},Tags:["alone"]}}')
    assert _no_tag(a, "@e[tag=follows,limit=1]", "patrol_target")
    step_game(a, 6)
    assert "LongDistancePatrolGoal" in _running(a, lead), _running(a, lead)
    # Vec3.yRot, of the 38 blocks it is short of the middle of that block: x' = x cos + z sin, z' = z cos - x sin.
    short, turn = -38.0, 90.0
    to_x, to_z = 38.0 + 0.4 * short * math.cos(turn), -0.4 * short * math.sin(turn)
    far = math.hypot(to_x, to_z)
    want = (x + 2 + 10 * to_x / far, z + 10 * to_z / far)
    told = [int(v) for v in _entity_tag(a, "@e[tag=follows,limit=1]", "patrol_target").strip("[]I; ").split(",")]
    assert told[1] == ground and abs(told[0] + 0.5 - want[0]) < 1.1 and abs(told[2] + 0.5 - want[1]) < 1.1, (told, want)
    assert [_entity_tag(a, f"@e[tag={tag},limit=1]", "Patrolling") for tag in ("lead", "follows", "alone")] == ["1b", "1b", "0b"]
    # At 0.35 * 0.595 and * 0.7: nine hundredths of a block a tick and thirteen.
    run_command(a, "tick rate 1000")
    step_game(a, 100)
    assert min(lead.pos[0], follows.pos[0]) > x + 2 + 5.0, (lead.pos, follows.pos)

    run_command(a, "kill @e[type=vindicator]")
    step_game(a, 21)
    _mob(a, "kVindicator", f'summon vindicator {x + 2} {y} {z} {{Patrolling:1b,PatrolLeader:1b,patrol_target:[I;{int(x) + 5},{ground},{int(z)}],'
                           f'{NO_SPEED},Tags:["lead"]}}')
    _mob(a, "kVindicator", f"summon vindicator {x + 2} {y} {z + 4} {{Patrolling:1b,{NO_SPEED}}}")
    step_game(a, 6)
    drawn = [int(v) for v in _entity_tag(a, "@e[tag=lead,limit=1]", "patrol_target").strip("[]I; ").split(",")]
    assert drawn != [int(x) + 5, ground, int(z)] and drawn[1] == ground, drawn
    assert -500 <= drawn[0] - (int(x) + 2) < 500 and -500 <= drawn[2] - int(z) < 500, drawn


@test()
def test_raids_a_patrol_stands_before_it_goes_for_somebody(srv):
    """Raider$HoldGroundAttackGoal: one that patrols and has seen somebody tells the raiders within eight blocks of it whom, and stands -
    its arms crossed - until that one is within ten blocks. Those it told go at once."""
    a = monster_start(srv)
    x, y, z = SPAWN
    FLAGS, AGGRESSIVE = mc.MOB_DATA["kMobFlags"], 4
    # It sees twelve blocks far; the other is further off than that.
    first = _mob(a, "kVindicator", f"summon vindicator {x + 11.5} {y} {z} {{Patrolling:1b,{NO_SPEED}}}")
    told = _mob(a, "kVindicator", f"summon vindicator {x + 17} {y} {z} {{{NO_SPEED}}}")
    run_command(a, "tick rate 1000")
    step_game(a, 40)
    assert not {"HoldGroundAttackGoal", "MeleeAttackGoal"} & set(_running(a, first) + _running(a, told)), "of who has everything it wants nothing"
    change_mode(a, "gamemode survival")
    # (one look in five, every other tick: none of 80 finds her once in fifty million)
    assert _until(a, lambda: "HoldGroundAttackGoal" in _running(a, first), 160), _running(a, first)
    assert _until(a, lambda: "MeleeAttackGoal" in _running(a, told), 40), _running(a, told)
    assert told.data[FLAGS][1] & AGGRESSIVE, told.data
    run_command(a, f"attribute {_by_uuid(first)} minecraft:movement_speed base set 0.35")
    stood = first.pos
    for _ in range(10):
        step_game(a, 4)
        assert "HoldGroundAttackGoal" in _running(a, first) and "MeleeAttackGoal" not in _running(a, first), _running(a, first)
    assert math.dist(first.pos, stood) < 0.01 and not first.data.get(FLAGS, (0, 0))[1] & AGGRESSIVE, (stood, first.pos, first.data)

    had = a.health
    run_command(a, f"tp @s {x + 3} {y} {z}")
    # Its attack asks once in twenty ticks; then six and a half blocks at over a quarter of a block a tick.
    assert _until(a, lambda: a.health < had, 120), (first.pos, _running(a, first))
    # (Five: one that a tag makes has no axe.)
    assert a.health == had - 5.0 and first.data[FLAGS][1] & AGGRESSIVE, (a.health, first.data)
    change_mode(a, "gamemode creative")


@test()
def test_raids_a_bell_shows_who_comes(srv):
    """BellBlockEntity: a bell that is rung looks who is within 48 blocks of it. Five ticks later it hums, if a raider - of #raiders, whether it
    thinks or not - is within 32, and forty ticks after that all of them it knows of glow, for three seconds; what is no raider does not.
    With none within 32 it is a bell. It looks again only when more than sixty ticks have passed since it last did."""
    a = srv.client()
    join(a, "Alice", view=4)        # (whom she sees is no further than her view)
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
    BELL, SOUTH = (8, -60, 10), 3
    HUMS = mc.SOUND["kBlockBellResonate"]
    setblock(a, BELL, "bell[attachment=floor,facing=north]")
    cow = _mob(a, "kCow", "summon cow 12.5 -60 14.5 {NoAI:1b}")
    near = _mob(a, "kVindicator", "summon vindicator 32.5 -60 10.5 {NoAI:1b}")
    far = _mob(a, "kPillager", "summon pillager -21.5 -60 36.5 {NoAI:1b}")      # (39.7 blocks)
    seq = [7100]

    def ring() -> None:
        seq[0] += 1
        click(a, BELL, SOUTH, seq=seq[0], cursor=(0.5, 0.5, 1.0))
        collect(a)

    def hummed(since: int) -> int:
        return [s[0] for s in a.sounds[since:]].count(HUMS)

    def glow() -> list:
        return [bool(e.data.get(D_FLAGS, (BYTE, 0))[1] & 0x40) for e in (cow, near, far)]

    mark = len(a.sounds)
    ring()
    step_game(a, 4)         # (the ring is an event of the first of them)
    assert hummed(mark) == 0
    step_game(a, 1)
    assert hummed(mark) == 1, a.sounds[mark:]
    step_game(a, 39)
    assert glow() == [False, False, False], glow()
    step_game(a, 1)
    assert glow() == [False, True, True], glow()
    step_game(a, 59)
    assert glow() == [False, True, True], glow()
    step_game(a, 1)
    assert glow() == [False, False, False], glow()
    assert hummed(mark) == 1

    run_command(a, "kill @e[type=vindicator]")
    step_game(a, 1)
    mark = len(a.sounds)
    ring()
    step_game(a, 50)
    assert hummed(mark) == 0 and glow()[2] is False
    _mob(a, "kVindicator", "summon vindicator 32.5 -60 10.5 {NoAI:1b}")
    ring()
    step_game(a, 6)
    assert hummed(mark) == 0        # (fifty ticks after it looked: whom it knows of is whom it knew of)
    step_game(a, 6)
    ring()                          # (sixty-two)
    step_game(a, 5)
    assert hummed(mark) == 1


@test()
def test_raids_each_bell_knows_whom_it_found(srv):
    """BellBlockEntity.nearbyEntities is each bell's own: of three that are rung ten ticks apart the first may look about it again while the others
    still know of whom they found, which is nobody; and one that is broken and set again is another, that has not looked yet."""
    a = srv.client()
    join(a, "Alice", view=4)
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    run_command(a, "tick freeze")
    BELLS = [(6, -60, 10), (8, -60, 10), (10, -60, 10)]
    BELL, SOUTH = "bell[attachment=floor,facing=north]", 3
    for at in BELLS:
        setblock(a, at, BELL)
    seq = [7200]

    def ring(which: int, ticks: int) -> None:
        """...and so many ticks, in the first of which it looks."""
        seq[0] += 1
        click(a, BELLS[which], SOUTH, seq=seq[0], cursor=(0.5, 0.5, 1.0))
        collect(a)
        step_game(a, ticks)

    def hum() -> list:
        """Which of them have hummed so far."""
        return [BELLS.index(tuple(math.floor(v) for v in at)) for sound, _, at, *_ in a.sounds if sound == mc.SOUND["kBlockBellResonate"]]

    ring(0, 10)         # (it looks in tick 1)
    ring(1, 10)         # (11)
    ring(2, 42)         # (21; in tick 62 the first is through)
    _mob(a, "kVindicator", "summon vindicator 20.5 -60 10.5 {NoAI:1b}")
    ring(2, 5)          # (63: until 81 it knows of nobody)
    ring(1, 5)          # (68: until 71)
    assert hum() == [], hum()
    ring(1, 5)          # (73)
    assert hum() == [1], hum()
    setblock(a, BELLS[2], "air")
    setblock(a, BELLS[2], BELL)
    ring(2, 5)          # (78)
    assert hum() == [1, 2], hum()
    ring(0, 5)
    assert hum() == [1, 2, 0], hum()


@_raid_manager
def _patrol_world():
    """A world with one village, each start of which has one go at a patrol, in a tick that is known: the count to the next one
    (PatrolSpawner.nextTick) is not kept, so it is over as a server begins - and it waits for the rule spawn_patrols, which is, and is off."""
    with _raid_village(spawn_mobs="true", advance_time="false") as v:
        a = wet_start(v.srv)
        _patrols_may_come(a, False)
        v.stop()
        yield v


def _patrols_may_come(a: Client, may: bool) -> None:
    said = run_command(a, f"gamerule minecraft:spawn_patrols {str(may).lower()}")["said"]
    assert said == [tr("commands.gamerule.set", "spawn_patrols", str(may).lower())], said


def _patrol_is_due(v: RaidVillage, x: float) -> Client:
    """Starts it: an operator at `x` with all her chunks about her - a place whose chunks within ten blocks are not there is none -, by day, when
    the clock's first five days are just over."""
    v.start()
    a = v.srv.client()
    join(a, "Alice", view=5)
    a.send("player_loaded")
    settle(a)
    make_op(v.srv, a, "Alice")
    for line in ("tick freeze", "difficulty normal", "time set 120000", f"tp @s {x} -60 8.5"):
        run_command(a, line)
    a.sync_chunks(5, (int(x) >> 4, 0))
    return a


def _patrol_is_thought_of(a: Client) -> int:
    """The tick in which one comes, or none: how many pillagers there are. (And the next start waits again.)"""
    _patrols_may_come(a, True)
    step_game(a, 1)
    _patrols_may_come(a, False)
    return _many(a, "pillager", "{}")


@test()
def test_raids_a_patrol_comes_over_the_land():
    """PatrolSpawner: every ten or eleven minutes, by day, from the clock's fifth day on, one time in five, as many pillagers as the place is
    hard and one - three of them here - come 24 to 47 blocks off somebody on either axis, the first with the banner; all of them patrol. Three
    sections from a village's is far enough. While the rule says no it does not count. (Sixty goes, of which none is one once in seven hundred
    thousand.)"""
    x = RAID_BED[0] + 48
    with _patrol_world() as v:
        for _ in range(60):
            a = _patrol_is_due(v, x + 0.5)
            step_game(a, 3)
            assert _many(a, "pillager", "{}") == 0
            if came := _patrol_is_thought_of(a):
                break
            v.stop()
        assert came == 3, came
        assert _many(a, "pillager", '{PatrolLeader:1b,Patrolling:1b,equipment:{head:{id:"minecraft:white_banner"}}}') == 1
        assert _many(a, "pillager", "{PatrolLeader:0b,Patrolling:1b}") == 2
        # (Each comes up to four blocks from the last on either axis; in the tick it comes in it may take a step.)
        first, *others = [e.spawned[0] for _, e in sorted(of_type(a, "kPillager").items())]
        assert all(23 <= abs(off) <= 48 for off in (first[0] - x, first[2] - 8)), first
        assert all(abs(at[axis] - first[axis]) <= 9 for at in others for axis in (0, 2)), (first, others)


@test(slow=True)
def test_raids_where_no_patrol_comes():
    """...and none comes by night, in the clock's first five days, to a spectator, in peace, where a village is two sections off, where it is lit,
    or on the mushrooms' fields. (Eight goes of each: were it not for its reason one of them would be a patrol, five times in six.)"""
    LAMPS = "fill 552 -58 -40 648 -58 56 light"
    far, near = RAID_BED[0] + 48.5, RAID_BED[0] + 32.5
    fields = RaidVillage(flat_world_of("mushroom_fields"), {"spawn_mobs": "true", "advance_time": "false"})
    try:
        fields.start()
        _patrols_may_come(wet_start(fields.srv), False)
        fields.stop()
        with _patrol_world() as v:
            for world, x, line in ((v, far, "time set 138000"), (v, far, "time set 119999"), (v, far, "difficulty peaceful"), (v, near, None),
                                   (v, 600.5, LAMPS), (v, far, "gamemode spectator"), (fields, far, None)):
                for go in range(8):
                    a = _patrol_is_due(world, x)
                    if line == LAMPS:       # (which are still there the next time - and she is a spectator still)
                        assert go or run_command(a, line)["said"][0]["translate"] == "commands.fill.success"
                    elif line == "gamemode spectator":
                        go or change_mode(a, line)
                    elif line:
                        run_command(a, line)
                    assert _patrol_is_thought_of(a) == 0, (x, line)
                    world.stop()
    finally:
        if fields.srv:
            fields.srv.stop()
        shutil.rmtree(fields.world, ignore_errors=True)
