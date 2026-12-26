# SPDX-License-Identifier: GPL-3.0-or-later
# The remote console and the query (docs/conventions/remote-console.md), with a client written out by hand from the jar's layouts:
# RconClient's packets - length, id, type, little endian; the text; two noughts - and QueryThreadGs4's datagrams.

RCON_PASSWORD = "open: s\u00e9same"


class _RconClient:
    def __init__(self, port: int, timeout: float = 30.0):
        self.sock = socket.create_connection(("127.0.0.1", port), timeout=timeout)
        self.ids = itertools.count(100)

    @staticmethod
    def packet(rid: int, kind: int, text: bytes) -> bytes:
        return struct.pack("<iii", len(text) + 10, rid, kind) + text + b"\0\0"

    def take(self, n: int) -> bytes:
        got = b""
        while len(got) < n:
            part = self.sock.recv(n - len(got))
            if not part:
                raise EOFError(got)
            got += part
        return got

    def answer(self) -> tuple:
        size, = struct.unpack("<i", self.take(4))
        body = self.take(size)
        assert size >= 10 and body.endswith(b"\0\0"), body
        rid, kind = struct.unpack("<ii", body[:8])
        return rid, kind, body[8:-2].decode()

    def ask(self, kind: int, text: str) -> tuple:
        rid = next(self.ids)
        self.sock.sendall(self.packet(rid, kind, text.encode()))
        got = self.answer()
        assert got[0] in (rid, -1), got
        return got

    def login(self, password: str = RCON_PASSWORD) -> "_RconClient":
        rid, kind, text = self.ask(3, password)
        assert rid != -1 and (kind, text) == (2, ""), (rid, kind, text)
        return self

    def parts(self, line: str) -> list:
        """What a line is answered, packet by packet, as real clients find its end: a request of no type there is, sent behind it."""
        rid, end = next(self.ids), next(self.ids)
        self.sock.sendall(self.packet(rid, 2, line.encode()) + self.packet(end, 0, b""))
        out = []
        while True:
            got = self.answer()
            if got[0] == end:
                assert got[1:] == (0, "Unknown request 0"), got
                return out
            assert got[:2] == (rid, 0), got
            out.append(got[2])

    def run(self, line: str) -> str:
        return "".join(self.parts(line))

    def closed(self) -> bool:
        try:
            return self.sock.recv(1) == b""
        except ConnectionResetError:
            return True

    def close(self) -> None:
        self.sock.close()


def _rcon_server(**args) -> tuple:
    port = free_port()
    srv = Server(EXE, **{"enable_rcon": "true", "rcon.port": port, "rcon.password": RCON_PASSWORD, **args})
    srv.wait_log(f"RCON running on 127.0.0.1:{port}")
    return srv, port


@test()
def rcon_nobody_is_heard_without_the_password():
    """A command before the password and a wrong password are answered -1 and nothing is run; with it a line is run as the console's: at
    the world's spawn, with every right, with or without a slash, and answered in one piece - a failure too, its lines straight behind
    one another. A wrong password takes it away again. Neither the password nor what was answered is in the log."""
    srv, port = _rcon_server()
    try:
        c = _RconClient(port)
        assert c.ask(2, "difficulty hard") == (-1, 2, "")
        assert c.ask(3, "") == (-1, 2, "") and c.ask(3, RCON_PASSWORD[:-1]) == (-1, 2, "")
        c.login()
        assert c.run("difficulty") == "The difficulty is Normal", "a line was run for who had not given the password"
        assert c.run("/difficulty hard") == "The difficulty has been set to Hard"
        assert c.run("list") == "There are 0 of a max of 500 players online: "
        assert c.run("nonsense") == "Unknown or incomplete command. See below for errornonsense<--[HERE]"
        assert c.parts("say h\u00e9llo \U0001F600") == [""]        # (what is told nobody is one packet of nothing)
        srv.wait_log("[Rcon] h\u00e9llo \U0001F600")
        assert c.ask(3, "wrong") == (-1, 2, "") and c.ask(2, "difficulty easy") == (-1, 2, "")
        c.login()
        assert c.run("difficulty") == "The difficulty is Hard"
        log = srv.read_log()
        assert RCON_PASSWORD not in log and "wrong\n" not in log and "The difficulty is" not in log, log
        assert "[Rcon: The difficulty has been set to Hard]" in log
        c.close()
        assert srv.stop() == 0, srv.read_log()
    finally:
        srv.stop()


@test()
def rcon_a_long_answer_is_cut():
    """What is longer than 4096 characters comes in packets of as many, and the last has the rest."""
    srv, port = _rcon_server()
    try:
        c = _RconClient(port).login()
        # (CommandSyntaxException.getContext says the whole rest of the line, from where it is wrong.)
        line = "x" * 9000
        parts = c.parts(line)
        assert [len(p) for p in parts[:-1]] == [4096] * 2, [len(p) for p in parts]
        assert "".join(parts) == f"Unknown or incomplete command. See below for error{line}<--[HERE]"
        # (HelpCommand says a line for each command: here they stand behind one another.)
        text = c.run("help")
        assert text.startswith("/") and "/stop" in text and "\n" not in text
        assert c.run("difficulty") == "The difficulty is Normal"
    finally:
        srv.stop()


@test()
def rcon_a_packet_in_pieces_and_two_connections():
    """A stream is read as a stream: a packet that comes byte by byte is one, and several that come at once are several, answered in their
    order. Who has sent half of one and says no more holds nobody up; what cannot be a packet closes its own connection and no other."""
    srv, port = _rcon_server()
    try:
        slow, c = _RconClient(port), _RconClient(port).login()
        whole = slow.packet(1, 3, RCON_PASSWORD.encode())
        for i in range(len(whole) - 1):
            slow.sock.sendall(whole[i:i + 1])
        assert c.run("difficulty") == "The difficulty is Normal"
        slow.sock.sendall(whole[-1:])
        assert slow.answer() == (1, 2, "")
        lines = [f"difficulty {d}" for d in ("easy", "hard", "easy", "normal")]
        slow.sock.sendall(b"".join(slow.packet(10 + i, 2, line.encode()) for i, line in enumerate(lines)))
        for i, name in enumerate(("Easy", "Hard", "Easy", "Normal")):
            assert slow.answer() == (10 + i, 0, f"The difficulty has been set to {name}")
        for size in (0, -1, 2 ** 31 - 1):
            bad = _RconClient(port)
            bad.sock.sendall(struct.pack("<iii", size, 1, 3) + b"x\0\0")
            assert bad.closed(), size
        assert c.run("difficulty") == "The difficulty is Normal"
        assert srv.stop() == 0, srv.read_log()
    finally:
        srv.stop()


@test()
def rcon_wrong_passwords_wait():
    """Behind five wrong passwords from one address the next is looked at a second later, whichever connection it comes by; whoever is let
    in already and who asks from elsewhere wait for nothing."""
    srv, port = _rcon_server()
    try:
        known = _RconClient(port).login()
        guess = _RconClient(port)
        other = _RconClient(port)
        for i in range(5):
            since = time.monotonic()
            assert guess.ask(3, f"guess {i}") == (-1, 2, "")
        other.sock.sendall(other.packet(1, 3, RCON_PASSWORD.encode()))
        assert known.run("difficulty") == "The difficulty is Normal"
        assert other.answer() == (1, 2, "")
        assert time.monotonic() - since >= 1, "the sixth try was looked at at once"
    finally:
        srv.stop()


def _rcon_operator(srv: Server):
    c = srv.client()
    join(c, "Alice")
    c.send("player_loaded")
    srv.console("op Alice")
    pass_ticks((c,), lambda got: c.permission_level == 4)
    srv.typed()
    settle(c)
    c.mark_chat_read()
    return c


def _rcon_told(who: str, difficulty: str) -> dict:
    return admin(who, tr("commands.difficulty.success", tr(f"options.difficulty.{difficulty}")))


def _rcon_read(c: Client, mark: int) -> list:
    return [m for m in c.said(mark) if isinstance(m, dict) and m.get("translate") == "chat.type.admin"]


@test()
def rcon_what_operators_read():
    """broadcast-rcon-to-ops and broadcast-console-to-ops: an operator reads what a line of either has done, unless it is switched off -
    then nobody does, and the log neither -, and what only answers a question is read by nobody."""
    for rcon_told, console_told in ((None, None), ("false", None), (None, "false")):
        srv, port = _rcon_server(broadcast_rcon_to_ops=rcon_told, broadcast_console_to_ops=console_told)
        try:
            a, c = _rcon_operator(srv), _RconClient(port).login()
            mark = len(a.chat)
            assert c.run("difficulty") == "The difficulty is Normal"
            assert c.run("gamerule max_entity_cramming") == "Game rule max_entity_cramming is currently set to 24"
            assert c.run("difficulty hard") == "The difficulty has been set to Hard"
            srv.console("difficulty easy")
            srv.wait_log("The difficulty has been set to Easy")
            # Whoever is told is told in the tick the line is run in: a word to everybody behind both ends the wait.
            assert c.run("say that is all") == ""
            pass_ticks((a,), lambda got: any("that is all" in str(m) for m in a.chat[mark:]))
            told = ([] if rcon_told else [_rcon_told("Rcon", "hard")]) + ([] if console_told else [_rcon_told("Server", "easy")])
            assert _rcon_read(a, mark) == told, a.chat[mark:]
            assert ("[Rcon: The difficulty has been set to Hard]" in srv.read_log()) == (rcon_told is None)
            assert "[Server: " not in srv.read_log()
        finally:
            srv.stop()


class _RconMojang(MockSessionServer):
    """...and api.mojang.com, whom only the names are asked of: it knows Carol, and says so once `open` is set."""

    def __init__(self):
        super().__init__()
        self.names, self.open = [], threading.Event()
        outer, session = self, self.httpd.RequestHandlerClass.do_GET

        def do_GET(h):
            if not h.path.startswith("/users/profiles/minecraft/"):
                return session(h)
            outer.names.append(h.path.rsplit("/", 1)[1])
            outer.open.wait(20)
            body = json.dumps({"id": "c" * 32, "name": "Carol"}).encode()
            h.send_response(200)
            h.send_header("Content-Length", str(len(body)))
            h.end_headers()
            h.wfile.write(body)
        self.httpd.RequestHandlerClass.do_GET = do_GET


@test()
def rcon_a_line_that_waits():
    """A line that another dimension has to do, and one that waits for Mojang, are answered when they are done, with what came of them; who
    asks by another connection meanwhile is answered meanwhile."""
    mock = _RconMojang()
    srv, port = _rcon_server(online_mode="true", session_server=mock.url, profile_server=mock.url)
    try:
        a, b = _RconClient(port).login(), _RconClient(port).login()
        assert a.run("execute in minecraft:the_nether run setblock 8 80 8 minecraft:stone") == "That position is not loaded"
        a.sock.sendall(a.packet(1, 2, b"ban CAROL for later") + a.packet(2, 2, b"banlist players"))
        deadline = time.time() + 20
        while not mock.names:
            assert time.time() < deadline, "nobody was asked"
            time.sleep(0.01)
        assert b.run("difficulty") == "The difficulty is Normal"
        a.sock.settimeout(0.1)
        try:
            raise AssertionError(f"answered before it was done: {a.answer()}")
        except TimeoutError:
            pass
        a.sock.settimeout(30)
        mock.open.set()
        assert a.answer() == (1, 0, "Banned Carol: for later")
        rid, kind, text = a.answer()
        assert (rid, kind) == (2, 0) and "Carol was banned by Rcon: for later" in text, text
    finally:
        srv.stop()
        mock.stop()


@test()
def rcon_operators_read_of_who_has_left():
    """broadcast-console-to-ops is the console's: what an operator typed who has left while Mojang was asked is read by the others all the
    same, under that name."""
    mock = _RconMojang()
    srv = Server(EXE, online_mode="true", session_server=mock.url, profile_server=mock.url, broadcast_console_to_ops="false")
    try:
        a, b = srv.client(), srv.client()
        for c, name in ((a, "Alice"), (b, "Bob")):
            join(c, name, online=True)
            c.send("player_loaded")
            srv.console(f"op {name}")
            pass_ticks((c,), lambda got: c.permission_level == 4)
        srv.typed()
        settle(b)
        mark = len(b.chat)
        a.send("chat_command", mc.mc_str("ban CAROL for later"))
        deadline = time.time() + 20
        while not mock.names:
            assert time.time() < deadline, "nobody was asked"
            time.sleep(0.01)
        a.close()
        srv.wait_log("Alice left the game", clients=(b,))
        mock.open.set()
        pass_ticks((b,), lambda got: _rcon_read(b, mark), ticks=4000)
        assert _rcon_read(b, mark) == [admin("Alice", tr("commands.ban.success", "Carol", "for later"))], b.chat[mark:]
    finally:
        srv.stop()
        mock.stop()


@test()
def rcon_stop_is_answered():
    """`/stop` by the remote console is answered before the connection is closed, and the server ends as ever."""
    srv, port = _rcon_server()
    try:
        c, idle = _RconClient(port).login(), _RconClient(port).login()
        assert c.ask(2, "stop")[1:] == (0, "Stopping the server")
        assert c.closed() and idle.closed()
        srv.proc.wait(timeout=30)
        assert srv.stop() == 0, srv.read_log()
    finally:
        srv.stop()


@test()
def rcon_nothing_is_lost_at_a_stop():
    """While one connection stops the server another goes on asking: what it is answered is the answer, or that the line is not done - never
    nothing, which is what is said of a line that was done and has nothing to say."""
    srv, port = _rcon_server()
    try:
        a, b = _RconClient(port).login(), _RconClient(port).login()
        a.sock.sendall(a.packet(1, 2, b"stop"))
        n = 0
        try:
            while True:
                b.sock.sendall(b.packet(n, 2, b"difficulty"))
                got = b.answer()
                assert got in ((n, 0, "The difficulty is Normal"), (n, 0, "The server stops, and this is not done: /difficulty")), got
                n += 1
        except (EOFError, ConnectionError):
            pass        # (it has stopped)
        assert a.answer() == (1, 0, "Stopping the server")
        a.close()
        b.close()
        srv.proc.wait(timeout=30)
        assert srv.stop() == 0, srv.read_log()
    finally:
        srv.stop()


@test()
def rcon_who_is_somewhere_else():
    """A line about somebody who is in another dimension, and one about several who are in two of them, are done there and answered here: once,
    and in one piece."""
    srv, port = _rcon_server()
    try:
        a, b = srv.client(), srv.client()
        for c, name in ((a, "Alice"), (b, "Bob")):
            join(c, name)
            c.send("player_loaded")
        a.order = []
        r = _RconClient(port).login()
        assert r.run("execute in minecraft:the_nether run tp Alice 8.5 80 8.5").startswith("Teleported Alice to 8.5")
        crossed(a, said=False)
        for line, said in (("experience add Alice 5 points", "Gave 5 experience points to Alice"),
                           ("experience add @a 5 points", "Gave 5 experience points to 2 players")):
            assert r.run(line) == said
    finally:
        srv.stop()


@test()
def rcon_does_not_start_without_a_password():
    """Without a password, or with a port there is none of, there is no remote console, and the log says why; the server is there all the
    same. And it is off, as the query is, where nobody has switched it on."""
    for args, says in (({"rcon.password": ""}, "No rcon password set in server.properties, rcon disabled!"),
                       ({"rcon.port": 0}, "Invalid rcon port 0 found in server.properties, rcon disabled!"),
                       ({"enable_rcon": None}, None)):
        port = free_port()
        srv = Server(EXE, **{"enable_rcon": "true", "rcon.port": port, "rcon.password": "x", **args})
        try:
            srv.typed()
            log = srv.read_log()
            assert (says is None or says in log) and "RCON running" not in log and "Query running" not in log, log
            try:
                socket.create_connection(("127.0.0.1", port), timeout=5).close()
                raise AssertionError("somebody listens")
            except ConnectionRefusedError:
                pass
        finally:
            srv.stop()


@test()
def rcon_the_query():
    """The server list's old question: a token first, without which nobody is answered; then the short answer and the long one, their fields
    in vanilla's order and the players by when they came. The long one is the same for whoever asks, but for the four bytes they call
    it by; the token is another's for nobody."""
    port = free_port()
    srv = Server(EXE, **{"enable_query": "true", "query.port": port, "motd": "A \u00a7cred\u00a7r server", "max_players": 7})
    try:
        srv.wait_log(f"Query running on 127.0.0.1:{port}")
        b, a = srv.client(), srv.client()
        join(b, "Bob")
        join(a, "Alice")
        srv.typed()     # (the hub has read of both, and has told who is online by the time it hands the second line on)
        srv.typed()

        def open_one() -> tuple:
            s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            s.settimeout(30)
            s.connect(("127.0.0.1", port))
            s.send(b"\xfe\xfd\x09\x01\x02\x03\x04")
            got = s.recv(4096)
            assert got[:5] == b"\x09\x01\x02\x03\x04" and got[-1:] == b"\0", got
            return s, struct.pack(">i", int(got[5:-1]))
        s, token = open_one()
        ask, end = b"\xfe\xfd\x00\x01\x02\x03\x04", b"\0\0\0\0"
        motd, world = "A \u00a7cred\u00a7r server".encode(), srv.world.encode()
        # (A token that is not its own: no answer, and the next one is the next question's.)
        s.send(ask + bytes([token[0], token[1], token[2], token[3] ^ 1]))
        s.send(ask + token)
        assert s.recv(4096) == (b"\0\x01\x02\x03\x04" + motd + b"\0SMP\0" + world + b"\0" b"2\0" b"7\0" + struct.pack("<H", srv.port) +
                                b"127.0.0.1\0")
        s.send(ask + token + end)
        got = s.recv(65536)
        head, players = got.split(b"\0\x01player_\0\0")
        assert head.startswith(b"\0\x01\x02\x03\x04splitnum\0\x80\0"), head
        fields = head[len(b"\0\x01\x02\x03\x04splitnum\0\x80\0"):].split(b"\0")
        version = fields[7]
        assert fields == [b"hostname", motd, b"gametype", b"SMP", b"game_id", b"MINECRAFT", b"version", version, b"plugins", b"",
                          b"map", world, b"numplayers", b"2", b"maxplayers", b"7", b"hostport", str(srv.port).encode(),
                          b"hostip", b"127.0.0.1", b""], fields
        assert version.startswith(b"26."), version
        assert players == b"Bob\0Alice\0\0", players
        other, theirs = open_one()
        if theirs != token:         # (one time in sixteen million it is the same)
            other.send(ask + token)
            other.send(b"\xfe\xfd\x00\x05\x06\x07\x08" + theirs + end)
            assert other.recv(65536) == b"\0\x05\x06\x07\x08" + got[5:]
    finally:
        srv.stop()
