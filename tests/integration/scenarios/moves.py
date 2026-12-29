# SPDX-License-Identifier: GPL-3.0-or-later
# What a client says of its place, and what the server makes of it (docs/conventions/physics.md, "What a client says of its place"):
# moved wrongly, into something, hanging in the air - itself or on what it steers -, and nobody put back who goes by the rules. The
# last by a client that has a body (body.py). What a vanilla server says to the same is compared by tools/vanilla/record_steps/moves.py.
# (Too far in a tick: who_moves_too_quickly_is_put_back in run.py.)
import body as client_body

MOVES_STOPPED = 12.0 - 0.30000001192092896     # where the stone at x = 12 stops who comes from the west


def _moves_start(srv: Server, *names: str) -> tuple:
    """Alice, an operator who is creative, and whoever else, as the world has them; all of them loaded."""
    clients = [srv.client() for _ in range(len(names) + 1)]
    for c, name in zip(clients, ("Alice", *names)):
        j = join(c, name, view=4)               # (who is put anywhere about the spawn has every chunk of it all the time)
        c.sync_chunks(j["view"], j["center"])
        c.send("player_loaded")
        c.put_out = None                        # what it was disconnected with
    for c in clients:
        _moves_back(c, 4)
    srv.console("op Alice")
    srv.console("gamemode creative Alice")
    _moves_typed(srv, *clients)
    return tuple(clients)


def _moves_back(c: Client, ticks: int = 3, answers: bool = True) -> list:
    """Where the server says that this client is, in so many ticks: the teleports, answered as a client does. (Whatever else it is told
    goes to the client's model, or is nothing of these scenarios'.) One that is put out: its reason is in c.put_out."""
    told = []
    for i in range(ticks):
        _moves_asks(c, i)
        told += _moves_hears(c, i, answers)
        if c.put_out is not None:
            break
    return told


def _moves_asks(c: Client, i: int = 0) -> None:
    c.send("ping_request", struct.pack(">q", 0x30E500 + i))


def _moves_hears(c: Client, i: int = 0, answers: bool = True) -> list:
    """...and what it was told until that was answered. (All that it sent before it asked has been read by then, and a tick is over.)"""
    told = []
    while True:
        name, r = c.recv()
        if name == "pong_response":
            if r.i64() == 0x30E500 + i:
                return told
        elif name == "keep_alive":
            c.send("keep_alive", r.take(8))
        elif name == "disconnect":
            c.put_out = r.nbt()
            return told
        elif name == "player_position":
            tp = {"id": r.varint(), "pos": (r.f64(), r.f64(), r.f64()), "delta": (r.f64(), r.f64(), r.f64()),
                  "rot": (r.f32(), r.f32()), "relative": r.i32()}
            r.done()
            told.append(tp)
            if answers:
                accept_teleport(c, tp)


def _moves_time(a: Client) -> int:
    """The level's time, as an operator is told it."""
    mark = len(a.chat)
    a.send("chat_command", mc.mc_str("time query gametime"))
    for _ in range(200):
        _moves_back(a, 1)
        for said in a.said(mark):
            if isinstance(said, dict) and said.get("translate") == "commands.time.query.gametime":
                return int(said["with"][0])
    raise AssertionError("nobody says how late it is")


def _moves_typed(srv: Server, *clients: Client) -> None:
    """All that was typed on the console is done, and what came of it has reached them."""
    srv.typed()
    for c in clients:
        _moves_back(c)


def _moves_sent(srv: Server, c: Client, name: str, x: float, y: float, z: float) -> None:
    """The console puts it there, and it has answered - and says that it stands, if there is ground."""
    srv.console(f"tp {name} {x} {y} {z} 0 0")
    srv.typed()
    told = []
    for _ in range(100):
        told += _moves_back(c, 1)
        if told:
            break
    assert [tp["pos"] for tp in told] == [(x, y, z)], told
    _moves_says(c, (x, y, z))


def _moves_says(c: Client, at: tuple, ground: int = 1, ticks: int = 3) -> list:
    """It says that it is there: the places it is told in return."""
    c.send("move_player_pos", struct.pack(">dddB", *at, ground))
    return [tp["pos"] for tp in _moves_back(c, ticks)]


def _moves_hangs(c: Client, at: tuple, ground: int = 0) -> None:
    """It says that it is there, in the air, and in another tick that it still is: by the first of the two it left what it stood on
    (playerStandsOnSomething), and hangs by the second."""
    for _ in range(2):
        assert _moves_says(c, at, ground) == [], at


def _moves_seen(a: Client, c: Client) -> tuple:
    _moves_back(a, 4)
    return a.entities[c.entity_id].pos


def _moves_near(a: tuple, b: tuple) -> bool:
    return math.dist(a, b) < 1.0e-3


def _moves_blocks(srv: Server, *blocks: tuple) -> None:
    """((x, y, z), the block) of each, from the console."""
    for (x, y, z), block in blocks:
        srv.console(f"setblock {x} {y} {z} minecraft:{block}")
    srv.typed()


@test(gamemode="survival")
def moves_through_a_wall_and_is_put_back(srv: Server):
    """handlePlayerPositionChange: who says that it is behind a wall, or in it, is where it was - to itself, turned as it said, and to
    whoever sees it -, and is not listened to before it has answered. Where its own body ends more than a quarter of a block beside its
    word that is "moved wrongly!", which the log has; a little into the stone is not, and is not taken either. No game rule changes
    that. A creative player goes through the wall, and into it no more than anybody; who watches goes where it likes."""
    a, b = _moves_start(srv, "Bob")
    _moves_blocks(srv, *(((12, y, 8), "stone") for y in (-60, -59)))
    start = (10.5, -60.0, 8.5)
    _moves_sent(srv, b, "Bob", *start)

    def wrongly() -> int:
        return srv.read_log().count("Bob moved wrongly!")

    b.send("move_player_pos_rot", struct.pack(">dddffB", 13.5, -60.0, 8.5, 90.0, 20.0, 1))
    (tp,) = _moves_back(b, answers=False)
    assert (tp["pos"], tp["rot"], tp["delta"], tp["relative"]) == (start, (90.0, 20.0), (0.0, 0.0, 0.0), 0), tp
    assert wrongly() == 1 and _moves_near(_moves_seen(a, b), start), (wrongly(), _moves_seen(a, b))
    assert _moves_says(b, (10.0, -60.0, 8.5)) == [] and _moves_near(_moves_seen(a, b), start), "it has yet to answer"
    accept_teleport(b, tp)
    assert _moves_says(b, (MOVES_STOPPED, -60.0, 8.5)) == [], "as far as the stone is"
    against = (MOVES_STOPPED, -60.0, 8.5)
    assert _moves_near(_moves_seen(a, b), against), _moves_seen(a, b)

    # (The log has one line of it a second: twenty ticks.)
    _moves_back(b, 25)
    said = wrongly()
    assert _moves_says(b, (MOVES_STOPPED + 0.2, -60.0, 8.5)) == [against] and wrongly() == said, "a little into it"
    assert _moves_says(b, (12.5, -60.0, 8.5)) == [against] and wrongly() == said + 1, "in the middle of it"
    srv.console("gamerule minecraft:player_movement_check false")
    _moves_typed(srv, b)
    assert _moves_says(b, (13.5, -60.0, 8.5)) == [against], "no rule says otherwise"
    srv.console("tick freeze")
    _moves_typed(srv, b)
    assert _moves_says(b, (13.5, -60.0, 8.5)) == [against], "nor does a game that stands still"
    srv.console("tick unfreeze")
    assert _moves_says(b, (12.5, -58.0, 8.5), ground=0) == [], "over it"

    srv.console("gamemode creative Bob")
    _moves_sent(srv, b, "Bob", *start)
    _moves_back(b, 25)
    said = wrongly()
    for at, back in (((13.5, -60.0, 8.5), []), (start, []), ((12.5, -60.0, 8.5), [start]), ((12.0, -60.0, 8.5), [start])):
        assert _moves_says(b, at) == back, (at, back)
    assert wrongly() == said, "nobody says that of a creative player"
    srv.console("gamemode spectator Bob")
    _moves_typed(srv, b)
    assert _moves_says(b, (12.5, -60.0, 8.5), ground=0) == [] and _moves_says(b, (12.5, -61.5, 8.5), ground=0) == []


@test(gamemode="survival")
def moves_out_of_what_was_set_where_it_stands(srv: Server):
    """"fail && level.noCollision(player, oldAABB) || isEntityCollidingWithAnythingNew(...)": who has a block set on it gets out as it
    likes, through what is beside it too - and into nothing that it was not in."""
    a, b = _moves_start(srv, "Bob")
    srv.console("effect give Bob minecraft:resistance infinite 4 true")     # (who is in a block is choked by it)
    _moves_blocks(srv, *(((12, y, 8), "stone") for y in (-60, -59)))
    start = (10.5, -60.0, 8.5)
    _moves_sent(srv, b, "Bob", *start)
    _moves_blocks(srv, ((10, -60, 8), "stone"), ((10, -59, 8), "stone"))
    assert _moves_says(b, (10.7, -60.0, 8.5)) == [], "within it"
    assert _moves_says(b, (12.5, -60.0, 8.5)) == [(10.7, -60.0, 8.5)], "into the next"
    assert _moves_says(b, (13.5, -60.0, 8.5)) == [], "through that, and out"
    assert _moves_near(_moves_seen(a, b), (13.5, -60.0, 8.5)), _moves_seen(a, b)
    assert "Bob moved wrongly!" in srv.read_log()       # (it did, twice: it was in something, the second time)
    assert _moves_says(b, (10.5, -60.0, 8.5)) == [(13.5, -60.0, 8.5)], "and not in again"

    # A gate is shut on it - a quarter of a block of the way, in the middle of its own -: it is in that, and goes on through. (No door: a
    # half of one that is set is as open as the other half is, Block.updateFromNeighbourShapes.)
    _moves_blocks(srv, ((20, -60, 8), "oak_fence_gate[facing=east,open=true]"))
    _moves_sent(srv, b, "Bob", 20.2, -60.0, 8.6)
    _moves_blocks(srv, ((20, -60, 8), "oak_fence_gate[facing=east]"))
    assert _moves_says(b, (20.4, -60.0, 8.6)) == [] and _moves_says(b, (21.0, -60.0, 8.6)) == []
    assert _moves_says(b, (20.8, -60.0, 8.6)) == [(21.0, -60.0, 8.6)]


@test(gamemode="survival")
def moves_wrongly_and_its_fall_is_over_there(srv: Server):
    """"player.updateFallDistanceAndCheckFallDamageForClientControlledEntity(.., isOnGround)": who falls and says that it is
    behind the wall has come down where it is; who does not say so falls on, as deep as before."""
    a, b = _moves_start(srv, "Bob")
    _moves_blocks(srv, *(((12, y, 8), "stone") for y in range(-60, -50)))
    for ground, health in ((1, 17.0), (0, 20.0)):
        srv.console("effect give Bob minecraft:instant_health 1 5")
        _moves_sent(srv, b, "Bob", 10.5, -60.0, 8.5)
        assert b.health == 20.0
        # (Six blocks, in one breath: what its own body makes of the air it hangs in between is not asked for.)
        b.send_together(*(("move_player_pos", struct.pack(">dddB", 10.5, y, 8.5, 0)) for y in (-52.0, -58.0)),
                        ("move_player_pos", struct.pack(">dddB", 13.5, -58.0, 8.5, ground)))
        told = [tp["pos"] for tp in _moves_back(b, 5)]
        assert told == [(10.5, -58.0, 8.5)], told
        assert b.health == health, (ground, b.health)
    # (Six and two are eight: five points.)
    assert _moves_says(b, (10.5, -60.0, 8.5)) == [] and b.health == 15.0, b.health


@test(gamemode="survival", tick_rate=20)
def moves_as_it_likes_in_the_grace_of_a_gust(srv: Server):
    """isInPostImpulseGraceTime: for two seconds behind a burst of wind nobody says of a player that it moved wrongly - it was thrown,
    and its client knows better where to -, and then again."""
    a, b = _moves_start(srv, "Bob")
    _moves_blocks(srv, *(((12, y, 8), "stone") for y in (-60, -59)))
    start = (10.5, -60.0, 8.5)
    _moves_sent(srv, b, "Bob", *start)
    srv.console("summon wind_charge 9.5 -59.5 8.5 {Motion:[0d,-1d,0d],acceleration_power:0d}")
    for _ in range(100):
        _moves_back(b, 1)
        if b.explosions:
            break
    assert b.explosions, "it bursts beside him"
    assert _moves_says(b, (13.5, -60.0, 8.5), ticks=2) == []
    assert _moves_says(b, start, ticks=2) == []
    _moves_back(b, 60)
    assert _moves_says(b, (13.5, -60.0, 8.5)) == [start]


@test(gamemode="survival", allow_flight="false")
def moves_nowhere_and_hangs_in_the_air(srv: Server):
    """clientIsFloating, getMaximumFlyingTicks, resetFlyingTicks: eighty ticks of the server's after a client's last word had it in the
    air with nothing about it, it is out - whether it says anything more or not. Not who is creative, who levitates, who has a blade of
    grass beside it, and not who weighs half as much before twice as long; and whom a command puts elsewhere, in this dimension or
    another, hangs there from then on."""
    names = ("Bob", "Carl", "Dave", "Erin", "Frank", "Gina", "Hank")
    clients = _moves_start(srv, *names)
    a = clients[0]
    srv.console("effect give Carl minecraft:levitation infinite 0 true")
    srv.console("gamemode creative Dave")
    srv.console("attribute Frank minecraft:gravity base set 0.04")
    _moves_blocks(srv, ((25, -56, 8), "dirt"), ((25, -55, 8), "short_grass"))
    for i, (c, name) in enumerate(zip(clients[1:], names)):
        _moves_sent(srv, c, name, 0.5 + 4 * i, -60.0, 8.5)
    _moves_sent(srv, clients[4], "Erin", 24.65, -60.0, 8.5)

    begins = _moves_time(a)
    for c in clients[1:]:
        x, _, z = c.feet
        _moves_hangs(c, (x, -55.0, z))
    over: dict = {}
    moved_on = 0
    while (now := _moves_time(a)) < begins + 260:
        for c, name in zip(clients[1:], names):
            if name not in over:
                _moves_back(c, 1)
                if c.put_out:
                    over[name] = (_moves_time(a) - begins, c.put_out)
        if not moved_on and now >= begins + 60:
            srv.console("tp Gina 20.5 -50 14.5")
            srv.console("execute in minecraft:the_nether run tp Hank 8.5 120 8.5")
            moved_on = now
    assert set(over) == {"Bob", "Frank", "Gina", "Hank"}, over
    assert all(why == tr("multiplayer.disconnect.flying") for _, why in over.values()), over
    # (Between the word and the question lie some ticks, on either side.)
    assert 78 <= over["Bob"][0] <= 130 and 158 <= over["Frank"][0] <= 230, over
    assert all(over[name][0] + begins >= moved_on + 78 for name in ("Gina", "Hank")), (over, moved_on - begins)
    assert srv.read_log().count("was kicked for floating too long!") == 4


@test(gamemode="survival", allow_flight="false")
def moves_nothing_while_the_game_stands_and_is_put_out(srv: Server):
    """tickPlayer is the connection's, and counts in a frozen game too; and who has come down again by then is not counted any more."""
    a, b, c = _moves_start(srv, "Bob", "Carl")
    srv.console("tick freeze")
    _moves_typed(srv, a, b, c)
    x, y, z = c.feet
    _moves_hangs(b, (x, y + 4.0, z))
    _moves_hangs(c, (x, y + 4.0, z))
    for _ in range(25):
        _moves_back(c, 1)
    assert _moves_says(c, (x, y, z)) == []
    for _ in range(200):
        if b.put_out:
            break
        _moves_back(b, 1)
    assert b.put_out == tr("multiplayer.disconnect.flying"), b.put_out
    for _ in range(100):
        _moves_back(c, 1)
    assert c.put_out is None


@test(gamemode="survival", allow_flight="false")
def moves_a_boat_through_the_air(srv: Server):
    """clientVehicleIsFloating: a boat weighs half of what a player does and may hang for a hundred and sixty ticks, then whoever steers
    it is out; a grown happy ghast flies (isFlyingVehicle)."""
    a, b, c = _moves_start(srv, "Bob", "Carl")
    srv.console("summon oak_boat 4.5 -60 4.5")
    srv.console('summon happy_ghast 20.5 -58 20.5 {NoAI:1b,Tags:[g],equipment:{body:{id:"minecraft:red_harness",count:1}}}')
    _moves_typed(srv, b, c)
    srv.console("ride Bob mount @e[type=oak_boat,limit=1]")
    srv.console("ride Carl mount @e[tag=g,limit=1]")
    _moves_typed(srv, a, b, c)
    assert b.rides() is not None and c.rides() is not None
    boat, ghast = b.entities[b.rides()].pos, c.entities[c.rides()].pos
    for up in (4.0, 5.0):       # (by the first of the two it rose off what it rested on: vehicleRestsOnSomething)
        b.send("move_vehicle", mc.move_vehicle(boat[0], boat[1] + up, boat[2], 0.0, 0.0, False))
        c.send("move_vehicle", mc.move_vehicle(ghast[0], ghast[1] + up, ghast[2], 0.0, 0.0, False))
    _moves_back(b)
    _moves_back(c)
    assert b.vehicle_moves == [] and c.vehicle_moves == [], (b.vehicle_moves, c.vehicle_moves)
    begins, out = _moves_time(a), None
    while _moves_time(a) < begins + 220:
        _moves_back(c, 1)
        if out is None:
            _moves_back(b, 1)
            if b.put_out:
                out = _moves_time(a) - begins
    assert out is not None and 145 <= out <= 200 and b.put_out == tr("multiplayer.disconnect.flying"), (out, b.put_out)
    assert c.put_out is None and c.rides() is not None
    assert "Bob was kicked for floating a vehicle too long!" in srv.read_log()


@test(gamemode="survival")
def moves_before_it_has_answered_and_is_asked_again(srv: Server):
    """updateAwaitingTeleport: what a client says of its place before it has answered a teleport is stale, and one that goes on so for
    twenty ticks is told once more where it is; the answer to the first of the two is none then."""
    a, b = _moves_start(srv, "Bob")
    there = (4.5, -60.0, 4.5)
    srv.console("tp Bob 4.5 -60 4.5 0 0")
    srv.typed()
    told: list = []
    while not told:
        told = _moves_back(b, 1, answers=False)
    (first,) = told
    b.leaps = True                              # (what it says is of where it was)
    for _ in range(60):                         # (some twenty ticks, or as many more as the machine is slow)
        b.send("move_player_pos", struct.pack(">dddB", 8.5, -60.0, 9.0, 1))
        told = _moves_back(b, 1, answers=False)
        if told:
            break
    (again,) = told
    assert (again["id"], again["pos"], again["relative"]) == (first["id"] + 1, there, 0), (first, again)
    accept_teleport(b, first)
    assert _moves_says(b, (5.0, -60.0, 4.5)) == [] and _moves_near(_moves_seen(a, b), there), _moves_seen(a, b)
    accept_teleport(b, again)
    assert _moves_says(b, (5.0, -60.0, 4.5)) == [] and _moves_near(_moves_seen(a, b), (5.0, -60.0, 4.5)), _moves_seen(a, b)


@test(gamemode="survival")
def moves_with_an_answer_it_cannot_have_heard_of(srv: Server):
    """What a loop of the server's says a client hears when that is over. One that answers in the same - the next number is easily
    guessed - has answered, and is where it was put, wherever it says that it is by then: the place in an answer is held to none a tick,
    and is no way to have the server look at one for each packet."""
    a, b = _moves_start(srv, "Bob")
    _moves_blocks(srv, *(((12, y, 8), "stone") for y in (-60, -59)))
    start = (10.5, -60.0, 8.5)
    b.leaps = True
    ended = []
    for _ in range(6):          # (one write is read in one loop as a rule, and now and then in two: then the answer is none that was guessed)
        _moves_sent(srv, b, "Bob", *start)
        b.send("move_player_pos", struct.pack(">dddB", 13.5, -60.0, 8.5, 1))
        (tp,) = _moves_back(b)
        assert tp["pos"] == start, tp
        b.send_together(("move_player_pos", struct.pack(">dddB", 13.5, -60.0, 8.5, 1)),
                        ("accept_teleportation", varint(tp["id"] + 1) + struct.pack(">dddff", 7.5, -60.0, 8.5, 0.0, 0.0)))
        told = _moves_back(b, answers=False)
        assert [t["pos"] for t in told] == [start], told
        ended.append(_moves_seen(a, b))
    where_it_was = [at for at in ended if _moves_near(at, start)]
    assert len(where_it_was) >= 4 and all(_moves_near(at, start) or _moves_near(at, (7.5, -60.0, 8.5)) for at in ended), ended
    assert _moves_says(b, (9.0, -60.0, 8.5)) == [] and _moves_near(_moves_seen(a, b), (9.0, -60.0, 8.5)), "it has answered"


@test(gamemode="survival", tick_rate=20)
def moves_as_it_likes_in_the_grace_of_a_lunge(srv: Server):
    """...and for half a second behind a spear's lunge (ApplyEntityImpulse: "applyPostImpulseGraceTime(10)")."""
    a, b = _moves_start(srv, "Bob")
    _moves_blocks(srv, *(((12, y, 8), "stone") for y in (-60, -59)))
    start = (10.5, -60.0, 8.5)
    srv.console("item replace entity Bob weapon.mainhand with iron_spear[enchantments={lunge:3}]")
    _moves_sent(srv, b, "Bob", *start)
    b.send("move_player_rot", struct.pack(">ffB", -90.0, 0.0, 1))
    _moves_back(b, 30)          # (an arm that has rested)
    before = b.own_velocity
    b.send("player_action", varint(9) + mc.pack_block_pos(0, 0, 0) + b"\x00" + varint(0))      # STAB
    for _ in range(20):
        _moves_back(b, 1)
        if b.own_velocity != before:
            break
    assert b.own_velocity != before and b.own_velocity[0] > 0.3, b.own_velocity
    assert _moves_says(b, (13.5, -60.0, 8.5), ticks=1) == []
    assert _moves_says(b, start, ticks=1) == []
    _moves_back(b, 20)
    assert _moves_says(b, (13.5, -60.0, 8.5)) == [start]


@test(gamemode="survival")
def moves_up_into_a_ceiling_and_pays_for_the_jump(srv: Server):
    """The jump is taken before the way is held against what is there (handlePlayerPositionChange: "if (player.onGround() && !isOnGround
    && deltaY > 0.0) player.jumpFromGround()"): who is put back has jumped all the same - counted, and paid for. (Into it: nobody is asked how
    high it got, and who says that it stands on top of it is believed.)"""
    a, b = _moves_start(srv, "Bob")
    srv.console("scoreboard objectives add jumps minecraft.custom:minecraft.jump")
    srv.console("scoreboard players set Bob jumps 0")
    _moves_blocks(srv, ((8, -58, 8), "stone"))
    start = (8.5, -60.0, 8.5)
    _moves_sent(srv, b, "Bob", *start)
    _moves_back(b, 4)
    tired = float(_moves_reads(a, "data get entity Bob foodExhaustionLevel"))
    assert _moves_says(b, (8.5, -59.0, 8.5), ground=0) == [start]
    assert _moves_reads(a, "scoreboard players get Bob jumps") == "1"
    spent = float(_moves_reads(a, "data get entity Bob foodExhaustionLevel")) - tired
    assert abs(spent - 0.05) < 1.0e-5, spent


def _moves_reads(a: Client, line: str) -> str:
    """The number an operator is told when she asks for one."""
    mark = len(a.chat)
    a.send("chat_command", mc.mc_str(line))
    for _ in range(100):
        _moves_back(a, 1)
        for said in a.said(mark):
            if isinstance(said, dict) and said.get("translate", "").startswith(("commands.data.entity.query", "commands.scoreboard.players.get.success")):
                number = said["with"][1]
                while isinstance(number, dict):
                    number = number.get("text") or number["extra"][0]
                return str(number).rstrip("fdb")
    raise AssertionError(f"nobody answers {line}")


@test(gamemode="survival")
def moves_out_of_a_web_with_its_answer(srv: Server):
    """stuckSpeedMultiplier: who is in a web until its answer to a teleport comes - the ticks until then are spent where it was, if it was in one
    of its own that it was put elsewhere: a chorus fruit's - is let go by that answer, for it is a move, if one of nothing; and its
    next packet is a way like any other, and no quarter of one."""
    a, b = _moves_start(srv, "Bob")
    srv.console("item replace entity Bob weapon.mainhand with chorus_fruit 16")
    _moves_typed(srv, b)
    _moves_blocks(srv, ((8, -60, 8), "cobweb"), ((8, -59, 8), "cobweb"))
    went = 0
    for _ in range(12):                 # (it finds no place now and then, or one that is no more than that)
        _moves_sent(srv, b, "Bob", 8.5, -60.0, 8.5)
        b.send("use_item", varint(0) + varint(1) + struct.pack(">ff", 0.0, 0.0))
        told: list = []
        for _ in range(80):
            told += _moves_back(b, 1, answers=False)
            if told:
                break
        if not told:
            continue
        _moves_back(b, 3, answers=False)
        tp = told[-1]
        x, y, z = tp["pos"]
        on = -0.9 if x > 8.5 else 0.9
        # (Beside the web it is no way through the open, and more than ten blocks off nobody believes the answer itself: answer_fruit.)
        if abs(x + on - 8.5) < 1.5 and abs(z - 8.5) < 1.5 or math.dist(tp["pos"], (8.5, -60.0, 8.5)) > 9:
            accept_teleport(b, tp)
            _moves_back(b)
            continue
        b.send_together(("accept_teleportation", varint(tp["id"]) + struct.pack(">dddff", x, y, z, *tp["rot"])),
                        ("move_player_pos", struct.pack(">dddB", x + on, y, z, 0)))
        assert _moves_back(b) == [], (tp, on)
        went += 1
        if went == 2:
            break
    assert went, "the fruit took it nowhere"
    assert "moved wrongly" not in srv.read_log()


def _moves_walks(srv: Server, clients: tuple, names: tuple, runs: list, ticks: int, at_once: int = 1, others: tuple = (), **size) -> int:
    """`runs`: (what it is, where it begins, how it is turned, its keys, the walls about it) of each walk; as many at a time as there are
    clients, each by a body of its own, which says what LocalPlayer.sendPosition would: nobody may be put back. How many packets
    that were. (`others`: who is there too, and has to be listened to.)"""
    said = 0
    for first in range(0, len(runs), len(clients)):
        group = list(zip(clients, names, runs[first:first + len(clients)]))
        bodies = []
        for _, name, (_, (x, y, z), *_) in group:
            srv.console(f"tp {name} {x} {y} {z} 0 0")
        srv.typed()
        for c, _, (what, at, turned, held, walls) in group:
            told: list = []
            for _ in range(100):
                told += _moves_back(c, 1)
                if told:
                    break
            assert [tp["pos"] for tp in told] == [at], (what, told)
            one = client_body.Body(client_body.Blocks(c.block_at), at, **size)
            one.blocks.walls += walls
            one.blocks.water = tuple(state for state in [mc.BLOCK["kWater"]] if c.block_at(tuple(map(math.floor, at))) == state)
            client_body.keys(one, turned, held)
            c.send("player_input", bytes([(0x20 if one.sneaks else 0) | (0x10 if one.jumps else 0) | (0x40 if one.sprints else 0) | 1]))
            c.send("player_command", varint(c.entity_id) + varint(1 if one.sprints else 2) + varint(0))
            bodies.append(one)
        for c, _, _ in group:               # (the server knows by its next tick how it stands: Player.updatePlayerPose)
            _moves_back(c, 2)
        for tick in range(1, ticks + 1):
            for (c, _, _), one in zip(group, bodies):
                one.tick()
                packet = one.packet()
                if packet:
                    c.send(*packet)
                    said += 1
            if tick % at_once == 0:             # (one tick of the server's for each of them, and for all at once)
                for c, _, _ in group:
                    _moves_asks(c)
                for (c, _, (what, *_)), one in zip(group, bodies):
                    told = _moves_hears(c)
                    assert told == [] and c.put_out is None, (what, tick, [tp["pos"] for tp in told], one.pos, one.height, c.put_out)
        for (c, _, (what, *_)), one in zip(group, bodies):
            told = _moves_back(c)
            assert told == [], (what, [tp["pos"] for tp in told], one.pos)
        for c in others:
            _moves_back(c, 1)
    log = srv.read_log()
    assert "moved wrongly" not in log and "moved too quickly" not in log, [line for line in log.splitlines() if " moved " in line][:5]
    return said


def _moves_lay(srv: Server, tracks: list, clients: tuple, lay=client_body.track, long: int = 13, first: int = -30) -> dict:
    """Lays each track (body.track, or another of its kind) at a place of its own about the spawn: the corner of each."""
    corners = {}
    blocks = []
    for i, block in enumerate(tracks):
        x, z = -31 + 5 * (i % 15), first + long * (i // 15)
        corners[block] = (x, z)
        blocks += [((x + dx, -60 + dy, z + dz), what) for (dx, dy, dz), what in lay(block)]
    _moves_blocks(srv, *blocks)
    for c in clients:
        _moves_back(c, 5)
    refused = [line for line in srv.read_log().splitlines() if "Could not set the block" in line or "Unknown block" in line or "not supported" in line]
    assert refused == [], refused[:5]
    return corners


# (allow-flight=false, and so in what follows: whoever goes by the rules hangs nowhere in the air either. At fifty ticks a second the
# server makes eighty of them in no fewer than a second and a half, and nobody's jump is as long as that on a machine with much to do.)
@test(gamemode="survival", heavy=True, allow_flight="false", tick_rate=50)
def moves_by_the_rules_and_is_put_back_nowhere(srv: Server):
    """A client that goes as a client goes - over, along, into and past a block of every kind there is that is no plain cube, walking,
    sprinting and jumping, sneaking, falling - is believed everywhere: no word of it is held against it."""
    names = ("Bob", "Carl", "Dave", "Erin", "Frank", "Gina", "Hank", "Ivy", "Jack", "Kate")
    a, *walkers = _moves_start(srv, *names)
    srv.console("effect give @a minecraft:resistance infinite 4 true")
    corners = _moves_lay(srv, list(client_body.LED_OVER), tuple(walkers))
    # (Each block by one of the ways, in turn. By all of them, and with every shape that a state has, it is the unit test
    # NobodyWhoGoesByTheRulesIsPutBack, and the probe's on both servers.)
    runs = []
    for i, (block, (x, z)) in enumerate(corners.items()):
        way, (dx, dy, dz), turned, held = client_body.WAYS[i % len(client_body.WAYS)]
        runs.append((f"{block}: {way}", (x + dx, -60.0 + dy, z + dz), turned, held, []))
    said = _moves_walks(srv, tuple(walkers), names, runs, 45, others=(a,))
    assert said > 30 * len(runs), said


@test(gamemode="survival", heavy=True, allow_flight="false", tick_rate=50)
def moves_where_it_is_low_and_is_put_back_nowhere(srv: Server):
    """Player.updatePlayerPose: a client is as high as there is room for - it crouches under a slab, lies in a tunnel, stands up behind it
    -, and swims in a passage under water; and the server has it as high by the same rules, a tick behind. Under a dripstone's tip and
    in a scaffold too (Level.noCollision, asked by the player itself)."""
    names = ("Bob", "Carl", "Dave", "Erin", "Frank", "Gina", "Hank", "Ivy", "Jack", "Kate")
    a, *walkers = _moves_start(srv, *names)
    srv.console("effect give @a minecraft:resistance infinite 4 true")
    srv.console("effect give @a minecraft:water_breathing infinite 0 true")
    walkers = tuple(walkers)
    low = _moves_lay(srv, list(client_body.LOW_OVER), walkers, client_body.passage, first=-20)
    wet = _moves_lay(srv, ["stone", "oak_slab[type=top]"], walkers, client_body.basin, first=8)
    runs = [(f"{block}: {way}", (x + dx, -60.0 + dy, z + dz), turned, held, []) for i, (block, (x, z)) in enumerate(low.items())
            for way, (dx, dy, dz), turned, held in client_body.STOOPS[i % 3::3]]
    runs += [(f"under {block}: {way}", (x + dx, -60.0 + dy, z + dz), turned, held, []) for block, (x, z) in wet.items()
             for way, (dx, dy, dz), turned, held in client_body.SWIMS]
    assert _moves_walks(srv, walkers, names, runs, 50, others=(a,)) > 25 * len(runs)
    # In a scaffold, on the ground and on a rung, a player stands: 1.8 high, and nobody sees it lie.
    b = walkers[0]
    _moves_blocks(srv, *(((20, y, 24), "scaffolding[distance=0]") for y in range(-60, -56)))
    for y in (-60.0, -59.0):
        _moves_sent(srv, b, "Bob", 20.5, y, 24.5)
        _moves_back(b, 3)
        assert _moves_pose(a, b) == "standing", y


def _moves_pose(a: Client, c: Client) -> str:
    """How the others see it: DATA_POSE."""
    _moves_back(a)
    kind, pose = a.entities[c.entity_id].data.get(mc.DATA["kPose"], (mc.SERIALIZER["kPose"], 0))
    return {0: "standing", 3: "lying", 5: "crouching"}.get(pose, str(pose))


def _moves_lives(c: Client, ticks: int = 110, at: tuple | None = None) -> client_body.Body:
    """A client that touches no key goes on by the rules for so many ticks of the server's and more: nobody tells it otherwise, and nobody
    puts it out."""
    one = client_body.Body(client_body.Blocks(c.block_at), at or tuple(c.feet))
    one.blocks.water = (mc.BLOCK["kWater"],)
    for tick in range(ticks):
        one.tick()
        packet = one.packet()
        if packet:
            c.send(*packet)
        told = _moves_back(c, 1)
        assert told == [] and c.put_out is None, (tick, told, one.pos, c.put_out)
    assert one.on_ground, one.pos
    return one


@test(gamemode="survival", allow_flight="false", tick_rate=50)
def moves_on_from_a_portal_a_new_life_and_a_ride(srv: Server):
    """handleAcceptTeleportPacket says of whom it puts somewhere that it is not on the ground, and with nothing under it as yet it floats
    by that (clientIsFloating): the client's own next word takes that back. So nobody is put out who has come through a portal,
    to life again, down from what it rode in the air, or has waited for a second as long as it likes."""
    a, b = _moves_start(srv, "Bob")
    srv.console("gamerule minecraft:players_nether_portal_default_delay 0")
    srv.console("gamerule minecraft:respawn_radius 0")
    # On something in the air that does not come down: a hundred ticks and more, and nobody counts them. Then it is no more.
    srv.console("summon pig 8.5 -52 14.5 {NoAI:1b,NoGravity:1b,Invulnerable:1b,Tags:[p]}")
    srv.console("effect give Bob minecraft:slow_falling infinite 0 true")
    srv.console("ride Bob mount @e[tag=p,limit=1]")
    _moves_typed(srv, a, b)
    assert b.rides() is not None
    _moves_back(b, 110)
    assert b.put_out is None
    srv.console("effect clear Bob")
    srv.console("effect give Bob minecraft:resistance infinite 4 true")
    srv.console("ride Bob dismount")
    srv.typed()
    told: list = []
    for _ in range(100):
        told += _moves_back(b, 1)
        if told:
            break
    assert len(told) == 1 and told[0]["pos"][1] > -54.0, told
    assert _moves_lives(b, at=told[0]["pos"]).pos[1] == -60.0
    # Through a portal.
    _moves_blocks(srv, *(((x, y, 12), "obsidian") for x in range(10, 14) for y in range(-61, -56) if x in (10, 13) or y in (-61, -57)))
    _moves_blocks(srv, ((11, -60, 12), "fire"))
    srv.console("tp Bob 12.0 -60 12.5")
    went = by_portal(b, ticks=200)
    assert went["respawn"]["dimension"] == "minecraft:the_nether", went["respawn"]
    b.sync_chunks(4)
    b.send("player_loaded")
    _moves_lives(b, at=went["teleport"]["pos"])
    # Dead, and alive again.
    srv.console("kill Bob")
    for _ in range(100):
        _moves_back(b, 1)
        if b.health <= 0:
            break
    back = come_back(b, view=4)
    b.send("player_loaded")
    _moves_lives(b, at=back["teleport"]["pos"])
    assert "too long!" not in srv.read_log()


@test(gamemode="survival", tick_rate=50)
def moves_five_times_in_a_tick_and_is_believed(srv: Server):
    """A client whose packets come five at a time - a bad line, or a server that runs late - is held to the same, and passes: what its
    first packet of the five ran into is behind it by the last."""
    names = ("Bob", "Carl", "Dave", "Erin")
    a, *walkers = _moves_start(srv, *names)
    corners = _moves_lay(srv, ["oak_stairs[facing=south]", "oak_slab[type=bottom]", "oak_fence", "snow[layers=5]", "white_carpet", "honey_block",
                               "ladder[facing=north]", "cobweb"], tuple(walkers))
    runs = [(f"{block}: {way}", (x + dx, -60.0 + dy, z + dz), turned, held, []) for way, (dx, dy, dz), turned, held in client_body.WAYS[:2]
            for block, (x, z) in corners.items()]
    assert _moves_walks(srv, tuple(walkers), names, runs, 45, at_once=5, others=(a,)) > 500


@test(gamemode="survival", allow_flight="false")
def moves_against_a_boat_and_stands_on_a_shulker(srv: Server):
    """Who is a wall himself (Entity.canBeCollidedWith) is in the way of a client as the blocks are: one that goes by the rules is
    stopped by them, steps up onto them and stands there - on nothing that is a block, and does not hang in the air -; who says that it is
    in one is put back."""
    a, b, c = _moves_start(srv, "Bob", "Carl")
    srv.console("summon oak_boat 4.5 -60 6.5 {Rotation:[0f,0f]}")
    srv.console("summon shulker 14.5 -60 6.5 {NoAI:1b,AttachFace:0b,Peek:0b}")
    _moves_typed(srv, a, b, c)
    boat, shulker = (4.5 - 0.6875, -60.0, 6.5 - 0.6875, 4.5 + 0.6875, -59.4375, 6.5 + 0.6875), (14.0, -60.0, 6.0, 15.0, -59.0, 7.0)
    # (Round the shulker alone: a boat gives way to who runs into it.)
    runs = [("onto it", (14.4, -60.0, 3.5), 0.0, "RJ", [shulker]), ("at it", (14.7, -60.0, 4.1), 4.0, "R", [shulker]),
            ("past it", (15.2, -60.0, 3.5), 3.0, "S", [shulker]), ("along it", (13.6, -60.0, 3.9), -9.0, "W", [shulker])]
    _moves_walks(srv, (b, c), ("Bob", "Carl"), runs, 40)
    for name, who, top, at in (("Bob", b, boat[4], (4.5, 6.5)), ("Carl", c, shulker[4], (14.5, 6.5))):
        _moves_sent(srv, who, name, at[0], top, at[1])
    for _ in range(120):                        # (it would be out by then)
        _moves_back(b, 1)
        _moves_back(c, 1)
    assert b.put_out is None and c.put_out is None
    for name, who, beside in (("Bob", b, (4.5, -60.0, 4.5)), ("Carl", c, (14.5, -60.0, 4.5))):
        _moves_sent(srv, who, name, *beside)
        assert _moves_says(who, (beside[0], -60.0, 6.5)) == [beside], name
        assert _moves_says(who, (beside[0], -60.0, 6.0)) == [beside], name


@test(gamemode="survival", allow_flight="false", tick_rate=50)
def moves_a_horse_over_the_same_ground(srv: Server):
    """handleMoveVehicle: a horse goes over stairs, stones, snow and scaffolding and along fences as its client's rules have it - a step
    of it is a whole block -, and nobody tells its rider otherwise. In a wall it is not."""
    a, b = _moves_start(srv, "Bob")
    corners = _moves_lay(srv, ["oak_stairs[facing=south]", "oak_fence", "snow[layers=5]", "scaffolding[distance=0]", "stone"], (b,))
    srv.console('summon horse 8.5 -60 20.5 {Tame:1b,Tags:[h],equipment:{saddle:{id:"minecraft:saddle",count:1}}}')
    _moves_typed(srv, b)
    srv.console("ride Bob mount @e[tag=h,limit=1]")
    _moves_typed(srv, b)
    assert b.rides() is not None
    for i, (block, (x, z)) in enumerate(corners.items()):
        at, turned = (x + 1.5, -60.0, z + 0.4), (-6.0, 5.0)[i % 2]
        srv.console("ride Bob dismount")
        srv.console(f"tp @e[tag=h,limit=1] {at[0]} {at[1]} {at[2]} 0 0")
        srv.console("ride Bob mount @e[tag=h,limit=1]")
        _moves_typed(srv, b)
        assert b.rides() is not None
        horse = client_body.Body(client_body.Blocks(b.block_at), at, wide=1.3964844, tall=1.6, step=1.0)
        client_body.keys(horse, turned, "W")
        horse.speed = (0.15, 0.225)[i % 2]
        mark = len(b.vehicle_moves)
        for _ in range(40):
            horse.tick()
            b.send("move_vehicle", mc.move_vehicle(*horse.pos, turned, 0.0, horse.on_ground))
            _moves_back(b, 1)
        _moves_back(b)
        assert b.vehicle_moves[mark:] == [], (block, b.vehicle_moves[mark:], horse.pos)
    assert "moved wrongly" not in srv.read_log()
    # ...and into the stone beside it: back.
    x, z = corners["stone"]
    _moves_blocks(srv, *(((x + 1, y, z + 3), "stone") for y in (-59, -58)))
    srv.console("ride Bob dismount")
    srv.console(f"tp @e[tag=h,limit=1] {x + 1.5} -60 {z + 0.5} 0 0")
    srv.console("ride Bob mount @e[tag=h,limit=1]")
    _moves_typed(srv, b)
    mark = len(b.vehicle_moves)
    b.send("move_vehicle", mc.move_vehicle(x + 1.5, -60.0, z + 3.5, 0.0, 0.0, True))
    _moves_back(b)
    assert [m[:3] for m in b.vehicle_moves[mark:]] == [(x + 1.5, -60.0, z + 0.5)], b.vehicle_moves[mark:]
    assert "(vehicle of Bob) moved wrongly!" in srv.read_log()
    # The step that falls due on a way that is refused is taken, and heard (Entity.move has ended by the time anybody asks): each of these
    # goes as far as the wall, which is a step. (Of a horse that is ridden every third is, once it gallops.)
    _moves_sent(srv, a, "Alice", x + 1.5, -60.0, z - 2.5)
    mark, heard, others = len(b.vehicle_moves), len(a.step_sounds), len(a.sounds)
    for _ in range(6):
        b.send("move_vehicle", mc.move_vehicle(x + 1.5, -60.0, z + 3.5, 0.0, 0.0, True))
        _moves_back(b)
    _moves_back(a)
    assert len(b.vehicle_moves[mark:]) == 6 and a.step_sounds[heard:] + a.sounds[others:] != [], "nobody has heard a step"
