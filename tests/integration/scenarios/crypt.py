# SPDX-License-Identifier: GPL-3.0-or-later
# Connections that are enciphered, over several reactors (net::Reactor::encipher; src/net/reactor.hpp): who writes to one posts plain
# bytes, and the reactor that has it enciphers them in the order they were posted in. A byte too many, too few or out of its place
# and nothing behind it can be read any more: whoever reads on to the end of these has been sent every byte as it was written.
# Run in the names of run.py.

from contextlib import contextmanager as _crypt_manager


@_crypt_manager
def _crypt_online(threads: int = 3, **args):
    """A server in online mode that has so many reactors."""
    mock = MockSessionServer()
    # (What is typed here is signed by nobody.)
    srv = Server(EXE, online_mode="true", session_server=mock.url, net_threads=threads, enforce_secure_profile="false", **args)
    try:
        srv.wait_log(f"{threads} net thread(s)")
        yield srv
    finally:
        code = srv.stop()
        mock.stop()
        assert code == 0, f"server exit code {code}\n{srv.read_log()[-3000:]}"


def _crypt_join(srv: Server, *names: str) -> list:
    """Players who have come one after the other, and have loaded. (The rows of the others' coming and going are passed over.)"""
    clients = []
    for name in names:
        c = srv.client()
        assert join(c, name, online=True)["profile"]["encrypted"]
        c.ignore = {"player_info_update", "player_info_remove"}
        c.send("player_loaded")
        clients.append(c)
    settle(*clients)
    return clients


def _crypt_crosses(c: Client, dimension: str) -> None:
    """Its own command sends it there, and it has the chunks about it. What else it hears on the way its model takes, and what that does
    not is passed over."""
    before = len(c.respawns)
    c.send("chat_command", mc.mc_str(f"execute in minecraft:{dimension} run tp @s 8.5 70 8.5"))
    while True:
        name, r = c.recv()
        if name == "player_position" and len(c.respawns) > before:
            break
        if name == "keep_alive":
            c.send("keep_alive", r.take(8))
    accept_teleport(c, {"id": r.varint(), "pos": (r.f64(), r.f64(), r.f64()), "delta": (r.f64(), r.f64(), r.f64()),
                        "rot": (r.f32(), r.f32()), "relative": r.i32()})
    c.sync_chunks(2)
    c.send("player_loaded")
    assert c.dimension == f"minecraft:{dimension}" and len(c.respawns) == before + 1, c.respawns


def _crypt_flood(srv: Server, op: Client, name: str, first: int, n: int) -> None:
    """The operator has `n` lines of thirty kilobytes each said to somebody, numbered from `first`."""
    for i in range(first, first + n):
        op.send("chat_command", mc.mc_str(f'tellraw {name} "{i:05d}{"x" * 30000}"'))
    settle(op)


def _crypt_flooded(c: Client, first: int, n: int) -> bool:
    """Whether those lines are all it was told since then, each whole and in its order."""
    said = c.said()
    return said[first:] == [f"{i:05d}{'x' * 30000}" for i in range(first, first + n)]


@test()
def crypt_a_traveller_hears_everybody():
    """One goes from dimension to dimension - its connection has another writer each time - while three others talk without waiting for
    it: everything that is said reaches all four, in the order each said it and once."""
    with _crypt_online(max_players=20, chat_spam_threshold_seconds=0, command_spam_threshold_seconds=0) as srv:
        names = ("Ann", "Ben", "Cid")
        tess, *talkers = everybody = _crypt_join(srv, "Tess", *names)
        make_op(srv, tess, "Tess")
        said = 0

        def talk(n: int) -> None:
            nonlocal said
            for i in range(said, said + n):
                for name, c in zip(names, talkers):
                    c.send("chat", chat_body(f"{name} {i}"))
            said += n
        for dimension in ("the_nether", "the_end", "overworld", "the_nether", "overworld"):
            talk(4)
            _crypt_crosses(tess, dimension)
            talk(4)

        def heard(c: Client, name: str) -> list:
            return [m["content"] for kind, m in spoken(c) if kind == "player" and m["content"].startswith(name + " ")]
        # (Between two dimensions a line takes a loop or two.)
        pass_ticks(tuple(everybody), lambda _: all(len(heard(c, name)) >= said for c in everybody for name in names))
        for c in everybody:
            for name in names:
                assert heard(c, name) == [f"{name} {i}" for i in range(said)], (name, heard(c, name))
        settle(*everybody)


@test()
def crypt_kicked_between_two_chunks():
    """Who is thrown out while the chunks of its view are on their way is told why, behind what was sent before; and nobody else is
    touched by it."""
    with _crypt_online(max_players=20) as srv:
        ann, = _crypt_join(srv, "Ann")
        kim = srv.client()
        kim.login("Kim", online=True)
        kim.configure(view_distance=10)
        kim.entity_id = mc.parse_login(kim.expect("login"))["entity_id"]
        while not kim.chunks:
            name, r = kim.recv_any()
            kim.take(name, r)
        # (It says of no batch that it has it, so the rest of its 473 chunks waits at the server.)
        srv.console("kick Kim that will do")
        srv.wait_log("Kim kicked: that will do")
        name = ""
        while name != "disconnect":
            name, r = kim.recv_any()
            if name == "level_chunk_with_light":
                kim.take(name, r)
        assert r.nbt() == "that will do"
        r.done()
        assert 0 < len(kim.chunks) < 473, len(kim.chunks)
        kim.expect_closed()
        settle(ann)
        again, = _crypt_join(srv, "Kim")        # (its slot, or another: with a cipher that begins anew)
        settle(ann, again)


@test()
def crypt_twenty_come_at_once():
    """Twenty log in together, and each is sent its view while the others are: all are there, and each sees the nineteen others."""
    with _crypt_online(max_players=40) as srv:
        n = 20
        clients = join_many(srv, n, view=5, online=True)
        for c in clients:
            c.ignore = {"player_info_update"}       # (the rows of those who came after it)
        settle(*clients)
        ids = {c.entity_id for c in clients}
        assert len(ids) == n
        for c in clients:
            assert set(c.entities) == ids - {c.entity_id}, (c.entity_id, sorted(c.entities))


@test()
def crypt_who_reads_slowly_holds_nobody_up():
    """Twelve megabytes wait for one who reads nothing: the others go on, tick for tick. It reads all of it after all, in order, and what
    is said to it then; and of what waits for it as it is thrown out it is sent every byte before it is told why."""
    with _crypt_online(threads=2, max_players=20, network_compression_threshold=-1, command_spam_threshold_seconds=0) as srv:
        ann, ben, sam = _crypt_join(srv, "Ann", "Ben", "Sam")
        make_op(srv, ann, "Ann")
        sam.sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1 << 16)
        assert sam.said() == []
        _crypt_flood(srv, ann, "Sam", 0, 400)
        settle(ann, ben, ticks=20)
        settle(sam)
        assert _crypt_flooded(sam, 0, 400), len(sam.said())
        _crypt_flood(srv, ann, "Sam", 400, 200)
        srv.console("kick Sam wake up")
        srv.wait_log("Sam kicked: wake up", clients=(ann, ben))
        while (got := sam.recv())[0] != "disconnect":
            pass
        assert got[1].nbt() == "wake up"
        assert _crypt_flooded(sam, 400, 200), len(sam.said())
        sam.expect_closed()
        settle(ann, ben)
