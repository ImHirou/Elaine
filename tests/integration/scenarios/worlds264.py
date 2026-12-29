# SPDX-License-Identifier: GPL-3.0-or-later
# A world of an older version of the game (docs/conventions/what-is-kept-on-disk.md, "Files of an older version"): one that the server of 26.3 made
# and saved (tests/integration/kept_world.py), opened by this one. What each kind of file is read as, byte for byte, is the units' to say
# (tests/unit/older_files_test.cpp, older_cells_test.cpp).
import zipfile

import kept_world

OLDER = os.path.join(os.path.dirname(os.path.abspath(kept_world.__file__)), "data", "world_26_3")
OLDER_ARGS = dict(generate_nether_and_end="false", view_distance=2, simulation_distance=2)


def _older_world(path: str) -> list:
    """The world of 26.3, laid out there; what 26.3 answered of it."""
    with zipfile.ZipFile(OLDER + ".zip") as z:
        z.extractall(path)
    with open(OLDER + ".json", encoding="utf-8") as f:
        return json.load(f)


def _older_tag(text: str):
    """What /data writes, without the order of a compound's keys: a compound as a dict, a list as a list, all else as it is written."""
    token = re.compile(r'\s*("(?:[^"\\]|\\.)*"|\'(?:[^\'\\]|\\.)*\'|[{}\[\]:,;]|[^\s{}\[\]:,;"\']+)')
    at = 0

    def take(peek: bool = False) -> str:
        nonlocal at
        m = token.match(text, at)
        if not peek:
            at = m.end()
        return m[1]

    def value():
        t = take()
        if t == "{":
            out = {}
            while (t := take()) != "}":
                if t != ",":
                    assert take() == ":", text[at - 20:at + 20]
                    out[t.strip('"')] = value()
            return out
        if t == "[":
            out = []
            while (t := take(peek=True)) != "]":
                if t in ",;":
                    take()
                else:
                    out.append(value())
            take()
            return out
        return t
    return value()


def _older_said(answer: str):
    """An answer to be compared: its words, and the tag behind them."""
    head, colon, tag = answer.partition(": ")
    return (head, _older_tag(tag)) if colon and "following" in head else answer


def _older_now(tag):
    """What 26.4 has of what 26.3 had: a sound that a component does not name is none now, so what was the default is named
    (DefaultComponentSoundRemainderFix), and the sound that was silence is none. A jukebox has one property more."""
    if isinstance(tag, list):
        return [_older_now(v) for v in tag]
    if not isinstance(tag, dict):
        return tag
    out = {k: _older_now(v) for k, v in tag.items()}
    if out.get("id") == '"minecraft:jukebox"' and "properties" in out:
        out["properties"]["playlist_mode"] = '"false"'      # (a block's state has it now, and what was a jukebox is none that goes through a playlist)
    for component, sounds in (("minecraft:consumable", {"sound": "entity.generic.eat"}),
                              ("minecraft:equippable", {"equip_sound": "item.armor.equip_generic", "shearing_sound": "item.shears.snip"})):
        for key, was in sounds.items() if component in out else ():
            if out[component].setdefault(key, f'"minecraft:{was}"') == '"minecraft:intentionally_empty"':
                del out[component][key]
    return out


def _older_differs(srv, asked: list) -> list:
    """What is answered to the questions now, where it is not what 26.3 had: (question, then, now)."""
    out = []
    for (question, then), now in zip(asked, kept_world.ask(srv, [q for q, _ in asked])):
        was, is_ = _older_said(then), _older_said(now)
        if isinstance(was, tuple):
            was = (was[0], _older_now(was[1]))
        if was != is_:
            out.append((question, was, is_))
    return out


def _older_join(srv) -> Client:
    b = srv.client()
    join(b, "Bob", view=2)
    b.send("player_loaded")
    _worlds_waits(b, lambda: b.chunk_center is not None and set(mc.view_chunks(*b.chunk_center, 2)) <= set(b.chunks), "Bob's chunks are here")
    return b


def _older_ticks(c: Client, ticks: int) -> None:
    """So many ticks go by, whatever they bring."""
    for n in range(ticks):
        c.send("ping_request", struct.pack(">q", n))
        while c.recv()[0] != "pong_response":
            pass


@test()
def older_a_world_of_26_3_has_all_it_had():
    """Its blocks by their names and states, what is in its chests, on its signs, in its hives; who stands in it and what they wear; a player with
    a boat under them, thirty levels, what they carry and keep, what works on them and where they come back to; where a bell, a bed and a
    lightning rod are found; the biome of the blocks about an edge between two chunks. What it was in the middle of goes on. And all of it is there again
    after a restart, of files that are of this version by then; and the world says that it is."""
    with tempfile.TemporaryDirectory() as path:
        asked = _older_world(path)
        srv = Server(EXE, world=path, **OLDER_ARGS)
        try:
            assert "saved by an older version of the game" in srv.read_log(), srv.read_log()
            srv.console("tick freeze")
            srv.typed()
            b = _older_join(srv)
            other = _older_differs(srv, asked)
            assert not other, "\n".join(map(str, other))
            # Water, lava and a repeater were due to do something, and do.
            goes_on = ["execute if block 3 -53 4 water", "execute if block 9 -53 4 lava", "execute unless block 20 -60 4 repeater[powered=false]"]
            assert kept_world.ask(srv, goes_on) == ["Test failed"] * 3
            goes_on[2] = "execute if block 20 -60 4 repeater[powered=true]"
            srv.console("tick unfreeze")
            srv.typed()
            _older_ticks(b, 40)
            assert kept_world.ask(srv, goes_on) == ["Test passed"] * 3
        finally:
            code = srv.stop()
        assert code == 0, srv.log_text[-2000:]
        with open(os.path.join(path, "world.json"), encoding="utf-8") as f:
            assert json.load(f)["data_version"] == mc.META["world_version"]
        srv = Server(EXE, world=path, **OLDER_ARGS)
        try:
            assert "older version" not in srv.read_log(), srv.read_log()
            srv.console("tick freeze")
            srv.typed()
            b = _older_join(srv)
            other = _older_differs(srv, asked)
            assert not other, "\n".join(map(str, other))
        finally:
            code = srv.stop()
        assert code == 0, srv.log_text[-2000:]


@test()
def older_a_world_of_no_version_that_is_known_is_refused():
    """One of a version that is to come, one of a snapshot between two; and one of 26.3 that is only read while what is kept of players is written:
    26.3 would open it again and take their files for none. The server does not start, says why, and has written nothing."""
    with tempfile.TemporaryDirectory() as path:
        _older_world(path)
        meta = os.path.join(path, "world.json")
        with open(meta, encoding="utf-8") as f:
            was = json.load(f)
        assert was["data_version"] == 5023, was["data_version"]

        def refused(version: int, words: str, **args) -> None:
            text = json.dumps({**was, "data_version": version})
            with open(meta, "w", encoding="utf-8") as f:
                f.write(text)
            try:
                srv = Server(EXE, world=path, **OLDER_ARGS, **args)
            except RuntimeError as e:
                assert "server exited with" in str(e) and words in str(e), e
            else:
                srv.stop()
                raise AssertionError(f"a world of data version {version} was opened")
            with open(meta, encoding="utf-8") as f:
                assert f.read() == text
        refused(mc.META["world_version"] + 1, "reads no newer one")
        refused(5100, "does not know that one")
        refused(5023, "saved by an older version of the game, and it is only read", options={"saving.world": "false"})
