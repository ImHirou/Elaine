# SPDX-License-Identifier: GPL-3.0-or-later
# A world of an older version of the game (docs/conventions/what-is-kept-on-disk.md, "Files of an older version"): one that the server of 26.3 made
# and saved, or that of 26.4 (tests/integration/kept_world.py), opened by this one. What each kind of file is read as, byte for byte, is the units' to say
# (tests/unit/older_files_test.cpp, older_cells_test.cpp).
import zipfile

import kept_world

OLDER = os.path.join(os.path.dirname(os.path.abspath(kept_world.__file__)), "data", "world_")
OLDER_ARGS = dict(generate_nether_and_end="false", view_distance=2, simulation_distance=2)


def _older_world(path: str, which: str = "26_3", only=None) -> list:
    """The world of that version, laid out there - or `only` those of its files, as if of a copy of before; what that version answered of it."""
    with zipfile.ZipFile(OLDER + which + ".zip") as z:
        z.extractall(path, only and [n for n in z.namelist() if only(n)])
    with open(OLDER + which + ".json", encoding="utf-8") as f:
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
    """What there is now of what 26.3 had, as 26.4 changed it: a sound that a component does not name is none now, so what was the default is named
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


def _older_differs(srv, asked: list, now_is=_older_now) -> list:
    """What is answered to the questions now, where it is not what the older version had - 26.3, unless another is said, of which `now_is`
    makes what is now: (question, then, now)."""
    out = []
    for (question, then), now in zip(asked, kept_world.ask(srv, [q for q, _ in asked])):
        was, is_ = _older_said(then), _older_said(now)
        if isinstance(was, tuple):
            was = (was[0], now_is(was[1]))
        if was != is_:
            out.append((question, was, is_))
    return out


def _older_join(srv, name: str = "Bob") -> Client:
    b = srv.client()
    join(b, name, view=2)
    b.send("player_loaded")
    _worlds_waits(b, lambda: b.chunk_center is not None and set(mc.view_chunks(*b.chunk_center, 2)) <= set(b.chunks), f"{name}'s chunks are here")
    return b


def _older_ticks(c: Client, ticks: int) -> None:
    """So many ticks go by, whatever they bring."""
    for n in range(ticks):
        c.send("ping_request", struct.pack(">q", n))
        while c.recv()[0] != "pong_response":
            pass


def _older_has_all(which: str, now_is) -> None:
    """Its blocks by their names and states, what is in its chests, on its signs, in its hives; who stands in it and what they wear; a player with
    a boat under them, thirty levels, what they carry and keep, what works on them and where they come back to; where a bell, a bed and a
    lightning rod are found; the biome of the blocks about an edge between two chunks. What it was in the middle of goes on. And all of it is there again
    after a restart, of files that are of this version by then; and the world says that it is."""
    with tempfile.TemporaryDirectory() as path:
        asked = _older_world(path, which)
        srv = Server(EXE, world=path, **OLDER_ARGS)
        try:
            assert "saved by an older version of the game" in srv.read_log(), srv.read_log()
            srv.console("tick freeze")
            srv.typed()
            b = _older_join(srv)
            other = _older_differs(srv, asked, now_is)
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
            other = _older_differs(srv, asked, now_is)
            assert not other, "\n".join(map(str, other))
        finally:
            code = srv.stop()
        assert code == 0, srv.log_text[-2000:]


@test()
def older_a_world_of_26_3_has_all_it_had():
    """What _older_has_all asks of the world that 26.3 made: with sounds that were the default, and biomes of cells."""
    _older_has_all("26_3", _older_now)


@test()
def older_a_world_of_26_4_has_all_it_had():
    """...and of the one that 26.4 made: every answer is 26.4's, for nothing that is in a file has moved since."""
    _older_has_all("26_4", lambda tag: tag)


@test()
def older_a_world_may_be_of_three_versions():
    """A world that 26.4 saved, with a region that is 26.3's yet, as one has that nobody came by: what stands in it is what 26.3 had, and Bob, whose
    file is 26.4's, has what 26.4 gave him."""
    with tempfile.TemporaryDirectory() as path:
        of_bob = [(q, said) for q, said in _older_world(path, "26_4") if "Bob" in q]
        of_there = [(q, said) for q, said in _older_world(path, "26_3", lambda n: n.endswith("r.0.0.rgn")) if "Bob" not in q]
        assert len(of_bob) > 40 and len(of_there) > 80, (len(of_bob), len(of_there))
        srv = Server(EXE, world=path, **OLDER_ARGS)
        try:
            srv.console("tick freeze")
            srv.typed()
            b = _older_join(srv)
            other = _older_differs(srv, of_there) + _older_differs(srv, of_bob, lambda tag: tag)
            assert not other and b, "\n".join(map(str, other))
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
        refused(5138, "does not know that one")     # (between 26.4 and 26.4.1)
        refused(5023, "saved by an older version of the game, and it is only read", options={"saving.world": "false"})


def _older_asks(path: str, asked: list, name: str = "Bob", now_is=_older_now) -> str:
    """A server opens the world, `name` is there, and what is asked is as it was; the log."""
    srv = Server(EXE, world=path, **OLDER_ARGS)
    try:
        srv.console("tick freeze")
        srv.typed()
        c = _older_join(srv, name)
        other = _older_differs(srv, asked, now_is)
        assert not other and c, "\n".join(map(str, other))
    finally:
        code = srv.stop()
    assert code == 0, srv.log_text[-2000:]
    return srv.log_text


@test()
def older_what_packs_brought_is_what_it_was():
    """A world of 26.3 with a pack that adds to registries of which 26.4 has more of its own: what stands in a file behind the jar's entries is
    found behind as many as there were then - and one of 26.4, which has as many as there are now. Songs, enchantments, a painting and a stack in a bundle, in a barrel and with Alice; the biomes
    about the place where four chunks meet. And so after a restart, and with the files of before put back one after the other."""
    for of, now_is in (("26_3", _older_now), ("26_4", lambda tag: tag)):
        with tempfile.TemporaryDirectory() as path:
            asked = _older_world(path, of + "_packs")
            _older_asks(path, asked, "Alice", now_is)
            _older_asks(path, asked, "Alice", now_is)
            for which in (lambda n: n.endswith("r.0.0.rgn"), lambda n: n.startswith("playerstate/"), lambda n: n == "world.json"):
                _older_world(path, of + "_packs", which)
                _older_asks(path, asked, "Alice", now_is)


@test()
def older_a_file_that_is_put_back_is_what_it_was():
    """Of a world that 26.3 made and this version has written: a region, a player, the points of interest and world.json, each as a copy of before has it,
    beside the others as they are now. Each says whose it is."""
    with tempfile.TemporaryDirectory() as path:
        asked = _older_world(path)
        _older_asks(path, asked)
        for which in (lambda n: n.endswith("r.0.0.rgn"), lambda n: n.startswith("playerstate/"), lambda n: n.endswith("poi.bin"), lambda n: n == "world.json"):
            _older_world(path, "26_3", which)
            _older_asks(path, asked)


@test()
def older_a_server_that_is_killed_leaves_files_of_both():
    """Killed as it writes a world of 26.3 for the first time - at once, and after a while -: each file is 26.3's or this version's, whole."""
    with tempfile.TemporaryDirectory() as path:
        asked = _older_world(path)
        for ticks in (0, 1, 5):
            srv = Server(EXE, world=path, **OLDER_ARGS)
            try:
                srv.console("tick freeze")
                srv.typed()
                b = _older_join(srv)
                srv.console("save-all")
                _older_ticks(b, ticks)
            finally:
                srv.proc.kill()
                srv.proc.wait()
        log = _older_asks(path, asked)
        assert "cannot be read" not in log and "unreadable" not in log, log


def _older_chunk(path: str, cx: int, cz: int) -> bytes:
    """What the region has of a chunk."""
    held = []
    rewrite_chunk(path, cx, cz, lambda raw: held.append(raw) or raw, whole=True)
    return held[0]


@test()
def older_what_a_newer_server_wrote_is_not_written_over():
    """world.json is of this version - put back from a copy of before, it may be -, and a chunk and a player are of one that is to come. Bob is not let
    in, and told why; who comes instead finds the ground in the chunk's place, and nothing they do there is kept; and after all of it both files are what
    they were, byte for byte. With their own version again Bob and the gold are there."""
    gold, B = mc.BLOCK["kGoldBlock"], mc.BLOCK
    later = mc.META["world_version"] + 7
    with tempfile.TemporaryDirectory() as path:
        srv = None

        def starts() -> tuple:
            nonlocal srv
            srv = Server(EXE, world=path, **OLDER_ARGS)
            a = srv.client()
            join(a, "Alice", view=2)
            a.send("player_loaded")
            make_op(srv, a, "Alice")
            return srv, a

        try:
            srv, a = starts()
            b = _older_join(srv)
            run_command(a, "setblock 4 -60 4 gold_block")
            run_command(a, "setblock 20 -60 4 gold_block")
            run_command(a, "item replace entity Bob container.3 with diamond 5")
            assert srv.stop() == 0 and b, srv.log_text[-2000:]
            mine = os.path.join(path, "playerstate", player_file("Bob"))
            with open(mine, "rb") as f:
                of_now = f.read()
            whole = _older_chunk(path, 0, 0)

            def is_of(chunk: bytes, player: bytes) -> None:
                rewrite_chunk(path, 0, 0, lambda raw: chunk, whole=True)
                with open(mine, "wb") as f:
                    f.write(player)
            newer = (whole[:2] + struct.pack("<H", later) + whole[4:], of_now[:2] + struct.pack(">H", later) + of_now[4:])
            is_of(*newer)
            for again in range(2):
                srv, a = starts()
                assert a.block_at((4, -60, 4)) == 0 and a.block_at((20, -60, 4)) == gold, (a.block_at((4, -60, 4)), a.block_at((20, -60, 4)))
                run_command(a, "setblock 5 -60 5 diamond_block")
                run_command(a, f"setblock 21 -60 {5 + again} diamond_block")
                b = srv.client()
                why = _older_turned_away(b, "Bob")
                assert "newer version" in why and "Nothing was changed" in why, why
                assert srv.stop() == 0, srv.log_text[-2000:]
                log = srv.log_text
                assert log.count("is of a version of the game that this server does not know") == 1 and "Bob is turned away" in log, log[-3000:]
                with open(mine, "rb") as f:
                    assert (_older_chunk(path, 0, 0), f.read()) == newer
            is_of(whole, of_now)
            srv, a = starts()
            b = _older_join(srv)
            assert a.block_at((4, -60, 4)) == gold and a.block_at((5, -60, 5)) == 0 and a.block_at((21, -60, 6)) == B["kDiamondBlock"]
            assert kept_world.ask(srv, ["execute if items entity Bob container.3 diamond"]) == ["Test passed. Count: 5"] and b
            assert srv.stop() == 0, srv.log_text[-2000:]
        finally:
            if srv:
                srv.stop()


def _older_turned_away(c: Client, name: str) -> str:
    """Somebody comes and is not let in; the words they are told."""
    c.login(name)
    c.configure(view_distance=2)
    got, r = c.recv()
    assert got == "disconnect", f"{name} was let in: {got}"
    return json.dumps(r.nbt())


@test()
def older_what_is_broken_is_set_aside():
    """A player's file that ends too early, one whose statistics are none, a chunk that is none, and one that says a stack of an item there is not: whose
    it was is new, or without that; the ground is there anew, or the barrel without the stack; and what there was lies beside it, byte for byte, in a file that
    the log names."""
    with tempfile.TemporaryDirectory() as path:
        srv = None
        try:
            srv = Server(EXE, world=path, **OLDER_ARGS)
            a, b = srv.client(), srv.client()
            for c, name in ((a, "Alice"), (b, "Bob")):
                join(c, name, view=2)
                c.send("player_loaded")
            make_op(srv, a, "Alice")
            run_command(a, "setblock 4 -60 4 gold_block")
            run_command(a, "setblock 20 -60 4 barrel{Items:[{Slot:0b,id:apple,count:3},{Slot:1b,id:stick,count:2}]}")
            for name in ("Alice", "Bob"):
                run_command(a, f"item replace entity {name} container.3 with diamond 5")
            assert srv.stop() == 0, srv.log_text[-2000:]
            files = {name: os.path.join(path, "playerstate", player_file(name)) for name in ("Alice", "Bob")}
            kept, _, version, _ = _stats_kept(files["Alice"])
            broken = {"Alice": kept[:version] + b"\x63" + kept[version + 1:]}
            with open(files["Bob"], "rb") as f:
                broken["Bob"] = f.read()[:-40]
            for name, data in broken.items():
                with open(files[name], "wb") as f:
                    f.write(data)
            first = _older_chunk(path, 0, 0)[:-9]
            rewrite_chunk(path, 0, 0, lambda raw: first, whole=True)
            # (A stack of apples: how many, which item, no components more or less.)
            apples = mc.varint(3) + mc.varint(mc.ITEM["kApple"]) + b"\x00\x00"
            nothing = mc.varint(3) + mc.varint((1 << 7 * (len(mc.varint(mc.ITEM["kApple"]))) - 1) | 1) + b"\x00\x00"
            assert len(nothing) == len(apples), (nothing, apples)
            second = _older_chunk(path, 1, 0)
            assert second.count(apples) == 1, second.count(apples)
            second = second.replace(apples, nothing)
            rewrite_chunk(path, 1, 0, lambda raw: second, whole=True)

            srv = Server(EXE, world=path, **OLDER_ARGS)
            a, b = srv.client(), srv.client()
            for c, name in ((a, "Alice"), (b, "Bob")):
                join(c, name, view=2)
                c.send("player_loaded")
            assert a.block_at((4, -60, 4)) == 0
            assert kept_world.ask(srv, [f"execute if items entity {name} container.3 diamond" for name in ("Alice", "Bob")]) == ["Test passed. Count: 5", "Test failed"]
            assert kept_world.ask(srv, ["execute if items block 20 -60 4 container.0 *", "execute if items block 20 -60 4 container.1 stick"]) == ["Test failed", "Test passed. Count: 2"]
            assert srv.stop() == 0, srv.log_text[-2000:]
            log = srv.log_text
            for name, data in broken.items():
                with open(files[name] + ".unreadable", "rb") as f:
                    assert f.read() == data, name
                assert files[name] + ".unreadable" in log, log[-3000:]
            folder = os.path.join(path, "chunks", "minecraft", "overworld", "unreadable")
            lies = {n.split(".")[0]: n for n in os.listdir(folder)}
            assert sorted(lies) == ["block-entities", "chunk"] and all(n in log for n in lies.values()), (lies, log[-3000:])
            with open(os.path.join(folder, lies["chunk"]), "rb") as f:
                assert f.read() == first
            with open(os.path.join(folder, lies["block-entities"]), "rb") as f:
                assert (part := f.read()) in second and nothing in part
        finally:
            if srv:
                srv.stop()


@test()
def older_an_import_is_of_a_version_that_is_known():
    """A world of vanilla's whose level.dat is of 26.4, and of 26.3: it is imported, its chest and its ground are there. One of a version between them and
    this one, one of before, one that is to come: the server does not start, says why, and has made nothing."""
    import gzip
    said = b"\x03\x00\x0bDataVersion"
    for version, words in ((5136, ""), (5023, ""), (5138, "open the world in that version of vanilla first"), (5022, "open the world in that version of vanilla first"),
                           (mc.META["world_version"] + 1, "it is of a newer version of the game")):
        with tempfile.TemporaryDirectory() as path:
            anvil_world(path)
            level = os.path.join(path, "level.dat")
            with open(level, "rb") as f:
                head, _, rest = gzip.decompress(f.read()).partition(said)
            assert rest[:4] == struct.pack(">i", mc.META["world_version"]), rest[:4]
            with open(level, "wb") as f:
                f.write(gzip.compress(head + said + struct.pack(">i", version) + rest[4:]))
            try:
                srv = Server(EXE, world=path, view_distance=2, simulation_distance=2)
            except RuntimeError as e:
                assert words and words in str(e), (version, e)
                assert not os.path.exists(os.path.join(path, "world.json")), version
                continue
            try:
                assert not words, f"a world of data version {version} was imported"
                a = _older_join(srv, "Alice")
                assert kept_world.ask(srv, ["execute if block 1 -60 1 chest", "execute if block 6 -62 6 sandstone"]) == ["Test passed"] * 2 and a, version
            finally:
                code = srv.stop()
            assert code == 0, srv.log_text[-2000:]


@test(heavy=True)
def older_a_house_of_1_17_stands_when_its_world_is_imported():
    """A world of vanilla's that 1.17 made and a newer version upgraded: chunks in which nobody has been since say that they are not finished
    ("empty", with what they are to become in `retrogen`), for there is nothing below y 0 yet. The chest, the planks and who stands there are as they
    were, and so is the old bottom, with its hole: of an overworld that vanilla's noise made nothing is made here beyond what was explored (import.cpp), and
    so nothing beneath it. (What goes beneath where there is a generator: tests/unit/import_beneath_test.cpp.) The log says how many there were. And so
    after a restart."""
    hole = (3 * 16 + 9)     # (x 9, z 3: a BitSet of the columns, z * 16 + x)
    with tempfile.TemporaryDirectory() as path:
        anvil_world(path, spawn=("minecraft:overworld", (4, 6, 4)))
        root = os.path.join(path, "dimensions", "minecraft", "overworld")
        settings = {"DataVersion": mc.META["world_version"], "data": {"seed": mc.Long(42), "dimensions": {"minecraft:overworld": {
            "type": "minecraft:overworld", "generator": {"type": "minecraft:noise", "settings": "minecraft:overworld", "biome_source": {
                "type": "minecraft:multi_noise", "preset": "minecraft:overworld"}}}, **ANVIL_BELOW}}}
        import gzip
        with open(os.path.join(path, "data", "minecraft", "world_gen_settings.dat"), "wb") as f:
            f.write(gzip.compress(anvil_named(settings)))
        chunks = {}
        for x in range(4):
            for z in range(4):
                things = {(4, 4, 4): "minecraft:chest", (6, 4, 4): "minecraft:oak_planks", (9, 0, 3): "minecraft:air", (12, 3, 12): "minecraft:bedrock"}
                chest = {"id": "minecraft:chest", "x": x * 16 + 4, "y": 4, "z": z * 16 + 4, "Items": [{"Slot": mc.Byte(3), "id": "minecraft:diamond", "count": 5}]}
                chunk = anvil_chunk(x, z, things, [chest], bottom=0, count=16, status="minecraft:empty")
                for section in chunk["sections"]:
                    section["noise_biomes"] = section.pop("biomes")
                chunk["retrogen"] = {"target_status": "minecraft:spawn", "has_below_zero_retrogen": mc.Byte(1), "missing_bedrock": mc.LongArray([1 << hole]),
                                     "statuses_to_rerun": [f"minecraft:{s}" for s in ("structure_starts", "structure_references", "noise_biomes", "biomes", "terrain", "features")]}
                chunk["entities"] = [{"id": "minecraft:armor_stand", "Pos": [mc.Double(x * 16 + 8.5), mc.Double(4.0), mc.Double(z * 16 + 8.5)], "Tags": ["kept"]}]
                chunks[(x, z)] = chunk
        anvil_region(os.path.join(root, "region", "r.0.0.mca"), chunks)
        for name in ("region/r.-1.-1.mca", "entities/r.0.0.mca"):
            os.unlink(os.path.join(root, *name.split("/")))
        at = [(cx * 16, cz * 16) for cx in (0, 1) for cz in (0, 1)]
        asked = [f"execute if block {x + dx} {y} {z + dz} {what}" for x, z in at for dx, y, dz, what in (
            (4, 4, 4, "chest"), (6, 4, 4, "oak_planks"), (5, 4, 4, "air"), (6, 40, 6, "air"), (6, 0, 6, "bedrock"), (12, 3, 12, "bedrock"), (6, 2, 6, "sandstone"),
            (9, 0, 3, "air"), (6, -1, 6, "air"), (6, -64, 6, "air"))]
        asked += [f"execute if items block {x + 4} 4 {z + 4} container.3 diamond" for x, z in at] + ["execute if entity @e[type=armor_stand,tag=kept,distance=..12]"]
        for again in range(2):
            srv = Server(EXE, world=path, level_type=None, generate_nether_and_end=None, view_distance=2, simulation_distance=2, start_timeout=90)
            try:
                if not again:
                    assert "16 of the chunks were finished before the world went below y 0" in srv.read_log(), srv.read_log()
                srv.console("tick freeze")
                srv.typed()
                a = _older_join(srv, "Alice")
                said = kept_world.ask(srv, ["execute positioned 8.5 4 8.5 run " + q if "@e" in q else q for q in asked])
                wrong = [(q, s) for q, s in zip(asked, said) if not s.startswith("Test passed")]
                assert not wrong and a, wrong
            finally:
                code = srv.stop()
            assert code == 0, srv.log_text[-2000:]
