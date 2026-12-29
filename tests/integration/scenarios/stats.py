# SPDX-License-Identifier: GPL-3.0-or-later
# Statistics (src/server/records/stats.*, docs/conventions/records.md, "Statistics"): what a player's own ways and ticks are counted
# as, what its client is told when it asks, and what stays of them - over a restart, a death, a portal. What a player does to a
# block, an item, a mob is counted where that is done: the scenarios of those.

_STATS_TIMES = {"play_time", "total_world_time", "time_since_death", "time_since_rest"}     # what every tick of a player's counts


def _stats_asked(c: Client) -> dict:
    """What the client is told as it asks: of the statistics that are of nothing in particular, by their names alone."""
    return {name.split(":")[1]: n for name, n in c.ask_stats().items() if name.startswith("custom/")}


def _stats_ways(c: Client) -> dict:
    """...and of those the ways (in hundredths of a block) and the jumps."""
    return {name: n for name, n in _stats_asked(c).items() if name.endswith("_one_cm") or name == "jump"}


def _stats_placed(c: Client) -> dict:
    """The next player_position, and it is not answered yet: _stats_answers."""
    while True:
        name, r = c.recv()
        if name == "player_position":
            tp = {"id": r.varint(), "pos": (r.f64(), r.f64(), r.f64()), "delta": (r.f64(), r.f64(), r.f64()), "rot": (r.f32(), r.f32()),
                  "relative": r.i32()}
            r.done()
            return tp
        if name == "keep_alive":
            c.send("keep_alive", r.take(8))
            continue
        assert name in ("block_update", "section_blocks_update", "block_changed_ack", "light_update"), f"unexpected {name}"


def _stats_answers(c: Client, tp: dict, x: float, y: float, z: float) -> None:
    """...answered as a client would that is there by now."""
    c.send("accept_teleportation", varint(tp["id"]) + struct.pack(">dddff", x, y, z, 0.0, 0.0))


def _stats_goes_on(c: Client, line: str, x: float, y: float, z: float) -> dict:
    """The ways and jumps of who is put somewhere by an offset, and is at that place by the time it hears of it."""
    c.send("chat_command", mc.mc_str("tp @s " + line))
    _stats_answers(c, _stats_placed(c), x, y, z)
    collect(c)
    return _stats_ways(c)


def _stats_tired(c: Client) -> float:
    return float(said_one(c, "data get entity @s foodExhaustionLevel")["with"][1]["extra"][0]["text"])


def _stats_put(c: Client, x: float, y: float, z: float) -> None:
    """Sent there by a command, which is no way: and what its body had left of a jump is over."""
    assert len(run_command(c, f"tp @s {x} {y} {z}", ticks=12)["teleports"]) == 1


@test(gamemode="survival")
def stats_a_way_is_counted_by_what_it_goes_through(srv: Server):
    """ServerPlayer.checkMovementStatistics, jumpFromGround, Player.causeFallDamage, in a game that stands still: a way on the ground
    is walked, sprinted or crouched, by hundredths of a block, each move rounded by itself; one in the air is flown if it is more than a
    quarter of a block; a jump is one off the ground; a fall counts from two blocks on, and not of a creative player. In water, over
    the eyes or not, and swimming a way counts as that whatever is under the feet - from the tick on that finds her in it (Entity.baseTick
    alone looks: the move that ends in it is one over land). On a ladder only the
    height counts that is won, and a way on the ground that ends there not at all. On wings every way counts, one of nothing too.
    What a way through water costs is a hundredth of a point a block."""
    a = wet_start(srv)
    me, y = varint(a.entity_id), SPAWN[1]
    sprint = lambda on: a.send("player_command", me + varint(1 if on else 2) + varint(0))       # noqa: E731
    first = _stats_asked(a)
    assert set(first) == _STATS_TIMES and first["play_time"] == first["total_world_time"] > 0, first

    # ---- on the ground
    a.go(11.5, y, 8.5)
    assert _stats_ways(a) == {"walk_one_cm": 300}
    a.go(8.5, y, 12.5)
    assert _stats_ways(a) == {"walk_one_cm": 800}
    a.go(8.504, y, 12.5)
    assert _stats_ways(a) == {}, "two fifths of a hundredth are none"
    a.go(8.51, y, 12.5)
    assert _stats_ways(a) == {"walk_one_cm": 801}, "...and three fifths are one"
    sprint(True)
    a.go(8.51, y, 10.5)
    assert _stats_ways(a) == {"sprint_one_cm": 200}
    sprint(False)
    a.send("player_input", bytes([INPUT_SHIFT]))
    collect(a)                                  # (its pose follows with its tick)
    a.go(8.51, y, 11.5)
    crouched = _stats_asked(a)
    assert crouched["crouch_one_cm"] == 100 and "walk_one_cm" not in crouched and crouched["sneak_time"] >= 2, crouched
    a.send("player_input", bytes([0]))
    collect(a)
    assert _stats_asked(a)["sneak_time"] >= crouched["sneak_time"]
    collect(a)
    assert "sneak_time" not in _stats_asked(a), "the key is let go of"

    # ---- up, and down again
    a.go(8.51, y + 1, 11.5, False)
    assert _stats_ways(a) == {"jump": 1}
    a.go(9.01, y + 1, 11.5, False)
    assert _stats_ways(a) == {"fly_one_cm": 50}
    a.go(9.26, y + 1, 11.5, False)
    assert _stats_ways(a) == {}, "a quarter of a block is not flown"
    a.go(9.26, y, 11.5)
    assert _stats_ways(a) == {}, "a fall of one block is none, and a way straight down is not walked"
    collect(a, ticks=12)                        # (the server's own body of her has yet to come down)
    a.go(9.26, y + 5, 11.5, False)
    a.go(9.26, y, 11.5)
    assert _stats_ways(a) == {"jump": 2, "fall_one_cm": 500}
    collect(a, ticks=12)
    assert a.health == 18.0, a.health

    # ---- a ladder: three stones high, and one more
    run_command(a, "fill 12 -60 8 12 -57 8 stone")
    run_command(a, "fill 11 -60 8 11 -57 8 ladder[facing=west]")
    a.go(11.5, y, 8.5)
    assert _stats_ways(a) == {}, "on to a ladder nobody walks"
    a.go(11.5, y + 1.5, 8.5, False)
    assert _stats_ways(a) == {"jump": 3, "climb_one_cm": 150}
    a.go(11.5, y + 2.004, 8.5, False)
    a.go(11.5, y + 2.51, 8.5, False)
    assert _stats_ways(a) == {"climb_one_cm": 150 + 50 + 51}
    a.go(11.5, y + 2.0, 8.5, False)
    assert _stats_ways(a) == {}, "down is not climbed"

    # ---- water, as deep as her knees; then over her head
    run_command(a, "fill 2 -60 1 6 -60 3 water")
    run_command(a, "fill 2 -60 5 6 -58 7 water")
    _stats_put(a, 7.5, y, 2.5)
    assert _stats_ways(a) == {}, "a command takes nobody anywhere on foot"
    before = _stats_tired(a)
    a.go(5.5, y, 2.5)
    assert _stats_ways(a) == {"walk_one_cm": 1001}, "the way into it is one over land"
    assert _stats_tired(a) == before
    collect(a)
    a.go(3.5, y + 0.25, 2.5)
    assert _stats_ways(a) == {"walk_on_water_one_cm": 200}, "its height is not asked"
    after = _stats_tired(a)
    assert abs(after - before - 0.02) < 1e-5, (before, after)
    # (Who is put four blocks on by a command and has gone half a block meanwhile, into the water that is there.)
    _stats_put(a, 7.5, y, -1.5)
    before = _stats_tired(a)
    assert _stats_goes_on(a, "~ ~ ~4", 7.0, y, 2.5) == {"fly_one_cm": 100}, "no tick has found her in it yet: a way in an answer is one in the air"
    assert _stats_tired(a) == before
    _stats_put(a, 7.5, y, 6.5)
    a.go(5.5, y, 6.5)
    assert _stats_ways(a) == {"walk_one_cm": 1201}
    collect(a)
    a.go(4.5, y + 0.75, 6.5)
    assert _stats_ways(a) == {"walk_under_water_one_cm": 125}, "...and here its height is"
    sprint(True)
    collect(a, ticks=5)                         # (she swims from the tick after next on)
    a.go(3.5, y + 0.75, 6.5)
    assert _stats_ways(a) == {"swim_one_cm": 100}
    sprint(False)
    _stats_put(a, 8.5, y, 12.5)

    # ---- a way that is in the answer to a teleport is one in the air: none is walked; a jump, a ladder, a fall count as ever
    assert _stats_goes_on(a, "~ ~ ~-1", 9.0, y, 11.5) == {"fly_one_cm": 150}
    _stats_put(a, 8.5, y, 12.5)
    before = _stats_tired(a)
    assert _stats_goes_on(a, "~ ~ ~-1", 8.5, y + 0.5, 11.5) == {"jump": 4}, "who was put on the ground, and is over it"
    after = _stats_tired(a)
    assert abs(after - before - 0.05) < 1e-5, (before, after)
    _stats_put(a, 11.5, y, 8.5)
    assert _stats_goes_on(a, "~ ~ ~", 11.5, y + 1.5, 8.5) == {"jump": 5, "climb_one_cm": 251 + 150}
    _stats_put(a, 8.5, y, 12.5)
    assert _stats_goes_on(a, "~ ~8 ~", 8.5, y + 5.0, 12.5) == {}
    a.go(8.5, y, 12.5)
    assert _stats_ways(a) == {"fall_one_cm": 500 + 800}, "three of the eight blocks are in the answer"
    collect(a, ticks=12)

    # ---- wings
    assert _stats_ways(a) == {}
    said_one(a, "item replace entity @s armor.chest with elytra")
    _stats_put(a, 8.5, y + 20, 8.5)
    a.send("player_command", me + varint(6) + varint(0))
    a.go(11.5, y + 16, 8.5, False)
    assert _stats_ways(a) == {"aviate_one_cm": 500}
    a.go(11.501, y + 16, 8.5, False)
    assert _stats_ways(a) == {"aviate_one_cm": 500}, "a way of nothing is awarded all the same, and told"
    _stats_put(a, 8.5, y, 12.5)
    a.go(8.5, y, 12.5)                          # (on the ground: the wings are shut)

    # ---- and in creative mode
    change_mode(a, "gamemode creative")
    collect(a, ticks=12)
    _stats_ways(a)
    a.go(8.5, y + 5, 12.5, False)
    a.go(8.5, y, 12.5)
    assert _stats_ways(a) == {"jump": 6}, "who may fly has not fallen"

    # ---- who only watches is in the water it goes through all the same, once it has been in it for a tick
    change_mode(a, "gamemode spectator")
    _stats_put(a, 7.5, y, 2.5)
    _stats_ways(a)
    a.go(5.5, y, 2.5, False)
    ways = _stats_ways(a)
    assert ways == {"fly_one_cm": 350}, ways
    collect(a)
    a.go(4.5, y, 2.5, False)
    assert _stats_ways(a) == {"walk_on_water_one_cm": 300}
    _stats_put(a, 7.5, y, 6.5)
    a.go(5.5, y, 6.5, False)
    assert _stats_ways(a) == {"fly_one_cm": 550}
    collect(a)
    a.go(4.5, y, 6.5, False)
    assert _stats_ways(a) == {"walk_under_water_one_cm": 225}


@test()
def stats_are_told_to_who_asks(srv: Server):
    """ServerStatsCounter.sendStats: nothing is told unasked; whoever asks is told all it has, and the next time what was set since -
    a second question in one tick is answered with nothing. The four times go up together, a tick at a time."""
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    y = SPAWN[1]
    a.go(11.5, y, 8.5)
    a.go(11.5, y + 1, 8.5, False)
    settle(a, ticks=12)
    assert a.stat_packets == [], a.stat_packets

    first = _stats_asked(a)
    assert set(first) == _STATS_TIMES | {"walk_one_cm", "jump"} and (first["walk_one_cm"], first["jump"]) == (300, 1), first
    assert len({first[time] for time in _STATS_TIMES}) == 1 and first["play_time"] >= 12, first
    a.go(11.5, y, 8.5)
    a.go(9.5, y, 8.5)
    second = _stats_asked(a)
    assert set(second) - _STATS_TIMES == {"walk_one_cm"} and second["walk_one_cm"] == 500, second

    a.ticks(10)
    third = _stats_asked(a)
    assert set(third) == _STATS_TIMES, third
    assert len({third[time] for time in _STATS_TIMES}) == 1 and third["play_time"] - second.get("play_time", first["play_time"]) >= 9, \
        (second, third)
    a.ticks(2)
    before = len(a.stat_packets)
    a.send_together(("client_command", varint(1)), ("client_command", varint(1)))
    a.wait("award_stats"), a.wait("award_stats")
    assert len(a.stat_packets) == before + 2 and a.stat_packets[-2] and a.stat_packets[-1] == {}, a.stat_packets[before:]


@test(gamemode="survival")
def stats_of_a_sleep_and_a_death(srv: Server):
    """Stats.TIME_SINCE_REST, TIME_SINCE_DEATH: nought as one lies down, and not counted while one sleeps; nought at a death, from which
    the one goes on at once and the other when its player is back. Nothing else is less for it, and what is played counts throughout."""
    a = wet_start(srv)
    b = srv.client()                            # (awake: no night is slept through)
    join(b, "Bob")
    collect(a)
    x, y, z = (math.floor(v) for v in SPAWN)
    a.go(11.5, y, 8.5)
    a.go(8.5, y, 8.5)
    run_command(a, "time set midnight")
    run_command(a, f"setblock {x} {y} {z + 2} red_bed[facing=south]")
    run_command(a, f"setblock {x} {y} {z + 3} red_bed[facing=south,part=head]")
    awake = _stats_asked(a)
    assert awake["time_since_rest"] == awake["play_time"] > 0 and awake["walk_one_cm"] == 600, awake
    click(a, (x, y, z + 2), 1, seq=1, cursor=(0.5, 0.5, 0.5))
    collect(a, ticks=5, teleports=[])           # (she is put on the bed)
    assert a.own_data[D_POSE] == (POSE_T, mc.POSE["kSleeping"]), a.own_data
    asleep = _stats_asked(a)
    assert asleep["time_since_rest"] == 0 and asleep["time_since_death"] == asleep["play_time"] > awake["play_time"], asleep
    collect(a)
    asleep = _stats_asked(a)
    assert "time_since_rest" not in asleep and "play_time" in asleep, asleep
    a.send("player_command", varint(a.entity_id) + varint(0) + varint(0))       # STOP_SLEEPING
    collect(a, ticks=5, teleports=[])
    up = _stats_asked(a)
    assert 0 < up["time_since_rest"] < up["play_time"] - asleep["play_time"] + 1, (asleep, up)

    run_command(a, "kill @s")
    assert a.death_message is not None
    dead = _stats_asked(a)
    assert dead["time_since_death"] == 0 and 0 < dead["time_since_rest"] <= dead["play_time"] - up["play_time"], (up, dead)
    collect(a, ticks=4)
    still = _stats_asked(a)
    assert "time_since_death" not in still and "walk_one_cm" not in still, still
    assert still["play_time"] - dead["play_time"] == still["time_since_rest"] - dead["time_since_rest"] > 0, (dead, still)
    come_back(a)
    a.send("player_loaded")
    collect(a, ticks=4)
    back = _stats_asked(a)
    assert 0 < back["time_since_death"] < back["time_since_rest"], back
    x, y, z = a.feet                            # (beside the bed: away from it)
    a.go(x + (1.0 if x > 8.5 else -1.0), y, z)
    assert _stats_ways(a) == {"walk_one_cm": 700}, "what was walked before is no life's"


@test(gamemode="survival")
def stats_who_sleeps_goes_nowhere(srv: Server):
    """ServerGamePacketListenerImpl.handleAcceptTeleportPacket, handlePlayerPositionChange: "if (player.isSleeping()) { if (movedDist > 1.0)
    teleport(player's place, ...); return; }", for the answer to being put on the bed as for every move. A client that answers from nine
    blocks off is put on the bed once more; one from half a block off is told nothing. It stays on the bed, for everybody, asleep, and
    has gone no way."""
    a = wet_start(srv)
    b = srv.client()                            # (awake: no night is slept through)
    join(b, "Bob")
    collect(a)
    x, y, z = (math.floor(v) for v in SPAWN)
    run_command(a, "time set midnight")
    run_command(a, f"setblock {x} {y} {z + 2} red_bed[facing=south]")
    run_command(a, f"setblock {x} {y} {z + 3} red_bed[facing=south,part=head]")
    collect(b)
    _stats_ways(a)
    bed = (x + 0.5, y + 0.5625 + 0.125, z + 3.5)

    def lies() -> None:
        collect(b)
        seen = b.entities[a.entity_id]
        assert seen.data[D_POSE] == (POSE_T, mc.POSE["kSleeping"]) and math.dist(seen.pos, bed) < 1e-3, (seen.data, seen.pos)
        assert tuple(float(_entity_tag(a, "@s", f"Pos[{i}]").rstrip("d")) for i in range(3)) == bed

    click(a, (x, y, z + 2), 1, seq=1, cursor=(0.5, 0.5, 0.5))
    laid = _stats_placed(a)
    assert laid["pos"] == bed, laid
    collect(a, ticks=2)                         # (her tick begins on the bed)
    _stats_answers(a, laid, bed[0] + 9.0, bed[1], bed[2])
    again = _stats_placed(a)
    assert again["pos"] == bed and again["relative"] == 0 and again["id"] != laid["id"], (laid, again)
    lies()
    _stats_answers(a, again, bed[0] + 0.5, bed[1], bed[2])
    collect(a)                                  # (which takes no teleport)
    lies()
    a.go(bed[0] + 0.5, bed[1], bed[2])          # (a move, as it was)
    collect(a)
    lies()
    assert _stats_ways(a) == {}


@test()
def stats_of_a_ride_are_of_what_is_ridden(srv: Server):
    """ServerPlayer.checkRidingStatistics: who is carried has walked nowhere - the way is one in a boat, or on a pig, by where the
    rider itself was and is as what it sits on has had its tick -, and one that stands still counts for nothing. What falls falls with
    its rider (Entity.propagateFallToPassengers): that is a fall of the rider's too, if it is one that may not fly."""
    a = wet_start(srv)
    x, y, z = SPAWN
    a.go(9.5, y, 8.5)
    assert _stats_ways(a) == {"walk_one_cm": 100}

    def rides(what: str, z: float) -> None:
        run_command(a, f"ride @s mount @e[type={what},limit=1]")
        assert a.rides() is not None
        assert _stats_ways(a) == {}, "to be put on it is no way"
        for px, pz in ((x + 4, z), (x + 4, z + 1.5)):
            a.send("move_vehicle", mc.move_vehicle(px, y, pz, -90.0, 0.0, True))
            collect(a)
        assert a.vehicle_moves == [], a.vehicle_moves

    run_command(a, f"summon oak_boat {x + 2} {y} {z} {{Rotation:[-90f,0f]}}")
    rides("oak_boat", z)
    assert _stats_ways(a) == {"boat_one_cm": 200 + 150}
    _gets_off(a)
    assert _stats_ways(a) == {}
    pig = _mob(a, "kPig", f'summon pig {x + 2} {y} {z - 4} {{{STILL},Rotation:[-90f,0f],equipment:{{saddle:{{id:"minecraft:saddle",count:1}}}}}}')
    give(a, 36, I["kCarrotOnAStick"])
    hold(a, 0)
    collect(a)
    rides("pig", z - 4)
    assert a.rides() == pig.id and _stats_ways(a) == {"pig_one_cm": 200 + 150}

    def leaps() -> None:
        """Five blocks up and down again, each in a tick of its own."""
        for py, ground in ((y + 5.0, False), (y, True)):
            a.send("move_vehicle", mc.move_vehicle(x + 4, py, z - 4 + 1.5, -90.0, 0.0, ground))
            collect(a)
        assert a.vehicle_moves == [] and a.rides() == pig.id, a.vehicle_moves

    leaps()
    assert _stats_ways(a) == {"pig_one_cm": 350 + 1000}
    change_mode(a, "gamemode survival")
    leaps()
    assert _stats_ways(a) == {"pig_one_cm": 350 + 2000, "fall_one_cm": 500} and a.health == 18.0, a.health


@test()
def stats_go_along_to_another_dimension(srv: Server):
    """A player's statistics are the player's, in whichever dimension it is: what it walks in the nether is added to what it walked before,
    what its client was told before it left is not news there, and what it was not told is."""
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    y = SPAWN[1]
    a.go(11.5, y, 8.5)
    before = _stats_asked(a)
    assert before["walk_one_cm"] == 300, before
    a.go(11.5, y + 1, 8.5, False)
    cross_over(a, "execute in minecraft:the_nether run tp @s 8.5 70 8.5")
    a.send("player_loaded")
    run_command(a, "fill 7 69 7 9 73 12 air")   # (whatever a nether has there: nothing is in her way)
    there = _stats_asked(a)
    assert set(there) == _STATS_TIMES | {"jump"} and there["jump"] == 1, there
    assert there["play_time"] > before["play_time"] and len({there[time] for time in _STATS_TIMES}) == 1, (before, there)
    a.go(8.5, 70.0, 10.5)
    assert _stats_ways(a) == {"walk_one_cm": 500}
    cross_over(a, "execute in minecraft:overworld run tp @s {} {} {}".format(*SPAWN))
    a.send("player_loaded")
    collect(a)
    assert _stats_ways(a) == {}


def _stats_kept(path: str) -> tuple[bytes, int, int, dict]:
    """A player's file, by server/save/player_data.hpp and stats.hpp: its bytes; where the number of ticks since it slept stands, with
    which a file of version 17 ends; where its statistics begin, behind how many bytes they are; and what they say, by the names the test
    client has for them. (What stands ahead of all that is of any length: the place is the one where both agree on that number.)"""
    with open(path, "rb") as f:
        kept = f.read()
    assert kept[0] == PLAYER_VERSION, kept[0]
    found = []
    for at in range(1, len(kept) - 5):
        r = mc.Reader(kept)
        r.i = at
        try:
            awake, size = r.i32(), r.varint()
            begins, end = r.i, r.i + size
            assert end <= len(kept) and r.u8() == 2 and r.take(2) == PLAYER_DATA_VERSION
            said = {}
            for kind, names in mc.STAT_TYPES:
                which = 0
                for _ in range(r.varint()):
                    which += r.varint()
                    said[f"{kind}/{names[which]}"] = r.svarint()
                    which += 1
            assert r.i == end and said["custom/minecraft:time_since_rest"] == awake
        except (AssertionError, LookupError, struct.error):     # (a number of five bytes that is none of an int's)
            continue
        found.append((kept, at, begins, said))
    assert len(found) == 1, (path, [(at, begins) for _, at, begins, _ in found])
    return found[0]


@test()
def stats_are_kept():
    """ServerStatsCounter.save, load, markAllDirty: who comes back has what it had - and was counted to leave, PlayerList.remove, before
    that was written - and is told all of it, whatever it was told before. The file of a server from before the statistics says how long
    its player has been awake, and that goes on; one whose statistics cannot be read begins them anew, but for that, and is where it was."""
    world = tempfile.mkdtemp(prefix="world-stats-")
    path = os.path.join(world, "playerstate", player_file("Alice"))
    srv = None

    def begins() -> tuple[Client, dict]:
        a = srv.client()
        j = join(a, "Alice")
        a.send("player_loaded")
        settle(a)
        return a, j

    def leaves(a: Client) -> None:
        since = len(srv.read_log())
        a.close()
        srv.wait_log("Alice left the game", since=since)

    def stops() -> str:
        nonlocal srv
        assert srv.stop() == 0, srv.read_log()
        log = srv.read_log()
        os.unlink(srv.log.name)
        srv = None
        return log

    try:
        srv = Server(EXE, world=world)
        a, _ = begins()
        a.go(11.5, SPAWN[1], 8.5)
        first = _stats_asked(a)
        assert first["walk_one_cm"] == 300 and "leave_game" not in first, first
        leaves(a)
        a, _ = begins()
        again = _stats_asked(a)
        assert (again["walk_one_cm"], again["leave_game"]) == (300, 1) and again["play_time"] > first["play_time"], (first, again)
        stops()                                 # (which puts her out)

        kept, at, _, said = _stats_kept(path)
        assert (said["custom/minecraft:walk_one_cm"], said["custom/minecraft:leave_game"]) == (300, 2), said
        srv = Server(EXE, world=world)
        a, _ = begins()
        third = _stats_asked(a)
        assert (third["walk_one_cm"], third["leave_game"]) == (300, 2) and third["play_time"] > again["play_time"], (again, third)
        leaves(a)
        stops()

        # A file of version 17: it ends with the number.
        with open(path, "wb") as f:
            f.write(b"\x11" + kept[1:2] + kept[4:at] + struct.pack(">i", 50000))     # (nor did it say a data version)
        srv = Server(EXE, world=world)
        a, j = begins()
        old = _stats_asked(a)
        assert set(old) == _STATS_TIMES and 50000 < old["time_since_rest"] == 50000 + old["play_time"], old
        assert j["teleport"]["pos"] == (11.5, SPAWN[1], 8.5), j["teleport"]
        leaves(a)
        stops()

        # A version of the statistics that is to come.
        kept, _, version, said = _stats_kept(path)
        awake = said["custom/minecraft:time_since_rest"]
        with open(path, "wb") as f:
            f.write(kept[:version] + b"\x63" + kept[version + 1:])
        srv = Server(EXE, world=world)
        a, j = begins()
        anew = _stats_asked(a)
        assert set(anew) == _STATS_TIMES and anew["time_since_rest"] == awake + anew["play_time"], (awake, anew)
        assert j["teleport"]["pos"] == (11.5, SPAWN[1], 8.5), j["teleport"]
        leaves(a)
        assert "the statistics of Alice cannot be read" in stops()
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)
