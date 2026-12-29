# SPDX-License-Identifier: GPL-3.0-or-later
# The login of 26.4: the key exchange of an online server, when each side goes over to what was agreed on, what is refused and in which
# form it is told, and what a client says behind the host of its handshake. (The keys themselves: tests/unit/login_test.cpp, against the
# jar's; here both ends are, each by its own code.) Run in the names of run.py.

from contextlib import contextmanager as _login264_manager


@_login264_manager
def _login264_online(**args):
    """A server in online mode, and who answers for Mojang."""
    mock = MockSessionServer()
    srv = Server(EXE, online_mode="true", session_server=mock.url, **args)
    try:
        yield srv, mock
    finally:
        mock.gate.set()
        code = srv.stop()
        mock.stop()
        assert code == 0, f"server exit code {code}\n{srv.read_log()[-3000:]}"


def _login264_shown(srv: Server, name: str = "Notch") -> tuple:
    """A client that has said who it is, and the server's `key`, which it has not answered."""
    c = srv.client()
    c.handshake(2)
    c.send("hello", mc.mc_str(name) + bytes(16))
    return c, c.expect("key")


def _login264_threw(what: str) -> dict:
    return tr("disconnect.genericReason", "Internal Exception: java.lang.IllegalStateException: " + what)


def _login264_told(c: Client, told: dict, what) -> None:
    said = json.loads(c.expect("login_disconnect").str())
    assert said == told, (what, said)
    c.expect_closed()


@test()
def login264_each_side_goes_over_with_its_answer():
    """`apply_options` comes in the clear and so does its answer; behind them all is enciphered, each way with a key of its own. What
    follows up to `login_acknowledged` is not deflated, though `setup_compression` was said; what is behind it is. Mojang was asked with
    what this client made of the keys, once."""
    with _login264_online() as (srv, mock):
        c, r = _login264_shown(srv)
        shown = c.answer_key("Notch", r)
        assert (shown["server"], shown["should_authenticate"], len(shown["server_key"])) == ("server", True, 44), shown
        r = c.expect("apply_options")
        assert r.u8() == mc.ENCRYPTION and c.dec is None
        r.done()
        assert [(q["username"], q["serverId"]) for _, q in mock.requests] == [(["Notch"], [shown["hash"]])], mock.requests
        assert re.fullmatch("[0-9A-V]{40}", shown["hash"]), shown["hash"]
        c.apply_options(mc.ENCRYPTION, "options_applied")
        r = c.expect("setup_compression")
        assert r.varint() == 256
        r.done()
        r = c.expect("login_finished")
        assert (r.uuid(), r.str(), r.varint()) == ("069a79f444e94726a5befca90e38aaf5", "Notch", 1)
        assert (r.str(), r.str(), r.bool(), r.str()) == ("textures", "dGV4", True, "c2ln")
        r.take(16)
        assert r.u8() == mc.COMPRESSION
        r.done()
        assert (c.stored, c.deflated, c.threshold) == (0, 0, -1)
        c.apply_options(mc.COMPRESSION, "login_acknowledged", 256)
        c.state = "configuration"
        c.configure()
        assert c.stored > 0 and c.deflated > 0, (c.stored, c.deflated)
        assert c.expect("login").i32() > 0


@test()
def login264_nothing_is_deflated_that_was_not_agreed_on():
    """With compression off there is no `setup_compression`, and `login_finished` switches on nothing: enciphered it is all the same."""
    with _login264_online(network_compression_threshold=-1) as (srv, _):
        c = srv.client()
        check_join(join(c, "Notch", online=True), "Notch", online=True)
        assert (c.threshold, c.stored, c.deflated) == (-1, 0, 0) and c.enc and c.dec


@test()
def login264_a_key_that_is_none_is_refused():
    """What cannot be read as a public key, or is cut short, does not decode. A key of another curve, a point with which every secret is
    nought, and a signature that is not of these very keys, this name, this salt and this version are a protocol error. All of it is said in
    the clear; Mojang is asked about none of them, and the next one comes in."""
    with _login264_online() as (srv, mock):
        me, base = os.urandom(32), b"\x09" + bytes(31)
        public = mc.X25519_HEAD + mc.x25519(me, base)
        error = _login264_threw("Protocol error")
        other_curve = bytes.fromhex("3042300506032b656f033900") + bytes(range(1, 57))
        for what, key, signature, told in (
                ("no key", b"", bytes(32), not_decoded("key")), ("noise", b"\x00", bytes(32), not_decoded("key")),
                ("a byte too few", public[:-1], bytes(32), not_decoded("key")), ("a byte too many", public + b"\x00", bytes(32), not_decoded("key")),
                ("Ed25519", public.replace(b"\x2b\x65\x6e", b"\x2b\x65\x70", 1), bytes(32), not_decoded("key")),
                ("a signature cut short", public, bytes(31), not_decoded("key")), ("a signature and a byte", public, bytes(33), not_decoded("key")),
                ("X448", other_curve, bytes(32), error), ("a point of nought", mc.X25519_HEAD + bytes(32), bytes(32), error),
                ("the point at one", mc.X25519_HEAD + b"\x01" + bytes(31), bytes(32), error), ("no signature", public, bytes(32), error)):
            c, _ = _login264_shown(srv)
            c.send("key", mc.key_body(key, signature))
            _login264_told(c, told, what)
        for what in ("name", "salt", "protocol", "server", "authenticates", "a bit"):
            c, r = _login264_shown(srv)
            salt, server, server_key, _ = r.i64(), r.str(), r.byte_array(), r.bool()
            keys = mc.SessionKeys(me, server_key, "servex" if what == "server" else server, "Notcg" if what == "name" else "Notch",
                                  salt ^ (what == "salt"), META["protocol"] - (what == "protocol"), what != "authenticates")
            last = keys.signature[-1] ^ (what == "a bit")
            c.send("key", mc.key_body(keys.public, keys.signature[:-1] + bytes([last])))
            _login264_told(c, error, what)
        assert srv.read_log().count("Signature mismatch, potential tampering detected!") == 7, srv.read_log()[-3000:]
        assert mock.requests == []
        check_join(join(srv.client(), "Notch", online=True), "Notch", online=True)


@test()
def login264_out_of_its_turn():
    """Each packet of the login where another was due, in every state an online login has: what it is told, and in which form - in the clear
    until `options_applied`, enciphered from there on, and in a frame of the deflated kind where `login_acknowledged` came too soon."""
    unexpected = tr("multiplayer.disconnect.unexpected_query_response")
    hello, key, applied, acknowledged = (_login264_threw(f"Unexpected {what} packet") for what in
                                         ("hello", "key", "acknowledgement", "login acknowledgement"))
    a_key = mc.key_body(mc.X25519_HEAD + b"\x09" + bytes(31), bytes(32))
    cases = {"hello": (mc.mc_str("Notch") + bytes(16), hello), "key": (a_key, key), "options_applied": (b"", applied),
             "login_acknowledged": (b"", acknowledged), "custom_query_answer": (varint(1) + b"\x00", unexpected),
             "cookie_response": (mc.mc_str("minecraft:crumb") + b"\x00", unexpected)}
    with _login264_online() as (srv, mock):
        for state, due in (("KEY", "key"), ("AUTHENTICATING", None), ("APPLYING_ENCRYPTION", "options_applied"),
                           ("PROTOCOL_SWITCHING", "login_acknowledged")):
            for name, (body, told) in cases.items():
                if name == due:
                    continue
                mock.gate.clear() if state == "AUTHENTICATING" else mock.gate.set()
                c, r = _login264_shown(srv)
                if state != "KEY":
                    c.answer_key("Notch", r)
                if state in ("APPLYING_ENCRYPTION", "PROTOCOL_SWITCHING"):
                    assert c.expect("apply_options").u8() == mc.ENCRYPTION
                if state == "PROTOCOL_SWITCHING":
                    c.apply_options(mc.ENCRYPTION, "options_applied")
                    c.expect("setup_compression")
                    c.expect("login_finished")
                c.send(name, body)
                if name == "login_acknowledged":
                    c.threshold = 256
                _login264_told(c, told, (state, name))
                assert (c.enc is not None) == (state == "PROTOCOL_SWITCHING")
                mock.gate.set()


@test()
def login264_who_may_not_come_in_is_told_enciphered():
    """Who may come in is asked when both sides encipher, and the answer is enciphered and not deflated; what Mojang says of somebody comes
    before that, in the clear."""
    with _login264_online(max_players=1) as (srv, _):
        first = srv.client()        # (one that nobody holds has hung up)
        join(first, "First", online=True)
        for name, told, enciphered in (("Second", "server_full", True), ("Denied", "unverified_username", False)):
            c = srv.client()
            try:
                c.login(name, online=True)
                raise AssertionError(f"{name} is let in")
            except ConnectionRefusedError as e:
                assert json.loads(str(e)) == tr("multiplayer.disconnect." + told), e
            assert (c.enc is not None, c.threshold, c.stored) == (enciphered, -1, 0), name
            c.expect_closed()


@test()
def login264_a_player_keeps_the_name_it_said():
    """The session server says whose profile it is by a UUID; what name it calls them by, if any, is nothing to go by: the player has the
    one it logged in with, for itself and for everybody else (authlib: "new GameProfile(response.id(), profileName, ...)")."""
    with _login264_online() as (srv, mock):
        mock.called = {"Notch": "nOTCH", "Alice": None}
        kept = []
        for name in ("Notch", "Alice"):
            c = srv.client()
            kept.append(c)
            j = join(c, name, online=True)
            assert j["profile"]["name"] == name and j["profile"]["props"] == [("textures", "dGV4", "c2ln")], j["profile"]
            check_join(j, name, online=True)
        assert {t["name"] for t in j["tab"]} == {"Notch", "Alice"}, j["tab"]
        assert kept[0]


@test()
def login264_what_comes_in_one_piece_is_read_as_it_was_written():
    """A client writes the answer that switches something on and what follows it - which is in the new form - into one piece: behind
    `login_acknowledged` its brand, its mods and its options, deflated (handleLoginFinished), and here behind `options_applied` what is
    enciphered already. Whatever is behind the packet that switches is read in the new form, and nothing before it: the view is the one
    that those options ask for."""
    options = mc.mc_str("en_us") + struct.pack(">b", 5) + varint(0) + b"\x01\x7f" + varint(1) + b"\x00\x01" + varint(0)
    brand, mods = mc.mc_str("minecraft:brand") + mc.mc_str("vanilla" * 60), mc.mc_str("minecraft:mod_list") + varint(0)

    def switched(c: Client, threshold: int) -> bytes:
        """`login_acknowledged` and what a client writes behind it, as one piece."""
        piece = c.frame("login_acknowledged")
        c.threshold, c.state = threshold, "configuration"
        return piece + c.frame("custom_payload", brand) + c.frame("custom_payload", mods) + c.frame("client_information", options)

    def comes_in(c: Client) -> None:
        c.configure(introduced=True)
        assert c.stored > 0 and c.deflated > 0
        c.entity_id = mc.parse_login(c.expect("login"))["entity_id"]

        def take_until(done) -> None:
            name = ""
            while not done(name):
                name, r = c.recv_any()
                if name != "pong_response":
                    c.take(name, r)
        take_until(lambda _: c.chunk_center and mc.view_chunks(*c.chunk_center, 5) <= set(c.chunks))
        for i in range(5):          # (of a wider view more would have come by then)
            c.send("ping_request", struct.pack(">q", i))
            take_until(lambda name: name == "pong_response")
        assert set(c.chunks) == mc.view_chunks(*c.chunk_center, 5), len(c.chunks)
    with _login264_online() as (srv, _):
        for early in (False, True):
            c, r = _login264_shown(srv, "Early" if early else "Notch")
            c.answer_key("Early" if early else "Notch", r)
            assert c.expect("apply_options").u8() == mc.ENCRYPTION
            if early:       # (vanilla's server looks at the door a tick later, and would refuse the second: no client does this)
                keys = c.keys
                piece = c.frame("options_applied")
                c.dec, enc = mc.Cfb8(keys.to_client, keys.client_iv, False), mc.Cfb8(keys.to_server, keys.server_iv, True)
                c.sock.sendall(piece + enc.update(switched(c, 256)))
                c.enc, c.threshold, c.state = enc, -1, "login"
            else:
                c.apply_options(mc.ENCRYPTION, "options_applied")
            assert c.expect("setup_compression").varint() == 256
            c.expect("login_finished")
            if early:
                c.threshold, c.state = 256, "configuration"
            else:
                c.send_raw(switched(c, 256))
            comes_in(c)
    srv = Server(EXE)
    try:
        c = srv.client()
        c.handshake(2)
        c.send("hello", mc.mc_str("Alice") + bytes(16))
        assert c.expect("setup_compression").varint() == 256
        c.expect("login_finished")
        c.send_raw(switched(c, 256))
        comes_in(c)
    finally:
        code = srv.stop()
        assert code == 0, f"server exit code {code}\n{srv.read_log()[-3000:]}"


@test()
def login264_an_answer_that_comes_too_late_is_nobodys():
    """Who is refused while Mojang is asked about them is told why once, and that is the end of it: what Mojang says of them then is told to
    nobody, and is not in the log. (Whether it has come by the time that others are through with their login is likely, not certain: this
    may pass over a server that gets it wrong, and never fails over one that does not.)"""
    with _login264_online(net_threads=1) as (srv, mock):
        mock.gate.clear()
        kept = []       # (one that is let go of hangs up, and nothing is told to it whatever comes)
        for name in ("Denied", "Broken"):
            c, r = _login264_shown(srv, name)
            c.answer_key(name, r)
            c.send("options_applied")
            assert json.loads(c.expect("login_disconnect").str()) == _login264_threw("Unexpected acknowledgement packet")
            deadline = time.time() + 20
            while len(mock.requests) <= len(kept):
                assert time.time() < deadline, "the session server was not asked"
                time.sleep(0.01)
            c.expect_closed()
            assert not c.buf, c.buf
            kept.append(c)
        mock.gate.set()
        for name in ("Ann", "Ben", "Cid"):
            check_join(join(srv.client(), name, online=True), name, online=True)
        log = srv.read_log()
        assert "login of 'Denied' refused" not in log and "login of 'Broken' refused" not in log, log[-3000:]


@test()
def login264_a_key_is_shown_for_a_while():
    """All that log in within key-rotation-period-seconds are shown one key, with a salt each; with nought there each is shown its own."""
    for seconds, keys in ((3600, 1), (0, 3)):
        with _login264_online(key_rotation_period_seconds=seconds) as (srv, _):
            shown = [c.answer_key("Notch", r) for c, r in (_login264_shown(srv) for _ in range(3))]
            assert len({s["server_key"] for s in shown}) == keys and len({s["salt"] for s in shown}) == 3, shown


@test(status_contact_details='ask "Al"\\, or Bo')
def login264_a_status_says_whom_to_ask(srv: Server):
    """status-contact-details is the status's `contact`. And the host of a handshake may have 1024 letters, of whatever script."""
    for host in ("localhost", "x" * 1024, "\u4e16" * 1024):
        c = srv.client()
        c.handshake(1, host=host)
        c.send("status_request")
        assert json.loads(c.expect("status_response").str())["contact"] == 'ask "Al"\\, or Bo'
    c = srv.client()
    c.handshake(1, host="\u4e16" * 1025)
    c.expect_closed()
    assert not c.buf, c.buf


@test(allowed_connection_ids="lobby, b c,")
def login264_who_names_no_id_is_not_heard(srv: Server):
    """With allowed-connection-ids whoever does not name one of them behind its host is closed without a word, whether it wants to log in or
    the status; the last that is named counts, and what cannot be read is none."""
    for host in ("localhost", "localhost?", "localhost?_id", "localhost?_id=Lobby", "localhost?id=lobby", "localhost?_id=lobby&_id=x",
                 "localhost?_id=lobby&x=%4", "lobby"):
        for intent in (1, 2, 3):
            c = srv.client()
            c.handshake(intent, host=host)
            c.expect_closed()
            assert not c.buf, (host, intent, c.buf)
    assert "it names no id of allowed-connection-ids" in srv.read_log()
    for host in ("localhost?_id=lobby", "localhost?a=1&_id=x&_id=b+c&z", "?%5fid=%6cobby"):
        c = srv.client()
        c.handshake(1, host=host)
        c.send("status_request")
        c.expect("status_response")
    c = srv.client()
    c.host = "localhost?_id=b%20c"
    check_join(join(c, "Alice"), "Alice")


@test(options={"proxy.mode": "bungeecord"}, allowed_connection_ids="lobby")
def login264_an_id_stands_before_what_a_proxy_forwards(srv: Server):
    """BungeeCord writes behind what the client said, with a NUL between: the id is looked for in front of that."""
    for said, ok in (("play.example.org?_id=lobby", True), ("play.example.org", False), ("play.example.org?_id=lobb", False)):
        c = srv.client()
        c.host = "\0".join((said, "203.0.113.7", mc.offline_uuid("Alice")))
        if ok:
            assert join(c, "Alice")["profile"]["name"] == "Alice"
            continue
        c.handshake(2, host=c.host)
        c.expect_closed()
        assert not c.buf, (said, c.buf)
