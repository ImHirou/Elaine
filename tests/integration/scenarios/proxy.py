# SPDX-License-Identifier: GPL-3.0-or-later
# The server behind a proxy (docs/conventions/proxies.md): Velocity, BungeeCord, BungeeGuard, HAProxy. The test client plays the proxy: what one
# puts on the wire is written out here, from what each of the protocols says of itself. A real one is the user's to run.
import hmac

PROXY_SECRET = "a secret of these tests: \u00e7\u00fc"      # (its UTF-8 is the key)
PROXY_SKIN = [("textures", "dGV4", "c2ln"), ("cape", "none", None)]
PROXY_ONLY_VELOCITY = {"text": "This server requires you to connect with Velocity."}
PROXY_UNVERIFIED = {"text": "Unable to verify player details"}
PROXY_NOT_FORWARDED = {"text": "If you wish to use IP forwarding, please enable it in your BungeeCord config as well!"}
PROXY_NOT_THE_PROXY = {"text": "This server can only be joined through its proxy."}
PROXY_VELOCITY = {"proxy.mode": "velocity", "proxy.secret": PROXY_SECRET}
# Headers of HAProxy's that say nothing of who connects: UNKNOWN, a line; LOCAL, UNSPEC, UDP and a socket of UNIX's, binary.
PROXY_SILENT = [b"PROXY UNKNOWN\r\n", b"PROXY UNKNOWN 203.0.113.7 whatever\r\n"] + [
    b"\r\n\r\n\x00\r\nQUIT\n" + bytes([command, family]) + struct.pack(">H", len(rest)) + rest
    for command, family, rest in ((0x20, 0x00, b""), (0x20, 0x11, bytes(12)), (0x21, 0x00, b"\x04\x00\x00"), (0x21, 0x12, bytes(12)),
                                  (0x21, 0x31, bytes(216)))]


def _proxy_uuid(name: str) -> str:
    """What the proxy has of Mojang for this name: some UUID that is not the one of offline mode."""
    return mc.offline_uuid("online:" + name)


def _proxy_said(name: str, address: str, uid: str | None = None, props: list | None = None, version: int = 1) -> bytes:
    """What Velocity forwards, without its signature."""
    props = PROXY_SKIN if props is None else props
    out = varint(version) + mc.mc_str(address) + bytes.fromhex(uid or _proxy_uuid(name)) + mc.mc_str(name) + varint(len(props))
    for key, value, signature in props:
        out += mc.mc_str(key) + mc.mc_str(value) + (b"\x00" if signature is None else b"\x01" + mc.mc_str(signature))
    return out


def _proxy_signed(said: bytes, secret: str = PROXY_SECRET) -> bytes:
    return hmac.new(secret.encode(), said, "sha256").digest() + said


def _proxy_velocity(srv: Server, answer: bytes | None) -> Client:
    """A connection of Velocity's, which answers the server's question with this."""
    c = srv.client()

    def says(channel: str, asked: bytes) -> bytes | None:
        assert (channel, asked) == ("velocity:player_info", b"\x01"), (channel, asked)
        return answer
    c.on_query = says
    return c


def _proxy_from(srv: Server, ip: str) -> Client:
    """A client that connects from this address of the machine's own (all of 127.0.0.0/8 are)."""
    connect = socket.create_connection
    socket.create_connection = lambda to, timeout=None: connect(to, timeout=timeout, source_address=(ip, 0))
    try:
        return srv.client()
    finally:
        socket.create_connection = connect


def _proxy_bungee(srv: Server, *parts: str, props: list | None = None, ip: str = "127.0.0.1") -> Client:
    """A connection of BungeeCord's: the address in its handshake is these parts, and the properties as JSON behind them."""
    c = _proxy_from(srv, ip)
    if props is not None:
        parts += (json.dumps([{"name": n, "value": v} | ({} if s is None else {"signature": s}) for n, v, s in props]),)
    c.host = "\0".join(parts)
    return c


def _proxy_refused(c: Client, name: str = "Whoever") -> dict:
    """A login that is turned away while it is one: what it is told."""
    try:
        c.login(name)
    except ConnectionRefusedError as e:
        c.expect_closed()
        return json.loads(str(e))
    finally:
        c.close()
    raise AssertionError(f"{name} is let in")


def _proxy_put_out(c: Client):
    while True:
        name, r = c.recv()
        if name == "keep_alive":
            c.send("keep_alive", r.take(8))
        if name == "disconnect":
            why = r.nbt()
            c.expect_closed()
            c.close()
            return why


def _proxy_header(version: int, source: str, port: int) -> bytes:
    """HAProxy's PROXY protocol: version 1, a line, or version 2, with something behind the addresses that nobody has to know (a TLV)."""
    v4 = ":" not in source
    to = "192.0.2.1" if v4 else "2001:db8::1"
    if version == 1:
        return f"PROXY {'TCP4' if v4 else 'TCP6'} {source} {to} {port} 25565\r\n".encode()
    family = socket.AF_INET if v4 else socket.AF_INET6
    rest = socket.inet_pton(family, source) + socket.inet_pton(family, to) + struct.pack(">HH", port, 25565) + b"\x04\x00\x03abc"
    return b"\r\n\r\n\x00\r\nQUIT\n" + bytes([0x21, 0x11 if v4 else 0x21]) + struct.pack(">H", len(rest)) + rest


@test(options=PROXY_VELOCITY)
def proxy_velocity_says_who_somebody_is(srv: Server):
    """Velocity is asked who comes, and what it says and signs is so: the name - not the one of `hello` -, the UUID, the textures, for the
    player and for everybody else, and the address in the log. `login` says that the server is an online one: a client shows faces, and
    sends its key for the chat, only then."""
    a = _proxy_velocity(srv, _proxy_signed(_proxy_said("Notch", "203.0.113.7")))
    j = join(a, "Whoever")
    assert (j["profile"]["name"], j["profile"]["uuid"], j["profile"]["props"]) == ("Notch", _proxy_uuid("Notch"), PROXY_SKIN), j["profile"]
    assert not j["profile"]["encrypted"]
    check_join(j, "Notch", online=True)
    srv.wait_log("Notch (203.0.113.7:")
    b = _proxy_velocity(srv, _proxy_signed(_proxy_said("Bob", "2001:db8::7", props=[])))
    j = join(b, "Bob")
    assert {t["name"]: (t["uuid"], t["props"]) for t in j["tab"]} == {"Notch": (_proxy_uuid("Notch"), PROXY_SKIN), "Bob": (_proxy_uuid("Bob"), [])}
    srv.wait_log("Bob (2001:db8::7:")
    # A token of BungeeGuard's that Velocity has among the properties is for other servers, and told to nobody.
    c = _proxy_velocity(srv, _proxy_signed(_proxy_said("Carol", "203.0.113.8", props=PROXY_SKIN + [("bungeeguard-token", "hush", "")])))
    j = join(c, "Carol")
    assert j["profile"]["props"] == PROXY_SKIN and {t["name"]: t["props"] for t in j["tab"]}["Carol"] == PROXY_SKIN, j["profile"]
    assert "a secret of these tests" not in srv.read_log()


@test(options=PROXY_VELOCITY)
def proxy_velocity_refuses_who_is_not_its_proxys(srv: Server):
    """Whoever connects by himself is told to go through Velocity; what is not signed with the secret, or is changed behind the signature,
    is nobody - and neither is what is signed and is no profile. Nothing is answered that was not asked, and the next one comes in."""
    good = _proxy_said("Notch", "203.0.113.7")
    signed = _proxy_signed(good)
    unverified = [good, signed[:31], signed[:32], _proxy_signed(good, "another secret"), _proxy_signed(good, ""),
                  signed[:-1] + bytes([signed[-1] ^ 1]), bytes([signed[0] ^ 1]) + signed[1:], signed + b"\x00",
                  _proxy_signed(good[:-1]), _proxy_signed(good + b"\x00"), _proxy_signed(b""),
                  _proxy_signed(_proxy_said("Notch", "203.0.113.7", version=2)), _proxy_signed(_proxy_said("Notch", "203.0.113.7", version=0)),
                  _proxy_signed(_proxy_said("Notch", "nowhere")), _proxy_signed(_proxy_said("Notch", "")),
                  _proxy_signed(_proxy_said("Notch", "203.0.113.7", uid="0" * 32)),
                  _proxy_signed(_proxy_said("Notch", "203.0.113.7", props=[("a", "b", None)] * 17)),
                  _proxy_signed(_proxy_said("SeventeenLetters.", "203.0.113.7"))]
    for answer in (None, b""):
        assert _proxy_refused(_proxy_velocity(srv, answer)) == PROXY_ONLY_VELOCITY, answer
    for i, answer in enumerate(unverified):
        assert _proxy_refused(_proxy_velocity(srv, answer)) == PROXY_UNVERIFIED, i
    told = _proxy_refused(_proxy_velocity(srv, _proxy_signed(_proxy_said("No name", "203.0.113.7"))))
    assert told["translate"] == "disconnect.genericReason" and "Invalid characters in username" in told["with"][0], told
    # The answer before the question, and one to another question.
    unexpected = tr("multiplayer.disconnect.unexpected_query_response")
    c = srv.client()
    c.handshake(2)
    c.send("custom_query_answer", varint(1) + b"\x01" + signed)
    assert json.loads(c.expect("login_disconnect").str()) == unexpected
    c.expect_closed()
    c = srv.client()
    c.handshake(2)
    c.send("hello", mc.mc_str("Whoever") + bytes(16))
    number = c.expect("custom_query").varint()
    c.send("custom_query_answer", varint(number + 1) + b"\x01" + signed)
    assert json.loads(c.expect("login_disconnect").str()) == unexpected
    c.expect_closed()
    # While the question is open nothing else goes on, and once it is answered no other answer is taken.
    illegal = lambda what: tr("disconnect.genericReason", "Internal Exception: java.lang.IllegalStateException: " + what)   # noqa: E731
    hello = mc.mc_str("Whoever") + bytes(16)
    for name, body, told in (("hello", hello, illegal("Unexpected hello packet")), ("key", mc.key_body(mc.X25519_HEAD + b"\x09" + bytes(31), bytes(32)), illegal("Unexpected key packet")),
                             ("login_acknowledged", b"", illegal("Unexpected login acknowledgement packet"))):
        c = srv.client()
        c.handshake(2)
        c.send("hello", hello)
        c.expect("custom_query")
        c.send(name, body)
        if name == "login_acknowledged":    # (what it would have switched on is, before it is asked whether it was its turn)
            c.threshold = 256
        assert json.loads(c.expect("login_disconnect").str()) == told, name
        c.expect_closed()
    other = _proxy_signed(_proxy_said("Mallory", "203.0.113.9"))
    for name, body, told in (("custom_query_answer", varint(number) + b"\x01" + other, unexpected),
                             ("custom_query_answer", varint(number) + b"\x01" + signed, unexpected),
                             ("hello", hello, illegal("Unexpected hello packet"))):
        c = srv.client()
        c.handshake(2)
        c.send("hello", hello)
        c.expect("custom_query")
        c.send("custom_query_answer", varint(number) + b"\x01" + signed)
        c.expect("setup_compression")       # (which begins behind `login_acknowledged`)
        r = c.expect("login_finished")
        assert (r.uuid(), r.str()) == (_proxy_uuid("Notch"), "Notch")
        c.send(name, body)
        assert json.loads(c.expect("login_disconnect").str()) == told, name
        c.expect_closed()
    # (An address is 1024 characters at the most where nobody forwards anything in it.)
    c = srv.client()
    c.handshake(1, host="x" * 1025)
    c.expect_closed()
    assert join(_proxy_velocity(srv, signed), "Whoever")["profile"]["name"] == "Notch"


@test(options=PROXY_VELOCITY)
def proxy_an_address_is_banned_and_not_the_proxy(srv: Server):
    """A ban by address is of the address that was forwarded: it puts out who plays from there, keeps out whoever comes from there next, and
    nobody else, though all of them have one address on the wire."""
    a, b = (_proxy_velocity(srv, _proxy_signed(_proxy_said(name, address))) for name, address in (("Alice", "203.0.113.7"), ("Bob", "203.0.113.8")))
    join(a, "Alice")
    join(b, "Bob")
    srv.console("ban-ip 203.0.113.7 enough")
    assert _proxy_put_out(a) == tr("multiplayer.disconnect.ip_banned")
    srv.typed()
    srv.typed()     # (the door has heard it by then: scenarios/access.py)
    carol = _proxy_signed(_proxy_said("Carol", "203.0.113.7"))
    assert _proxy_refused(_proxy_velocity(srv, carol)) == {"translate": "multiplayer.disconnect.banned_ip.reason", "with": ["enough"]}
    join(_proxy_velocity(srv, _proxy_signed(_proxy_said("Dave", "203.0.113.9"))), "Dave")
    pass_ticks((b,), lambda got: True)
    srv.console("pardon-ip 203.0.113.7")
    srv.typed()
    srv.typed()
    assert join(_proxy_velocity(srv, carol), "Carol")["profile"]["name"] == "Carol"


@test()
def proxy_the_whitelist_and_the_operators_are_by_the_forwarded_uuid():
    """Who is on the whitelist and who is an operator is whom the proxy brings - its UUID, not the one a name has in offline mode, nor whoever
    `hello` names: an operator's name there opens nothing, and gives nothing to somebody who may come in."""
    lists = tempfile.mkdtemp(prefix="lists-proxy-")
    dashed = lambda u: "-".join((u[:8], u[8:12], u[12:16], u[16:20], u[20:]))      # noqa: E731
    who = {name: {"uuid": dashed(_proxy_uuid(name)), "name": name} for name in ("Olga", "Alice")}
    for name, what in (("ops.json", [who["Olga"] | {"level": 4, "bypassesPlayerLimit": False}]), ("whitelist.json", [who["Alice"]])):
        with open(os.path.join(lists, name), "w") as f:
            json.dump(what, f)
    srv = Server(EXE, options=PROXY_VELOCITY, ops_file=os.path.join(lists, "ops.json"), white_list="true")
    try:
        def comes(name: str, uid: str) -> Client:
            return _proxy_velocity(srv, _proxy_signed(_proxy_said(name, "203.0.113.7", uid=uid)))
        not_listed = tr("multiplayer.disconnect.not_whitelisted")
        for name, uid, hello in (("Bob", _proxy_uuid("Bob"), "Bob"), ("Bob", _proxy_uuid("Bob"), "Olga"), ("Bob", _proxy_uuid("Bob"), "Alice"),
                                 ("Olga", _proxy_uuid("Bob"), "Olga"), ("Olga", mc.offline_uuid("Olga"), "Olga"),
                                 ("Alice", mc.offline_uuid("Alice"), "Alice")):
            assert _proxy_refused(comes(name, uid), hello) == not_listed, (name, uid, hello)
        o, a = comes("Olga", _proxy_uuid("Olga")), comes("Alice", _proxy_uuid("Alice"))
        assert join(o, "Whoever")["profile"]["name"] == "Olga"
        assert join(a, "Olga")["profile"]["name"] == "Alice"
        assert (o.permission_level, a.permission_level) == (4, 0), (o.permission_level, a.permission_level)
    finally:
        code = srv.stop()
        shutil.rmtree(lists, ignore_errors=True)
        assert code == 0, f"server exit code {code}\n{srv.read_log()}"


class _ProxyMojang(MockSessionServer):
    """api.mojang.com, whom names are asked of, in small letters: it knows everybody (_proxy_uuid)."""

    def __init__(self):
        super().__init__()
        self.names = names = []

        def do_GET(h):
            names.append(h.path.rpartition("/")[2])
            name = names[-1].capitalize()
            body = json.dumps({"id": _proxy_uuid(name), "name": name}).encode()
            h.send_response(200)
            h.send_header("Content-Length", str(len(body)))
            h.end_headers()
            h.wfile.write(body)
        self.httpd.RequestHandlerClass.do_GET = do_GET


@test()
def proxy_a_name_is_mojangs_as_the_proxy_has_it():
    """Behind a proxy that asks Mojang who somebody is, a name that has not been here is Mojang's to know, as in online mode; behind one that
    does not (proxy.online_mode) a name is its own profile, nobody is asked, and `login` says so."""
    for online in (True, False):
        mock = _ProxyMojang()
        srv = Server(EXE, options=PROXY_VELOCITY | {"proxy.online_mode": str(online).lower()}, profile_server=mock.url)
        try:
            uid = _proxy_uuid if online else mc.offline_uuid
            srv.console("ban Carol not her")
            dashed = "-".join((uid("Carol")[:8], uid("Carol")[8:12], uid("Carol")[12:16], uid("Carol")[16:20], uid("Carol")[20:]))
            bans = list_says(os.path.join(os.path.dirname(srv.ops_file), "banned-players.json"), bool)
            assert [(e["name"], e["uuid"]) for e in bans] == [("Carol", dashed)], bans
            assert mock.names == (["carol"] if online else []), mock.names
            srv.typed()
            srv.typed()
            told = _proxy_refused(_proxy_velocity(srv, _proxy_signed(_proxy_said("Carol", "203.0.113.7", uid=uid("Carol")))))
            assert told == {"translate": "multiplayer.disconnect.banned.reason", "with": ["not her"]}, told
            j = join(_proxy_velocity(srv, _proxy_signed(_proxy_said("Bob", "203.0.113.7", uid=uid("Bob")))), "Bob")
            assert j["login"]["online_mode"] is online and j["profile"]["uuid"] == uid("Bob")
            assert ("in OFFLINE mode itself" in srv.read_log()) is not online
        finally:
            code = srv.stop()
            mock.stop()
            assert code == 0, f"server exit code {code}\n{srv.read_log()}"


@test(options={"proxy.mode": "bungeecord", "proxy.trusted": "127.0.0.1,10.0.0.0/8"})
def proxy_bungeecord_says_who_somebody_is(srv: Server):
    """BungeeCord says it in the handshake, in thousands of letters if need be - to whoever listens, so only the addresses of proxy.trusted
    are listened to. Who comes without it is told what to set; a status is anybody's to ask for."""
    skin = [("textures", "x" * 9000 + "\u00fc", "s" * 1000), ("bungeeguard-token", "not asked for", "")]
    uid = _proxy_uuid("Alice")
    a = _proxy_bungee(srv, "play.example.org", "203.0.113.7", uid, props=skin)
    j = join(a, "Alice")
    # (A token is told to nobody, asked for or not.)
    assert (j["profile"]["name"], j["profile"]["uuid"], j["profile"]["props"]) == ("Alice", uid, skin[:1]), j["profile"]
    check_join(j, "Alice", online=True)
    srv.wait_log("Alice (203.0.113.7:")
    b = _proxy_bungee(srv, "", "2001:db8::7", _proxy_uuid("Bob"))
    j = join(b, "Bob")
    assert j["profile"]["uuid"] == _proxy_uuid("Bob") and j["profile"]["props"] == []
    assert {t["name"]: t["props"] for t in j["tab"]} == {"Alice": skin[:1], "Bob": []}

    host = "play.example.org"
    for parts in ((host,), (host, "203.0.113.7"), (host, "203.0.113.7", uid, "[]", "more")):
        assert _proxy_refused(_proxy_bungee(srv, *parts)) == PROXY_NOT_FORWARDED, parts
    for parts in ((host, "nowhere", uid), (host, "203.0.113.7", uid[:-1]), (host, "203.0.113.7", "0" * 32), (host, "203.0.113.7", uid, ""),
                  (host, "203.0.113.7", uid, "{}"), (host, "203.0.113.7", uid, "[1]"), (host, "203.0.113.7", uid, '[{"name":"a"}]'),
                  (host, "203.0.113.7", uid, json.dumps([{"name": "a", "value": "b"}] * 17)),
                  (host, "203.0.113.7", uid, json.dumps([{"name": "a", "value": "b", "signature": "s" * 1025}]))):
        assert _proxy_refused(_proxy_bungee(srv, *parts)) == PROXY_UNVERIFIED, parts
    assert _proxy_refused(_proxy_bungee(srv, host, "203.0.113.7", uid, ip="127.0.0.2")) == PROXY_NOT_THE_PROXY
    assert "127.0.0.2:" in srv.read_log() and "it is not in proxy.trusted" in srv.read_log()
    c = _proxy_from(srv, "127.0.0.2")
    c.handshake(1)
    c.send("status_request")
    assert json.loads(c.expect("status_response").str())["players"]["online"] == 2


@test(options={"proxy.mode": "bungeeguard", "proxy.tokens": "first token,second token", "proxy.trusted": "127.0.0.9"})
def proxy_bungeeguard_has_a_token(srv: Server):
    """The same with a token in the properties, which is proof enough, wherever it comes from: any one of proxy.tokens, once. It is told to
    nobody."""
    who = ("play.example.org", "203.0.113.7")
    a = _proxy_bungee(srv, *who, _proxy_uuid("Alice"), props=PROXY_SKIN + [("bungeeguard-token", "second token", "")])
    j = join(a, "Alice")
    assert j["profile"]["props"] == PROXY_SKIN and j["profile"]["uuid"] == _proxy_uuid("Alice"), j["profile"]
    j = join(_proxy_bungee(srv, *who, _proxy_uuid("Bob"), props=[("bungeeguard-token", "first token", None)]), "Bob")
    assert {t["name"]: t["props"] for t in j["tab"]} == {"Alice": PROXY_SKIN, "Bob": []}
    token = lambda *all: [("bungeeguard-token", t, "") for t in all]      # noqa: E731
    for props in (None, [], PROXY_SKIN, token("third token"), token(""), token("first token "), token("first token", "first token"),
                  token("first token", "third token")):
        assert _proxy_refused(_proxy_bungee(srv, *who, _proxy_uuid("Carol"), props=props), "Carol") == PROXY_UNVERIFIED, props
    assert _proxy_refused(srv.client()) == PROXY_NOT_FORWARDED
    assert "first token" not in srv.read_log() and "third token" not in srv.read_log()


@test(options={"proxy.haproxy": "true"})
def proxy_a_header_says_from_where(srv: Server):
    """HAProxy's header in front of all else, of either version and either kind of address, whole or a byte at a time: the connection is
    called by what it says - also by a ban -, or by its own address where the header says nothing. One without it is closed."""
    there = []      # (whose clients are kept: one that is forgotten has hung up)
    for i, (version, source) in enumerate(((1, "203.0.113.7"), (2, "203.0.113.8"), (1, "2001:db8::7"), (2, "2001:db8::8"))):
        c = srv.client()
        c.send_raw(_proxy_header(version, source, 41000 + i))
        check_join(join(c, f"Bot{i}"), f"Bot{i}")
        srv.wait_log(f"Bot{i} ({source}:{41000 + i}) joined")
        there.append(c)
    for i, header in enumerate(PROXY_SILENT):
        c = srv.client()
        own = c.sock.getsockname()[1]
        c.send_raw(header)
        join(c, f"Own{i}")
        srv.wait_log(f"Own{i} (127.0.0.1:{own}) joined")
        there.append(c)
    hs = varint(META["protocol"]) + mc.mc_str("localhost") + struct.pack(">H", 25565) + varint(1)
    ping = varint(len(hs) + 1) + b"\x00" + hs + varint(1) + b"\x00"
    for version in (1, 2):
        header = _proxy_header(version, "203.0.113.9", 41009)
        for cut in (header + ping, header[:-1], header):        # with what follows it; in two; a byte at a time
            c = srv.client()
            if cut == header:
                for b in header:
                    c.send_raw(bytes([b]))
                    time.sleep(0.001)
            else:
                c.send_raw(cut)
                time.sleep(0.005)
            c.send_raw((header + ping)[len(cut):])
            c.state = "status"
            assert json.loads(c.expect("status_response").str())["players"]["online"] == len(there)
    line = _proxy_header(1, "203.0.113.9", 41009)
    for wrong in (ping, line.replace(b"TCP4", b"TCP5"), line.replace(b"TCP4", b"TCP6"), line.replace(b"41009", b"65536"), b"PROXY " + b"x" * 101,
                  _proxy_header(2, "203.0.113.9", 1).replace(b"QUIT\n\x21", b"QUIT\n\x31"), b"\r\n\r\n\x00\r\nQUIT\n\x21\x11\x00\x0b" + bytes(11)):
        c = srv.client()
        c.send_raw(wrong)
        c.expect_closed()
        assert not c.buf, (wrong, c.buf)
    srv.console("ban-ip 203.0.113.7")
    srv.typed()
    srv.typed()
    c = srv.client()
    c.send_raw(_proxy_header(2, "203.0.113.7", 41010))
    assert _proxy_refused(c, "Carol")["translate"] == "multiplayer.disconnect.banned_ip.reason"


@test()
def proxy_a_header_is_taken_of_the_proxy_alone():
    """Of an address that is not in proxy.trusted no header is taken: it is closed, whatever it wants. In online mode the header stands in
    front of what is encrypted. And where BungeeCord is behind HAProxy it is asked whether BungeeCord's own address is trusted - which the
    header says -: whoever comes by HAProxy straight is not."""
    mock = MockSessionServer()
    srv = Server(EXE, options={"proxy.haproxy": "true", "proxy.trusted": "127.0.0.2"}, online_mode="true", session_server=mock.url)
    try:
        c = srv.client()
        c.send_raw(_proxy_header(1, "203.0.113.7", 41000))
        c.expect_closed()
        assert not c.buf and "it is not in proxy.trusted" in srv.read_log()
        c = _proxy_from(srv, "127.0.0.2")
        c.send_raw(_proxy_header(1, "203.0.113.7", 41000))
        check_join(join(c, "Notch", online=True), "Notch", online=True)
        srv.wait_log("Notch (203.0.113.7:41000) joined")
        assert srv.stop() == 0, srv.read_log()
        srv = Server(EXE, options={"proxy.haproxy": "true", "proxy.mode": "bungeecord"})
        forwarded = "\0".join(("play.example.org", "203.0.113.8", _proxy_uuid("Alice")))
        for source, ok in (("203.0.113.7", False), ("127.0.0.3", True)):
            c = srv.client()
            c.send_raw(_proxy_header(2, source, 41000))
            c.host = forwarded
            if ok:
                assert join(c, "Alice")["profile"]["uuid"] == _proxy_uuid("Alice")
                srv.wait_log("Alice (203.0.113.8:41000) joined")
            else:
                assert _proxy_refused(c, "Alice") == PROXY_NOT_THE_PROXY
        # A header that does not say from where: HAProxy is trusted to send it, and not to bring anybody. (A status is anybody's.)
        for header in PROXY_SILENT:
            c = srv.client()
            c.send_raw(header)
            c.host = forwarded
            assert _proxy_refused(c, "Alice") == PROXY_NOT_THE_PROXY, header
        assert "it is not known from where it comes" in srv.read_log()
        c = srv.client()
        c.send_raw(PROXY_SILENT[0])
        c.handshake(1)
        c.send("status_request")
        c.expect("status_response")
    finally:
        code = srv.stop()
        mock.stop()
        assert code == 0, f"server exit code {code}\n{srv.read_log()}"


@test(options=PROXY_VELOCITY)
def proxy_twenty_join_at_once(srv: Server):
    """Twenty logins at a time on one proxy: each is who the proxy says of it, and nobody else."""
    errors, clients = [], {}

    def one(i: int) -> None:
        try:
            name = f"Bot{i:02d}"
            c = _proxy_velocity(srv, _proxy_signed(_proxy_said(name, f"203.0.113.{i}", props=[("number", str(i), None)])))
            j = join(c, "Whoever")
            assert (j["profile"]["name"], j["profile"]["uuid"], j["profile"]["props"]) == (name, _proxy_uuid(name), [("number", str(i), None)])
            clients[name] = c
        except Exception as e:  # noqa: BLE001
            errors.append(f"{i}: {e!r}")
    threads = [threading.Thread(target=one, args=(i,)) for i in range(20)]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    assert not errors, errors
    log = srv.read_log()
    for i in range(20):
        assert f"Bot{i:02d} (203.0.113.{i}:" in log, i
    pass_ticks(tuple(clients.values()), lambda got: True)


@test()
def proxy_a_start_that_would_trust_anybody():
    """A server does not start whose options leave the door open or let nobody in: with online-mode, without a secret or a token, with a net
    that is none. It says which option, and never what a secret is. A secret in a file is read as Velocity writes it."""
    def why(online: str = "false", **options) -> str:
        srv = None
        try:
            srv = Server(EXE, options={"proxy." + k: v for k, v in options.items()}, online_mode=online)
        except RuntimeError as e:
            assert "server exited with 1" in str(e), e
            return str(e)
        finally:
            if srv:
                srv.stop()
        raise AssertionError(f"it starts: {options}")

    where = tempfile.mkdtemp(prefix="secrets-")
    try:
        paths = {}
        for name, what in (("good", PROXY_SECRET + "\n"), ("empty", "\r\n")):
            paths[name] = os.path.join(where, name)
            with open(paths[name], "w", encoding="utf-8", newline="") as f:
                f.write(what)
        for said, online, options in (("online-mode is to be false", "true", {"mode": "velocity", "secret": "hush"}),
                                      ("online-mode is to be false", "true", {"mode": "bungeecord"}),
                                      ("proxy.secret_file is to name", "false", {"mode": "velocity"}),
                                      ("both set", "false", {"mode": "velocity", "secret": "hush", "secret_file": paths["good"]}),
                                      (paths["empty"] + ": it is empty", "false", {"mode": "velocity", "secret_file": paths["empty"]}),
                                      ("there is no such file", "false", {"mode": "velocity", "secret_file": paths["good"] + "er"}),
                                      ("proxy.tokens is to have", "false", {"mode": "bungeeguard"}),
                                      ("a secret is set, which nobody", "false", {"secret": "hush"}),
                                      ("a secret is set, which nobody", "false", {"secret_file": paths["good"]}),
                                      ("a secret is set, which nobody", "false", {"mode": "bungeecord", "secret": "hush"}),
                                      ("proxy.tokens are set, which nobody", "false", {"mode": "bungeecord", "tokens": "hush"}),
                                      ("proxy.tokens are set, which nobody", "false", {"mode": "velocity", "secret": "a", "tokens": "hush"}),
                                      ("a net with everybody in it", "false", {"mode": "bungeecord", "trusted": "::1,0.0.0.0/0"}),
                                      ("proxy.trusted is empty", "false", {"mode": "bungeecord", "trusted": ""}),
                                      ("proxy.trusted is empty", "false", {"haproxy": "true", "trusted": ""}),
                                      ("'10.0.0.0/33' is no address and no net", "false", {"mode": "bungeecord", "trusted": "::1,10.0.0.0/33"})):
            log = why(online, **options)
            assert said in log and "hush" not in log, (options, log)
        srv = Server(EXE, options={"proxy.mode": "velocity", "proxy.secret_file": paths["good"]})
        try:
            assert join(_proxy_velocity(srv, _proxy_signed(_proxy_said("Notch", "203.0.113.7"))), "Notch")["profile"]["name"] == "Notch"
        finally:
            assert srv.stop() == 0, srv.read_log()
        # Velocity's own mode "bungeeguard": the token is its secret, and the file of the one is that of the other.
        srv = Server(EXE, options={"proxy.mode": "bungeeguard", "proxy.secret_file": paths["good"]})
        try:
            at = ("play.example.org", "203.0.113.7", _proxy_uuid("Notch"))
            c = _proxy_bungee(srv, *at, props=[("bungeeguard-token", PROXY_SECRET, "")])
            assert join(c, "Notch")["profile"]["uuid"] == _proxy_uuid("Notch")
            c = _proxy_bungee(srv, *at, props=[("bungeeguard-token", PROXY_SECRET + "\n", "")])
            assert _proxy_refused(c, "Notch") == PROXY_UNVERIFIED
        finally:
            assert srv.stop() == 0, srv.read_log()
        # With a header alone everybody may be trusted, and the log says what comes of it.
        srv = Server(EXE, options={"proxy.haproxy": "true", "proxy.trusted": "0.0.0.0/0"})
        try:
            assert "no ban by address holds" in srv.read_log()
        finally:
            assert srv.stop() == 0, srv.read_log()
    finally:
        shutil.rmtree(where, ignore_errors=True)
