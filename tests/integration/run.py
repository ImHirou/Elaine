#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""End-to-end tests: start the real server binary and talk to it with mcproto.Client.

    python3 tests/integration/run.py build/release/elaine [build/dev/elaine ...] [-k substring]... [-j N] [--failed] [-q] [--slow] [--keep-log]

Each scenario gets a fresh server on a free port. --slow adds the tests that wait on real timers
(keep-alive every 15 s). -j runs N scenarios at a time, each in a process of its own (0: two a core,
sixteen at most), the ones that took longest the last time first; several binaries are tested side by
side, in one pool. --failed runs the ones that failed the last time a binary was tested; -q prints
what failed and the last line, nothing else.
"""
from __future__ import annotations

import argparse
import concurrent.futures
import hashlib
import http.server
import itertools
import json
import math
import os
import re
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import traceback
import urllib.parse

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import plat  # noqa: E402
plat.utf8_mode()  # (before mcproto reads the generated headers)
import mcproto as mc  # noqa: E402
from mcproto import Client, META, varint  # noqa: E402

TESTS = []


def test(fn=None, *, slow=False, alone=False, heavy=False, **server_args):
    """`alone`: the scenario measures the server's ticks, so with -j it runs after the others, with
    nothing beside it. `heavy`: it fills cores by itself - a world of terrain is three workers making
    chunks - and measures nothing: after the pool too, as many at a time as the machine has cores
    for (HEAVY_AT_ONCE). One by one the five of them and many_players, on two builds, were 74 s of a
    full run's two minutes with half the cores idle."""
    def deco(f):
        TESTS.append((f, slow, "alone" if alone else "heavy" if heavy else "", server_args))
        return f
    return deco(fn) if fn else deco


# Scenarios that run side by side (-j) are processes of their own, and each asks the kernel for free
# ports. A port is free again the moment it was looked at, so two of them may be given the same one -
# and the servers bind with SO_REUSEPORT: both would start, and share the connections. A port is
# therefore claimed by a file in a directory the runs share before it is used.
PORT_CLAIMS = os.environ.get("MC_TEST_PORT_CLAIMS")


def free_port() -> int:
    while True:
        with socket.socket() as s:
            s.bind(("127.0.0.1", 0))
            port = s.getsockname()[1]
        if not PORT_CLAIMS:
            return port
        try:
            os.close(os.open(os.path.join(PORT_CLAIMS, str(port)), os.O_CREAT | os.O_EXCL))
            return port
        except FileExistsError:
            pass


# The ticks a second a scenario's server runs at (tick-rate, vanilla's /tick rate). A scenario waits
# for ticks, not for seconds - settle() and the rest count pongs - so five times the rate is a fifth of
# the waiting. One that measures the server's ticks, or times what it does by the clock, asks for 20.
TICK_RATE = 100


class Server:
    def __init__(self, exe: str, world: str | None = None, **args):
        """`world`: the directory of a world to run (and to leave behind); without one the server
        gets a new world of its own, which goes when it stops."""
        self.port = free_port()
        # The operators' file: none to begin with, and nothing of a test left in the working directory.
        self.ops_file = os.path.join(tempfile.gettempdir(), f"ops-{os.getpid()}-{self.port}.json")
        self.own_world = None if world else tempfile.mkdtemp(prefix="world-")
        self.world = world or self.own_world
        # No random ticks unless a scenario asks for them: grass under a stone that was placed dies
        # whenever chance has it, and what a scenario is told must not depend on when.
        # Nor does a player heal by itself (@test(natural_health_regeneration="true")): a health that a
        # scenario reads is the one a hit left, however many loops the server has had since.
        # A flat world unless a scenario asks for terrain (the server's default, as vanilla's): what most
        # scenarios stand on and count is the flat world's ground.
        opts = {"server-ip": "127.0.0.1", "server-port": self.port, "online-mode": "false", "debug": "true",
                "config": "/nonexistent/server.properties", "ops-file": self.ops_file, "level-name": self.world,
                "level-type": "minecraft:flat", "random-tick-speed": 0, "tick-rate": TICK_RATE,
                "natural-health-regeneration": "false"}
        start_timeout = float(args.pop("start_timeout", 5))  # (importing a world takes its time)
        opts.update({k.replace("_", "-"): v for k, v in args.items()})
        self.tick = 1.0 / float(opts["tick-rate"])   # seconds a tick
        self.log = tempfile.NamedTemporaryFile("w+", suffix=".log", delete=False)
        # A world of terrain that is new finds where it begins before the game runs - its first
        # chunks, with all that grows in them, which takes a build with sanitizers many seconds. That
        # is waited for by the line that says so, not by every scenario's first wait.
        begins = opts.get("level-type") == "minecraft:normal" and not os.path.exists(os.path.join(self.world, "world.json"))
        # stdin is the server's console: a pipe, so that a test can type on it.
        self.proc = subprocess.Popen([exe] + [f"--{k}={v}" for k, v in opts.items()], stderr=self.log, stdout=self.log,
                                     stdin=subprocess.PIPE)
        deadline = time.time() + (max(start_timeout, 15) if plat.WINDOWS else start_timeout)
        while True:
            if self.proc.poll() is not None:
                raise RuntimeError(f"server exited with {self.proc.returncode}:\n{self.read_log()}")
            try:
                if plat.AS_WINDOWS:
                    # Windows answers a connection to a port nobody listens on after two seconds, not at
                    # once: the server is asked for when its log says it listens.
                    if "listening on" not in self.read_log():
                        raise ConnectionRefusedError
                    socket.create_connection(("127.0.0.1", self.port), timeout=5).close()
                else:
                    socket.create_connection(("127.0.0.1", self.port), timeout=0.2).close()
                break
            except OSError:
                if time.time() > deadline:
                    self.stop()
                    raise RuntimeError("server did not start listening")
                time.sleep(0.002)
        if begins:
            self.wait_log("the world begins at", timeout=180)

    def client(self, timeout: float = 30.0) -> Client:
        return Client("127.0.0.1", self.port, timeout)

    def cpu_seconds(self) -> float:
        """User + system CPU time the server process has used so far."""
        return plat.process_cpu_seconds(self.proc.pid)

    def read_log(self) -> str:
        if not self.log.closed:
            self.log.flush()
        with open(self.log.name) as f:
            return f.read()

    def console(self, line: str) -> None:
        """Type a line on the server's console."""
        self.proc.stdin.write(line.encode() + b"\n")
        self.proc.stdin.flush()

    def wait_log(self, text: str, timeout: float = 30.0, since: int = 0) -> str:
        """The server's log once `text` is in it - after its first `since` characters, for a line
        that may be there already."""
        deadline = time.time() + timeout
        while True:
            log = self.read_log()
            if text in log[since:]:
                return log
            assert time.time() < deadline, f"{text!r} never came up in the log:\n" + "\n".join(log.splitlines()[-15:])
            time.sleep(0.02)

    def stop(self) -> int:
        if self.proc.poll() is None:
            plat.ask_stop(self.proc)
            try:
                self.proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait()
        if self.proc.stdin:
            self.proc.stdin.close()
        if os.path.exists(self.ops_file):
            os.unlink(self.ops_file)
        if self.own_world:
            shutil.rmtree(self.own_world, ignore_errors=True)
        self.log.close()  # (the file stays, for whoever reads the log of a server that stopped)
        return self.proc.returncode


class MockSessionServer:
    """Stands in for sessionserver.mojang.com: approves everyone except the user 'Denied'."""

    def __init__(self):
        self.requests = []
        outer = self

        class Handler(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                url = urllib.parse.urlparse(self.path)
                q = urllib.parse.parse_qs(url.query)
                outer.requests.append((url.path, q))
                name = q.get("username", [""])[0]
                if name == "Denied":
                    self.send_response(204)
                    self.end_headers()
                    return
                # One fixed id for the test that checks it; everyone else gets an id of their own.
                uid = "069a79f444e94726a5befca90e38aaf5" if name == "Notch" else mc.offline_uuid("online:" + name)
                body = json.dumps({"id": uid, "name": name,
                                   "properties": [{"name": "textures", "value": "dGV4", "signature": "c2ln"}]}).encode()
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def log_message(self, *a):
                pass

        self.httpd = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.url = f"http://127.0.0.1:{self.httpd.server_address[1]}"
        threading.Thread(target=self.httpd.serve_forever, daemon=True).start()

    def stop(self):
        self.httpd.shutdown()


# ----------------------------------------------------------------------------- shared flows

def accept_teleport(c: Client, tp: dict):
    """What a client answers a teleport with: where it is now and how it is turned - which the server
    takes as its movement (handleAcceptTeleportPacket). A part that came as an offset (Relative: bits
    0 - 2 the position, 3 and 4 the angles) is added to where the last teleport left the client."""
    was = getattr(c, "teleported", (0.0, 0.0, 0.0, 0.0, 0.0))
    now = tuple(v + o if tp["relative"] >> i & 1 else v for i, (v, o) in enumerate(zip(tp["pos"] + tp["rot"], was)))
    c.teleported = now
    c.send("accept_teleportation", varint(tp["id"]) + struct.pack(">dddff", *now))


def spawn_told(r) -> tuple:
    """set_default_spawn_position (LevelData.RespawnData): the dimension, the block, the yaw, the pitch."""
    told = (r.str(), mc.unpack_block_pos(r.u64()), r.f32(), r.f32())
    r.done()
    return told


def join(c: Client, name: str, online: bool = False, view: int = 2, chat: int = 0) -> dict:
    """Login + configuration + the whole join burst. Returns everything observed.

    The view is the smallest a client may ask for: what is sent of it is paced by ticks
    (PlayerChunkSender), and the default view of 10 is 473 chunks - half a second of waiting at each
    join, for chunks most scenarios never look at. A scenario about the view asks for it."""
    out = {"profile": c.login(name, online)}
    out["config"] = c.configure(view_distance=view, chat=chat)
    out["login"] = mc.parse_login(c.expect("login"))
    c.entity_id = out["login"]["entity_id"]
    r = c.expect("player_abilities")
    out["abilities"] = (r.u8(), r.f32(), r.f32())
    r.done()
    r = c.expect("player_position")
    tp = {"id": r.varint(), "pos": (r.f64(), r.f64(), r.f64()), "delta": (r.f64(), r.f64(), r.f64()),
          "rot": (r.f32(), r.f32()), "relative": r.i32()}
    r.done()
    out["teleport"] = tp
    accept_teleport(c, tp)

    out["tab"] = []
    while True:
        got, r = c.recv()
        if got == "player_info_update":
            actions = r.u8()
            assert actions == 0b00011101, bin(actions)
            count = r.varint()
            assert count >= 1
            out["tab_packets"] = out.get("tab_packets", 0) + 1
            for _ in range(count):
                entry = {"uuid": r.uuid(), "name": r.str(), "props": []}
                for _ in range(r.varint()):
                    pname, value = r.str(), r.str()
                    entry["props"].append((pname, value, r.str() if r.bool() else None))
                entry.update(game_mode=r.varint(), listed=r.bool(), latency=r.varint())
                out["tab"].append(entry)
            r.done()
        elif got == "set_default_spawn_position":
            out["spawn"] = spawn_told(r)
        elif got == "game_event":
            out["game_event"] = (r.u8(), r.f32())
            r.done()
            break      # (what follows - the view's centre, the chunks, the menu - is the client's model's)
        else:
            raise AssertionError(f"unexpected play packet {got}")
    # The chunks come batch by batch from the end of the join's tick on (PlayerChunkSender): the
    # client's own cache (c.chunks) takes them; here the view is waited for.
    out["view"] = min(max(view, 2), out["login"]["view_distance"])
    c.sync_chunks(out["view"])
    assert c.chunk_log[0][0] == "center", "no set_chunk_cache_center before the first chunk"
    # A client says where it is every tick, at the least once a second. A server looks again at
    # who sees whom on each such packet (ChunkMap.move) - which is when what stands in the chunks
    # that have just come is shown.
    c.send("move_player_status_only", b"\x00")
    out["center"] = c.chunk_center
    out["chunks"] = c.chunks
    out["ticking"] = (c.tick_rate, c.tick_frozen, c.tick_steps)
    out["first_chunk"] = next(e[1][0] for e in c.chunk_log if e[0] == "batch")
    return out


def hashed_seed(seed: int) -> int:
    """What a client is told of a world's seed (BiomeManager.obfuscateSeed): the first eight bytes of
    the SHA-256 of its eight - Guava's hashLong and asLong, both low byte first."""
    return struct.unpack("<q", hashlib.sha256(struct.pack("<q", seed)).digest()[:8])[0]


def text_seed(text: str) -> int:
    """The seed a level-seed that is no number stands for: its String.hashCode()."""
    h = 0
    units = text.encode("utf-16-be")
    for i in range(0, len(units), 2):
        h = (h * 31 + (units[i] << 8 | units[i + 1])) & 0xFFFFFFFF
    return h - (1 << 32) if h >> 31 else h


def check_join(j: dict, name: str, view: int = 2, online: bool = False) -> None:
    cfg, login = j["config"], j["login"]
    assert cfg["features"] == ["minecraft:vanilla"], cfg["features"]
    assert cfg["known_packs"] == [("minecraft", "core", META["version"])], cfg["known_packs"]
    assert len(cfg["registries"]) == 32, len(cfg["registries"])
    for key in ("minecraft:dimension_type", "minecraft:worldgen/biome", "minecraft:damage_type", "minecraft:enchantment"):
        assert cfg["registries"].get(key), f"{key} missing or empty"
    dims = cfg["registries"]["minecraft:dimension_type"]
    assert dims == mc.load_registry("dimension_type")
    assert cfg["tags"] is not None, "no update_tags packet: a vanilla client cannot leave configuration"
    for key in ("minecraft:block", "minecraft:item", "minecraft:worldgen/biome"):
        assert cfg["tags"].get(key), f"no tags for {key}"

    assert login["dimensions"] == ["minecraft:overworld"] and login["dimension"] == "minecraft:overworld"
    assert dims[login["dimension_type"]] == "minecraft:overworld"
    assert login["game_mode"] == 1 and login["previous_game_mode"] == -1
    assert login["online_mode"] == online and login["secure_chat"] is False
    # The flat generator: FlatLevelSource.getSeaLevel() is -63 (a negative VarInt), spawn on the grass.
    assert login["is_flat"] is True and login["sea_level"] == 0x100000000 - 63, login
    assert j["teleport"]["id"] == 1 and j["teleport"]["relative"] == 0
    assert j["teleport"]["pos"] == (8.5, -60.0, 8.5), j["teleport"]["pos"]
    assert j["abilities"][0] == 0x01 | 0x04 | 0x08, j["abilities"]  # invulnerable, may fly, instabuild - not flying
    assert j["game_event"] == (13, 0.0)
    # ServerTickRateManager.updateJoiningPlayer: the rate the world ticks at, not frozen, no steps.
    assert j["ticking"] == (float(TICK_RATE), False, 0), j["ticking"]

    cx, cz = j["center"]
    assert j["first_chunk"] == (cx, cz), "the player's own chunk must be sent first"
    # ChunkTrackingView: a square of the view distance + 1 with its corners cut (a square for small ones).
    assert set(j["chunks"]) == mc.view_chunks(cx, cz, view)
    assert len(j["chunks"]) == {2: 49, 3: 81, 10: 473}.get(view, len(j["chunks"])), len(j["chunks"])
    plains = mc.load_registry("worldgen_biome").index("minecraft:plains")
    for ch in j["chunks"].values():
        check_flat_chunk(ch, plains)


def check_flat_chunk(ch: dict, plains: int) -> None:
    """An untouched chunk of the default flat world: bedrock, 2 dirt, grass from y = -64, lit from the surface up."""
    # The three heightmaps a vanilla server sends: WORLD_SURFACE, MOTION_BLOCKING, MOTION_BLOCKING_NO_LEAVES.
    assert set(ch["heightmaps"]) == {1, 4, 5} and all(len(v) == 37 for v in ch["heightmaps"].values())
    for hm in ch["heightmaps"].values():
        assert {mc.heightmap_get(hm, i) for i in range(256)} == {4}  # top block at y = -61: -61 + 1 - (-64)
    assert all(s["biomes"]["palette"] == [plains] for s in ch["sections"])
    assert [s["non_air"] for s in ch["sections"]] == [4 * 256] + [0] * 23
    assert all(s["fluids"] == 0 for s in ch["sections"])
    assert all(s["blocks"]["bits"] == 0 and s["blocks"]["palette"] == [0] for s in ch["sections"][1:])
    ground = ch["sections"][0]["blocks"]
    assert ground["bits"] == 4 and len(ground["palette"]) == 4, (ground["bits"], ground["palette"])
    for x, z in ((0, 0), (15, 15), (7, 3)):
        column = [mc.chunk_block(ch, x, y, z) for y in range(-64, -58)]
        assert column == [mc.BLOCK["kBedrock"], mc.BLOCK["kDirt"], mc.BLOCK["kDirt"], mc.BLOCK["kGrassBlock"], 0, 0], column
    # Light sections start one below the world. Stored: the ground's section and its two neighbours.
    light = ch["light"]
    assert (light["sky_mask"], light["empty_sky"], light["block_mask"], light["empty_block"]) == (0b110, 0b001, 0, 0b111), light
    for y in range(16):
        assert mc.light_get(light["sky"][1], 5, y, 9) == (15 if y >= 4 else 0)
        assert mc.light_get(light["sky"][2], 5, y, 9) == 15


# ----------------------------------------------------------------------------- tests

@test(motd='Hello "world"\\!', max_players=123)
def status_ping(srv: Server):
    c = srv.client()
    c.handshake(1)
    c.send("status_request")
    status = json.loads(c.expect("status_response").str())
    assert status["version"] == {"name": META["version"], "protocol": META["protocol"]}, status
    assert status["players"] == {"max": 123, "online": 0}, status
    assert status["description"] == {"text": 'Hello "world"\\!'}, status
    c.send("ping_request", struct.pack(">q", 0x1122334455667788))
    assert c.expect("pong_response").i64() == 0x1122334455667788
    c.expect_closed()


@test(network_compression_threshold=-1)
def join_offline_uncompressed(srv: Server):
    c = srv.client()
    j = join(c, "Steve", view=10)     # (the default view of a vanilla server)
    assert j["profile"]["uuid"] == mc.offline_uuid("Steve") and j["profile"]["name"] == "Steve"
    assert c.threshold == -1 and not j["profile"]["encrypted"]
    assert j["config"]["brand"] == "vanilla"
    check_join(j, "Steve", view=10)
    assert [t["name"] for t in j["tab"]] == ["Steve"]


@test(heavy=True, level_type="minecraft:normal", level_seed=20261123)
def a_world_of_terrain(srv: Server):
    """level-type=minecraft:normal: the overworld's terrain, made from the seed - not flat, the sea at
    63, a biome a cell. (What it is block for block is the unit tests' to say, against the jar; this
    is that a client is sent it, whole. Out of the pool: making terrain takes every core the workers
    have, and the scenarios of the pool are counting ticks.)"""
    c = srv.client()
    j = join(c, "Steve")
    login = j["login"]
    assert login["is_flat"] is False and login["sea_level"] == 63, login
    assert login["seed"] == hashed_seed(20261123), login["seed"]
    cx, cz = j["center"]
    assert set(j["chunks"]) == mc.view_chunks(cx, cz, 2)
    stone, water, lava = mc.BLOCK["kStone"], mc.BLOCK["kWater"], mc.BLOCK["kLava"]
    bedrock, deepslate = mc.BLOCK["kBedrock"], mc.BLOCK["kDeepslate"]
    # The world begins where its climate says a world should (NoiseSpawnFinder: for this seed, 262
    # blocks west of the origin's frozen sea), and a player appears on the ground there: grass under
    # its feet - with the snow of that cold place on it, which is a feature - and air about it.
    x, y, z = (math.floor(v) for v in j["teleport"]["pos"])
    assert (cx, cz) == (-17, -1) and (x >> 4, z >> 4) == (cx, cz), (j["teleport"], cx, cz)
    here = j["chunks"][(cx, cz)]
    snowy = mc.BLOCK["kGrassBlock"] - 1  # snowy=true comes before the default snowy=false
    assert mc.chunk_block(here, x & 15, y - 1, z & 15) == snowy, mc.chunk_block(here, x & 15, y - 1, z & 15)
    assert mc.chunk_block(here, x & 15, y, z & 15) == mc.BLOCK["kSnow"] and mc.chunk_block(here, x & 15, y + 1, z & 15) == 0
    biomes = mc.load_registry("worldgen_biome")
    seen, kinds = set(), set()
    for ch in j["chunks"].values():
        # Bedrock under everything, and at the top of the world nothing.
        column = [mc.chunk_block(ch, 8, y, 8) for y in range(-64, 320)]
        assert column[0] == bedrock and set(column[-40:]) == {0}, column
        kinds |= set(column)
        for section in ch["sections"]:
            for cell in range(64):
                seen.add(biomes[mc.paletted_get(section["biomes"], cell)])
    # Rock, deepslate below it, and on it the surface of its biome: something that is none of these.
    assert {stone, deepslate} <= kinds and kinds - {0, stone, deepslate, bedrock, water, lava}, kinds
    assert len(seen) > 1 and "minecraft:the_void" not in seen, seen


@test(heavy=True, level_type="minecraft:normal", level_seed=20261123)
def a_structure_is_in_the_world(srv):
    """A world of terrain has the structures the server makes (generate-structures, vanilla's default):
    what starts around a chunk is made before the chunk's terrain, and its pieces are placed when the
    chunk is decorated. Four chunks from where this world begins a treasure is buried - vanilla's,
    for this seed: the chest at the block vanilla puts it, naming the loot it will hold - and the
    world says which structures it has."""
    srv.console("tick freeze")          # (water that an aquifer left standing would run, and say so)
    srv.wait_log("The game is frozen")
    c = srv.client()
    j = join(c, "Alice", view=4)
    assert j["center"] == (-17, -1), j["center"]
    c.send("player_loaded")
    collect(c, ticks=4)
    x, y, z = -295, 61, 57
    chest = mc.chunk_block(c.chunks[(x >> 4, z >> 4)], x & 15, y, z & 15)
    assert mc.BLOCK["kChest"] - 1 <= chest <= mc.BLOCK["kChest"] + 22, chest   # (a chest, turned some way: 24 states)
    at = len(srv.read_log())
    srv.console(f"data get block {x} {y} {z}")
    said = srv.wait_log(f"{x}, {y}, {z} has the following block data", since=at)[at:]
    assert 'LootTable: "minecraft:chests/buried_treasure"' in said and "LootTableSeed: 8700036683355984946L" in said, said
    # Dug out and looked into, it holds what vanilla's table makes by that seed (the jar's own answer:
    # WorldgenLoot.java with WORLDGEN_LOOT_AT) - a heart of the sea among it.
    srv.console(f"setblock {x} {y + 1} {z} air")       # (a chest under something solid stays shut)
    srv.console(f"setblock {x} {y + 2} {z} air")
    taken_to(srv, c, "Alice", x, y + 1, z, 4)
    collect(c)
    click(c, (x, y, z), 1, seq=1)
    collect(c)
    treasure = {0: ("kEmerald", 1), 1: ("kEmerald", 1), 2: ("kEmerald", 1), 3: ("kIronIngot", 1), 4: ("kCookedSalmon", 1), 5: ("kDiamond", 1),
                6: ("kIronIngot", 1), 7: ("kDiamond", 1), 8: ("kIronIngot", 1), 9: ("kEmerald", 1), 10: ("kCookedSalmon", 1),
                11: ("kEmerald", 1), 12: ("kCookedCod", 1), 13: ("kHeartOfTheSea", 1), 14: ("kIronIngot", 2), 15: ("kPotion", 1),
                16: ("kEmerald", 2), 17: ("kGoldIngot", 1), 18: ("kIronIngot", 1), 19: ("kCookedCod", 1), 20: ("kEmerald", 1),
                21: ("kEmerald", 5), 22: ("kIronIngot", 1), 23: ("kIronIngot", 1), 24: ("kIronIngot", 1), 25: ("kIronIngot", 1),
                26: ("kIronIngot", 2)}
    assert c.window and holds(c.window, treasure), c.window
    assert list(c.window["slots"][15][2]) == ["kPotionContents"], c.window["slots"][15]     # water breathing
    with open(os.path.join(srv.world, "world.json")) as f:
        structures = json.load(f)["generator"]["structures"]
    assert "minecraft:buried_treasure" in structures and "minecraft:swamp_hut" in structures, structures


def taken_to(srv, c: Client, name: str, x: int, y: int, z: int, view: int) -> None:
    """The console takes a player somewhere far off; the client answers the teleport and has its view there."""
    srv.console(f"tp {name} {x} {y} {z}")
    while True:
        what, r = c.recv()
        if what == "player_position":
            tp = {"id": r.varint(), "pos": (r.f64(), r.f64(), r.f64()), "delta": (r.f64(), r.f64(), r.f64()),
                  "rot": (r.f32(), r.f32()), "relative": r.i32()}
            r.done()
            accept_teleport(c, tp)
            break
    c.sync_chunks(view, (x >> 4, z >> 4))


def blocks_in(chunks: dict, first: int, states: int = 1) -> list:
    """Where the chunks have a block whose state is one of `states` from `first`: x, y, z of each."""
    found = []
    for (cx, cz), ch in sorted(chunks.items()):
        for si, section in enumerate(ch["sections"]):
            blocks = section["blocks"]
            if blocks["palette"] and not any(first <= state < first + states for state in blocks["palette"]):
                continue
            found += [(cx * 16 + (i & 15), si * 16 - 64 + (i >> 8), cz * 16 + (i >> 4 & 15))
                      for i in range(4096) if first <= mc.paletted_get(blocks, i) < first + states]
    return found


@test(heavy=True, level_type="minecraft:normal", level_seed=20261123)
def a_village_is_in_the_world(srv):
    """A structure that is put together of templates: in this world vanilla has a village of the plains
    sixty chunks from where the world begins, and so has this one - its bell hangs at the block vanilla
    hangs it at, its paths are trodden, and the world says it has every structure of the overworld."""
    srv.console("tick freeze")
    srv.wait_log("The game is frozen")
    c = srv.client()
    join(c, "Alice", view=3)
    c.send("player_loaded")
    taken_to(srv, c, "Alice", 19 * 16 + 8, 120, -59 * 16 + 8, 3)
    bells = blocks_in(c.chunks, mc.BLOCK["kBell"] - 1, 32)      # (a bell, hung some way: 32 states, the default the second)
    assert bells == [(297, 72, -941)], bells     # (where the jar's own classes hang it: structure_test's site of this village)
    paths = blocks_in(c.chunks, mc.BLOCK["kDirtPath"])
    assert len(paths) > 100, len(paths)
    with open(os.path.join(srv.world, "world.json")) as f:
        structures = json.load(f)["generator"]["structures"]
    assert len(structures) == 48 and {"minecraft:village_plains", "minecraft:stronghold", "minecraft:mansion"} <= set(structures), structures


@test(heavy=True, level_type="minecraft:normal", level_seed=20261123, generate_structures="false")
def a_world_without_structures_has_none(srv):
    """generate-structures=false: the same ground with nothing built on it or buried in it - where
    a_structure_is_in_the_world finds its chest there is none - and the world says that it has none."""
    srv.console("tick freeze")
    srv.wait_log("The game is frozen")
    c = srv.client()
    j = join(c, "Alice", view=4)
    assert j["center"] == (-17, -1), j["center"]
    c.send("player_loaded")
    collect(c, ticks=4)
    x, y, z = -295, 61, 57
    there = mc.chunk_block(c.chunks[(x >> 4, z >> 4)], x & 15, y, z & 15)
    assert not mc.BLOCK["kChest"] - 1 <= there <= mc.BLOCK["kChest"] + 22, there
    with open(os.path.join(srv.world, "world.json")) as f:
        assert json.load(f)["generator"]["structures"] == []


@test(heavy=True, level_type="minecraft:normal", level_seed=20261123)
def the_nearest_structure_is_located(srv):
    """`/locate structure` (LocateCommand): where the nearest start of a structure - or of one of a tag's - is, in
    the words vanilla says it in: the name, the place in green brackets with a /tp behind them, how far over the
    ground. The search is a worker's (ChunkGenerator.findNearestMapStructure, a step at a time), so the answer
    comes when it is back and is waited for, not counted in ticks. This seed's nearest buried treasure is the one
    a_structure_is_in_the_world digs up: vanilla's."""
    srv.console("tick freeze")
    srv.wait_log("The game is frozen")
    c = srv.client()
    j = join(c, "Alice")
    c.send("player_loaded")
    collect(c, ticks=4)
    make_op(srv, c, "Alice")
    x, _, z = (math.floor(v) for v in j["teleport"]["pos"])

    def located(what: str) -> list:
        mark = len(c.chat)
        c.send("chat_command", mc.mc_str("locate structure " + what))
        for _ in range(4000):
            collect(c, ticks=1)
            if len(c.chat) > mark:
                break
        said = c.said(mark)
        c.mark_chat_read()
        return said

    def at(name: str, fx: int, fz: int) -> dict:
        place = {"translate": "chat.square_brackets", "with": [tr("chat.coordinates", fx, "~", fz)], "color": "green",
                 "click_event": {"action": "suggest_command", "command": f"/tp @s {fx} ~ {fz}"},
                 "hover_event": {"action": "show_text", "value": {"translate": "chat.coordinates.tooltip"}}}
        return tr("commands.locate.structure.success", name, place, math.floor(math.sqrt((fx - x) ** 2 + (fz - z) ** 2)))

    assert located("buried_treasure") == [at("minecraft:buried_treasure", -295, 57)]
    assert located("#on_treasure_maps") == [at("#minecraft:on_treasure_maps (minecraft:buried_treasure)", -295, 57)]
    # A structure of another dimension has no place in this one, and one this world was made without has none.
    assert located("fortress") == [failure(tr("commands.locate.structure.not_found", "minecraft:fortress"))]
    # Two searches at once are answered in the order they were asked.
    mark = len(c.chat)
    c.send("chat_command", mc.mc_str("locate structure #minecraft:village"))
    c.send("chat_command", mc.mc_str("locate structure buried_treasure"))
    for _ in range(4000):
        collect(c, ticks=1)
        if len(c.chat) >= mark + 2:
            break
    said = c.said(mark)
    assert len(said) == 2 and said[0]["with"][0].startswith("#minecraft:village (minecraft:village_") and \
        said[1] == at("minecraft:buried_treasure", -295, 57), said
    # The console asks from where the world begins.
    since = len(srv.read_log())
    srv.console("locate structure buried_treasure")
    srv.wait_log("The nearest minecraft:buried_treasure is at [-295, ~, 57] (", since=since)


@test(heavy=True)
def a_world_is_the_same_whoever_makes_it():
    """A chunk of terrain is made in stages on the workers - its features reach into the chunks around
    it, in one order that is the same everywhere (world/gen_pipeline.hpp) - and comes out the same
    however many workers there are and whichever was done first: two servers of one seed send the
    same bytes. And the chunks have what the features put there: ores, so far."""
    def made_by(**workers) -> dict:
        srv = Server(EXE, level_type="minecraft:normal", level_seed=20261124, simulation_distance=2, **workers)
        try:
            srv.console("tick freeze")
            srv.wait_log("The game is frozen", timeout=60)     # (the chunk the world begins in is made first)
            a = srv.client()
            join(a, "Alice")
            a.send("player_loaded")
            collect(a, ticks=4)
            # Bob looks when it is all there, as in a_world_of_terrain_comes_back.
            b = srv.client()
            join(b, "Bob")
            settle(b)
            assert srv.stop() == 0, srv.read_log()
            return {"frames": frames(b), "chunks": dict(b.chunks.items())}
        finally:
            srv.stop()
    few, many = made_by(worker_threads=3), made_by()
    assert set(few["frames"]) == set(many["frames"]) and len(few["frames"]) >= 25
    differ = sorted(pos for pos in few["frames"] if few["frames"][pos] != many["frames"][pos])
    assert not differ, f"chunks that three workers and all of them made differently: {differ}"
    # What a feature put there: ore in the stone, somewhere in every chunk or nearly.
    ores = {mc.BLOCK[name] for name in ("kCoalOre", "kIronOre", "kCopperOre", "kDeepslateIronOre", "kDeepslateRedstoneOre")}
    with_ore = 0
    for ch in few["chunks"].values():
        states = set()
        for section in ch["sections"]:
            blocks = section["blocks"]
            states |= set(blocks["palette"]) if blocks["palette"] else {mc.paletted_get(blocks, i) for i in range(4096)}
        with_ore += bool(states & ores)
    assert with_ore > len(few["chunks"]) * 3 // 4, (with_ore, len(few["chunks"]))


def flowing(ch: dict) -> bool:
    """Whether a chunk holds water or lava that has run: a state of them that is no source."""
    water, lava = mc.BLOCK["kWater"], mc.BLOCK["kLava"]
    for section in ch["sections"]:
        blocks = section["blocks"]
        states = blocks["palette"] if blocks["palette"] else {mc.paletted_get(blocks, i) for i in range(4096)}
        if any(water < s <= water + 15 or lava < s <= lava + 15 for s in states):
            return True
    return False


@test(heavy=True)
def a_world_of_terrain_comes_back():
    """A world of terrain that is stopped and started again is the same world, chunk for chunk - it is
    read, not made anew - and what generation left to be done is done once: the water an aquifer left
    standing beside a cave runs when its chunk first ticks, and a chunk that has not ticked yet keeps
    its marks through the restart. (The game stands still: what the first tick of a fluid asks for is
    not run, so what a client is sent does not depend on when it looks.)"""
    world = tempfile.mkdtemp(prefix="world-terrain-")
    srv = None
    try:
        srv = Server(EXE, world=world, level_type="minecraft:normal", level_seed=7, simulation_distance=2)
        srv.console("tick freeze")
        srv.wait_log("The game is frozen")
        a = srv.client()
        ja = join(a, "Alice", view=4)
        a.send("player_loaded")
        # (A chunk is sent as soon as it may be, and the water of the chunk beside it may run into
        # it afterwards: Alice is told of blocks that changed, as she would be anywhere.)
        collect(a, ticks=4)
        cx, cz = ja["center"]
        # Bob comes to look when all of it is there.
        b = srv.client()
        jb = join(b, "Bob", view=4)
        assert jb["center"] == (cx, cz)
        settle(b)
        before = frames(b)
        far = lambda pos: max(abs(pos[0] - cx), abs(pos[1] - cz))
        # Within the simulation distance and one chunk more the chunks run their ticks, and there
        # water has begun to run (in this world: in four chunks about the spawn); further out
        # nothing has, but for what ran across a border.
        ran = sorted(pos for pos in b.chunks if flowing(b.chunks[pos]))
        assert ran and all(far(pos) <= 4 for pos in ran), ran
        # What generation left in block entities is the game's: a monster room five chunks from where
        # this world begins has its spawner with the mob it was made for and a chest that names its
        # loot, and a tree further on a nest with its bees.
        def made(x: int, y: int, z: int) -> str:
            at = len(srv.read_log())
            srv.console(f"data get block {x} {y} {z}")
            said = srv.wait_log(f"{x}, {y}, {z} has the following block data", since=at)[at:]
            return said[said.index("block data"):].splitlines()[0]
        spawner, chest, nest = made(140, -5, 511), made(139, -5, 513), made(296, 65, 555)
        assert 'SpawnData: {entity: {id: "minecraft:' in spawner and "MaxSpawnDelay: 800s" in spawner, spawner
        assert 'LootTable: "minecraft:chests/simple_dungeon"' in chest and "LootTableSeed: " in chest, chest
        assert 'bees: [{' in nest and "min_ticks_in_hive: 600" in nest, nest
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)

        srv = Server(EXE, world=world, simulation_distance=2)     # (what kind of world it is, the world says)
        assert "a new" not in srv.read_log(), srv.read_log()
        srv.console("tick freeze")
        srv.wait_log("The game is frozen")
        c = srv.client()
        jc = join(c, "Carol", view=4)
        assert jc["center"] == (cx, cz) and jc["login"]["seed"] == hashed_seed(7) and jc["login"]["is_flat"] is False
        c.send("player_loaded")
        settle(c)
        after = frames(c)
        assert set(after) == set(before)
        differ = sorted(pos for pos in before if before[pos] != after[pos])
        assert not differ, f"chunks that came back different: {differ}"
        # ...and they hold what they held (the same words: the chest's seed, the bees' ticks).
        assert (made(140, -5, 511), made(139, -5, 513), made(296, 65, 555)) == (spawner, chest, nest)
        # Carol goes where no chunk has ticked yet: the marks those chunks were saved with are run
        # now. Four chunks west - she has those chunks already, as they were saved - there is water
        # that has somewhere to go, and she is told.
        x, y, z = jc["teleport"]["pos"]
        c.send("move_player_pos", struct.pack(">dddB", x - 16.0 * 7, y, z, 1))
        c.sync_chunks(4, (cx - 7, cz))
        ran_now = {(pos[0] >> 4, pos[2] >> 4) for pos in collect(c)}
        assert any(cx - pos[0] >= 4 for pos in ran_now), sorted(ran_now)
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        # The world says which structures it was made with (generate-structures: the ones the server
        # made then), and has those ever after. A structure this server does not make cannot be left
        # out of a world that has it - the chunks to come would end where the ones that are there
        # begin - so such a world is not taken.
        with open(os.path.join(world, "world.json")) as f:
            meta = json.load(f)
        had = meta["generator"]["structures"]
        assert isinstance(had, list) and all(name.startswith("minecraft:") for name in had), meta["generator"]
        meta["generator"]["structures"] = had + ["minecraft:fortress"]
        with open(os.path.join(world, "world.json"), "w") as f:
            json.dump(meta, f)
        try:
            Server(EXE, world=world).stop()
            raise AssertionError("a world with a structure the server does not make was taken")
        except RuntimeError as e:
            assert "the world has the structure fortress, which this server does not make" in str(e), e
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test(heavy=True)
def potent_sulfur_of_a_spring_is_kept():
    """Generation leaves most block entities as no more than "one is here" (vanilla's DUMMY): the
    potent sulfur of a spring, mostly. The game has no class for it and no tag of it - it is kept as
    nothing but its place, saved with its chunk, and there when the world comes back. (A world went
    down saving one.) Seed 2 has a spring eight chunks from where it begins."""
    world = tempfile.mkdtemp(prefix="world-sulfur-")
    at, chunk = (-152, 27, 139), (-10, 8)
    srv = None
    try:
        def look(name: str, new: bool):
            c = srv.client()
            j = join(c, name)
            if new:   # (who comes back stands where it stood)
                c.send("move_player_pos", struct.pack(">dddB", at[0] + 0.5, 200.0, at[2] + 0.5, 0))
            c.sync_chunks(j["view"], chunk)
            listed = [be for be in c.chunks[chunk]["block_entities"] if be[0] == (at[0] & 15, at[1], at[2] & 15)]
            assert len(listed) == 1 and listed[0][2] is None, c.chunks[chunk]["block_entities"]
            # What it holds only vanilla's class of it could say: asked, the server says so.
            since = len(srv.read_log())
            srv.console("data get block %d %d %d" % at)
            srv.wait_log("What this block entity holds is not known to this server yet", since=since)
            return listed[0][1]

        srv = Server(EXE, world=world, level_type="minecraft:normal", level_seed=2)
        kind = look("Alice", True)
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = Server(EXE, world=world)
        assert "a new" not in srv.read_log(), srv.read_log()
        assert look("Alice", False) == kind
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def join_offline_compressed(srv: Server):
    c = srv.client()
    j = join(c, "Alex", view=10)
    assert c.threshold == 256
    assert c.deflated > 0 and c.stored > 0, (c.deflated, c.stored)
    check_join(j, "Alex", view=10)


@test(view_distance=4)
def view_distance_is_min_of_client_and_server(srv: Server):
    a = srv.client()
    check_join(join(a, "Near", view=12), "Near", view=4)   # server caps the client
    b = srv.client()
    check_join(join(b, "Tiny", view=2), "Tiny", view=2)    # client asks for less


@test()
def join_online_encrypted():
    mock = MockSessionServer()
    srv = Server(EXE, online_mode="true", session_server=mock.url)
    try:
        c = srv.client()
        j = join(c, "Notch", online=True, view=10)
        prof = j["profile"]
        assert prof["encrypted"] and prof["should_authenticate"] is True
        assert prof["uuid"] == "069a79f444e94726a5befca90e38aaf5" and prof["name"] == "Notch"
        assert prof["props"] == [("textures", "dGV4", "c2ln")]
        # The server must have asked about exactly the hash this client computed independently.
        path, q = mock.requests[-1]
        assert path == "/session/minecraft/hasJoined"
        assert q["username"] == ["Notch"] and q["serverId"] == [prof["hash"]], (q, prof["hash"])
        check_join(j, "Notch", view=10, online=True)
        assert j["tab"][0]["props"] == [("textures", "dGV4", "c2ln")]

        d = srv.client()
        try:
            d.login("Denied", online=True)
            raise AssertionError("login of an unverified user succeeded")
        except ConnectionRefusedError as e:
            assert "Failed to verify username" in str(e), e
        d.expect_closed()
    finally:
        code = srv.stop()
        mock.stop()
        assert code == 0, f"server exit code {code}\n{srv.read_log()}"


@test()
def movement_streams_chunks(srv: Server):
    c = srv.client()
    j = join(c, "Walker", view=3)
    cx, cz = j["center"]
    # Walk +x across a chunk border: the view moves with the player (ChunkMap.move). The centre
    # first, then - at once - what left the view; what entered it comes in batches from this
    # tick's end on.
    before = set(c.chunks)
    assert before == mc.view_chunks(cx, cz, 3)
    mark = len(c.chunk_log)
    x, y, z = j["teleport"]["pos"]
    c.send("move_player_pos", struct.pack(">dddB", x + 16.0, y, z, 1))
    c.sync_chunks(3, (cx + 1, cz))
    after = mc.view_chunks(cx + 1, cz, 3)
    assert c.chunk_center == (cx + 1, cz) and set(c.chunks) == after
    log = c.chunk_log[mark:]
    assert log[0] == ("center", cx + 1, cz), log[0]
    gone = [e[1:] for e in log if e[0] == "forget"]
    assert set(gone) == before - after and len(gone) == len(before - after), gone
    assert gone == sorted(gone), "ChunkTrackingView.difference walks x, then z"
    new = [pos for e in log if e[0] == "batch" for pos in e[1]]
    assert set(new) == after - before and len(new) == len(after - before), new
    assert all(e[0] != "forget" for e in log[1 + len(gone):]), "what leaves the view is forgotten before anything is sent"
    # Within a batch the nearest first (PlayerChunkSender.collectChunksToSend).
    for e in log:
        if e[0] == "batch":
            dist = [(px - cx - 1) ** 2 + (pz - cz) ** 2 for px, pz in e[1]]
            assert dist == sorted(dist), dist
    # F3 ping graph
    c.send("ping_request", struct.pack(">q", 42))
    assert c.expect("pong_response").i64() == 42


@test()
def tab_list_and_duplicate_login(srv: Server):
    a = srv.client()
    join(a, "Alice")
    b = srv.client()
    jb = join(b, "Bob")
    assert [t["name"] for t in jb["tab"]] == ["Alice", "Bob"]
    r = a.expect("player_info_update")  # Alice learns about Bob
    r.u8(); r.varint(); r.uuid()
    assert r.str() == "Bob"

    # Same name logs in again: the old session is kicked, the new one is not.
    a2 = srv.client()
    ja2 = join(a2, "Alice")
    assert sorted(t["name"] for t in ja2["tab"]) == ["Alice", "Bob"]
    assert ja2["tab_packets"] == 2  # everyone already online arrives in ONE packet, then the newcomer itself
    assert a.expect("disconnect").nbt_text() == "You logged in from another location"
    a.expect_closed()
    # Bob sees old Alice leave, then new Alice arrive.
    r = b.expect("player_info_remove")
    assert r.varint() == 1 and r.uuid() == mc.offline_uuid("Alice")
    r = b.expect("player_info_update")
    r.u8(); r.varint(); r.uuid()
    assert r.str() == "Alice"

    # A client that just drops the connection is removed too.
    a2.close()
    r = b.expect("player_info_remove")
    assert r.varint() == 1 and r.uuid() == mc.offline_uuid("Alice")
    c = srv.client()
    c.handshake(1)
    c.send("status_request")
    assert json.loads(c.expect("status_response").str())["players"]["online"] == 1


@test(max_players=1)
def server_full(srv: Server):
    a = srv.client()
    join(a, "First")
    b = srv.client()
    try:
        b.login("Second")
        raise AssertionError("second player got into a full server")
    except ConnectionRefusedError as e:
        assert "full" in str(e), e
    b.expect_closed()


@test()
def rejects_wrong_version_and_bad_input(srv: Server):
    c = srv.client()
    c.handshake(2, protocol=META["protocol"] - 1)
    c.send("hello", mc.mc_str("Old") + bytes(16))
    msg = json.loads(c.expect("login_disconnect").str())["text"]
    assert msg == f"Outdated client! Please use {META['version']}", msg
    c.expect_closed()

    c = srv.client()
    c.handshake(2, protocol=META["protocol"] + 1)
    msg = json.loads(c.expect("login_disconnect").str())["text"]
    assert msg.startswith("Outdated server!"), msg

    # Zero length, over-long length varint, unknown handshake id, oversized frame, noise.
    for garbage in (b"\x00", b"\xff\xff\xff\xff\xff", b"\x02\x55\x00", b"\xff\x7f" + bytes(64), os.urandom(4096)):
        c = srv.client()
        c.send_raw(garbage)
        c.expect_closed()

    c = srv.client()  # invalid player name
    c.handshake(2)
    c.send("hello", mc.mc_str("has space") + bytes(16))
    c.expect_closed()

    c = srv.client()  # login packets out of order
    c.handshake(2)
    c.send("login_acknowledged")
    c.expect_closed()

    c = srv.client()  # client without the vanilla core pack is told why
    c.login("NoPack")
    try:
        c.configure(known_packs=[])
        raise AssertionError("configuration succeeded without known packs")
    except ConnectionRefusedError as e:
        assert "minecraft:core" in str(e), e

    check_join(join(srv.client(), "StillAlive"), "StillAlive")  # and the server is still fine


@test(login_timeout=1)
def stalled_login_times_out(srv: Server):
    """A connection that never completes a frame (slow loris, port scanner, HTTP probe) is dropped."""
    for partial in (b"\x05\x00\x01", b"GET / HTTP/1.1\r\n\r\n"):
        c = srv.client()
        t0 = time.time()
        c.send_raw(partial)
        c.expect_closed()
        assert 0.5 < time.time() - t0 < 3.5, time.time() - t0
    c = srv.client()  # ...and so is one that completes the handshake but never logs in
    c.handshake(2)
    c.expect_closed()


@test()
def split_and_coalesced_writes(srv: Server):
    """Frames cut at every possible byte boundary, and many frames in one segment."""
    c = srv.client()
    hs = varint(META["protocol"]) + mc.mc_str("localhost") + struct.pack(">H", 25565) + varint(1)
    f1 = varint(len(hs) + 1) + b"\x00" + hs
    f2 = varint(1) + b"\x00"
    f3 = varint(9) + b"\x01" + struct.pack(">q", 7)
    for b in f1 + f2:
        c.send_raw(bytes([b]))
        time.sleep(0.001)
    c.state = "status"
    assert json.loads(c.expect("status_response").str())["version"]["protocol"] == META["protocol"]
    c.send_raw(f3)
    assert c.expect("pong_response").i64() == 7

    c = srv.client()
    c.send_raw(f1 + f2 + f3)  # everything at once
    c.state = "status"
    c.expect("status_response")
    assert c.expect("pong_response").i64() == 7


# ----------------------------------------------------------------------------- blocks

def give(c: Client, slot: int, item: int, count: int = 1) -> None:
    """Creative inventory: put a stack into a slot of the inventory menu (36..44 = hotbar, 45 = off hand)."""
    c.send("set_creative_mode_slot", struct.pack(">h", slot) + mc.item_stack(item, count))


def click(c: Client, pos: tuple, face: int, seq: int, hand: int = 0, cursor: tuple = (0.5, 1.0, 0.5)) -> None:
    """use_item_on: right-click a face of a block (0 down, 1 up, 2 north, 3 south, 4 west, 5 east)."""
    c.send("use_item_on", varint(hand) + mc.pack_block_pos(*pos) + varint(face) + struct.pack(">fff", *cursor) +
           b"\x00\x00" + varint(seq))


def dig(c: Client, pos: tuple, seq: int, action: int = 0, face: int = 1) -> None:
    """player_action; action 0 = START_DESTROY_BLOCK, which is all a creative client sends to break a block."""
    c.send("player_action", varint(action) + mc.pack_block_pos(*pos) + bytes([face]) + varint(seq))


def expect_block(c: Client, pos: tuple, state: int) -> None:
    got = mc.parse_block_update(c.expect("block_update"))
    assert got == (pos, state), f"block_update {got}, expected {(pos, state)}"


def expect_ack(c: Client, seq: int) -> None:
    r = c.expect("block_changed_ack")
    assert r.varint() == seq
    r.done()


def expect_quiet(c: Client) -> None:
    """Nothing is on its way to this client: the next packet it gets is the answer to a ping sent now."""
    token = int(time.time() * 1000) & 0xFFFFFFFF
    c.send("ping_request", struct.pack(">q", token))
    assert c.expect("pong_response").i64() == token


def skip_tab_updates(c: Client, n: int) -> None:
    for _ in range(n):
        c.expect("player_info_update")


def walk_to_chunk(c: Client, j: dict, x: float, z: float, view: int) -> None:
    """Move and take the chunk stream that follows; returns once the view is settled."""
    c.send("move_player_pos", struct.pack(">dddB", x, j["teleport"]["pos"][1], z, 1))
    new = (int(x // 16), int(z // 16))
    c.sync_chunks(j["view"], new)
    # ...and, as a client would, says where it is again: what stands in the new chunks is shown.
    c.send("move_player_pos", struct.pack(">dddB", x, j["teleport"]["pos"][1], z, 1))
    j["center"] = new


GRASS_TOP = (0.5, 1.0, 0.5)  # hit location for a click on the middle of a block's top face
STONE, GLOW = "kStone", "kGlowstone"


@test()
def place_and_break_blocks(srv: Server):
    """A places and breaks; B stands next to A; C has A's chunk on the very edge of its view."""
    a, b, c = srv.client(), srv.client(), srv.client()
    ja = join(a, "Alice")
    join(b, "Bob")
    jc = join(c, "Carol", view=2)
    skip_tab_updates(a, 2)
    skip_tab_updates(b, 1)
    for cl in (a, b, c):
        cl.send("player_loaded")
    walk_to_chunk(c, jc, -40.0, 8.5, view=2)  # chunk (-3, 0): chunk (0, 0) is now on the border of Carol's view

    ground = (8, -61, 10)                      # a grass block two steps from Alice
    above = (8, -60, 10)
    give(a, 36, mc.ITEM["kGlowstone"])
    a.send("set_carried_item", struct.pack(">h", 0))
    click(a, ground, 1, seq=1)

    # Alice: the two blocks her click could have touched (straight from the handler), then the change
    # itself like every other viewer, then the acknowledgement of her prediction.
    expect_block(a, ground, mc.BLOCK["kGrassBlock"])
    expect_block(a, above, mc.BLOCK["kGlowstone"])
    expect_block(a, above, mc.BLOCK["kGlowstone"])
    expect_ack(a, 1)
    # Bob sees the block; his client relights its own copy, so no light is sent to him.
    expect_block(b, above, mc.BLOCK["kGlowstone"])
    expect_quiet(b)
    # ...and hears it (BlockItem.place: the block's place sound at its middle, (volume + 1) / 2,
    # pitch * 0.8). Alice does not: her client made the sound when it predicted the block.
    f32 = lambda v: struct.unpack(">f", struct.pack(">f", v))[0]
    assert b.sounds == [(mc.SOUND["kBlockGlassPlace"], 4, (8.5, -59.5, 10.5), 1.0, f32(0.8))], b.sounds
    assert not a.sounds, a.sounds
    # Carol has chunk (0, 0) at the edge of her view and cannot relight it herself: she gets the
    # light of every border chunk that changed (the glowstone reaches z = -4 and z = 24), then the block.
    lit = {}
    for _ in range(3):
        u = mc.parse_light_update(c.expect("light_update"))
        lit[(u["x"], u["z"])] = u
    assert set(lit) == {(0, 0), (0, -1), (0, 1)}, set(lit)
    here = lit[(0, 0)]
    assert here["block_mask"] == 0b110 and here["sky_mask"] == 0b010, (bin(here["block_mask"]), bin(here["sky_mask"]))
    assert mc.light_get(here["block"][1], 8, 4, 10) == 15       # the glowstone itself (y = -60 is local y 4)
    assert mc.light_get(here["block"][1], 8, 5, 10) == 14
    assert mc.light_get(here["block"][1], 11, 4, 10) == 12
    assert mc.light_get(here["block"][2], 8, 0, 10) == 3        # y = -48: twelve blocks up
    assert mc.light_get(here["sky"][1], 8, 4, 10) == 0          # opaque: no sky light inside it
    assert mc.light_get(here["sky"][1], 8, 5, 10) == 15
    assert lit[(0, 1)]["block_mask"] == 0b010 and mc.light_get(lit[(0, 1)]["block"][1], 8, 4, 0) == 9  # z = 16
    expect_block(c, above, mc.BLOCK["kGlowstone"])
    expect_quiet(c)

    # Someone who joins now gets the chunk with the block and its light already in it (the cached
    # frame was thrown away), and the heightmaps know the column grew.
    d = srv.client()
    jd = join(d, "Dave", view=2)
    skip_tab_updates(a, 1); skip_tab_updates(b, 1); skip_tab_updates(c, 1)
    ch = jd["chunks"][(0, 0)]
    assert mc.chunk_block(ch, 8, -60, 10) == mc.BLOCK["kGlowstone"]
    assert ch["sections"][0]["non_air"] == 4 * 256 + 1
    assert all(mc.heightmap_get(hm, 8 + 10 * 16) == 5 for hm in ch["heightmaps"].values())
    assert ch["light"]["block_mask"] == 0b110 and mc.light_get(ch["light"]["block"][1], 8, 4, 10) == 15
    assert mc.light_get(ch["light"]["sky"][1], 8, 4, 10) == 0
    plains = mc.load_registry("worldgen_biome").index("minecraft:plains")
    check_flat_chunk(jd["chunks"][(2, 2)], plains)  # light never got that far
    d.close()
    for cl in (a, b, c):
        cl.expect("player_info_remove")

    # Break it again (creative: one START_DESTROY_BLOCK and the block is gone).
    dig(a, above, seq=2)
    expect_block(a, above, 0)
    expect_ack(a, 2)
    expect_block(b, above, 0)
    dark = {}
    for _ in range(3):
        u = mc.parse_light_update(c.expect("light_update"))
        dark[(u["x"], u["z"])] = u
    assert set(dark) == {(0, 0), (0, -1), (0, 1)}
    # The layers were written, so vanilla keeps sending them as arrays (now all zero), not as "empty".
    assert dark[(0, 0)]["block_mask"] == 0b110 and set(dark[(0, 0)]["block"][1]) == {0}
    assert mc.light_get(dark[(0, 0)]["sky"][1], 8, 4, 10) == 15
    expect_block(c, above, 0)
    expect_quiet(a); expect_quiet(b); expect_quiet(c)


@test()
def placement_rules(srv: Server):
    a, b = srv.client(), srv.client()
    # A small view: the sixty ticks below run from the moment Alice joined, and the 441 chunks of
    # the default view take a sanitized server longer than that to make and send.
    join(a, "Alice", view=2)
    grass, air = mc.BLOCK["kGrassBlock"], 0

    # Until the client says it finished loading (or 60 ticks pass) block actions are ignored - no
    # acknowledgement either. (Before Bob joins: on a busy machine that alone is sixty ticks.)
    give(a, 36, mc.ITEM["kStone"])
    click(a, (8, -61, 10), 1, seq=1)
    dig(a, (8, -61, 10), seq=2)
    expect_quiet(a)
    join(b, "Bob", view=2)
    skip_tab_updates(a, 1)
    a.send("player_loaded")
    b.send("player_loaded")

    # Out of reach (creative: 5 blocks, the server allows 1 more): acknowledged, nothing else.
    click(a, (8, -61, 40), 1, seq=3)
    expect_ack(a, 3)
    # In reach again: several actions in one tick are acknowledged once, with the highest sequence.
    seq = 4
    click(a, (10, -61, 10), 1, seq=seq)      # stone on the grass at (10, -60, 10)
    expect_block(a, (10, -61, 10), grass)
    expect_block(a, (10, -60, 10), mc.BLOCK["kStone"])
    expect_block(a, (10, -60, 10), mc.BLOCK["kStone"])
    expect_ack(a, seq)
    expect_block(b, (10, -60, 10), mc.BLOCK["kStone"])

    # Cannot build where a player stands (both are at 8.5, -60, 8.5).
    seq += 1
    click(a, (8, -61, 8), 1, seq=seq)
    expect_block(a, (8, -61, 8), grass)
    expect_block(a, (8, -60, 8), air)
    expect_ack(a, seq)
    expect_quiet(b)

    # A log takes its axis from the clicked face: against the east side of the stone it lies along x.
    give(a, 37, mc.ITEM["kOakLog"])
    a.send("set_carried_item", struct.pack(">h", 1))
    seq += 1
    click(a, (10, -60, 10), 5, seq=seq, cursor=(1.0, 0.5, 0.5))
    log_x = mc.BLOCK["kOakLog"] - 1  # states are ordered axis = x, y (default), z
    expect_block(a, (10, -60, 10), mc.BLOCK["kStone"])
    expect_block(a, (11, -60, 10), log_x)
    expect_block(a, (11, -60, 10), log_x)
    expect_ack(a, seq)
    expect_block(b, (11, -60, 10), log_x)

    # Snow on grass: the grass below turns snowy. Two changes in one section travel as one packet.
    give(a, 38, mc.ITEM["kSnowBlock"])
    a.send("set_carried_item", struct.pack(">h", 2))
    seq += 1
    click(a, (8, -61, 11), 1, seq=seq)
    snowy = grass - 1  # snowy=true comes before the default snowy=false
    both = {(8, -60, 11): mc.BLOCK["kSnowBlock"], (8, -61, 11): snowy}
    expect_block(a, (8, -61, 11), snowy)
    expect_block(a, (8, -60, 11), mc.BLOCK["kSnowBlock"])
    assert mc.parse_section_blocks_update(a.expect("section_blocks_update")) == both
    expect_ack(a, seq)
    assert mc.parse_section_blocks_update(b.expect("section_blocks_update")) == both
    seq += 1
    dig(a, (8, -60, 11), seq=seq)  # and back
    back = {(8, -60, 11): air, (8, -61, 11): grass}
    assert mc.parse_section_blocks_update(a.expect("section_blocks_update")) == back
    expect_ack(a, seq)
    assert mc.parse_section_blocks_update(b.expect("section_blocks_update")) == back

    # A block whose placement needs behaviour that is not written yet (a bell: what it hangs on, its
    # signal) is not placed at all; the client is told what is really there.
    give(a, 39, mc.ITEM["kBell"])
    a.send("set_carried_item", struct.pack(">h", 3))
    seq += 1
    click(a, (8, -61, 12), 1, seq=seq)
    expect_block(a, (8, -61, 12), grass)
    expect_block(a, (8, -60, 12), air)
    expect_ack(a, seq)
    expect_quiet(b)

    # A sword in hand does not break blocks in creative: the client's prediction is undone.
    give(a, 40, mc.ITEM["kDiamondSword"])
    a.send("set_carried_item", struct.pack(">h", 4))
    seq += 1
    dig(a, (10, -60, 10), seq=seq)
    expect_block(a, (10, -60, 10), mc.BLOCK["kStone"])
    expect_ack(a, seq)
    expect_quiet(b)

    # Empty hand: the click does nothing, the block breaks.
    a.send("set_carried_item", struct.pack(">h", 8))
    seq += 1
    click(a, (10, -60, 10), 1, seq=seq)
    expect_block(a, (10, -60, 10), mc.BLOCK["kStone"])
    expect_block(a, (10, -59, 10), air)
    expect_ack(a, seq)
    seq += 1
    dig(a, (10, -60, 10), seq=seq)
    expect_block(a, (10, -60, 10), air)
    expect_ack(a, seq)
    expect_block(b, (10, -60, 10), air)
    # Bedrock is just a block to a creative player; below it there is nothing to break.
    seq += 1
    dig(a, (8, -61, 9), seq=seq)
    dig(a, (8, -62, 9), seq=seq + 1)
    dig(a, (8, -63, 9), seq=seq + 2)
    dig(a, (8, -64, 9), seq=seq + 3)
    dig(a, (8, -65, 9), seq=seq + 4)
    changes = {}
    while len(changes) < 4:
        got, r = a.recv()
        if got == "block_update":
            pos, state = mc.parse_block_update(r)
            changes[pos] = state
        else:
            assert got == "section_blocks_update", got
            changes.update(mc.parse_section_blocks_update(r))
    assert changes == {(8, y, 9): air for y in (-61, -62, -63, -64)}, changes
    expect_ack(a, seq + 4)
    expect_quiet(a)


# ----------------------------------------------------------------------------- entities

BYTE, FLOAT, POSE_T, ARM = mc.SERIALIZER["kByte"], mc.SERIALIZER["kFloat"], mc.SERIALIZER["kPose"], mc.SERIALIZER["kHumanoidArm"]
D_FLAGS, D_POSE, D_HEALTH = mc.DATA["kSharedFlags"], mc.DATA["kPose"], mc.DATA["kHealth"]
D_HAND, D_SKIN = mc.DATA["kPlayerMainHand"], mc.DATA["kPlayerModeCustomisation"]
# What everyone is told about a player that just stands there: full health and the skin layers its
# client asked for (mcproto sends 0x7F). The same two entries a vanilla server sends.
FRESH_PLAYER = {D_HEALTH: (FLOAT, 20.0), D_SKIN: (BYTE, 0x7F)}
SPAWN = (8.5, -60.0, 8.5)


def settle(*clients: Client, ticks: int = 4) -> None:
    """Whatever the server decided because of packets already sent has reached these clients.

    A ping is answered in the tick that reads it, ahead of that tick's entity updates. Once every
    client has its first answer, the packets sent before are in; each further round is one more
    whole tick, and three cover the slowest reaction there is (an update interval of 2, then a
    pose that follows a tick later)."""
    for i in range(ticks):
        for c in clients:
            c.send("ping_request", struct.pack(">q", 0x5E77 + i))
        for c in clients:
            assert c.expect("pong_response").i64() == 0x5E77 + i


def walk(c: Client, j: dict, x: float, z: float, view: int, y: float = SPAWN[1], ground: bool = True) -> None:
    """Move to (x, y, z); if that crosses a chunk border, take the chunks that come with it."""
    if (int(x // 16), int(z // 16)) != tuple(j["center"]):
        assert y == SPAWN[1] and ground
        walk_to_chunk(c, j, x, z, view)
    else:
        c.send("move_player_pos", struct.pack(">dddB", x, y, z, 1 if ground else 0))


def look(c: Client, yaw: float, pitch: float) -> None:
    c.send("move_player_rot", struct.pack(">ffB", yaw, pitch, 1))


DOWN = 90.0     # the pitch of a player that looks at its feet: what it drops lands there


def log_of(c: Client, eid: int, since: int = 0) -> list:
    return [(name, what) for name, e, what in c.entity_log[since:] if e == eid]


@test()
def players_see_each_other(srv: Server):
    a, b = srv.client(), srv.client()
    ja = join(a, "Alice")
    ida = ja["login"]["entity_id"]
    a.ticks(3)
    # Alone in the world: the only entity news is about oneself, once - its permission level
    # (entity event 24: none) at the join, then its own data.
    assert a.own_data == FRESH_PLAYER, a.own_data
    assert not a.entities and [e[:1] + e[2:] if e[0] == "entity_event" else e[:1] for e in a.entity_log] == [
        ("entity_event", 24), ("set_entity_data",)], a.entity_log

    jb = join(b, "Bob")
    idb = jb["login"]["entity_id"]
    assert idb != ida
    # The tab-list entry first: a client cannot create a player it has no entry for.
    a.expect("player_info_update")
    assert not a.entities
    settle(b, a)
    assert set(a.entities) == {idb} and set(b.entities) == {ida}, (set(a.entities), set(b.entities))
    eb, ea = a.entities[idb], b.entities[ida]
    assert eb.uuid == mc.offline_uuid("Bob") and ea.uuid == mc.offline_uuid("Alice")
    assert eb.type == mc.ENTITY_TYPE["kPlayer"] and eb.object_data == 0 and eb.velocity == (0.0, 0.0, 0.0)
    assert eb.pos == SPAWN and ea.pos == SPAWN and (eb.yaw, eb.pitch, eb.head) == (0.0, 0.0, 0)
    assert eb.data == FRESH_PLAYER and ea.data == FRESH_PLAYER and b.own_data == FRESH_PLAYER
    # A sees Bob appear as vanilla shows it: the bundle, then Bob's first update - a zero move
    # (every 60th tick of an entity's life sends its position, tick 0 included) and its data.
    assert [n for n, _ in log_of(a, idb)] == ["add_entity", "set_entity_data", "move_entity_pos", "set_entity_data"], log_of(a, idb)
    names = [e[0] for e in a.entity_log]
    at = names.index("add_entity")
    assert names[at - 1:at + 3] == ["bundle_delimiter", "add_entity", "set_entity_data", "bundle_delimiter"] and eb.bundled
    assert log_of(a, idb)[2] == ("move_entity_pos", (0, SPAWN)) and not eb.on_ground  # no steps yet: a plain delta

    # ---- Bob walks. The first packet says "on the ground", which he was not: that goes out as an
    # absolute position; after it, deltas, each one step that took as many ticks as the update is apart.
    mark = len(a.entity_log)
    x, y, z = SPAWN
    for _ in range(8):
        x += 0.25
        b.send("move_player_pos", struct.pack(">dddB", x, y, z, 1))
        b.ticks(2)
    settle(b, a)
    assert eb.pos == (x, y, z) and eb.on_ground, eb.pos
    moves = log_of(a, idb, mark)
    assert moves[0][0] == "entity_position_sync" and moves[0][1][0] == 1, moves
    assert {n for n, _ in moves[1:]} == {"move_entity_pos"} and all(steps == 1 for _, (steps, _) in moves[1:]), moves
    assert set(eb.steps) <= {1, 2}, eb.steps
    assert not log_of(b, ida, 0)[4:], "Alice did nothing, and still Bob was told something"

    # ---- Bob turns: the body at once, the head after his own tick has copied it.
    mark = len(a.entity_log)
    b.send("move_player_rot", struct.pack(">ffB", 90.0, -20.0, 1))
    settle(b, a)
    assert (eb.yaw, eb.pitch, eb.head) == (90.0, -15 * 360 / 256, 64), (eb.yaw, eb.pitch, eb.head)
    assert [n for n, _ in log_of(a, idb, mark)] == ["move_entity_rot", "rotate_head"], log_of(a, idb, mark)
    # Angles are wrapped and the pitch clamped before anyone is told.
    b.send("move_player_pos_rot", struct.pack(">dddffB", x, y, z + 0.5, 270.0, 123.0, 1))
    z += 0.5
    settle(b, a)
    assert (eb.yaw, eb.pitch, eb.head) == (-90.0, 90.0, -64) and eb.pos == (x, y, z), (eb.yaw, eb.pitch, eb.head, eb.pos)

    # ---- sneaking: the key is a flag at once; the pose follows from Bob's own tick, one tick later.
    for cl in (a, b):
        cl.send("player_loaded")
    mark = len(a.entity_log)
    b.send("player_input", bytes([0x20]))
    settle(b, a)
    assert [w for n, w in log_of(a, idb, mark)] == [{D_FLAGS: (BYTE, 0x02)}, {D_POSE: (POSE_T, mc.POSE["kCrouching"])}], log_of(a, idb, mark)
    assert b.own_data[D_FLAGS] == (BYTE, 0x02) and b.own_data[D_POSE] == (POSE_T, mc.POSE["kCrouching"])  # Bob is told too
    b.send("player_input", bytes([0x00]))
    b.send("player_command", varint(idb) + varint(1) + varint(0))  # START_SPRINTING
    settle(b, a)
    assert eb.data[D_FLAGS] == (BYTE, 0x08) and eb.data[D_POSE] == (POSE_T, mc.POSE["kStanding"]), eb.data
    b.send("player_command", varint(idb) + varint(2) + varint(0))
    # Options changed in play: left-handed, no cape.
    b.send("client_information", mc.mc_str("en_us") + struct.pack(">b", 10) + varint(0) + b"\x01" + b"\x7e" + varint(0) +
           b"\x00\x01" + varint(0))
    settle(b, a)
    assert eb.data[D_FLAGS] == (BYTE, 0) and eb.data[D_HAND] == (ARM, 0) and eb.data[D_SKIN] == (BYTE, 0x7E), eb.data

    # ---- too far for a delta of shorts (8 blocks): an absolute position, exact to the last bit.
    mark = len(a.entity_log)
    x -= 9.3  # stays inside the chunk: no chunk traffic to wade through
    b.send("move_player_pos", struct.pack(">dddB", x, y, z, 1))
    settle(b, a)
    assert eb.pos == (x, y, z) and [n for n, _ in log_of(a, idb, mark)] == ["entity_position_sync"], log_of(a, idb, mark)
    # ...and leaving the ground is one too, whatever the distance.
    mark = len(a.entity_log)
    b.send("move_player_pos", struct.pack(">dddB", x, y + 0.5, z, 0))
    settle(b, a)
    assert eb.pos == (x, y + 0.5, z) and not eb.on_ground and log_of(a, idb, mark)[0][0] == "entity_position_sync"

    # ---- someone who joins now is shown Bob as he is: where his viewers believe him, turned, left-handed.
    c = srv.client()
    jc = join(c, "Carol")
    idc = jc["login"]["entity_id"]
    skip_tab_updates(a, 1)
    skip_tab_updates(b, 1)
    settle(c, a, b)
    assert set(c.entities) == {ida, idb} and set(a.entities) == {idb, idc}
    cb_ = c.entities[idb]
    assert cb_.pos == eb.pos and (cb_.yaw, cb_.pitch, cb_.head) == (eb.yaw, eb.pitch, eb.head), (cb_.pos, cb_.yaw, cb_.pitch, cb_.head)
    # Only what differs from a fresh entity is sent: no flags, no pose - Bob stands again.
    assert cb_.data == {D_HEALTH: (FLOAT, 20.0), D_HAND: (ARM, 0), D_SKIN: (BYTE, 0x7E)}, cb_.data

    # ---- Bob leaves: the entity goes, then the tab-list entry.
    b.close()
    a.expect("player_info_remove")
    assert set(a.entities) == {idc}
    c.expect("player_info_remove")
    assert set(c.entities) == {ida}


@test(view_distance=2)
def entities_enter_and_leave_view(srv: Server):
    """With a view of 2 chunks, entities are shown up to 32 blocks away (horizontally, inclusive)."""
    a, b = srv.client(), srv.client()
    ja = join(a, "Alice", view=2)
    jb = join(b, "Bob", view=2)
    ida, idb = ja["login"]["entity_id"], jb["login"]["entity_id"]
    a.expect("player_info_update")
    settle(b, a)
    assert idb in a.entities and ida in b.entities

    # Bob walks away along x; Alice never sends a thing.
    x = SPAWN[0]
    for step in range(8):
        x += 4.0
        walk(b, jb, x, SPAWN[2], view=2)
        settle(b, a)
        assert idb in a.entities and ida in b.entities, f"lost sight at {x - SPAWN[0]} blocks"
        assert a.entities[idb].pos == (x, SPAWN[1], SPAWN[2])
    assert x - SPAWN[0] == 32.0
    walk(b, jb, x + 0.5, SPAWN[2], view=2)
    settle(b, a)
    assert not a.entities and not b.entities, "still visible at 32.5 blocks"
    assert a.entity_log[-1] == ("remove_entities", idb, None) and b.entity_log[-1] == ("remove_entities", ida, None)
    # Height does not count.
    b.send("move_player_pos", struct.pack(">dddB", x, SPAWN[1] + 100.0, SPAWN[2], 0))
    settle(b, a)
    assert idb in a.entities and ida in b.entities
    eb = a.entities[idb]
    assert eb.pos == (x, SPAWN[1] + 100.0, SPAWN[2]) and eb.bundled and eb.data == FRESH_PLAYER, eb.pos
    # Out again (one block is enough), and this time it is Alice who walks up to Bob.
    b.send("move_player_pos", struct.pack(">dddB", x + 1.0, SPAWN[1] + 100.0, SPAWN[2], 0))
    settle(b, a)
    assert not a.entities and not b.entities
    walk(a, ja, SPAWN[0] + 8.0, SPAWN[2], view=2)
    settle(a, b)
    assert idb in a.entities and ida in b.entities
    assert a.entities[idb].pos == (x + 1.0, SPAWN[1] + 100.0, SPAWN[2]) and b.entities[ida].pos == (SPAWN[0] + 8.0, SPAWN[1], SPAWN[2])

    # Entity ids are reused (they index a table): whoever joins after Bob left gets his.
    b.close()
    a.expect("player_info_remove")
    assert not a.entities
    c = srv.client()
    jc = join(c, "Carol", view=2)
    assert jc["login"]["entity_id"] == idb
    a.expect("player_info_update")
    settle(c, a)
    assert a.entities[idb].uuid == mc.offline_uuid("Carol") and a.entities[idb].pos == SPAWN


# ----------------------------------------------------------------------------- inventory

PICKUP, QUICK_MOVE, SWAP, CLONE, THROW, QUICK_CRAFT, PICKUP_ALL = range(7)   # ContainerInput
OUTSIDE = -999
DROP_ALL, DROP_ONE, SWAP_HANDS = 4, 5, 7                                      # ServerboundPlayerActionPacket.Action
MAINHAND, OFFHAND, FEET, LEGS, CHEST, HEAD = (mc.EQUIPMENT_SLOT[k] for k in ("kMainhand", "kOffhand", "kFeet", "kLegs", "kChest", "kHead"))
I = mc.ITEM
D_ITEM = mc.ITEM_DATA["kItem"]
BOOL, STACK = mc.SERIALIZER["kBoolean"], mc.SERIALIZER["kItemStack"]
EYE = 1.62            # a standing player's eyes; an item appears 0.3 (as a float) below them
DROP_Y = SPAWN[1] + struct.unpack(">f", struct.pack(">f", EYE))[0] - struct.unpack(">f", struct.pack(">f", 0.3))[0]


def plain(item: str, count: int = 1) -> tuple:
    """A stack without components, as the test client reads it."""
    return (I[item], count, {})


def menu_click(c: Client, slot: int, button: int, kind: int, changed: dict | None = None, carried=None, state: int | None = None) -> None:
    """container_click on the menu that is open - the player's own, or the one a block opened.
    `changed` and `carried` are what a client reports of its own prediction: {slot: (item, count)
    or None}. Reporting nothing makes the server describe everything the click did."""
    changed = changed or {}
    body = varint(c.window["id"] if c.window else 0) + varint(c.state_id if state is None else state)
    body += struct.pack(">hb", slot, button) + varint(kind)
    body += varint(len(changed)) + b"".join(struct.pack(">h", k) + mc.hashed_stack(v) for k, v in changed.items())
    c.send("container_click", body + mc.hashed_stack(carried))


def action(c: Client, kind: int) -> None:
    c.send("player_action", varint(kind) + mc.pack_block_pos(0, 0, 0) + b"\x00" + varint(0))


def server_menu(c: Client) -> list:
    """The menu as the server holds it: a click that does nothing, with a state id the server
    has never used, makes it send everything (handleContainerClick: broadcastFullState)."""
    before = len(c.menu_log)
    menu_click(c, -1, 0, PICKUP, carried=c.cursor[:2] if c.cursor else None, state=(c.state_id + 1000) & 32767)
    settle(c, ticks=2)
    assert [m[0] for m in c.menu_log[before:]] == ["container_set_content"], c.menu_log[before:]
    return c.slots


def expect_kick(c: Client, why: str) -> None:
    got, r = c.recv()
    assert got == "disconnect", f"{why}: expected a disconnect, got {got}"
    c.expect_closed()


@test()
def creative_inventory(srv: Server):
    c = srv.client()
    join(c, "Alice")
    c.send("player_loaded")
    # The join: the hotbar slot in hand right after the abilities, the whole (empty) menu at the end.
    assert c.menu_log == [("set_held_slot", 0), ("container_set_content", 1)], c.menu_log
    assert c.slots == [None] * 46 and c.cursor is None and c.held_slot == 0

    # The creative inventory screen owns its slots and tells the server: nothing comes back -
    # but for the crafting result, which the server says again whenever the grid changes.
    give(c, 36, I["kStone"], 64)
    give(c, 9, I["kDirt"], 3)
    give(c, 1, I["kGlowstone"], 5)    # the crafting grid holds items too
    give(c, 6, I["kStone"], 2)        # ...and it may put anything anywhere, armour slots included
    give(c, 0, I["kStone"], 1)        # but not into the crafting result (slots 1..45 only)
    give(c, 46, I["kStone"], 1)
    give(c, 37, I["kStone"], 65)      # more than a stack of it: ignored
    give(c, 38, I["kEnderPearl"], 17)
    give(c, 38, I["kEnderPearl"], 16)
    settle(c)
    assert c.menu_log[2:] == [("container_set_slot", 0, None)] and not c.sounds, (c.menu_log, c.sounds)   # glowstone makes nothing
    slots = server_menu(c)
    held = {i: s for i, s in enumerate(slots) if s}
    assert held == {1: plain("kGlowstone", 5), 6: plain("kStone", 2), 9: plain("kDirt", 3), 36: plain("kStone", 64),
                    38: plain("kEnderPearl", 16)}, held
    give(c, 9, 0, 0)                  # an empty stack empties the slot
    give(c, 6, I["kAir"], 5)          # so does air
    settle(c)
    assert {i for i, s in enumerate(server_menu(c)) if s} == {1, 36, 38}

    # Components the server reads are kept and come back as vanilla would write them: here a
    # damaged sword with a padded VarInt, out of order with its repair cost.
    c.send("set_creative_mode_slot", struct.pack(">h", 40) + mc.item_stack(
        I["kDiamondSword"], 1, {"kRepairCost": varint(3), "kDamage": b"\x85\x00"}, removed=("kLore",)))
    potion = {"kPotionContents": b"\x01" + varint(7) + b"\x00" + varint(0) + b"\x00"}
    c.send("set_creative_mode_slot", struct.pack(">h", 41) + mc.item_stack(I["kPotion"], 1, potion))
    settle(c)
    slots = server_menu(c)
    assert slots[40] == (I["kDiamondSword"], 1, {"kDamage": 5, "kRepairCost": 3, "kLore": None}), slots[40]
    assert slots[41] == (I["kPotion"], 1, {"kPotionContents": {"potion": 7, "color": None, "effects": [], "name": None}}), slots[41]

    # Text and NBT are tags, and a tag has many spellings: what comes back is the one vanilla
    # writes - a name's entries in the order of its HashMap, custom data without the repeat.
    name = {"italic": mc.Byte(0), "text": "Excalibur", "color": "#ffaa00", "unknown": 1}
    lore = [{"text": "Forged"}, ["in ", {"text": "fire", "color": "red"}]]
    data = mc.nbt({"uses": 3, "owner": "Alice"})[:-1] + b"\x03\x00\x04uses\x00\x00\x00\x04\x00"   # ...and "uses" again
    c.send("set_creative_mode_slot", struct.pack(">h", 43) + mc.item_stack(I["kDiamondSword"], 1, {
        "kCustomName": mc.nbt(name), "kLore": varint(2) + mc.nbt(lore[0]) + mc.nbt(lore[1]), "kCustomData": data}))
    settle(c)
    comps = server_menu(c)[43][2]
    assert mc.nbt(comps["kCustomName"]) == mc.nbt({"color": "#FFAA00", "text": "Excalibur", "italic": mc.Byte(0)}), comps
    assert [mc.nbt(line) for line in comps["kLore"]] == [mc.nbt("Forged"), mc.nbt({"extra": [{"color": "red", "text": "fire"}], "text": "in "})], comps
    assert mc.nbt(comps["kCustomData"]) == mc.nbt({"owner": "Alice", "uses": 4}), comps
    give(c, 43, 0, 0)

    # The ominous banner, as Raid.getBannerComponentPatch makes it: the one stack among the
    # creative inventory's that carries text - its name.
    patterns, dye = mc.load_registry("banner_pattern"), {"gray": 7, "light_gray": 8, "cyan": 9, "black": 15}
    layers = [("rhombus", "cyan"), ("stripe_bottom", "light_gray"), ("stripe_center", "gray"), ("border", "light_gray"),
              ("stripe_middle", "black"), ("half_horizontal", "light_gray"), ("circle", "light_gray"), ("border", "black")]
    layers = [(patterns.index("minecraft:" + p), dye[d]) for p, d in layers]
    c.send("set_creative_mode_slot", struct.pack(">h", 43) + mc.item_stack(I["kWhiteBanner"], 1, {
        "kBannerPatterns": varint(8) + b"".join(varint(p + 1) + varint(d) for p, d in layers),
        "kTooltipDisplay": b"\x00" + varint(1) + varint(mc.COMPONENT["kBannerPatterns"]),
        "kItemName": mc.nbt({"translate": "block.minecraft.ominous_banner"}), "kRarity": varint(1)}))
    settle(c)
    assert server_menu(c)[43] == (I["kWhiteBanner"], 1, {
        "kItemName": {"translate": "block.minecraft.ominous_banner"}, "kRarity": 1,
        "kTooltipDisplay": (False, [mc.COMPONENT["kBannerPatterns"]]), "kBannerPatterns": layers}), c.slots[43]
    give(c, 43, 0, 0)

    # A component it does not read yet: the stack is refused, and the slot is sent back as it is
    # here - the client shows the stack already. (Vanilla would have taken it.)
    before = len(c.menu_log)
    boxed = {"kTool": varint(0)}   # what an item does: a behaviour component
    c.send("set_creative_mode_slot", struct.pack(">h", 42) + mc.item_stack(I["kStone"], 1, boxed))
    c.send("set_creative_mode_slot", struct.pack(">h", 36) + mc.item_stack(I["kStone"], 1, boxed))
    # ...and so is a text with a part it does not read (a selector), or lore longer than a stack carries here.
    c.send("set_creative_mode_slot", struct.pack(">h", 44) + mc.item_stack(I["kStone"], 1, {"kCustomName": mc.nbt({"selector": "@a"})}))
    c.send("set_creative_mode_slot", struct.pack(">h", 45) + mc.item_stack(I["kStone"], 1, {
        "kLore": varint(20) + b"".join(mc.nbt(chr(97 + i) * 60000) for i in range(20))}))     # 1.2 MiB
    settle(c)
    assert c.menu_log[before:] == [("container_set_slot", 42, None), ("container_set_slot", 36, plain("kStone", 64)),
                                   ("container_set_slot", 44, None), ("container_set_slot", 45, None)], c.menu_log[before:]
    c.send("set_creative_mode_slot", struct.pack(">h", -1) + mc.item_stack(I["kStone"], 1, boxed))  # thrown away: nothing to put right
    settle(c)
    assert len(c.menu_log) == before + 4 and not c.entities

    # set_carried_item: a slot outside the hotbar is ignored (vanilla logs a warning).
    c.send("set_carried_item", struct.pack(">h", 9))
    c.send("set_carried_item", struct.pack(">h", -1))
    expect_quiet(c)

    # ---- pick block (the middle click): the server finds the item and says which slot is in hand.
    def pick(pos):
        mark = len(c.menu_log)
        c.send("pick_item_from_block", mc.pack_block_pos(*pos) + b"\x00")
        settle(c, ticks=2)
        return c.menu_log[mark:]
    for slot in range(1, 46):
        give(c, slot, 0, 0)
    give(c, 20, I["kDirt"], 5)
    settle(c)             # emptying the crafting grid: its result is said each time
    under = (8, -61, 8)   # the grass block Alice stands on; dirt below it
    # Not in the inventory: creative makes one, in the hand's slot if that is free.
    assert pick(under) == [("set_held_slot", 0), ("container_set_slot", 36, plain("kGrassBlock"))]
    assert pick(under) == [("set_held_slot", 0)]   # in hand already: only the answer
    # Further back in the inventory: it trades places with the first free hotbar slot after the hand.
    assert pick((8, -62, 8)) == [("set_held_slot", 1), ("container_set_slot", 20, None), ("container_set_slot", 37, plain("kDirt", 5))]
    assert pick(under) == [("set_held_slot", 0)]   # in the hotbar: selected
    assert pick((8, -59, 8)) == []                 # air has no item
    assert pick((8, -61, 30)) == []                # out of reach
    assert pick((8, 400, 8)) == []                 # outside the world


@test()
def malformed_item_stacks_disconnect(srv: Server):
    """What vanilla's decoder throws on closes the connection; the server lives on."""
    bad = {
        "a count over 99": mc.item_stack(I["kStone"], 100),
        "an item that does not exist": varint(1) + varint(I["kCount"]) + varint(0) + varint(0),
        "a component type that does not exist": varint(1) + varint(1) + varint(1) + varint(0) + varint(mc.COMPONENT["kCount"]) + varint(0),
        "a value longer than the packet": varint(1) + varint(1) + varint(1) + varint(0) + varint(mc.COMPONENT["kDamage"]) + varint(9) + b"\x01",
        "a damage below zero": mc.item_stack(I["kDiamondSword"], 1, {"kDamage": varint(0xFFFFFFFF)}),
        "a stack size of 100": mc.item_stack(I["kStone"], 1, {"kMaxStackSize": varint(100)}),
        "an enchantment that does not exist": mc.item_stack(I["kDiamondSword"], 1, {"kEnchantments": varint(1) + varint(200) + varint(1)}),
        "a name that is half a tag": mc.item_stack(I["kStone"], 1, {"kCustomName": b"\x08\x00\x05hi"}),
        "a name that is a number": mc.item_stack(I["kStone"], 1, {"kCustomName": mc.nbt(5)}),
        "a name without text": mc.item_stack(I["kStone"], 1, {"kItemName": mc.nbt({"color": "red"})}),
        "a name in no colour": mc.item_stack(I["kStone"], 1, {"kCustomName": mc.nbt({"text": "x", "color": "pinkish"})}),
        "257 lines of lore": mc.item_stack(I["kStone"], 1, {"kLore": varint(257) + mc.nbt("") * 257}),
        "custom data that is a list": mc.item_stack(I["kStone"], 1, {"kCustomData": mc.nbt([1, 2])}),
        "the data of a block entity that does not exist": mc.item_stack(I["kStone"], 1, {"kBlockEntityData": varint(200) + mc.nbt({})}),
        "a book copied four times": mc.item_stack(I["kWrittenBook"], 1, {"kWrittenBookContent": mc.mc_str("t") + b"\x00" + mc.mc_str("a") + varint(4) + varint(0) + b"\x00"}),
        "bytes after the stack": mc.item_stack(I["kStone"], 1) + b"\x00",
        "no stack at all": b"",
    }
    for i, (why, stack) in enumerate(bad.items()):
        c = srv.client()
        join(c, f"Mallory{i}")
        c.send("set_creative_mode_slot", struct.pack(">h", 36) + stack)
        expect_kick(c, why)
        c.close()
    # A click that names a slot vanilla would index its list with, and one whose stacks are no stacks.
    for i, body in enumerate([
        varint(0) + varint(1) + struct.pack(">hb", -1, 0) + varint(SWAP) + varint(0) + b"\x00",
        varint(0) + varint(1) + struct.pack(">hb", 9, 0) + varint(PICKUP) + varint(0) + b"\x01" + varint(I["kCount"]) + varint(1) + varint(0) + varint(0),
        varint(0) + varint(1) + struct.pack(">hb", 9, 0) + varint(PICKUP) + varint(129),
    ]):
        c = srv.client()
        join(c, f"Clicky{i}")
        c.send("container_click", body)
        expect_kick(c, f"click {i}")
        c.close()
    c = srv.client()
    check_join(join(c, "Alice"), "Alice")


# At vanilla's rate: what a client sends is forgiven by the tick, and the burst below has to come
# within a tick or two. (Megabytes through the test client: it fills a core by itself.)
@test(tick_rate=20)
def heavy_stacks(srv: Server):
    """Stacks of up to a megabyte: kept, shown to others, there again when their holder is - sent slot by
    slot when no frame holds them all, and bounded: how fast a client may send them, how much of them it
    may come to carry."""
    a, b = srv.client(), srv.client()
    join(a, "Alice")
    jb = join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    settle(b, a)

    def stack(slot: int, floats: int, tint: int) -> tuple:
        """custom_model_data: so many floats, no flags, no strings, one colour that tells the stacks apart."""
        value = varint(floats) + struct.pack(">f", 1.0) * floats + varint(0) + varint(0) + varint(1) + struct.pack(">i", tint)
        return "set_creative_mode_slot", struct.pack(">h", slot) + mc.item_stack(I["kStone"], 1, {"kCustomModelData": value})

    def put(slot: int, floats: int, tint: int) -> None:
        b.send(*stack(slot, floats, tint))

    def read(floats: int, tint: int) -> tuple:
        return (I["kStone"], 1, {"kCustomModelData": ([1.0] * floats, [], [], [tint])})

    def whole_menu() -> list:
        """As server_menu() - but this menu is more than a frame holds, and comes slot by slot."""
        before = len(b.menu_log)
        menu_click(b, -1, 0, PICKUP, carried=None, state=(b.state_id + 1000) & 32767)
        settle(b, ticks=2)
        kinds = [m[0] for m in b.menu_log[before:]]
        assert kinds == ["container_set_slot"] * 46 + ["set_cursor_item"], kinds
        return b.slots

    # 160 KiB in the hand: kept, and Alice is shown it.
    put(36, 40000, 1)
    settle(b, a)
    assert a.entities[jb["login"]["entity_id"]].equipment == {MAINHAND: read(40000, 1)}

    # Eight stacks of 900 KiB at once. A client may send four megabytes of heavy stacks in a
    # burst: that is the one above and four of these. The rest are refused unread, and their
    # slots come back as they are here - empty.
    before = len(b.menu_log)
    b.send_together(*[stack(37 + i, 225000, 10 + i) for i in range(8)])     # (made first, then one write)
    settle(b, ticks=2)
    assert b.menu_log[before:] == [("container_set_slot", 41 + i, None) for i in range(4)], [m[:2] for m in b.menu_log[before:]]
    slots = whole_menu()
    assert slots[36] == read(40000, 1) and [slots[37 + i] for i in range(8)] == [read(225000, 10 + i) for i in range(4)] + [None] * 4

    # Bob leaves and is back: with all of it, and Alice is shown his hand again.
    b.close()
    a.expect("player_info_remove")
    b = srv.client()
    jb = join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    settle(b, a)
    assert b.slots[36] == read(40000, 1) and [b.slots[37 + i] for i in range(4)] == [read(225000, 10 + i) for i in range(4)]
    assert a.entities[jb["login"]["entity_id"]].equipment == {MAINHAND: read(40000, 1)}

    # What was sent is forgiven with time (a megabyte and a quarter a second). What a player may
    # come to carry is not: eight megabytes of heavy stacks, and the tenth of these would be more.
    for i in range(4):
        put(41 + i, 225000, 20 + i)
    settle(b, ticks=20)
    put(9, 225000, 30)
    settle(b, ticks=60)             # sixty ticks: nothing of what was sent counts any more
    before = len(b.menu_log)
    put(10, 225000, 31)
    settle(b)
    assert b.menu_log[before:] == [("container_set_slot", 10, None)], [m[:2] for m in b.menu_log[before:]]
    slots = whole_menu()
    assert [slots[41 + i] for i in range(4)] == [read(225000, 20 + i) for i in range(4)] and slots[9] == read(225000, 30)
    assert slots[10] is None


@test()
def equipment_is_shown(srv: Server):
    """What Bob holds and wears, as Alice sees it."""
    a, b = srv.client(), srv.client()
    ja = join(a, "Alice")
    jb = join(b, "Bob")
    ida, idb = ja["login"]["entity_id"], jb["login"]["entity_id"]
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    settle(b, a)
    eb = a.entities[idb]
    assert eb.equipment == {}

    def since(mark):
        return [(n, w) for n, e, w in a.entity_log[mark:] if e == idb and n in ("set_equipment", "entity_event", "swing_animation")]

    # ---- the hand: a stack in the selected hotbar slot, and another slot selected.
    mark = len(a.entity_log)
    give(b, 36, I["kStone"], 64)
    give(b, 37, I["kDirt"], 1)        # not in hand: nobody is told
    settle(b, a)
    assert since(mark) == [("set_equipment", {MAINHAND: plain("kStone", 64)})], since(mark)
    assert not log_of(b, ida)[4:] and not b.sounds
    mark = len(a.entity_log)
    b.send("set_carried_item", struct.pack(">h", 1))
    settle(b, a)
    assert since(mark) == [("set_equipment", {MAINHAND: plain("kDirt", 1)})] and eb.equipment == {MAINHAND: plain("kDirt", 1)}
    b.send("set_carried_item", struct.pack(">h", 5))   # an empty slot: an empty stack for the hand
    settle(b, a)
    assert eb.equipment == {}
    b.send("set_carried_item", struct.pack(">h", 0))
    settle(b, a)

    # ---- armour: several slots changed in one tick are one packet; what goes on sounds, for
    # everyone within 16 blocks, its wearer included.
    mark = len(a.entity_log)
    give(b, 5, I["kDiamondHelmet"])
    give(b, 8, I["kLeatherBoots"])
    give(b, 6, I["kStone"], 2)         # the creative inventory may; stone makes no sound going on
    settle(b, a)
    assert since(mark) == [("set_equipment", {FEET: plain("kLeatherBoots"), CHEST: plain("kStone", 2), HEAD: plain("kDiamondHelmet")})], since(mark)
    want = [(mc.ITEM_INFO["diamond_helmet"]["equip_sound"], 7, SPAWN, 1.0, 1.0),
            (mc.ITEM_INFO["leather_boots"]["equip_sound"], 7, SPAWN, 1.0, 1.0)]
    assert a.sounds == want and b.sounds == want, (a.sounds, b.sounds)
    give(b, 5, I["kDiamondHelmet"])    # the same again: no sound, nothing to show
    give(b, 6, 0, 0)
    settle(b, a)
    assert len(a.sounds) == 2 and eb.equipment == {MAINHAND: plain("kStone", 64), FEET: plain("kLeatherBoots"), HEAD: plain("kDiamondHelmet")}

    # ---- F: the hands trade places. Viewers get an event and swap what they know; the player's
    # own client did nothing and is sent both slots.
    give(b, 45, I["kShield"])
    settle(b, a)
    assert eb.equipment[OFFHAND] == plain("kShield") and len(a.sounds) == 3   # a shield onto the arm sounds as well
    mark, mmark = len(a.entity_log), len(b.menu_log)
    action(b, SWAP_HANDS)
    settle(b, a)
    assert since(mark) == [("entity_event", 55)], since(mark)
    assert eb.equipment[MAINHAND] == plain("kShield") and eb.equipment[OFFHAND] == plain("kStone", 64)
    assert b.menu_log[mmark:] == [("container_set_slot", 36, plain("kShield")), ("container_set_slot", 45, plain("kStone", 64))], b.menu_log[mmark:]
    assert len(a.sounds) == 3
    action(b, SWAP_HANDS)              # back: the shield goes onto the arm again
    settle(b, a)
    assert eb.equipment[MAINHAND] == plain("kStone", 64) and len(a.sounds) == 4
    mark = len(a.entity_log)
    action(b, SWAP_HANDS)              # twice within a tick: nothing to see
    action(b, SWAP_HANDS)
    settle(b, a)
    assert since(mark) == [], since(mark)

    # ---- components travel: a worn sword in hand.
    b.send("set_creative_mode_slot", struct.pack(">h", 36) + mc.item_stack(I["kDiamondSword"], 1, {"kDamage": varint(300)}))
    settle(b, a)
    assert eb.equipment[MAINHAND] == (I["kDiamondSword"], 1, {"kDamage": 300}), eb.equipment

    # ---- whoever comes later is shown all of it with the entity, in one bundle.
    c = srv.client()
    join(c, "Carol")
    skip_tab_updates(a, 1)
    skip_tab_updates(b, 1)
    settle(c, a, b)
    seen = c.entities[idb]
    assert seen.equipment == eb.equipment and seen.bundled, seen.equipment
    names = [n for n, e, _ in c.entity_log if e in (idb, None)]
    at = names.index("set_equipment")
    assert names[at - 2:at + 2] == ["add_entity", "set_entity_data", "set_equipment", "bundle_delimiter"], names
    assert c.entities[ida].equipment == {} and "set_equipment" not in [n for n, e, _ in c.entity_log if e == ida]


@test()
def drop_and_pick_up(srv: Server):
    a, b = srv.client(), srv.client()
    ja = join(a, "Alice")
    jb = join(b, "Bob")
    ida, idb = ja["login"]["entity_id"], jb["login"]["entity_id"]
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    walk(a, ja, 12.5, 12.5, 10)     # Alice watches from a few blocks away
    look(b, 0.0, DOWN)              # Bob looks at his feet: what he drops falls there
    settle(b, a)
    item_type = mc.ENTITY_TYPE["kItem"]

    def items(c):
        return {i: e for i, e in c.entities.items() if e.type == item_type}

    # ---- Q: one stone leaves the hand. Bob's client took it out itself; Alice sees the arm swing
    # and the item appear below Bob's eyes, thrown the way he looks: down, a fifth of a block a
    # tick give or take a tenth, and up to a fiftieth of one sideways (createItemStackToDrop).
    give(b, 36, I["kStone"], 3)
    settle(b, a)
    mark, mmark = len(a.entity_log), len(b.menu_log)
    action(b, DROP_ONE)
    settle(b, a)
    assert len(items(a)) == 1 and len(items(b)) == 1
    eid, e = next(iter(items(a).items()))
    where, (vx, vy, vz) = e.spawned
    assert where == (SPAWN[0], DROP_Y, SPAWN[2]) and e.bundled, (where, DROP_Y)
    assert abs(vx) < 0.0201 and abs(vz) < 0.0201 and -0.3001 < vy < -0.0999, e.spawned
    assert e.data == {D_ITEM: (STACK, plain("kStone", 1))}, e.data
    # It falls (a client lets it fall by itself, and is put right when it lands): half a second
    # later it lies on the ground by Bob's feet, and both clients know exactly how high.
    settle(b, a, ticks=12)
    for cl in (a, b):
        x, y, z = cl.entities[eid].pos
        assert y == SPAWN[1] and cl.entities[eid].on_ground and abs(x - SPAWN[0]) < 0.3 and abs(z - SPAWN[2]) < 0.3, (x, y, z)
    assert ("swing_animation", idb, (0, 1, 6)) in a.entity_log[mark:]     # main hand, WHACK, 6 ticks
    assert not [x for x in b.entity_log if x[0] == "swing_animation"]     # Bob's client swung by itself
    assert b.menu_log[mmark:] == [] and a.entities[idb].equipment == {MAINHAND: plain("kStone", 2)}
    assert server_menu(b)[36] == plain("kStone", 2)

    # ---- 40 ticks later it can be picked up, and Bob stands right there: the collect animation,
    # the entity goes, and the stack is back - which Bob's client has to be told.
    mark, mmark = len(a.entity_log), len(b.menu_log)
    b.ticks(45)
    settle(b, a)
    assert not items(a) and not items(b)
    # (Meanwhile Alice heard of it every so often, as of any item that lies somewhere: every
    # fourth tick it tries the ground under it, and its velocity is news each time.)
    assert [x for x in a.entity_log[mark:] if x[1] == eid][-2:] == [("take_item_entity", eid, (idb, 1)), ("remove_entities", eid, None)]
    assert [x for x in b.entity_log if x[1] == eid][-2:] == [("take_item_entity", eid, (idb, 1)), ("remove_entities", eid, None)]
    assert b.menu_log[mmark:] == [("container_set_slot", 36, plain("kStone", 3))], b.menu_log[mmark:]
    assert a.entities[idb].equipment == {MAINHAND: plain("kStone", 3)}

    # ---- ctrl+Q drops the stack; an empty hand drops nothing (and swings nothing).
    action(b, DROP_ALL)
    settle(b, a)
    assert [e.data[D_ITEM][1] for e in items(a).values()] == [plain("kStone", 3)] and a.entities[idb].equipment == {}
    mark = len(a.entity_log)
    action(b, DROP_ONE)
    settle(b, a)
    assert len(items(a)) == 1 and not [x for x in a.entity_log[mark:] if x[0] == "swing_animation"]

    # ---- Bob walks off before it can be picked up. Thrown out of the creative inventory (slot -1),
    # two more stacks land on the same spot... which is where Bob is now, so walk first.
    walk(b, jb, 2.5, 2.5, 10)
    mark = len(a.entity_log)
    b.send("set_creative_mode_slot", struct.pack(">h", -1) + mc.item_stack(I["kDirt"], 5))
    b.send("set_creative_mode_slot", struct.pack(">h", -1) + mc.item_stack(I["kDirt"], 7))
    settle(b, a)
    # Both appeared at the same place below his eyes. (Two items that fall through the same
    # blocks may become one on the way down already: see below.)
    thrown = [where for name, _, where in a.entity_log[mark:] if name == "add_entity"]
    assert thrown == [(2.5, DROP_Y, 2.5)] * 2, thrown
    dirt = {i: e for i, e in items(a).items() if e.data[D_ITEM][1][0] == I["kDirt"]}
    assert len(dirt) in (1, 2) and len(items(a)) == 1 + len(dirt)
    walk(b, jb, 8.5, 2.5, 10)       # six blocks from the dirt, six from the stone
    settle(b, a)
    # Items lying together become one: every other tick while it passes from block to block,
    # and every 40 ticks of its life where it lies, an item looks around; the smaller stack
    # goes into the larger, and the emptied entity is removed.
    b.ticks(45)
    settle(b, a)
    left = items(a)
    assert sorted(e.data[D_ITEM][1][:2] for e in left.values()) == sorted([(I["kDirt"], 12), (I["kStone"], 3)]), [e.data for e in left.values()]
    assert set(items(b)) == set(left)
    merged = next(i for i, e in left.items() if e.data[D_ITEM][1][0] == I["kDirt"])
    # ---- back onto the pile: all twelve at once.
    mark = len(a.entity_log)
    walk(b, jb, 2.5, 2.5, 10)
    settle(b, a, ticks=6)
    assert ("take_item_entity", merged, (idb, 12)) in a.entity_log[mark:] and merged not in a.entities
    assert sorted(s[:2] for s in server_menu(b) if s) == [(I["kDirt"], 12)]
    # The stone is still out of reach; Alice walking over it takes it.
    assert len(items(a)) == 1
    walk(a, ja, 8.5, 8.5, 10)
    settle(a, b, ticks=6)
    assert not items(a) and not items(b) and server_menu(a)[36] == plain("kStone", 3)

    # ---- a full inventory in creative: what is picked up and does not fit is destroyed.
    for slot in range(9, 45):
        give(a, slot, I["kGlowstone"], 64)
    walk(b, jb, 8.5, 2.5, 10)
    give(b, 36, I["kDiamondSword"])
    action(b, DROP_ONE)
    walk(b, jb, 2.5, 2.5, 10)
    walk(a, ja, 8.5, 2.5, 10)
    a.ticks(45)
    settle(a, b)
    assert not items(a) and not items(b)
    assert all(s == plain("kGlowstone", 64) for s in server_menu(a)[9:45])


@test()
def named_items(srv: Server):
    """Text and NBT components travel with the stack: into a hand, onto the ground, back."""
    a, b = srv.client(), srv.client()
    ja = join(a, "Alice")
    jb = join(b, "Bob")
    idb = jb["login"]["entity_id"]
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    walk(a, ja, 12.5, 12.5, 10)
    look(b, 0.0, DOWN)
    settle(b, a)
    item_type = mc.ENTITY_TYPE["kItem"]
    sent = {"kCustomName": mc.nbt({"text": "Sting", "italic": False, "color": "aqua"}),
            "kLore": varint(1) + mc.nbt({"translate": "item.minecraft.elytra", "with": ["a", 1]}),
            "kCustomData": mc.nbt({"b": mc.Byte(1), "a": {"z": [1, 2], "y": mc.LongArray((7,))}}),
            "kDamage": varint(10)}
    kept = {"kCustomName": {"color": "aqua", "text": "Sting", "italic": mc.Byte(0)},
            "kLore": [{"with": ["a", 1], "translate": "item.minecraft.elytra"}],
            "kCustomData": {"a": {"y": mc.LongArray((7,)), "z": [1, 2]}, "b": mc.Byte(1)},
            "kDamage": 10}

    def wire(comps):
        """Each tag among the components as its bytes: equal only if the entries are in the same order."""
        return {k: [mc.nbt(x) for x in v] if k == "kLore" else v if k == "kDamage" else mc.nbt(v) for k, v in comps.items()}

    def same(stack, count=1):
        return stack[:2] == (I["kDiamondSword"], count) and wire(stack[2]) == wire(kept)

    # In Bob's hand: Alice is shown the stack, name and all.
    b.send("set_creative_mode_slot", struct.pack(">h", 36) + mc.item_stack(I["kDiamondSword"], 1, sent))
    settle(b, a)
    assert same(a.entities[idb].equipment[MAINHAND]), a.entities[idb].equipment
    assert same(server_menu(b)[36])

    # Dropped: the item on the ground is that stack. (Bob's client took it out of the slot itself.)
    action(b, DROP_ALL)
    settle(b, a)
    on_ground = [e for e in a.entities.values() if e.type == item_type]
    assert len(on_ground) == 1 and same(on_ground[0].data[D_ITEM][1]), [e.data for e in on_ground]
    assert a.entities[idb].equipment == {}

    # Picked up again 40 ticks later: Bob's client is told what it holds - the same stack still.
    mmark = len(b.menu_log)
    b.ticks(45)
    settle(b, a)
    assert not [e for e in a.entities.values() if e.type == item_type]
    assert [m[:2] for m in b.menu_log[mmark:]] == [("container_set_slot", 36)] and same(b.menu_log[mmark][2]), b.menu_log[mmark:]
    assert same(a.entities[idb].equipment[MAINHAND])

    # One name spelled three ways is one name: the stacks that carry it are one kind of thing
    # and go together. Another name is another thing.
    for slot, name in ((37, mc.nbt("Rock")), (38, mc.nbt({"text": "Rock"})), (39, mc.nbt(["Rock"]))):
        b.send("set_creative_mode_slot", struct.pack(">h", slot) + mc.item_stack(I["kStone"], 10, {"kCustomName": name}))
    b.send("set_creative_mode_slot", struct.pack(">h", 40) + mc.item_stack(I["kStone"], 10, {"kCustomName": mc.nbt("Pebble")}))
    settle(b)
    slots = server_menu(b)
    assert slots[37] == slots[38] == slots[39] == (I["kStone"], 10, {"kCustomName": "Rock"}) and slots[40][2] == {"kCustomName": "Pebble"}
    menu_click(b, 38, 0, PICKUP)      # pick the second stack up...
    settle(b)
    menu_click(b, 37, 0, PICKUP)      # ...and put it on the first: they are the same thing
    settle(b)
    menu_click(b, 40, 0, PICKUP)      # the cursor is empty now; this picks the pebbles up
    settle(b)
    menu_click(b, 39, 0, PICKUP)      # which do not go onto rocks: the two trade places
    settle(b)
    slots = server_menu(b)
    assert slots[37] == (I["kStone"], 20, {"kCustomName": "Rock"}) and slots[38] is None, slots[36:41]
    assert slots[39] == (I["kStone"], 10, {"kCustomName": "Pebble"}) and b.cursor == (I["kStone"], 10, {"kCustomName": "Rock"}), (slots[39], b.cursor)


@test()
def arm_swings(srv: Server):
    """Whoever sees a player sees its arm swing: at a punch, at a block it places, at an item it
    drops - once per swing, which is the server's to decide (SwingState.startIfAble)."""
    a, b = srv.client(), srv.client()
    ja = join(a, "Alice")
    jb = join(b, "Bob")
    idb = jb["login"]["entity_id"]
    a.expect("player_info_update")
    walk(a, ja, 12.5, 12.5, 10)     # Alice watches from a few blocks away
    settle(b, a)
    for cl in (a, b):
        cl.ignore = {"block_update", "block_changed_ack", "keep_alive"}   # the blocks are place_and_break_blocks' subject
    WHACK, STAB = mc.SWING["kWhack"], mc.SWING["kStab"]
    MAIN, OFF = 0, 1
    default = (MAIN, WHACK, 6)       # SwingAnimation.DEFAULT in the main hand

    def swings(mark: int) -> list:
        return [what for name, e, what in a.entity_log[mark:] if name == "swing_animation" and e == idb]

    def rest(ticks: int = 0) -> int:
        """Where Alice's log stands, once Bob's last swing no longer stands in the way of another.
        Every step here ends with settle(): four ticks, more than half a whack. Half a spear's
        stab takes `ticks` more."""
        if ticks:
            b.ticks(ticks)
        return len(a.entity_log)

    def soon_after(first, second, between: int, within: int, ticks: int = 0) -> list:
        """`first`, then `second` at least `between` + 1 ticks later and - going by the clock - not
        many more: a client that was held up longer than `within` ticks' time tries again."""
        for attempt in range(20):
            if attempt:
                settle(b, a)   # the attempt before ended in the middle of something
            mark = rest(ticks)
            t0 = time.time()
            first()
            b.ticks(between + 1)
            second()
            if time.time() - t0 < within * srv.tick:
                settle(b, a)
                return swings(mark)
        raise AssertionError("never quick enough to tell")

    def punch():
        b.send("punch")

    # ---- a punch: the left button. Not held back until the client has loaded, unlike a drop.
    mark = rest()
    punch()
    settle(b, a)
    assert swings(mark) == [default], swings(mark)
    b.send("player_loaded")
    a.send("player_loaded")

    # Two in one tick are two swings: the second starts the first one again.
    mark = rest()
    b.send_together(("punch",), ("punch",))
    settle(b, a)
    assert swings(mark) == [default, default], swings(mark)
    # One that comes while a swing is in its first half - three ticks of a whack's six - is not
    # a swing; after that it is.
    assert soon_after(punch, punch, between=0, within=2) == [default]
    mark = rest()
    punch()
    b.ticks(4)
    punch()
    settle(b, a)
    assert swings(mark) == [default, default], swings(mark)
    # A packet with something behind it is not a punch.
    mark = rest()
    b.send("punch", b"\x00")
    settle(b, a)
    assert swings(mark) == []

    # ---- placing a block swings the hand that placed it (once: see Game::on_use_item_on).
    give(b, 36, I["kStone"], 64)
    give(b, 45, I["kDirt"], 8)
    mark = rest()
    click(b, (9, -61, 8), 1, seq=1)                 # stone onto the grass next to Bob
    settle(b, a)
    assert swings(mark) == [default], swings(mark)
    mark = rest()
    click(b, (9, -61, 8), 1, seq=2)                 # the place is taken: nothing happens, nothing swings
    click(b, (40, -61, 8), 1, seq=3)                # out of reach
    settle(b, a)
    assert swings(mark) == []
    b.send("set_carried_item", struct.pack(">h", 1))   # an empty main hand: the off hand's dirt is placed
    mark = rest()
    click(b, (8, -61, 9), 1, seq=4, hand=1)
    settle(b, a)
    assert swings(mark) == [(OFF, WHACK, 6)], swings(mark)
    give(b, 37, I["kStick"])                        # not a block: nothing to place
    give(b, 45, 0, 0)
    mark = rest()
    click(b, (7, -61, 8), 1, seq=5)
    settle(b, a)
    assert swings(mark) == []
    # Breaking is a punch like any other: the client names the block and swings.
    b.send("set_carried_item", struct.pack(">h", 0))
    mark = rest()
    dig(b, (9, -60, 8), seq=6)
    punch()
    settle(b, a)
    assert swings(mark) == [default], swings(mark)

    # ---- a drop is a swing by the same rule: begun again in the tick of a punch, not begun in
    # the first half of one - the item goes all the same.
    mark = rest()
    b.send_together(("player_action", varint(DROP_ONE) + mc.pack_block_pos(0, 0, 0) + b"\x00" + varint(0)), ("punch",))
    settle(b, a)
    assert swings(mark) == [default, default], swings(mark)
    held = a.entities[idb].equipment[MAINHAND]
    assert held == plain("kStone", 63), held
    assert soon_after(punch, lambda: action(b, DROP_ONE), between=0, within=2) == [default]
    assert a.entities[idb].equipment[MAINHAND][1] < held[1]

    # ---- the animation is the main hand's attack animation: a spear stabs, and for longer. The
    # half that refuses another swing is half of that: eleven ticks of a netherite spear's 23.
    give(b, 36, I["kNetheriteSpear"])
    stab = (MAIN, STAB, 23)
    assert mc.ITEM_INFO["netherite_spear"]["attack_swing"] == (STAB, 23)
    mark = rest()
    punch()
    settle(b, a)
    assert swings(mark) == [stab], swings(mark)
    assert soon_after(punch, punch, between=4, within=9, ticks=8) == [stab]      # a whack would be over
    mark = rest(8)
    punch()
    b.ticks(12)
    punch()
    settle(b, a)
    assert swings(mark) == [stab, stab], swings(mark)
    # What is dropped out of that hand swings as a drop does, not as the spear.
    mark = rest(8)
    action(b, DROP_ONE)
    settle(b, a)
    assert swings(mark) == [default], swings(mark)

    # Bob's client swung its own arm every time; it was never told to.
    assert not [x for x in b.entity_log if x[0] == "swing_animation"]


@test()
def dropped_items_expire(srv: Server):
    """ItemEntity.LIFETIME: an item nobody picks up is gone after 6000 ticks - five minutes at the
    rate of a vanilla server. Here most of them are a sprint (`/tick sprint`), the last hundred
    are counted one by one, and the game time says how many it was."""
    c = srv.client()
    j = join(c, "Alice")
    c.send("player_loaded")
    make_op(srv, c, "Alice")

    def game_time() -> int:
        said = run_command(c, "time query gametime", ticks=1)["said"]
        assert said and said[0]["translate"] == "commands.time.query.gametime", said
        return int(said[0]["with"][0])

    give(c, 36, I["kStone"], 1)
    action(c, DROP_ONE)
    walk(c, j, 2.5, 2.5, 10)        # out of reach before it can be picked up (forty ticks)
    dropped = game_time()           # (the drop's tick, or one of the few after it)
    settle(c)
    item_type = mc.ENTITY_TYPE["kItem"]
    lying = [i for i, e in c.entities.items() if e.type == item_type]
    assert len(lying) == 1
    mark = len(srv.read_log())
    srv.console("tick sprint 5900")
    srv.wait_log("Sprint completed", timeout=60, since=mark)
    c.mark_chat_read()      # (an operator is told of the sprint)
    settle(c)
    c.mark_chat_read()
    assert lying[0] in c.entities and game_time() - dropped < 6000 - 15
    for _ in range(200):
        if lying[0] not in c.entities:
            break
        c.ticks(1)
    lay = game_time() - dropped
    assert 6000 - 15 <= lay <= 6000 + 30, lay
    assert c.entity_log[-1] == ("remove_entities", lying[0], None), c.entity_log[-1]


@test()
def menu_clicks(srv: Server):
    """container_click on the player's own menu. The client reports no prediction, so the server
    says what each click did: the slots it changed, and the cursor."""
    c = srv.client()
    join(c, "Alice")
    c.send("player_loaded")
    look(c, 0.0, DOWN)      # what she throws out of the menu lands at her feet
    for slot, (item, count) in {9: ("kStone", 10), 10: ("kDirt", 5), 11: ("kStone", 64), 13: ("kIronChestplate", 1)}.items():
        give(c, slot, I[item], count)
        c.slots[slot] = plain(item, count)   # a client knows what it put there
    settle(c)

    def click(*args, **kw):
        mark = len(c.menu_log)
        menu_click(c, *args, **kw)
        settle(c, ticks=2)
        return c.menu_log[mark:]

    # Take a stack, put one down, put the rest onto it, take half back.
    assert click(9, 0, PICKUP) == [("container_set_slot", 9, None), ("set_cursor_item", plain("kStone", 10))]
    assert c.state_id == 2
    assert click(20, 1, PICKUP) == [("container_set_slot", 20, plain("kStone", 1)), ("set_cursor_item", plain("kStone", 9))]
    assert click(20, 0, PICKUP) == [("container_set_slot", 20, plain("kStone", 10))]   # an empty cursor is what was reported
    assert click(20, 1, PICKUP) == [("container_set_slot", 20, plain("kStone", 5)), ("set_cursor_item", plain("kStone", 5))]
    # Different items trade places; armour slots take armour only.
    assert click(10, 0, PICKUP) == [("container_set_slot", 10, plain("kStone", 5)), ("set_cursor_item", plain("kDirt", 5))]
    assert click(5, 0, PICKUP) == [("set_cursor_item", plain("kDirt", 5))]   # refused; the cursor is repeated, it was reported empty
    assert not c.sounds
    assert click(12, 0, PICKUP) == [("container_set_slot", 12, plain("kDirt", 5))]
    # Shift-click: armour goes on (with its sound), a stack goes to the hotbar and back.
    assert click(13, 0, QUICK_MOVE) == [("container_set_slot", 6, plain("kIronChestplate")), ("container_set_slot", 13, None)]
    assert c.sounds == [(mc.ITEM_INFO["iron_chestplate"]["equip_sound"], 7, SPAWN, 1.0, 1.0)], c.sounds
    assert click(11, 0, QUICK_MOVE) == [("container_set_slot", 11, None), ("container_set_slot", 36, plain("kStone", 64))]
    # ...back up: onto the stacks of 5 in slots 10 and 20 first - one fills, the other takes the rest.
    assert click(36, 0, QUICK_MOVE) == [("container_set_slot", 10, plain("kStone", 64)), ("container_set_slot", 20, plain("kStone", 10)),
                                        ("container_set_slot", 36, None)]
    # Number keys and F swap a slot with the hotbar or the off hand.
    assert click(10, 2, SWAP) == [("container_set_slot", 10, None), ("container_set_slot", 38, plain("kStone", 64))]
    assert click(20, 40, SWAP) == [("container_set_slot", 20, None), ("container_set_slot", 45, plain("kStone", 10))]
    # A drag: start, one click per slot, end - only the end does something.
    assert click(38, 0, PICKUP) == [("container_set_slot", 38, None), ("set_cursor_item", plain("kStone", 64))]
    mark = len(c.menu_log)
    menu_click(c, OUTSIDE, 0 | 0 << 2, QUICK_CRAFT)
    for slot in (21, 22, 23):
        menu_click(c, slot, 1 | 0 << 2, QUICK_CRAFT)
    menu_click(c, OUTSIDE, 2 | 0 << 2, QUICK_CRAFT)
    settle(c, ticks=2)
    got = c.menu_log[mark:]
    # Every click of the drag reported an empty cursor, so the cursor is repeated after each.
    assert [g for g in got if g[0] == "container_set_slot"] == [("container_set_slot", s, plain("kStone", 21)) for s in (21, 22, 23)], got
    assert got[-1] == ("set_cursor_item", plain("kStone", 1)) and c.cursor == plain("kStone", 1)
    # Double click gathers; Q throws from a slot; a middle click clones (creative).
    assert click(30, 0, PICKUP) == [("container_set_slot", 30, plain("kStone", 1))]
    assert click(31, 0, PICKUP) == []
    assert click(30, 0, PICKUP) == [("container_set_slot", 30, None), ("set_cursor_item", plain("kStone", 1))]
    got = click(31, 0, PICKUP_ALL)
    assert got[-1] == ("set_cursor_item", plain("kStone", 64)) and {g[1] for g in got[:-1]} == {21, 22, 23}, got
    assert click(31, 0, PICKUP) == [("container_set_slot", 31, plain("kStone", 64))]
    assert click(31, 2, CLONE) == [("set_cursor_item", plain("kStone", 64))]
    assert click(32, 0, PICKUP) == [("container_set_slot", 32, plain("kStone", 64))]

    # A client that predicted right and says so is told nothing...
    c.slots[33] = None
    assert click(32, 0, PICKUP, changed={32: None}, carried=(I["kStone"], 64)) == []
    assert click(33, 0, PICKUP, changed={33: (I["kStone"], 64)}, carried=None) == []
    # ...one that predicted wrong is put right, slot by slot...
    assert click(33, 0, PICKUP, changed={33: (I["kStone"], 60)}, carried=(I["kDirt"], 1)) == [
        ("container_set_slot", 33, None), ("set_cursor_item", plain("kStone", 64))]
    assert click(33, 0, PICKUP, changed={33: (I["kStone"], 64)}) == []
    # ...and one that clicked on an older state of the menu gets all of it.
    state = c.state_id
    got = click(33, 0, PICKUP, state=(state + 5) & 32767)
    assert got == [("container_set_content", state + 1)] and c.cursor == plain("kStone", 64) and c.slots[33] is None, got
    assert click(33, 0, PICKUP, changed={33: (I["kStone"], 64)}) == []
    # A click on a menu that is not open is not for us.
    c.send("container_click", varint(7) + varint(c.state_id) + struct.pack(">hb", 33, 0) + varint(PICKUP) + varint(0) + b"\x00")
    expect_quiet(c)

    # ---- out of the menu into the world: Q over a slot throws one, a click outside the window
    # throws the cursor. Both lie at Alice's feet and come back when they may be picked up - each
    # with the slot it went to, straight after the pickup.
    assert click(31, 0, THROW) == [("container_set_slot", 31, plain("kStone", 63))]
    assert click(12, 0, PICKUP) == [("container_set_slot", 12, None), ("set_cursor_item", plain("kDirt", 5))]
    assert click(OUTSIDE, 0, PICKUP) == [] and c.cursor == plain("kDirt", 5)   # the client believes what it predicted
    c.cursor = None
    item_type = mc.ENTITY_TYPE["kItem"]
    lying = {i: e.data[D_ITEM][1] for i, e in c.entities.items() if e.type == item_type}
    assert sorted(lying.values()) == [plain("kStone", 1), plain("kDirt", 5)], lying
    mark, emark = len(c.menu_log), len(c.entity_log)
    c.ticks(45)
    settle(c)
    # The stone joins the stack in the off hand, the dirt takes the first free slot: the hand's.
    assert sorted(c.menu_log[mark:]) == sorted([("container_set_slot", 45, plain("kStone", 11)), ("container_set_slot", 36, plain("kDirt", 5))])
    taken = [(n, w) for n, e, w in c.entity_log[emark:] if e in lying and n in ("take_item_entity", "remove_entities")]
    assert sorted(taken) == sorted([("take_item_entity", (c.entity_id, lying[i][1])) for i in lying] + [("remove_entities", None)] * 2), taken
    assert not [e for e in c.entities.values() if e.type == item_type]

    # ---- closing the menu: what is in the crafting grid and on the cursor goes back into the
    # inventory. The client is told twice, as by vanilla: at once by inventory index, and in the
    # next tick by menu slot.
    give(c, 1, I["kGlowstone"], 3)
    give(c, 4, I["kGlowstone"], 2)
    c.slots[1], c.slots[4] = plain("kGlowstone", 3), plain("kGlowstone", 2)
    settle(c)    # the result slot is said twice, empty both times
    assert click(31, 0, PICKUP) == [("container_set_slot", 31, None), ("set_cursor_item", plain("kStone", 63))]
    mark = len(c.menu_log)
    c.send("container_close", varint(0))
    settle(c)
    got = c.menu_log[mark:]
    # The stone tops up the stack in the off hand (inventory index 40) and the rest takes the first
    # free slot; the glowstone of both grid cells ends up in one.
    assert got[:4] == [("set_player_inventory", 40, plain("kStone", 64)), ("set_player_inventory", 1, plain("kStone", 10)),
                       ("set_player_inventory", 2, plain("kGlowstone", 3)), ("set_player_inventory", 2, plain("kGlowstone", 5))], got
    assert got[4:] == [("container_set_slot", 1, None), ("container_set_slot", 4, None), ("container_set_slot", 37, plain("kStone", 10)),
                       ("container_set_slot", 38, plain("kGlowstone", 5)), ("container_set_slot", 45, plain("kStone", 64)),
                       ("set_cursor_item", None)], got
    # All of it, as the server holds it: nothing was lost or made on the way (but the clone).
    held = {i: st for i, st in enumerate(server_menu(c)) if st}
    assert c.cursor is None and held == {6: plain("kIronChestplate"), 33: plain("kStone", 64), 36: plain("kDirt", 5),
                                         37: plain("kStone", 10), 38: plain("kGlowstone", 5), 45: plain("kStone", 64)}, held


# ----------------------------------------------------------------------------- chests, furnaces, crafting, TNT

AIR = 0
INPUT_SHIFT = 0x20   # player_input: the sneak key


def collect(c: Client, ticks: int = 3) -> dict:
    """Let `ticks` server ticks pass and return the block changes they brought: {pos: state}.
    (Menus, entities, sounds, block events and explosions go into the client's model as always.)"""
    out = {}
    for i in range(ticks):
        token = 0xB10C00 + i
        c.send("ping_request", struct.pack(">q", token))
        while True:
            name, r = c.recv()
            if name == "pong_response":
                assert r.i64() == token
                break
            if name == "block_update":
                pos, state = mc.parse_block_update(r)
                out[pos] = state
            elif name == "section_blocks_update":
                out.update(mc.parse_section_blocks_update(r))
            elif name == "keep_alive":       # a scenario that watches a furnace outlasts the 15 seconds
                c.send("keep_alive", r.take(8))
            else:
                assert name in ("block_changed_ack", "light_update", "player_info_update"), f"unexpected {name}"
    return out


def close_window(c: Client) -> None:
    """The client closes the screen: it tells the server and goes back to its own menu, with
    nothing on the cursor (AbstractContainerMenu.removed runs on both sides)."""
    c.send("container_close", varint(c.window["id"]))
    c.window = None
    c.cursor = None


def of_type(c: Client, kind: str) -> dict:
    return {i: e for i, e in c.entities.items() if e.type == mc.ENTITY_TYPE[kind]}


@test()
def chest(srv: Server):
    """A chest: it faces whoever places it, two players have it open at once, its lid follows the
    count, a second one makes it a double chest, and breaking it spills what it holds."""
    a, b = srv.client(), srv.client()
    join(a, "Alice")
    join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    settle(a, b)
    # The join told the client what a furnace takes (update_recipes): nine property sets.
    # ...and what a stonecutter cuts: an ingredient and what it gives, recipe by recipe.
    assert len(a.recipe_sets) == 9 and a.stonecutter_recipes == len(a.stonecutter_list) > 300
    assert ([I["kAndesite"]], (I["kAndesiteSlab"], 2, {})) in a.stonecutter_list
    assert {I["kCobblestone"], I["kIronOre"], I["kOakLog"]} <= a.recipe_sets["minecraft:furnace_input"]
    assert I["kDirt"] not in a.recipe_sets["minecraft:furnace_input"]

    ground, pos = (8, -61, 10), (8, -60, 10)
    give(a, 36, I["kChest"], 2)
    give(a, 37, I["kStone"], 20)
    click(a, ground, 1, seq=1)
    assert collect(a)[pos] == mc.BLOCK["kChest"]   # facing north: at Alice, who looks south
    assert collect(b)[pos] == mc.BLOCK["kChest"]

    # A click on it opens it, whatever is in hand: the sound, the screen, the contents, the lid.
    click(a, pos, 1, seq=2)
    collect(a), collect(b)
    w = a.window
    assert w and (w["id"], w["type"], w["title"]) == (1, "kGeneric9x3", {"translate": "container.chest"}), w
    assert len(w["slots"]) == 63 and w["slots"][:27] == [None] * 27
    assert w["slots"][54] == plain("kChest", 2) and w["slots"][55] == plain("kStone", 20)   # the hotbar, after 27 + 27
    sound, source, where, volume, pitch = b.sounds[-1]
    assert (sound, source, where, volume) == (mc.SOUND["kBlockChestOpen"], 4, (8.5, -59.5, 10.5), 0.5) and 0.9 <= pitch < 1.0
    assert a.block_events[-1][:3] == (pos, 1, 1) and b.block_events[-1] == a.block_events[-1]
    assert ("swing_animation", a.entity_id, (0, 1, 6)) in b.entity_log     # the others see the arm

    menu_click(a, 55, 0, QUICK_MOVE)     # the stone, by shift-click
    settle(a)
    assert w["slots"][0] == plain("kStone", 20) and w["slots"][55] is None

    # Bob opens the same chest: he sees the stone, and the lid counts two.
    click(b, pos, 1, seq=1)
    collect(b), collect(a)
    assert b.window["id"] == 1 and b.window["slots"][0] == plain("kStone", 20)
    assert a.block_events[-1][:3] == (pos, 1, 2)
    menu_click(b, 0, 1, PICKUP)          # Bob takes half; Alice's screen follows a tick later
    settle(b, a)
    assert b.cursor == plain("kStone", 10) and a.window["slots"][0] == plain("kStone", 10)
    # While it is open the chest says so again every five ticks (ChestBlock.tick).
    n = len(a.block_events)
    settle(a, ticks=12)
    assert len(a.block_events) - n in (2, 3) and a.block_events[-1][:3] == (pos, 1, 2), a.block_events[n:]

    close_window(a)
    settle(a, b)
    assert b.block_events[-1][:3] == (pos, 1, 1)
    heard = len(a.sounds)
    close_window(b)                      # what was on Bob's cursor goes back into his inventory
    settle(a, b)
    assert a.block_events[-1][:3] == (pos, 1, 0) and a.sounds[heard][0] == mc.SOUND["kBlockChestClose"]
    assert b.slots[36] == plain("kStone", 10) and b.cursor is None and server_menu(b)[36] == plain("kStone", 10)

    # A second chest beside it, facing the same way: both become halves of one.
    pos2 = (9, -60, 10)
    click(a, (9, -61, 10), 1, seq=3)
    first = mc.BLOCK["kChest"] - 1       # facing north, single, waterlogged: the block's first state
    changes = collect(a)
    assert changes[pos] == first + 2 + 1 and changes[pos2] == first + 4 + 1, changes   # left, right
    collect(b)
    click(a, pos2, 1, seq=4)
    collect(a), collect(b)
    w = a.window
    assert (w["id"], w["type"], w["title"]) == (2, "kGeneric9x6", {"translate": "container.chestDouble"}) and len(w["slots"]) == 90
    assert w["slots"][27] == plain("kStone", 10)     # the right half comes first; the stone lies in the left one
    assert [e[:3] for e in a.block_events[-2:]] == [(pos2, 1, 1), (pos, 1, 1)]

    # Bob breaks the half with the stone in it: Alice's screen closes, the stone lies on the
    # ground, the other half is a chest of its own again.
    mark = len(a.menu_log)
    dig(b, pos, seq=2)
    changes = collect(a)
    collect(b)
    assert changes[pos] == AIR and changes[pos2] == mc.BLOCK["kChest"], changes
    # (The menu shows the slot the stone fell out of before it closes: as in vanilla, where it
    # looks at its container once more in the tick that finds it gone.)
    assert a.menu_log[mark:] == [("container_set_slot", 27, None), ("container_close", 2)] and a.window is None, a.menu_log[mark:]
    spilled = [e for e in of_type(a, "kItem").values() if e.data[D_ITEM] == (STACK, plain("kStone", 10))]
    assert len(spilled) == 1 and all(lo <= v < lo + 1 for v, lo in zip(spilled[0].pos, pos)), [e.pos for e in spilled]

    # Something solid on top keeps the lid shut: the click does nothing but swing the arm.
    a.send("set_carried_item", struct.pack(">h", 1))
    give(a, 37, I["kStone"], 20)
    a.send("player_input", bytes([INPUT_SHIFT]))    # sneaking, the click goes to the block in hand
    click(a, pos2, 1, seq=5)
    assert collect(a)[(9, -59, 10)] == mc.BLOCK["kStone"]
    a.send("player_input", bytes([0]))
    click(a, pos2, 2, seq=6, cursor=(0.5, 0.5, 0.0))
    collect(a), collect(b)
    assert a.window is None

    # Who joins now is told there is a block entity in the chunk: that is what draws a chest.
    d = srv.client()
    jd = join(d, "Dave", view=2)
    assert jd["chunks"][(0, 0)]["block_entities"] == [((9, -60, 10), mc.BLOCK_ENTITY["kChest"], None)]
    assert all(not ch["block_entities"] for at, ch in jd["chunks"].items() if at != (0, 0))


@test()
def picking_up_with_a_chest_open(srv: Server):
    """What a player picks up while it looks into a chest appears in that screen's inventory rows.
    (It crashed the server once: the menu was synchronised without its chest.)"""
    a, b = srv.client(), srv.client()
    join(a, "Alice")
    join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    settle(a, b)
    give(a, 36, I["kChest"])
    click(a, (8, -61, 10), 1, seq=1)
    click(a, (8, -60, 10), 1, seq=2)
    collect(a)
    assert a.window and a.window["type"] == "kGeneric9x3"
    # Bob, who stands where Alice stands, drops a stone at their feet and walks off.
    give(b, 36, I["kStone"], 1)
    look(b, 0.0, DOWN)
    action(b, DROP_ONE)
    collect(b)
    b.send("move_player_pos", struct.pack(">dddB", 13.5, SPAWN[1], 13.5, 1))
    for _ in range(30):                         # (a dropped item can be picked up after two seconds)
        collect(a, ticks=3)
        collect(b, ticks=1)
        if plain("kStone", 1) in a.window["slots"][27:]:
            break
    assert a.window and plain("kStone", 1) in a.window["slots"][27:], a.window["slots"][27:]
    assert not of_type(a, "kItem")


@test()
def a_lid_is_told_once(srv: Server):
    """A chest says how many have it open when that changes, and again with every recount - five
    ticks apart while it is open, and once more after. A block event that is asked for twice in a
    tick is sent once (vanilla keeps the tick's events in a set): closed in the very tick of the
    recount, the lid is told to fall once, not twice. (The game stands still and is stepped: in
    which tick the chest is closed is the scenario's to say, not the clock's.)"""
    a = wet_start(srv)
    ground, pos = (8, -61, 10), (8, -60, 10)
    give(a, 36, I["kChest"], 1)
    click(a, ground, 1, seq=1)
    assert collect(a)[pos] == mc.BLOCK["kChest"]
    told = []
    for wait in range(1, 9):                # every phase of the five ticks, and some of them again
        click(a, pos, 1, seq=1 + wait)
        collect(a)
        n = len(a.block_events)
        step_game(a, wait)
        close_window(a)
        collect(a)
        step_game(a, 8)                     # (the recount that was due when it closed has come by now)
        after = [e[:3] for e in a.block_events[n:]]
        assert set(after) <= {(pos, 1, 1), (pos, 1, 0)} and after[-1] == (pos, 1, 0), (wait, after)
        told.append(after.count((pos, 1, 0)))
    # By the close and by the recount - or, closed four ticks after it was opened, by both at once.
    assert told == [2, 2, 2, 1, 2, 2, 2, 2], told


def furnace_setup(srv: Server, stone: int, planks: int):
    c = srv.client()
    join(c, "Alice")
    c.send("player_loaded")
    ground, pos = (8, -61, 10), (8, -60, 10)
    give(c, 36, I["kFurnace"])
    give(c, 37, I["kCobblestone"], stone)
    give(c, 38, I["kOakPlanks"], planks)
    click(c, ground, 1, seq=1)
    off = mc.BLOCK["kFurnace"]                      # the default state: facing north, not lit
    assert collect(c)[pos] == off
    click(c, pos, 1, seq=2)
    collect(c)
    w = c.window
    assert (w["id"], w["type"], w["title"]) == (1, "kFurnace", {"translate": "container.furnace"}), w
    assert len(w["slots"]) == 39 and w["data"] == {0: 0, 1: 0, 2: 0, 3: 0}
    # Shift-clicks sort themselves: what smelts into the input, what burns into the fuel slot.
    menu_click(c, 31, 0, QUICK_MOVE)
    menu_click(c, 32, 0, QUICK_MOVE)
    changes = collect(c, ticks=4)
    assert changes[pos] == off - 1, changes         # lit
    assert w["slots"][0] == plain("kCobblestone", stone) and w["slots"][2] is None
    assert w["slots"][1] == (plain("kOakPlanks", planks - 1) if planks > 1 else None)
    # The fire: 300 ticks for a plank, 200 to cook a stone - counting down and up as we look, a tick
    # at a time: the tick that lit it cooked too, and burnt nothing yet (AbstractFurnaceBlockEntity.serverTick).
    assert w["data"][1] == 300 and w["data"][3] == 200 and 0 < w["data"][2] < 100 and w["data"][0] == 301 - w["data"][2], w["data"]
    return c, pos, off


@test()
def furnace(srv: Server):
    """A furnace lights up when it has something to smelt and something to burn, and its menu
    shows the fire."""
    c, pos, off = furnace_setup(srv, stone=3, planks=2)
    w = c.window
    before = dict(w["data"])
    settle(c, ticks=5)
    assert w["data"][2] > before[2] and w["data"][0] < before[0]
    # Taking the input out stops the cooking at once (AbstractFurnaceBlockEntity.setItem).
    menu_click(c, 0, 0, PICKUP)
    settle(c, ticks=3)
    assert c.cursor == plain("kCobblestone", 3) and w["data"][2] == 0 and w["data"][0] > 0
    # Breaking it spills the fuel and closes the screen.
    mark = len(c.menu_log)
    dig(c, pos, seq=3)
    assert collect(c)[pos] == AIR
    # The menu shows the fuel slot empty, then closes; what was on the cursor goes back.
    log = c.menu_log[mark:]
    assert ("container_set_slot", 1, None) in log and c.window is None, log
    assert log.index(("container_set_slot", 1, None)) < log.index(("container_close", 1)) < log.index(("set_player_inventory", 1, plain("kCobblestone", 3))), log
    assert [e.data[D_ITEM][1] for e in of_type(c, "kItem").values()] == [plain("kOakPlanks", 1)]
    # The plank flies off at random, and whether it lands within reach is chance: it is picked up
    # (or not) once its pickup delay of ten ticks is over and it has come to rest - not while the
    # server is asked for the menu below, whose answer would then not come alone.
    settle(c, ticks=20)
    assert server_menu(c)[37] == plain("kCobblestone", 3)    # the cursor went back into the inventory: the slot it came from is the first free one


@test()
def furnace_smelts(srv: Server):
    """One cobblestone, one plank: a stone after 200 ticks, and the fire out after 300."""
    c, pos, off = furnace_setup(srv, stone=1, planks=1)
    w = c.window
    changes = {}
    for _ in range(70):
        changes.update(collect(c, ticks=3))
        if w["slots"][2]:
            break
    assert w["slots"][2] == plain("kStone", 1) and w["slots"][0] is None and w["data"][2] == 0, (w["slots"][:3], w["data"])
    assert 50 < w["data"][0] <= 101 and pos not in changes, (w["data"], changes)     # still burning: the tick that lit it cooked too
    for _ in range(40):
        changes.update(collect(c, ticks=3))
        if pos in changes:
            break
    assert changes[pos] == off and w["data"][0] == 0, (changes, w["data"])
    # The furnace has used a recipe once (AbstractFurnaceBlockEntity.setRecipeUsed), and owes the tenth of a point it is
    # worth - paid when the stone is taken: one point, one time in ten (createExperience), and then it owes nothing.
    srv.console("data get block 8 -60 10 RecipesUsed")
    srv.wait_log('8, -60, 10 has the following block data: {"minecraft:stone": 1}')
    menu_click(c, 2, 0, QUICK_MOVE)          # the stone into the inventory: the hotbar's far end first
    settle(c, ticks=8)
    assert w["slots"][2] is None and w["slots"][38] == plain("kStone", 1)
    assert c.xp[1] in (0, 1), c.xp
    srv.console("data get block 8 -60 10 RecipesUsed")
    srv.wait_log("8, -60, 10 has the following block data: {}")


COOKERS = (("kSmoker", "container.smoker", "kBeef", "kCookedBeef", "kIronOre"),
           ("kBlastFurnace", "container.blast_furnace", "kIronOre", "kIronIngot", "kBeef"))


def cooker_setup(c: Client, n: int, count: int, planks: int):
    """Places the n-th of COOKERS, opens it and fills it by shift-clicks; (where it is, its unlit state)."""
    block, title, cooks, _, other = COOKERS[n]
    ground, pos = (8 + 2 * n, -61, 10), (8 + 2 * n, -60, 10)
    give(c, 36, I[block])
    give(c, 37, I[cooks], count)
    give(c, 38, I["kOakPlanks"], planks)
    give(c, 39, I[other], 3)
    click(c, ground, 1, seq=10 * n + 1)
    off = mc.BLOCK[block]                           # the default state: facing north, not lit
    assert collect(c)[pos] == off
    click(c, pos, 1, seq=10 * n + 2)
    collect(c)
    w = c.window
    assert (w["type"], w["title"]) == (block, {"translate": title}), w      # (the menu types are named as the blocks are)
    assert len(w["slots"]) == 39 and w["data"] == {0: 0, 1: 0, 2: 0, 3: 0}
    # What the other of the two cooks is nothing to this one: a shift-click sends it up into the inventory.
    menu_click(c, 33, 0, QUICK_MOVE)
    settle(c)
    assert w["slots"][0] is None and w["slots"][3] == plain(other, 3), w["slots"][:4]
    menu_click(c, 31, 0, QUICK_MOVE)
    menu_click(c, 32, 0, QUICK_MOVE)
    changes = collect(c, ticks=4)
    assert changes[pos] == off - 1, changes         # lit
    assert w["slots"][0] == plain(cooks, count) and w["slots"][2] is None
    assert w["slots"][1] == (plain("kOakPlanks", planks - 1) if planks > 1 else None)
    # A plank burns for 150 ticks here, not 300, and what cooks takes 100, not 200.
    assert w["data"][1] == 150 and w["data"][3] == 100 and 0 < w["data"][2] < 50 and w["data"][0] == 151 - w["data"][2], w["data"]
    return pos, off


@test()
def smoker_and_blast_furnace(srv: Server):
    """A smoker and a blast furnace are furnaces with recipes of their own - meat for the one, ore
    for the other - a menu of their own type and name, and twice the speed on half the fuel."""
    c = srv.client()
    join(c, "Alice")
    c.send("player_loaded")
    settle(c)
    smokes, blasts = c.recipe_sets["minecraft:smoker_input"], c.recipe_sets["minecraft:blast_furnace_input"]
    assert I["kBeef"] in smokes and I["kIronOre"] not in smokes and I["kCobblestone"] not in smokes
    assert I["kIronOre"] in blasts and I["kBeef"] not in blasts and I["kCobblestone"] not in blasts
    for n in range(2):
        cooker_setup(c, n, count=3, planks=2)
        close_window(c)
        settle(c)
        for slot in range(9, 45):               # (an empty inventory for the next one)
            give(c, slot, 0, 0)
    # Who joins is told of both, each by its own type.
    d = srv.client()
    jd = join(d, "Dave", view=2)
    assert sorted(jd["chunks"][(0, 0)]["block_entities"]) == [((8, -60, 10), mc.BLOCK_ENTITY["kSmoker"], None),
                                                               ((10, -60, 10), mc.BLOCK_ENTITY["kBlastFurnace"], None)]


@test()
def smoker_smokes(srv: Server):
    """One piece of beef, one plank, in a smoker: a steak after 100 ticks, and the fire out after
    150. An ingot from a blast furnace likewise."""
    c = srv.client()
    join(c, "Alice")
    c.send("player_loaded")
    settle(c)
    for n in range(2):
        pos, off = cooker_setup(c, n, count=1, planks=1)
        w = c.window
        changes = {}
        for _ in range(40):
            changes.update(collect(c, ticks=3))
            if w["slots"][2]:
                break
        assert w["slots"][2] == plain(COOKERS[n][3], 1) and w["slots"][0] is None and w["data"][2] == 0, (w["slots"][:3], w["data"])
        assert 10 < w["data"][0] <= 51 and pos not in changes, (w["data"], changes)
        for _ in range(25):
            changes.update(collect(c, ticks=3))
            if pos in changes:
                break
        assert changes[pos] == off and w["data"][0] == 0, (changes, w["data"])
        close_window(c)
        settle(c)
        for slot in range(9, 45):
            give(c, slot, 0, 0)


@test()
def barrel(srv: Server):
    """A barrel is a chest's 27 slots without a lid: it shows that it is open by its state, has
    sounds of its own, opens whatever stands on it, and its mouth is towards whoever placed it."""
    a, b = srv.client(), srv.client()
    join(a, "Alice")
    join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    settle(a, b)
    ground, pos = (8, -61, 10), (8, -60, 10)
    give(a, 36, I["kBarrel"], 2)
    give(a, 37, I["kStone"], 20)
    click(a, ground, 1, seq=1)
    shut = mc.BLOCK["kBarrel"]                  # the default state: facing north - at Alice, who looks south - and shut
    assert collect(a)[pos] == shut
    collect(b)
    a.send("set_carried_item", struct.pack(">h", 1))
    a.send("player_input", bytes([INPUT_SHIFT]))    # a stone on top of it does not keep it shut
    click(a, pos, 1, seq=2)
    assert collect(a)[(8, -59, 10)] == mc.BLOCK["kStone"]
    a.send("player_input", bytes([0]))
    collect(b)

    click(a, pos, 2, seq=3, cursor=(0.5, 0.5, 0.0))
    changes = collect(a)
    w = a.window
    assert w and (w["type"], w["title"]) == ("kGeneric9x3", {"translate": "container.barrel"}) and len(w["slots"]) == 63, w
    assert changes[pos] == shut - 1 and collect(b)[pos] == shut - 1         # `open`
    sound, source, where, volume, pitch = b.sounds[-1]                      # from the middle of the face that opens
    assert (sound, source, where, volume) == (mc.SOUND["kBlockBarrelOpen"], 4, (8.5, -59.5, 10.0), 0.5) and 0.9 <= pitch < 1.0
    assert not a.block_events and not b.block_events                        # no lid: nothing to tell about one
    menu_click(a, 55, 0, QUICK_MOVE)
    settle(a)
    assert w["slots"][0] == plain("kStone", 20)

    # Bob opens it too: it was open already. It shuts when the last of them has closed it.
    heard = len(a.sounds)
    click(b, pos, 2, seq=1, cursor=(0.5, 0.5, 0.0))
    assert pos not in collect(a)
    collect(b)
    assert b.window["slots"][0] == plain("kStone", 20) and len(a.sounds) == heard
    close_window(a)
    assert pos not in collect(a, ticks=8) and len(a.sounds) == heard     # (the recount of who has it open has come by)
    collect(b)
    close_window(b)
    assert collect(a)[pos] == shut
    assert a.sounds[heard][:4] == (mc.SOUND["kBlockBarrelClose"], 4, (8.5, -59.5, 10.0), 0.5)
    assert not a.block_events

    # Looking down as it is placed: its mouth is up, and so is where it is heard from.
    look(a, 0.0, DOWN)
    a.send("set_carried_item", struct.pack(">h", 0))
    click(a, (10, -61, 9), 1, seq=4)
    up = shut + 8                               # facing: north, east, south, west, up, down; then open
    assert collect(a)[(10, -60, 9)] == up
    click(a, (10, -60, 9), 1, seq=5)
    assert collect(a)[(10, -60, 9)] == up - 1
    assert a.sounds[-1][:4] == (mc.SOUND["kBlockBarrelOpen"], 4, (10.5, -59.0, 9.5), 0.5), a.sounds[-1]
    close_window(a)
    assert collect(a)[(10, -60, 9)] == up
    collect(b)

    # Broken, it spills what it holds.
    dig(b, pos, seq=2)
    assert collect(a)[pos] == AIR
    # (Containers.dropItemStack throws a stack out in pieces of 10 to 30: twenty stones are one item or
    # two - which may merge, and be shown as one gone before the other is shown its new count.)
    for _ in range(40):
        spilled = [e.data[D_ITEM][1] for e in of_type(a, "kItem").values() if e.data[D_ITEM][0] == STACK]
        if sum(s[1] for s in spilled) == 20:
            break
        collect(a, ticks=1)
    assert spilled and all(s[0] == I["kStone"] and s[2] == {} for s in spilled) and sum(s[1] for s in spilled) == 20, spilled
    d = srv.client()
    jd = join(d, "Dave", view=2)
    assert jd["chunks"][(0, 0)]["block_entities"] == [((10, -60, 9), mc.BLOCK_ENTITY["kBarrel"], None)]


LEFT, RIGHT = 2, 4      # a chest's `type`, counted from its default state (single, dry): props::chest


def put_stone_in(c: Client, pos: tuple, seq: int, hotbar: int, sound: str, title: str = "container.chest") -> None:
    """Opens the chest at pos - heard as `sound` -, shift-clicks the stone of that hotbar slot into it, closes it."""
    click(c, pos, 1, seq=seq)
    collect(c)
    assert c.window and c.window["title"] == {"translate": title}, c.window
    assert c.sounds[-1][0] == mc.SOUND[sound], (c.sounds[-1], mc.SOUND[sound])
    menu_click(c, len(c.window["slots"]) - 9 + hotbar, 0, QUICK_MOVE)
    settle(c)
    close_window(c)
    settle(c)


@test()
def copper_chests(srv: Server):
    """Copper chests join each other whatever their age - the pair is then of the less weathered
    block, and of no wax if only one had any - and keep what they hold as their block changes.
    They are heard as copper of their age, and are nothing to a chest of wood."""
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    copper, exposed, oxidized, wooden = (mc.BLOCK[k] for k in ("kCopperChest", "kExposedCopperChest", "kOxidizedCopperChest", "kChest"))
    for slot, (item, count) in enumerate((("kOxidizedCopperChest", 4), ("kCopperChest", 4), ("kStone", 20),
                                          ("kWaxedOxidizedCopperChest", 2), ("kExposedCopperChest", 2), ("kChest", 2),
                                          ("kWaxedCopperChest", 2))):
        give(a, 36 + slot, I[item], count)
    hold = lambda slot: a.send("set_carried_item", struct.pack(">h", slot))  # noqa: E731

    # An oxidized one with stone in it, then a new one beside it: both are new copper, and the stone is there.
    click(a, (8, -61, 10), 1, seq=1)
    assert collect(a)[(8, -60, 10)] == oxidized
    put_stone_in(a, (8, -60, 10), 2, 2, "kBlockCopperChestOxidizedOpen")
    assert a.sounds[-1][0] == mc.SOUND["kBlockCopperChestOxidizedClose"]
    hold(1)
    click(a, (9, -61, 10), 1, seq=3)
    assert shows(collect(a), {(8, -60, 10): copper + LEFT, (9, -60, 10): copper + RIGHT})
    click(a, (9, -60, 10), 1, seq=4)
    collect(a)
    w = a.window
    assert (w["type"], w["title"]) == ("kGeneric9x6", {"translate": "container.chestDouble"}), w
    assert w["slots"][27] == plain("kStone", 20) and a.sounds[-1][0] == mc.SOUND["kBlockCopperChestOpen"]
    close_window(a)
    settle(a)
    assert not of_type(a, "kItem")                      # nothing was spilled as the block became another

    # Wood and copper stand side by side, each a chest of its own.
    hold(5)
    click(a, (8, -61, 12), 1, seq=5)
    hold(1)
    click(a, (9, -61, 12), 1, seq=6)
    changes = collect(a)
    assert changes[(8, -60, 12)] == wooden and changes[(9, -60, 12)] == copper, changes

    # Wax on one of the two: the pair has none. Here the new one is the less weathered...
    hold(3)
    click(a, (11, -61, 10), 1, seq=7)
    assert collect(a)[(11, -60, 10)] == mc.BLOCK["kWaxedOxidizedCopperChest"]
    hold(4)
    click(a, (12, -61, 10), 1, seq=8)
    assert shows(collect(a), {(11, -60, 10): exposed + LEFT, (12, -60, 10): exposed + RIGHT})
    # ...and here the one that stood: the pair is the block that one is without its wax.
    hold(6)
    click(a, (11, -61, 12), 1, seq=9)
    assert collect(a)[(11, -60, 12)] == mc.BLOCK["kWaxedCopperChest"]
    hold(0)
    click(a, (12, -61, 12), 1, seq=10)
    assert shows(collect(a), {(11, -60, 12): copper + LEFT, (12, -60, 12): copper + RIGHT})
    # Two with wax keep it: the pair is the less weathered of them, waxed.
    hold(3)
    click(a, (5, -61, 10), 1, seq=11)
    hold(6)
    click(a, (6, -61, 10), 1, seq=12)
    waxed = mc.BLOCK["kWaxedCopperChest"]
    assert shows(collect(a), {(5, -60, 10): waxed + LEFT, (6, -60, 10): waxed + RIGHT})


@test()
def wax_and_axe(srv: Server):
    """A honeycomb waxes copper (HoneycombItem.useOn); an axe takes the wax off, scrapes copper a
    stage back and strips a log (the axe block transformer: BlockTransformer.transformBlock). The
    block keeps its properties, the others hear it and see its particles, whoever did it is told
    neither (its client did both), and a creative player's stack stays what it was. A pair of
    copper chests changes as one."""
    a, b = srv.client(), srv.client()
    join(a, "Alice")
    join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    settle(a, b)
    make_op(srv, a, "Alice")
    for slot, (item, count) in enumerate((("kHoneycomb", 3), ("kIronAxe", 1), ("kStick", 1), ("kExposedCopperChest", 2))):
        give(a, 36 + slot, I[item], count)
    hold = lambda slot: a.send("set_carried_item", struct.pack(">h", slot))  # noqa: E731
    seq = [0]

    def use_on(pos: tuple) -> tuple:
        """Alice clicks the top of a block: what it is afterwards (she is always told), and what
        Bob heard and saw of it - (sound, position) and (level event, position)."""
        sounds, events, own = len(b.sounds), len(b.level_events), (len(a.sounds), len(a.level_events))
        seq[0] += 1
        click(a, pos, 1, seq=seq[0])
        changed = collect(a)
        collect(b)
        assert (len(a.sounds), len(a.level_events)) == own, (a.sounds[own[0]:], a.level_events[own[1]:])
        return (changed[pos], [(x[0], x[2]) for x in b.sounds[sounds:]], [(x[0], x[1]) for x in b.level_events[events:]])

    def state_of(line: str, pos: tuple) -> int:
        return run_command(a, f"setblock {pos[0]} {pos[1]} {pos[2]} {line}")["blocks"][pos]

    block, stairs, log = (8, -60, 10), (10, -60, 10), (12, -60, 10)
    exposed = state_of("exposed_copper", block)
    waxed_stairs = state_of("waxed_exposed_cut_copper_stairs[facing=east,half=top]", stairs)
    oak = state_of("oak_log[axis=x]", log)
    middle = lambda pos: (pos[0] + 0.5, pos[1] + 0.5, pos[2] + 0.5)  # noqa: E731
    wax_on, wax_off, scrape, strip = (mc.SOUND[k] for k in ("kItemHoneycombWaxOn", "kItemAxeWaxOff", "kItemAxeScrape", "kItemAxeStrip"))

    # Wax on: the waxed block; once.
    assert exposed == mc.BLOCK["kExposedCopper"]
    got = use_on(block)
    assert got == (mc.BLOCK["kWaxedExposedCopper"], [(wax_on, middle(block))], [(3003, block)]), got
    assert use_on(block) == (mc.BLOCK["kWaxedExposedCopper"], [], [])
    assert server_menu(a)[36] == plain("kHoneycomb", 3)          # a creative player's
    # A stick is no axe.
    hold(2)
    assert use_on(block) == (mc.BLOCK["kWaxedExposedCopper"], [], [])
    # The axe: the wax comes off, then the copper is scraped a stage back - and no further.
    hold(1)
    assert use_on(block) == (exposed, [(wax_off, middle(block))], [(3004, block)])
    assert use_on(block) == (mc.BLOCK["kCopperBlock"], [(scrape, middle(block))], [(3005, block)])
    assert use_on(block) == (mc.BLOCK["kCopperBlock"], [], [])
    assert server_menu(a)[37] == plain("kIronAxe", 1)             # ...and whole
    # Stairs stay the stairs they were; a log keeps its axis, and makes no particles.
    off = waxed_stairs - mc.BLOCK["kWaxedExposedCutCopperStairs"]
    assert use_on(stairs)[0] == mc.BLOCK["kExposedCutCopperStairs"] + off
    assert use_on(stairs)[0] == mc.BLOCK["kCutCopperStairs"] + off
    got = use_on(log)
    assert got == (mc.BLOCK["kStrippedOakLog"] + (oak - mc.BLOCK["kOakLog"]), [(strip, middle(log))], []), got
    assert use_on(log) == (got[0], [], [])

    # A pair of chests: sneaking, or the click opens it. Scraped, both halves are new copper, and
    # both show it; waxed, both are waxed - the sound twice, where the click was.
    left, right = (8, -60, 13), (9, -60, 13)
    hold(3)
    for pos in (left, right):
        seq[0] += 1
        click(a, (pos[0], -61, pos[2]), 1, seq=seq[0])
    pair = collect(a)
    side = {pos: pair[pos] - mc.BLOCK["kExposedCopperChest"] for pos in (left, right)}
    assert sorted(side.values()) == [LEFT, RIGHT], pair
    a.send("player_input", bytes([INPUT_SHIFT]))
    hold(1)
    events = len(b.level_events)
    seq[0] += 1
    click(a, left, 1, seq=seq[0])
    changed = collect(a)
    collect(b)
    assert shows(changed, {pos: mc.BLOCK["kCopperChest"] + side[pos] for pos in (left, right)}), changed
    assert [(x[0], x[1]) for x in b.level_events[events:]] == [(3005, left), (3005, right)], b.level_events[events:]
    hold(0)
    sounds, events = len(b.sounds), len(b.level_events)
    seq[0] += 1
    click(a, right, 1, seq=seq[0])
    changed = collect(a)
    collect(b)
    assert shows(changed, {pos: mc.BLOCK["kWaxedCopperChest"] + side[pos] for pos in (left, right)}), changed
    assert [(x[0], x[2]) for x in b.sounds[sounds:]] == [(wax_on, middle(right))] * 2, b.sounds[sounds:]
    assert [(x[0], x[1]) for x in b.level_events[events:]] == [(3003, right), (3003, left)], b.level_events[events:]
    a.send("player_input", bytes([0]))
    assert a.window is None                                        # no click opened it


@test(random_tick_speed=4096, simulation_distance=2)
def copper_chest_weathers(srv: Server):
    """A copper chest weathers as copper does, and is the same chest after it: with what it held.
    Not while somebody has it open. Of a pair the left half weathers, and the right one with it."""
    a = srv.client()
    join(a, "Alice", view=2)
    a.send("player_loaded")
    settle(a)
    copper = mc.BLOCK["kCopperChest"]
    aged = [mc.BLOCK[k] for k in ("kExposedCopperChest", "kWeatheredCopperChest", "kOxidizedCopperChest")]
    held, shut, left, right = (4, -60, 8), (12, -60, 8), (8, -60, 12), (9, -60, 12)   # (far enough apart not to count each other)
    oxidized = mc.BLOCK["kOxidizedCopperChest"]
    give(a, 36, I["kCopperChest"], 4)
    give(a, 37, I["kStone"], 20)
    seen = {}                                   # the blocks as Alice knows them: they change whenever chance has it

    def wait(ticks: int = 3) -> None:
        seen.update(collect(a, ticks=ticks))
    for n, pos in enumerate((shut, left, right)):
        click(a, (pos[0], -61, pos[2]), 1, seq=1 + n)
    wait()
    assert seen[left] - LEFT == seen[right] - RIGHT and seen[left] - LEFT in (copper, *aged), seen
    click(a, shut, 1, seq=4)                    # stone into one of them
    wait()
    menu_click(a, 55, 0, QUICK_MOVE)
    wait()
    assert a.window and a.window["slots"][0] == plain("kStone", 20), a.window
    close_window(a)
    wait()
    # ...and another one, open for as long as the others take - opened as soon as it stands: copper
    # oxidizes in some eighty of these ticks, and one that had would never be seen to weather.
    click(a, (held[0], -61, held[2]), 1, seq=5)
    wait()
    click(a, held, 1, seq=6)
    wait()
    assert a.window and seen[held] != oxidized, (a.window, seen)
    frozen = seen[held]
    for _ in range(1200):
        wait(1)
        # The halves of a pair are one block whenever a client is told of them: the right one follows in the same tick.
        assert seen[left] - LEFT == seen[right] - RIGHT, seen
        if seen[shut] == oxidized and seen[left] != copper + LEFT:
            break
    else:
        raise AssertionError(f"never weathered: {seen}")
    assert seen[held] == frozen and a.window, (seen, frozen)
    close_window(a)
    for _ in range(1200):
        wait(1)
        if seen[held] != frozen:
            break
    else:
        raise AssertionError(f"the chest that was open never weathered once it was shut: {seen}")
    # Each is the chest it was: the stone is in the one it was put into, which is heard as old copper now.
    click(a, shut, 1, seq=7)
    wait()
    assert a.window and a.window["slots"][0] == plain("kStone", 20), a.window
    assert a.sounds[-1][0] == mc.SOUND["kBlockCopperChestOxidizedOpen"], a.sounds[-1]
    assert not of_type(a, "kItem")


@test()
def plants(srv: Server):
    """A flower stands on what its kind grows on and breaks - seen, heard, dropped - when that goes.
    Petals and leaf litter lie up to four to a block, each placed onto the ones before it."""
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    poppy, petals, litter, stone, grass = (mc.BLOCK[k] for k in ("kPoppy", "kPinkPetals", "kLeafLitter", "kStone", "kShortGrass"))
    for slot, (item, count) in enumerate((("kPoppy", 8), ("kStone", 8), ("kPinkPetals", 8), ("kLeafLitter", 8),
                                          ("kShortGrass", 4), ("kDeadBush", 4), ("kSand", 4))):
        give(a, 36 + slot, I[item], count)
    hold = lambda slot: a.send("set_carried_item", struct.pack(">h", slot))  # noqa: E731

    click(a, (8, -61, 12), 1, seq=1)            # a poppy on the grass
    assert collect(a)[(8, -60, 12)] == poppy
    hold(1)
    click(a, (10, -61, 12), 1, seq=2)           # ...and none on stone
    hold(0)
    click(a, (10, -60, 12), 1, seq=3)
    changes = collect(a)
    assert changes[(10, -60, 12)] == stone and changes.get((10, -59, 12), AIR) == AIR, changes
    # A dead bush wants sand (or soil); stone is nothing to it either.
    hold(5)
    click(a, (10, -60, 12), 1, seq=4)
    assert collect(a).get((10, -59, 12), AIR) == AIR
    hold(6)
    click(a, (12, -61, 12), 1, seq=5)
    hold(5)
    click(a, (12, -60, 12), 1, seq=6)
    assert shows(collect(a), {(12, -60, 12): mc.BLOCK["kSand"], (12, -59, 12): mc.BLOCK["kDeadBush"]})

    # Leaf litter lies on anything with a whole top. One, and three more onto it: the amount counts up.
    hold(3)
    click(a, (10, -60, 12), 1, seq=7)
    assert collect(a)[(10, -59, 12)] == litter  # facing north (at Alice), one of it
    for n in (2, 3, 4):
        click(a, (10, -59, 12), 1, seq=6 + n)
        assert collect(a)[(10, -59, 12)] == litter + n - 1
    click(a, (10, -59, 12), 1, seq=11)          # a fifth has nowhere to go: not into the block, not on top of it
    changes = collect(a)
    assert changes[(10, -59, 12)] == litter + 3 and changes.get((10, -58, 12), AIR) == AIR, changes
    # Petals the same, placed by a click on the ground under them - but not by one who sneaks.
    hold(2)
    for n in (1, 2, 3):
        click(a, (8, -61, 14), 1, seq=11 + n)
        assert collect(a)[(8, -60, 14)] == petals + n - 1
    a.send("player_input", bytes([INPUT_SHIFT]))
    click(a, (8, -61, 14), 1, seq=15)
    assert collect(a)[(8, -60, 14)] == petals + 2
    a.send("player_input", bytes([0]))
    click(a, (8, -61, 14), 1, seq=16)
    assert collect(a)[(8, -60, 14)] == petals + 3
    assert not a.level_events and not of_type(a, "kItem")

    # Short grass and leaf litter give way to a block that is set into them; petals and flowers do not.
    hold(4)
    click(a, (6, -61, 12), 1, seq=17)
    assert collect(a)[(6, -60, 12)] == grass
    click(a, (6, -60, 12), 1, seq=18)           # not to more of itself, though
    assert collect(a)[(6, -60, 12)] == grass
    hold(1)
    click(a, (6, -60, 12), 1, seq=19)
    click(a, (10, -59, 12), 1, seq=20)
    click(a, (8, -60, 12), 2, seq=21, cursor=(0.5, 0.5, 0.0))      # against the poppy's side: beside it
    assert shows(collect(a), {(6, -60, 12): stone, (10, -59, 12): stone, (8, -60, 12): poppy, (8, -60, 11): stone})
    assert not a.level_events and not of_type(a, "kItem")           # what was replaced is gone, not broken

    # The ground under them goes: the poppy breaks and drops, and the petals as many as there were.
    hold(8)
    dig(a, (8, -61, 12), seq=22)
    assert shows(collect(a), {(8, -61, 12): AIR, (8, -60, 12): AIR})
    dig(a, (8, -61, 14), seq=23)
    assert shows(collect(a), {(8, -61, 14): AIR, (8, -60, 14): AIR})
    assert a.level_events == [(DESTROY_BLOCK, (8, -60, 12), poppy, False), (DESTROY_BLOCK, (8, -60, 14), petals + 3, False)]
    settle(a)
    assert [e.data[D_ITEM][1] for e in items_of(a, "kPoppy")] == [plain("kPoppy", 1)]
    assert [e.data[D_ITEM][1] for e in items_of(a, "kPinkPetals")] == [plain("kPinkPetals", 4)]


@test()
def crafting(srv: Server):
    """The 2x2 grid of the inventory and the 3x3 of a crafting table: the result follows the grid,
    taking it uses the ingredients up."""
    c = srv.client()
    join(c, "Alice")
    c.send("player_loaded")
    settle(c)
    # A log in the inventory's grid (the creative screen has none, but the slots are there).
    mark = len(c.menu_log)
    give(c, 1, I["kOakLog"], 2)
    c.slots[1] = plain("kOakLog", 2)
    settle(c)
    assert c.menu_log[mark:] == [("container_set_slot", 0, plain("kOakPlanks", 4))], c.menu_log[mark:]
    mark = len(c.menu_log)
    menu_click(c, 0, 0, PICKUP)              # take the planks: one log is used, the other makes four more
    settle(c)
    assert c.menu_log[mark:] == [("container_set_slot", 0, plain("kOakPlanks", 4)), ("container_set_slot", 1, plain("kOakLog", 1)),
                                 ("set_cursor_item", plain("kOakPlanks", 4))], c.menu_log[mark:]
    menu_click(c, 36, 0, PICKUP)             # put them down in the hotbar
    settle(c)
    assert c.slots[36] == plain("kOakPlanks", 4)

    # A crafting table: placed with the planks' neighbour slot, opened by a click.
    ground, pos = (8, -61, 10), (8, -60, 10)
    give(c, 37, I["kCraftingTable"])
    c.send("set_carried_item", struct.pack(">h", 1))
    click(c, ground, 1, seq=1)
    assert collect(c)[pos] == mc.BLOCK["kCraftingTable"]
    click(c, pos, 1, seq=2)
    collect(c)
    w = c.window
    assert (w["id"], w["type"], w["title"]) == (1, "kCrafting", {"translate": "container.crafting"}) and len(w["slots"]) == 46
    assert w["slots"][37] == plain("kOakPlanks", 4)
    # Four planks in a square, one at a time: a button, a pressure plate, nothing, a table.
    menu_click(c, 37, 0, PICKUP)
    seen = []
    for slot in (1, 2, 4, 5):
        mark = len(c.menu_log)
        menu_click(c, slot, 1, PICKUP)
        settle(c)
        seen.append(next(m[2] for m in c.menu_log[mark:] if m[:2] == ("container_set_slot", 0)))
    assert seen == [plain("kOakButton"), plain("kOakPressurePlate"), None, plain("kCraftingTable")], seen
    menu_click(c, 0, 0, QUICK_MOVE)          # shift-click: onto the table already in the hotbar; the grid is used up
    settle(c)
    assert w["slots"][0] is None and w["slots"][1:10] == [None] * 9 and w["slots"][38] == plain("kCraftingTable", 2)

    # What is left in the grid comes back when the screen closes.
    menu_click(c, 38, 0, PICKUP)
    menu_click(c, 9, 0, PICKUP)
    settle(c)
    assert w["slots"][9] == plain("kCraftingTable", 2) and w["slots"][0] is None     # two tables make nothing
    close_window(c)
    settle(c)
    assert c.slots[36] == plain("kCraftingTable", 2) and server_menu(c)[36] == plain("kCraftingTable", 2)

    # Walking away closes it from the server's side (CraftingMenu.stillValid: 4 blocks past reach).
    click(c, pos, 1, seq=3)
    collect(c)
    assert c.window["id"] == 2
    c.send("move_player_pos", struct.pack(">dddB", 0.5, SPAWN[1], 0.5, 1))     # twelve blocks off
    settle(c)
    assert c.window is None and c.menu_log[-1] == ("container_close", 2)


@test()
def tnt(srv: Server):
    """TNT: lit with flint and steel it becomes an entity that hops, lands and - 80 ticks later -
    takes the ground with it, sets off the TNT beside it and pushes who stands near."""
    a, b = srv.client(), srv.client()
    ja = join(a, "Alice")
    jb = join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    walk(b, jb, 8.5, 26.5, 10)               # Bob watches from 14 blocks behind the TNT
    settle(a, b)
    ground, pos, pos2 = (8, -61, 12), (8, -60, 12), (9, -60, 12)
    give(a, 36, I["kTnt"], 2)
    give(a, 37, I["kFlintAndSteel"])
    click(a, ground, 1, seq=1)
    click(a, (9, -61, 12), 1, seq=2)
    changes = collect(a)
    assert changes[pos] == mc.BLOCK["kTnt"] and changes[pos2] == mc.BLOCK["kTnt"]
    collect(b)
    assert not of_type(b, "kTnt")            # TNT is a block like any other until something lights it

    a.send("set_carried_item", struct.pack(">h", 1))
    click(a, pos, 1, seq=4)                  # flint and steel
    assert collect(a)[pos] == AIR
    collect(b)
    (eid, e), = of_type(b, "kTnt").items()
    assert abs(e.pos[0] - 8.5) < 0.2 and abs(e.pos[2] - 12.5) < 0.2, e.pos
    sound, source, where, volume, pitch = b.sounds[-1]
    assert (sound, source, where, volume, pitch) == (mc.SOUND["kEntityTntPrimed"], 4, (8.5, -60.0, 12.5), 1.0, 1.0)
    settle(a, b, ticks=30)
    e = b.entities[eid]
    hops = [w[1][1] for n, i, w in b.entity_log if i == eid and n == "move_entity_pos"]
    assert max(hops) > -59.7, hops                                       # it hopped: a third of a block up
    assert e.pos[1] == -60.0 and e.on_ground, e.pos                      # ...and landed
    assert 20 <= e.data[mc.TNT_DATA["kFuse"]][1] <= 60, e.data            # the fuse burns

    changes, bchanges = {}, {}
    for _ in range(40):
        changes.update(collect(a, ticks=2))
        bchanges.update(collect(b, ticks=2))
        if len(a.explosions) == 2:
            break
    changes.update(collect(a))               # the blocks of an explosion follow it by a tick
    bchanges.update(collect(b))
    assert len(a.explosions) == 2 and len(b.explosions) == 2
    ex = a.explosions[0]
    assert abs(ex["center"][0] - 8.5) < 0.5 and abs(ex["center"][2] - 12.5) < 0.5 and abs(ex["center"][1] + 59.93875) < 1e-6, ex
    assert ex["radius"] == 4.0 and ex["blocks"] > 50 and ex["play_sound"]
    assert (ex["particle"], ex["sound"]) == (mc.PARTICLE["kExplosionEmitter"], mc.SOUND["kEntityGenericExplode"])
    assert ex["block_particles"] == [(mc.PARTICLE["kPoof"], 0.5, 1.0, 1), (mc.PARTICLE["kSmoke"], 1.0, 1.0, 1)]
    # Alice, four blocks off and on her feet, is pushed away from it; Bob is too far to feel it.
    assert ex["knockback"] and ex["knockback"][2] < -0.1 and abs(ex["knockback"][0]) < 0.1, ex["knockback"]
    assert b.explosions[0]["knockback"] is None and b.explosions[0]["center"] == ex["center"]
    # The ground is gone - grass and dirt, not the bedrock under them - and lies about as items.
    assert changes[ground] == AIR and changes[(8, -63, 12)] == AIR and (8, -64, 12) not in changes, sorted(changes)[:8]
    assert bchanges == changes
    dirt = sum(e.data[D_ITEM][1][1] for e in of_type(b, "kItem").values() if e.data[D_ITEM][1][0] == I["kDirt"])
    assert dirt > 10 and not any(e.data[D_ITEM][1][0] == I["kGrassBlock"] for e in of_type(b, "kItem").values())
    # The TNT beside it did not drop: it went off, on a short fuse, a little later and elsewhere.
    assert not of_type(b, "kTnt") and not any(e.data[D_ITEM][1][0] == I["kTnt"] for e in of_type(b, "kItem").values())
    assert a.explosions[1]["center"] != ex["center"]

    # A block of redstone beside it sets TNT off the moment it is placed.
    give(a, 38, I["kRedstoneBlock"])
    a.send("set_carried_item", struct.pack(">h", 2))
    click(a, (8, -61, 6), 1, seq=5)
    assert collect(a)[(8, -60, 6)] == mc.BLOCK["kRedstoneBlock"]
    a.send("set_carried_item", struct.pack(">h", 0))
    click(a, (9, -61, 6), 1, seq=6)
    assert collect(a).get((9, -60, 6), AIR) == AIR
    collect(b)
    assert len(of_type(b, "kTnt")) == 1


# ----------------------------------------------------------------------------- block updates

DESTROY_BLOCK = 2001   # LevelEvent.PARTICLES_AND_SOUND_DESTROY_BLOCK
BLOCK_POS = mc.SERIALIZER["kBlockPos"]


def until(c: Client, done, ticks: int = 60, others: tuple = ()) -> dict:
    """Let server ticks pass until done(changes so far) says so; the block changes they brought."""
    changes = {}
    for _ in range(ticks):
        changes.update(collect(c, ticks=1))
        for o in others:
            collect(o, ticks=1)
        if done(changes):
            return changes
    raise AssertionError(f"never happened; block changes so far: {changes}")


def shows(changes: dict, expected: dict) -> bool:
    """The block changes a client was sent hold these. (They hold more: whoever clicks is told
    what the block it clicked, and the one beside it, are - changed or not.)"""
    assert all(changes.get(pos) == state for pos, state in expected.items()), (changes, expected)
    return True


def items_of(c: Client, item: str) -> list:
    return [e for e in of_type(c, "kItem").values() if e.data[D_ITEM][1][0] == I[item]]


@test()
def torches(srv: Server):
    """A torch stands on what holds it or hangs on a wall, by the face that is clicked and by where
    its player looks; when what held it goes it breaks - seen and heard by whoever is near - and
    drops. The neighbours of a block take their new shapes in vanilla's order."""
    a, b = srv.client(), srv.client()
    join(a, "Alice")
    jb = join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    walk(b, jb, 8.5, 20.5, 10)
    settle(a, b)
    torch, wall, stone = mc.BLOCK["kTorch"], mc.BLOCK["kWallTorch"], mc.BLOCK["kStone"]   # wall: facing north, south, west, east
    give(a, 36, I["kStone"], 16)
    give(a, 37, I["kTorch"], 16)
    click(a, (8, -61, 12), 1, seq=1)                 # a pillar of two stones
    click(a, (8, -60, 12), 1, seq=2)
    assert shows(collect(a), {(8, -60, 12): stone, (8, -59, 12): stone})
    a.send("set_carried_item", struct.pack(">h", 1))
    click(a, (8, -59, 12), 1, seq=3)                 # on top of it: the torch stands
    click(a, (8, -59, 12), 2, seq=4)                 # against its sides: it hangs, facing away from the stone
    click(a, (8, -59, 12), 5, seq=5)
    click(a, (8, -59, 12), 3, seq=6)
    click(a, (8, -61, 14), 1, seq=7)                 # on the grass
    assert shows(collect(a), {(8, -58, 12): torch, (8, -59, 11): wall, (9, -59, 12): wall + 3, (8, -59, 13): wall + 1,
                              (8, -60, 14): torch})
    collect(b)
    # Nothing holds a torch on top of a torch, and there is no wall beside it.
    click(a, (8, -60, 14), 1, seq=8)
    assert collect(a).get((8, -59, 14), AIR) == AIR
    assert not a.level_events and not of_type(a, "kItem")

    # The stone that holds four of them goes. Its neighbours are asked west, east, north, south,
    # down, up (BlockBehaviour.UPDATE_SHAPE_ORDER): the torches break in that order.
    a.send("set_carried_item", struct.pack(">h", 0))
    dig(a, (8, -59, 12), seq=9)
    gone = collect(a)
    assert collect(b) == gone                            # (Bob clicked nothing: what he is told is what changed)
    assert gone == {(8, -59, 12): AIR, (9, -59, 12): AIR, (8, -59, 11): AIR, (8, -59, 13): AIR, (8, -58, 12): AIR}, gone
    broke = [(DESTROY_BLOCK, (9, -59, 12), wall + 3, False), (DESTROY_BLOCK, (8, -59, 11), wall, False),
             (DESTROY_BLOCK, (8, -59, 13), wall + 1, False), (DESTROY_BLOCK, (8, -58, 12), torch, False)]
    assert a.level_events == broke, a.level_events
    # Bob also sees the stone break under Alice's hand (her own client showed her that).
    assert b.level_events == [(DESTROY_BLOCK, (8, -59, 12), stone, False)] + broke, b.level_events
    settle(a, b)
    for cl in (a, b):
        dropped = items_of(cl, "kTorch")
        # Four torches - in how many stacks depends on how long this took: two that lie close merge.
        assert sum(e.data[D_ITEM][1][1] for e in dropped) == 4 and all(e.data[D_ITEM][1][2] == {} for e in dropped), [e.data for e in dropped]
    # The one on the grass stands until the grass goes.
    dig(a, (8, -61, 14), seq=10)
    assert shows(collect(a), {(8, -61, 14): AIR, (8, -60, 14): AIR})
    assert a.level_events[4:] == [(DESTROY_BLOCK, (8, -60, 14), torch, False)]

    # Under a block, where a torch cannot hang: it goes where its player looks. Level, towards a
    # wall in the south: onto that wall. Down: onto the ground.
    for x in (4, 12):
        click(a, (x, -61, 9), 1, seq=11)                 # a stone, one on it...
        click(a, (x, -60, 9), 1, seq=12)
        click(a, (x, -61, 10), 1, seq=13)                # ...and the wall to the south
    collect(a)
    dig(a, (4, -60, 9), seq=14)                          # the lower stones go: the upper ones hang there
    dig(a, (12, -60, 9), seq=15)
    collect(a)
    a.send("set_carried_item", struct.pack(">h", 1))
    look(a, 0.0, 0.0)
    click(a, (4, -59, 9), 0, seq=16, cursor=(0.5, 0.0, 0.5))
    assert shows(collect(a), {(4, -60, 9): wall})             # facing north, on the stone south of it
    look(a, 0.0, DOWN)
    click(a, (12, -59, 9), 0, seq=17, cursor=(0.5, 0.0, 0.5))
    assert shows(collect(a), {(12, -60, 9): torch})


@test()
def sand_falls(srv: Server):
    """Sand, gravel and concrete powder with nothing under them fall: two ticks after the block
    was placed, or lost its ground, it is an entity, and where it lands it is a block again -
    or an item, on what does not give way."""
    a, b = srv.client(), srv.client()
    join(a, "Alice")
    jb = join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    walk(b, jb, 8.5, 22.5, 10)
    settle(a, b)
    sand, stone, powder = mc.BLOCK["kSand"], mc.BLOCK["kStone"], mc.BLOCK["kWhiteConcretePowder"]
    falling = lambda cl: of_type(cl, "kFallingBlock")
    give(a, 36, I["kStone"], 32)
    give(a, 37, I["kSand"], 8)
    give(a, 38, I["kWhiteConcretePowder"], 8)
    give(a, 39, I["kTorch"], 8)
    give(a, 40, I["kGravel"], 8)

    # On the ground it lies.
    a.send("set_carried_item", struct.pack(">h", 1))
    click(a, (6, -61, 12), 1, seq=1)
    assert shows(collect(a), {(6, -60, 12): sand})
    assert collect(b) == {(6, -60, 12): sand}
    assert collect(a, ticks=6) == {} and collect(b, ticks=6) == {}
    assert not falling(a) and not falling(b)

    # On a stone that goes: the sand above it follows two ticks later.
    a.send("set_carried_item", struct.pack(">h", 0))
    click(a, (8, -61, 12), 1, seq=2)
    a.send("set_carried_item", struct.pack(">h", 1))
    click(a, (8, -60, 12), 1, seq=3)
    assert shows(collect(a), {(8, -60, 12): stone, (8, -59, 12): sand})
    collect(b)
    dig(a, (8, -60, 12), seq=4)
    changes = until(a, lambda ch: ch.get((8, -59, 12)) == AIR, others=(b,))
    assert changes == {(8, -60, 12): AIR, (8, -59, 12): AIR}, changes
    collect(a, ticks=2), collect(b, ticks=2)
    for cl in (a, b):
        (eid, e), = falling(cl).items()
        assert e.object_data == sand and e.spawned[0] == (8.5, -59.0, 12.5), (e.object_data, e.spawned)
        assert e.data[mc.FALLING_DATA["kStartPos"]] == (BLOCK_POS, (8, -59, 12)), e.data
    assert not a.transient_blocks
    changes = until(a, lambda ch: ch.get((8, -60, 12)) == sand, others=(b,))
    assert changes == {(8, -60, 12): sand}, changes
    # (Told twice: at once, as somebody who saw the entity; and with the chunk's changes, a tick later.)
    assert collect(a) in ({}, {(8, -60, 12): sand}) and collect(b) in ({}, {(8, -60, 12): sand})
    for cl in (a, b):
        assert not falling(cl)                                   # the entity went as the block came
        assert cl.transient_blocks == [((8, -60, 12), sand)], cl.transient_blocks
        assert not of_type(cl, "kItem")

    # Placed where nothing is under it - against the side of a pillar - it falls at once, and lands as itself.
    a.send("set_carried_item", struct.pack(">h", 0))
    for seq, y in enumerate((-61, -60, -59), start=5):
        click(a, (10, y, 12), 1, seq=seq)
    collect(a)
    a.send("set_carried_item", struct.pack(">h", 2))
    click(a, (10, -58, 12), 5, seq=8)
    changes = until(a, lambda ch: ch.get((11, -60, 12)) == powder, others=(b,))
    assert shows(changes, {(11, -58, 12): AIR, (11, -60, 12): powder})   # (it was there, and went)
    collect(a), collect(b)
    assert not falling(a) and not falling(b)

    # Onto a torch: that does not give way. What fell breaks, and lies there as an item.
    a.send("set_carried_item", struct.pack(">h", 3))
    click(a, (9, -61, 12), 1, seq=9)
    assert shows(collect(a), {(9, -60, 12): mc.BLOCK["kTorch"]})
    a.send("set_carried_item", struct.pack(">h", 4))
    click(a, (10, -58, 12), 4, seq=10)                           # gravel, west of the pillar's top: over the torch
    until(a, lambda ch: ch.get((9, -58, 12)) == AIR, others=(b,))
    for _ in range(40):
        collect(a, ticks=2), collect(b, ticks=2)
        if not falling(a):
            break
    assert not falling(a) and not falling(b)
    settle(a, b)       # (what the tick that broke it sent the one who was read first)
    for cl in (a, b):
        # (One time in ten gravel is flint when it is mined; this one was not mined.)
        assert [e.data[D_ITEM][1] for e in of_type(cl, "kItem").values()] == [plain("kGravel", 1)]
    assert collect(a).get((9, -60, 12), mc.BLOCK["kTorch"]) == mc.BLOCK["kTorch"]


@test()
def redstone_lamp(srv: Server):
    """A redstone lamp is lit the moment a signal arrives, and goes out four ticks after it left -
    a neighbour update, and a scheduled tick."""
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    lit, unlit, redstone = mc.BLOCK["kRedstoneLamp"] - 1, mc.BLOCK["kRedstoneLamp"], mc.BLOCK["kRedstoneBlock"]
    give(a, 36, I["kRedstoneLamp"], 4)
    give(a, 37, I["kRedstoneBlock"], 4)
    click(a, (8, -61, 12), 1, seq=1)
    assert shows(collect(a), {(8, -60, 12): unlit})
    a.send("set_carried_item", struct.pack(">h", 1))
    click(a, (9, -61, 12), 1, seq=2)
    assert shows(collect(a), {(9, -60, 12): redstone, (8, -60, 12): lit})        # at once
    # Beside a signal a lamp is placed lit.
    a.send("set_carried_item", struct.pack(">h", 0))
    click(a, (10, -61, 12), 1, seq=3)
    assert shows(collect(a), {(10, -60, 12): lit})
    # The signal goes: both stay lit for four ticks, then go out together.
    dig(a, (9, -60, 12), seq=4)
    assert collect(a, ticks=3) == {(9, -60, 12): AIR}    # (the block's going, and for three ticks no more)
    assert until(a, lambda ch: len(ch) == 2, ticks=5) == {(8, -60, 12): unlit, (10, -60, 12): unlit}
    # A signal that comes back before the four ticks are over: the lamp never goes out.
    a.send("set_carried_item", struct.pack(">h", 1))
    click(a, (9, -61, 12), 1, seq=5)
    assert shows(collect(a), {(9, -60, 12): redstone, (8, -60, 12): lit, (10, -60, 12): lit})
    dig(a, (9, -60, 12), seq=6)
    click(a, (9, -61, 12), 1, seq=7)
    after = collect(a, ticks=8)
    assert after.get((9, -60, 12)) == redstone and (8, -60, 12) not in after and (10, -60, 12) not in after, after


@test(random_tick_speed=4096, simulation_distance=2)
def crops_grow_on_farmland(srv: Server):
    """Farmland and what grows on it, with a great many random ticks a tick: farmland dries out and is
    dirt again, is wet near water, keeps what grows on it and is trampled; wheat, beetroots, the
    torchflower's crop and nether wart grow to their last age; a crop goes with its farmland."""
    a = srv.client()
    join(a, "Alice", view=2)
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    B = mc.BLOCK
    farmland, wheat = B["kFarmland"], B["kWheat"]
    soil = (B["kDirt"], B["kGrassBlock"])                # (dirt in the open is grass a tick later, at this speed)

    def put(pos: tuple, line: str) -> dict:
        return run_command(a, f"setblock {pos[0]} {pos[1]} {pos[2]} {line}")["blocks"]

    def becomes(pos: tuple, want, seen: dict) -> None:
        """The block at `pos` is one of `want` - already, in what a command's ticks brought, or before long."""
        want = want if isinstance(want, tuple) else (want,)
        if seen.get(pos) not in want:
            until(a, lambda ch: ch.get(pos) in want, ticks=400)

    # Dry, with nothing on it: dirt again.
    becomes((8, -61, 12), soil, put((8, -61, 12), "farmland"))
    # Water three blocks away: wet through, and it stays.
    put((5, -61, 6), "water")
    becomes((8, -61, 6), farmland + 7, put((8, -61, 6), "farmland"))
    # Wheat on it, set by a seed in a hand: seven stages older, and no more.
    give(a, 36, I["kWheatSeeds"], 4)
    click(a, (8, -61, 6), 1, seq=1)
    seen = until(a, lambda ch: ch.get((8, -60, 6)) == wheat + 7, ticks=400)
    assert seen.get((8, -61, 6), farmland + 7) == farmland + 7, seen   # (the click is answered with the block clicked)
    settle(a, ticks=10)
    assert collect(a) == {}, "grown wheat on wet farmland: nothing is left to happen"
    # The others: beetroots have four ages, the torchflower's crop is the flower at its third, nether wart
    # grows on soul sand and asks for no farmland.
    for i, (crop, last) in enumerate((("beetroots", B["kBeetroots"] + 3), ("torchflower_crop", B["kTorchflower"]),
                                      ("carrots", B["kCarrots"] + 7), ("potatoes", B["kPotatoes"] + 7))):
        put((7 - i, -61, 8), "farmland")
        becomes((7 - i, -60, 8), last, put((7 - i, -60, 8), crop))
    put((8, -61, 10), "soul_sand")
    becomes((8, -60, 10), B["kNetherWart"] + 3, put((8, -60, 10), "nether_wart"))
    # The farmland goes: so does the wheat on it.
    assert put((8, -61, 6), "stone").get((8, -60, 6)) == AIR
    # Stone on farmland: dirt, a tick on. A fence gate keeps it (#maintains_farmland).
    put((6, -61, 6), "farmland")
    becomes((6, -61, 6), B["kDirt"], put((6, -60, 6), "stone"))
    put((7, -61, 6), "farmland")
    seen = put((7, -60, 6), "oak_fence_gate")
    seen.update(collect(a, ticks=10))
    assert seen.get((7, -61, 6), farmland + 7) == farmland + 7, seen
    # A cow that comes down on farmland from three blocks up tramples it (a fall of 1.5 and more always does).
    becomes((6, -61, 4), farmland + 7, put((6, -61, 4), "farmland"))
    becomes((6, -61, 4), soil, run_command(a, "summon cow 6.5 -57 4.5 {" + NO_SPEED + "}")["blocks"])


@test(random_tick_speed=4096, simulation_distance=2)
def sugar_cane_and_cactus_grow(srv: Server):
    """Sugar cane stands on sand beside water and grows three high, a cactus on sand with nothing solid
    beside it - three high, or less under its flower; each goes, from the bottom up, a tick after what
    it needs. Nobody is told how old one is: what a client hears of is the block that appears."""
    a = srv.client()
    join(a, "Alice", view=2)
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    B = mc.BLOCK
    cane, cactus, flower = B["kSugarCane"], B["kCactus"], B["kCactusFlower"]

    def put(pos: tuple, line: str) -> dict:
        return run_command(a, f"setblock {pos[0]} {pos[1]} {pos[2]} {line}")["blocks"]

    # Sand without water: no cane (the click is answered with what is there). Water beside the sand: it stands.
    put((8, -61, 6), "sand")
    give(a, 36, I["kSugarCane"], 8)
    give(a, 37, I["kCactus"], 8)
    click(a, (8, -61, 6), 1, seq=1)
    assert collect(a).get((8, -60, 6)) == AIR
    put((7, -61, 6), "water")
    click(a, (8, -61, 6), 1, seq=2)
    seen = until(a, lambda ch: ch.get((8, -58, 6), AIR) != AIR, ticks=400)
    # (Each as it was when the tick that set it ended: older already, if a random tick of its own came in that one.)
    assert seen[(8, -60, 6)] in range(cane, cane + 16) and seen[(8, -59, 6)] in range(cane, cane + 16), seen
    assert collect(a, ticks=40) == {}, "three high, sugar cane grows no more - and its age is nobody's business"
    # The water goes: nothing, until a block beside the cane changes - then it breaks from the bottom up, a tick apart.
    assert put((7, -61, 6), "stone") == {(7, -61, 6): B["kStone"]}
    seen = put((9, -60, 6), "stone")
    if seen.get((8, -58, 6)) != AIR:
        seen.update(until(a, lambda ch: ch.get((8, -58, 6)) == AIR, ticks=10))
    assert seen[(8, -60, 6)] == AIR and seen[(8, -59, 6)] == AIR, seen
    run_command(a, "kill @e[type=item]")

    # A cactus: not beside stone; on sand in the open it grows - to three, or to the flower it puts on itself.
    put((8, -61, 10), "sand")
    put((9, -60, 10), "stone")
    a.send("set_carried_item", struct.pack(">h", 1))
    click(a, (8, -61, 10), 1, seq=3)
    assert collect(a).get((8, -60, 10)) == AIR
    put((9, -60, 10), "air")
    click(a, (8, -61, 10), 1, seq=4)
    column = [(8, -60 + i, 10) for i in range(4)]
    seen = until(a, lambda ch: ch.get(column[2], AIR) != AIR or flower in ch.values(), ticks=600)
    top = next((pos for pos in column if seen.get(pos) == flower), None)
    assert all(seen.get(pos) in (range(cactus, cactus + 16) if top is None or pos[1] < top[1] else (flower, None))
               for pos in column[:3]), seen
    # Stone beside its foot: the cactus goes from the bottom up, and the flower with it.
    seen = put((9, -60, 10), "stone")
    last = top or column[2]
    if seen.get(last) != AIR:
        seen.update(until(a, lambda ch: ch.get(last) == AIR, ticks=10))
    assert all(seen.get(pos, AIR) == AIR for pos in column), seen


@test(random_tick_speed=4096, simulation_distance=2)
def random_tick_speed_is_a_rule(srv: Server):
    """`/gamerule minecraft:random_tick_speed`: asked, set, and not set twice; at nothing no block ticks at random."""
    a = srv.client()
    join(a, "Alice", view=2)
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    rule = "random_tick_speed"
    assert said_one(a, f"gamerule minecraft:{rule}") == tr("commands.gamerule.query", rule, "4096")
    assert said_one(a, f"gamerule minecraft:{rule} 0") == tr("commands.gamerule.set", rule, "0")
    assert said_one(a, f"gamerule minecraft:{rule} 0") == failure(tr("commands.gamerule.not_set", rule, "0"))
    bush = mc.BLOCK["kSweetBerryBush"]
    assert run_command(a, "setblock 8 -60 6 sweet_berry_bush", ticks=40)["blocks"] == {(8, -60, 6): bush}
    seen = run_command(a, f"gamerule minecraft:{rule} 4096")["blocks"]
    if seen.get((8, -60, 6)) != bush + 3:
        until(a, lambda ch: ch.get((8, -60, 6)) == bush + 3, ticks=600)


@test(random_tick_speed=4096, simulation_distance=2)
def plants_grow_on(srv: Server):
    """What grows a block on: kelp up through water, twisting vines up and weeping vines down - the head moves on
    and leaves its body behind, and a body whose head goes is a head; kelp that loses its foot is water again.
    Bamboo comes up out of its shoot. A chorus flower leaves its plant behind."""
    a = srv.client()
    join(a, "Alice", view=2)
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    B = mc.BLOCK
    seen: dict = {}

    def put(pos: tuple, line: str) -> dict:
        got = run_command(a, f"setblock {pos[0]} {pos[1]} {pos[2]} {line}")["blocks"]
        seen.update(got)
        return got

    def wait(done, ticks: int = 600) -> None:
        if not done(seen):
            def both(ch: dict) -> bool:
                seen.update(ch)
                return done(seen)
            until(a, both, ticks=ticks)

    # Kelp in three blocks of water over the bedrock: two of its body, and its head in the last water.
    kelp, kelp_plant, water = B["kKelp"], B["kKelpPlant"], B["kWater"]
    for y in (-63, -62, -61):
        put((4, y, 4), "water")
    put((4, -63, 4), "kelp")
    wait(lambda ch: ch.get((4, -61, 4)) in range(kelp, kelp + 26) and ch.get((4, -62, 4)) == kelp_plant)
    assert seen[(4, -63, 4)] == kelp_plant, seen
    # Magma in the place of its foot, which holds no kelp: the rest breaks from the bottom up, and is water.
    put((4, -63, 4), "magma_block")
    wait(lambda ch: ch.get((4, -61, 4)) == water and ch.get((4, -62, 4)) == water, ticks=20)
    run_command(a, "kill @e[type=item]")
    # Twisting vines up from the ground, weeping vines down from a stone.
    twisting, weeping = B["kTwistingVines"], B["kWeepingVines"]
    put((6, -60, 4), "twisting_vines")
    wait(lambda ch: ch.get((6, -58, 4), AIR) != AIR)
    assert seen[(6, -60, 4)] == B["kTwistingVinesPlant"] and seen[(6, -59, 4)] == B["kTwistingVinesPlant"], seen
    put((8, -54, 4), "stone")
    put((8, -55, 4), "weeping_vines")
    wait(lambda ch: ch.get((8, -57, 4), AIR) != AIR)
    assert seen[(8, -55, 4)] == B["kWeepingVinesPlant"], seen
    # A body cut off below is a head again. (In a game that stands: it would grow on at once.)
    run_command(a, "tick freeze")
    put((8, -56, 4), "air")
    assert seen[(8, -55, 4)] in range(weeping, weeping + 26), seen
    seen.update(run_command(a, "tick unfreeze")["blocks"])
    # Bamboo: its item sets the shoot, which is a stalk once one stands on it.
    give(a, 36, I["kBamboo"], 8)
    click(a, (10, -61, 6), 1, seq=1)
    seen.update(collect(a))
    assert seen.get((10, -60, 6)) in (B["kBambooSapling"], *range(B["kBamboo"], B["kBamboo"] + 12)), seen
    wait(lambda ch: ch.get((10, -57, 6), AIR) != AIR)
    assert seen[(10, -60, 6)] in range(B["kBamboo"], B["kBamboo"] + 12), seen
    # A chorus flower on end stone: its plant where it stood, and a flower further up.
    flower, plant = B["kChorusFlower"], B["kChorusPlant"]
    put((6, -61, 10), "end_stone")
    put((6, -60, 10), "chorus_flower")
    wait(lambda ch: ch.get((6, -60, 10)) in range(plant - 63, plant + 1) and
         any(state in range(flower, flower + 6) for pos, state in ch.items() if pos != (6, -60, 10)))
    # The end stone goes: the plant breaks, a tick on.
    put((6, -61, 10), "glass")
    wait(lambda ch: ch.get((6, -60, 10)) == AIR, ticks=10)


@test(random_tick_speed=4096, simulation_distance=2)
def bushes_cocoa_and_vines(srv: Server):
    """A berry bush grows four stages and gives its berries to a hand; cocoa hangs on a jungle log, grows three
    stages and goes with the log; a vine hangs on a face that holds it and goes with it; a mushroom wants the
    dark, or podzol; glow berries are picked off cave vines."""
    a = srv.client()
    join(a, "Alice", view=2)
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    B = mc.BLOCK
    seen: dict = {}

    def put(pos: tuple, line: str) -> dict:
        got = run_command(a, f"setblock {pos[0]} {pos[1]} {pos[2]} {line}")["blocks"]
        seen.update(got)
        return got

    def wait(done, ticks: int = 600) -> None:
        if not done(seen):
            def both(ch: dict) -> bool:
                seen.update(ch)
                return done(seen)
            until(a, both, ticks=ticks)

    bush = B["kSweetBerryBush"]
    put((8, -60, 6), "sweet_berry_bush")
    wait(lambda ch: ch.get((8, -60, 6)) == bush + 3)
    run_command(a, "tick freeze")                    # (so that what a hand leaves does not grow back before it is looked at)
    click(a, (8, -60, 6), 1, seq=1)                  # an empty hand
    assert collect(a).get((8, -60, 6)) == bush + 1
    click(a, (8, -60, 6), 1, seq=2)
    assert collect(a).get((8, -60, 6)) == bush + 1, "at its second stage a bush has nothing to give"
    # Cocoa on the west side of a jungle log, turned to it; on stone: nothing.
    cocoa = B["kCocoa"]
    put((8, -60, 8), "jungle_log")
    put((8, -60, 10), "stone")
    give(a, 36, I["kCocoaBeans"], 8)
    click(a, (8, -60, 10), 4, seq=3, cursor=(0.0, 0.5, 0.5))
    assert collect(a).get((7, -60, 10)) == AIR
    click(a, (8, -60, 8), 4, seq=4, cursor=(0.0, 0.5, 0.5))
    assert collect(a).get((7, -60, 8)) == cocoa + 3          # (facing: north, south, west, east)
    # A vine on the east side of the stone; a second face onto it from a stone north of it.
    vine = B["kVine"]                                 # (no face at all: east, north, south, up, west - each true, false)
    give(a, 37, I["kVine"], 8)
    a.send("set_carried_item", struct.pack(">h", 1))
    click(a, (8, -60, 10), 5, seq=5, cursor=(1.0, 0.5, 0.5))
    assert collect(a).get((9, -60, 10)) == vine - 1          # west
    # A mushroom in daylight on grass: nothing. On podzol: it stands.
    give(a, 38, I["kBrownMushroom"], 8)
    a.send("set_carried_item", struct.pack(">h", 2))
    click(a, (6, -61, 8), 1, seq=6)
    assert collect(a).get((6, -60, 8)) == AIR
    put((6, -61, 6), "podzol")
    click(a, (6, -61, 6), 1, seq=7)
    assert collect(a).get((6, -60, 6)) == B["kBrownMushroom"]
    # Glow berries on a cave vine under a stone: picked by a hand, and put back by bone meal.
    vines = B["kCaveVines"]                          # (age 0, no berries; with berries: one less)
    put((10, -57, 8), "stone")
    put((10, -58, 8), "cave_vines[berries=true]")
    give(a, 39, I["kBoneMeal"], 8)
    a.send("set_carried_item", struct.pack(">h", 4))         # an empty hand
    click(a, (10, -58, 8), 0, seq=8, cursor=(0.5, 0.0, 0.5))
    assert collect(a).get((10, -58, 8)) == vines
    a.send("set_carried_item", struct.pack(">h", 3))
    click(a, (10, -58, 8), 0, seq=9, cursor=(0.5, 0.0, 0.5))
    assert collect(a).get((10, -58, 8)) == vines - 1
    # ...and bone meal on the bush: a stage.
    click(a, (8, -60, 6), 1, seq=10)
    assert collect(a).get((8, -60, 6)) == bush + 2
    seen.update(run_command(a, "tick unfreeze")["blocks"])
    # Cocoa grows three stages; the log gone, it goes. The stone gone, the vine goes.
    wait(lambda ch: ch.get((7, -60, 8)) == cocoa + 3 + 8)
    assert put((8, -60, 8), "air").get((7, -60, 8)) == AIR
    assert put((8, -60, 10), "air").get((9, -60, 10)) == AIR


@test(random_tick_speed=4096, simulation_distance=2)
def a_stem_bears_its_fruit(srv: Server):
    """A pumpkin's stem grows on farmland, puts a pumpkin beside it and is the attached stem that
    points to it; the pumpkin gone, it is a grown stem again."""
    a = srv.client()
    join(a, "Alice", view=2)
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    B = mc.BLOCK
    stem, attached, pumpkin = B["kPumpkinStem"], B["kAttachedPumpkinStem"], B["kPumpkin"]

    def put(pos: tuple, line: str) -> dict:
        return run_command(a, f"setblock {pos[0]} {pos[1]} {pos[2]} {line}")["blocks"]

    put((5, -61, 6), "water")
    put((8, -61, 6), "farmland")
    give(a, 36, I["kPumpkinSeeds"], 4)
    click(a, (8, -61, 6), 1, seq=1)
    sides = {(8, -60, 5): 0, (8, -60, 7): 1, (7, -60, 6): 2, (9, -60, 6): 3}     # `facing`: north, south, west, east
    seen = until(a, lambda ch: any(ch.get(side) == pumpkin for side in sides), ticks=2000)
    fruit = [side for side in sides if seen.get(side) == pumpkin]
    assert len(fruit) == 1, seen
    assert seen[(8, -60, 6)] == attached + sides[fruit[0]], seen
    under = (fruit[0][0], -61, fruit[0][2])                  # (the grass under a pumpkin dies: a random tick)
    if seen.get(under) != B["kDirt"]:
        until(a, lambda ch: ch.get(under) == B["kDirt"])
    assert collect(a, ticks=20) == {}, "a stem with its fruit has nothing left to do"
    # The fruit goes (in a game that stands, so that no other comes at once): a grown stem.
    run_command(a, "tick freeze")
    assert put(fruit[0], "air").get((8, -60, 6)) == stem + 7
    # A stem on grass does not stay (the game stands still: it would grow there).
    assert put((3, -60, 12), "pumpkin_stem").get((3, -60, 12)) in (None, stem)   # (a command sets what it is told to)
    assert put((3, -60, 13), "stone").get((3, -60, 12)) == AIR                   # ...until a block beside it changes
    run_command(a, "tick unfreeze")


@test()
def golems_are_built(srv: Server):
    """A carved pumpkin on two blocks of snow is a snow golem, a jack o'lantern on a T of iron an iron
    golem: the blocks are gone, each seen to break, and the golem stands where the lowest was."""
    a = srv.client()
    join(a, "Alice", view=2)
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")

    def put(pos: tuple, line: str) -> dict:
        return run_command(a, f"setblock {pos[0]} {pos[1]} {pos[2]} {line}")["blocks"]

    def golems(kind: str) -> list:
        return [e for e in a.entities.values() if e.type == mc.ENTITY_TYPE[kind]]

    # Snow: the pumpkin by a hand.
    put((8, -60, 6), "snow_block")
    put((8, -59, 6), "snow_block")
    give(a, 36, I["kCarvedPumpkin"], 4)
    events = len(a.level_events)
    click(a, (8, -59, 6), 1, seq=1)
    changes = collect(a)
    assert all(changes.get((8, y, 6)) == AIR for y in (-60, -59, -58)), changes
    broke = sorted(e[1] for e in a.level_events[events:] if e[0] == 2001)
    assert broke == [(8, -60, 6), (8, -59, 6), (8, -58, 6)], a.level_events[events:]
    (golem,) = golems("kSnowGolem")
    assert golem.pos == (8.5, -59.95, 6.5), golem.pos
    # A pumpkin alone, and one on a single block of snow: nothing.
    put((12, -60, 6), "snow_block")
    assert put((12, -59, 6), "carved_pumpkin").get((12, -60, 6)) is None
    assert len(golems("kSnowGolem")) == 1
    # Iron: a T, and the lantern set by a command. Nothing but air may be beside the head and the foot.
    for x, y in ((8, -60), (7, -59), (8, -59), (9, -59)):
        put((x, y, 10), "iron_block")
    put((7, -58, 10), "stone")
    assert put((8, -58, 10), "jack_o_lantern").get((8, -59, 10)) is None and not golems("kIronGolem")
    put((8, -58, 10), "air")
    put((7, -58, 10), "air")
    changes = put((8, -58, 10), "jack_o_lantern")
    assert all(changes.get(p) == AIR for p in ((8, -60, 10), (7, -59, 10), (8, -59, 10), (9, -59, 10), (8, -58, 10))), changes
    (golem,) = golems("kIronGolem")
    assert golem.pos == (8.5, -59.95, 10.5), golem.pos
    # Copper, of any age and waxed or not: a copper golem, where the pumpkin was.
    put((12, -60, 10), "waxed_weathered_copper")
    changes = put((12, -59, 10), "carved_pumpkin")
    assert changes.get((12, -60, 10)) == AIR and changes.get((12, -59, 10)) == AIR, changes
    (golem,) = golems("kCopperGolem")
    assert golem.pos == (12.5, -58.95, 10.5), golem.pos
    # Lying down: the pattern may be turned any way.
    put((4, -60, 12), "snow_block")
    put((5, -60, 12), "snow_block")
    changes = put((6, -60, 12), "carved_pumpkin")
    assert all(changes.get((x, -60, 12)) == AIR for x in (4, 5, 6)), changes
    assert len(golems("kSnowGolem")) == 2


@test()
def a_hoe_tills(srv: Server):
    """A hoe on grass with air on it makes farmland, on coarse dirt dirt, and takes the roots out of rooted
    dirt - out of the face it is used on; it does nothing under a block, to a bottom face, or to stone."""
    a = srv.client()
    join(a, "Alice", view=2)
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    B = mc.BLOCK

    def put(pos: tuple, line: str) -> dict:
        return run_command(a, f"setblock {pos[0]} {pos[1]} {pos[2]} {line}")["blocks"]

    def till(pos: tuple, face: int = 1) -> dict:
        till.seq += 1
        click(a, pos, face, seq=till.seq)
        return collect(a)
    till.seq = 0

    give(a, 36, I["kIronHoe"], 1)
    sounds = len(a.sounds)
    assert till((8, -61, 6)).get((8, -61, 6)) == B["kFarmland"]
    assert not a.sounds[sounds:], "the one who tills hears it by itself"
    assert till((8, -61, 6)).get((8, -61, 6), B["kFarmland"]) == B["kFarmland"]      # farmland is tilled no further
    put((10, -60, 6), "stone")
    assert till((10, -61, 6), face=4).get((10, -61, 6), B["kGrassBlock"]) == B["kGrassBlock"]   # no air on it
    assert till((10, -60, 6)).get((10, -60, 6), B["kStone"]) == B["kStone"]
    put((12, -61, 6), "coarse_dirt")
    assert till((12, -61, 6), face=0).get((12, -61, 6), B["kCoarseDirt"]) == B["kCoarseDirt"]   # not by its bottom
    assert till((12, -61, 6)).get((12, -61, 6)) == B["kDirt"]
    # Rooted dirt, whatever is on it: dirt, and hanging roots out of the face.
    put((14, -60, 6), "rooted_dirt")
    put((14, -59, 6), "stone")
    assert till((14, -60, 6), face=4).get((14, -60, 6)) == B["kDirt"]
    (roots,) = [e for e in a.entities.values() if e.type == mc.ENTITY_TYPE["kItem"]]
    x, y, z = roots.spawned[0]
    assert x == 14 - 0.125 and -60.0 + 0.125 <= y <= -60.0 + 0.625 and 6.25 <= z <= 6.75, roots.spawned


@test()
def bone_meal_grows_crops(srv: Server):
    """Bone meal on a crop: two to five stages older at a time, seen and heard to (level event 1505), up to
    its last age and no further; a beetroot by a third of that, the torchflower's crop by one; a stem
    too; nothing on stone. (No random ticks here: what grows, grows by the bone meal.)"""
    a = srv.client()
    join(a, "Alice", view=2)
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    B = mc.BLOCK

    def put(pos: tuple, line: str) -> dict:
        return run_command(a, f"setblock {pos[0]} {pos[1]} {pos[2]} {line}")["blocks"]

    def meal(pos: tuple) -> tuple:
        """One click with bone meal: (the state the block is told to be, was level event 1505 seen there)."""
        meal.seq += 1
        events = len(a.level_events)
        click(a, pos, 1, seq=meal.seq)
        changed = collect(a)
        return changed.get(pos), any(e[0] == 1505 and e[1] == pos and e[2] == 15 for e in a.level_events[events:])
    meal.seq = 0

    give(a, 36, I["kBoneMeal"], 64)
    for x, (crop, first, top, steps) in enumerate((("wheat", B["kWheat"], 7, range(2, 6)), ("beetroots", B["kBeetroots"], 3, (0, 1)),
                                                   ("torchflower_crop", B["kTorchflowerCrop"], 2, (1,)),
                                                   ("pumpkin_stem", B["kPumpkinStem"], 7, range(2, 6)))):
        pos = (4 + 2 * x, -60, 6)
        put((pos[0], -61, 6), "farmland")
        put(pos, crop)
        age, clicks = 0, 0
        while age < top:
            state, seen = meal(pos)
            clicks += 1
            assert seen and clicks < 40, (crop, age, clicks)
            if crop == "torchflower_crop" and age == 1:
                assert state == B["kTorchflower"]
                break
            if state is None or state == first + age:      # (a beetroot: a third of two is nothing - and it is used up all the same)
                assert 0 in steps, (crop, age)
                continue
            if crop == "pumpkin_stem" and state not in range(first, first + 8):
                break                                      # (grown, it bore its fruit in the same click: the attached stem)
            assert state - first - age in steps or state - first == top, (crop, age, state - first)
            age = state - first
        if crop != "pumpkin_stem":
            assert not meal(pos)[1], f"grown {crop} takes no more"
    assert not meal((8, -59, 10))[1]                      # air: nothing, and nothing used


@test()
def leaves_know_their_log(srv: Server):
    """Leaves count how far the nearest log is, a tick after a block beside them changed, each from the one
    before; leaves a hand places stay as they are placed, and know at once. (No random ticks: nothing goes.)"""
    a = srv.client()
    join(a, "Alice", view=2)
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    first = mc.BLOCK["kOakLeaves"] - 27        # distance 1..7 (x 4), persistent true / false (x 2), waterlogged true / false
    grown = lambda distance: first + (distance - 1) * 4 + 3
    placed = lambda distance: first + (distance - 1) * 4 + 1
    seen: dict = {}

    def put(pos: tuple, line: str) -> None:
        seen.update(run_command(a, f"setblock {pos[0]} {pos[1]} {pos[2]} {line}")["blocks"])

    def wait(done) -> None:
        if not done(seen):
            def both(ch: dict) -> bool:
                seen.update(ch)
                return done(seen)
            until(a, both, ticks=60)

    put((6, -60, 8), "oak_log")
    for x in (9, 8, 7):                        # from the far end: each is seven away until the row reaches the log
        put((x, -60, 8), "oak_leaves")
    wait(lambda ch: [ch.get((x, -60, 8)) for x in (7, 8, 9)] == [grown(1), grown(2), grown(3)])
    give(a, 36, I["kOakLeaves"], 8)
    click(a, (9, -60, 8), 5, seq=1, cursor=(1.0, 0.5, 0.5))
    seen.update(collect(a))
    assert seen.get((10, -60, 8)) == placed(4), seen.get((10, -60, 8))
    # The log gone, they are all seven away - the ones that grew and the one that was placed.
    put((6, -60, 8), "air")
    wait(lambda ch: [ch.get((x, -60, 8)) for x in (7, 8, 9, 10)] == [grown(7), grown(7), grown(7), placed(7)])


@test(random_tick_speed=4096, simulation_distance=2)
def leaves_without_a_log_go(srv: Server):
    """Leaves seven from a log go by a random tick; the ones beside a log stay, and so do the ones a hand placed."""
    a = srv.client()
    join(a, "Alice", view=2)
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    first = mc.BLOCK["kOakLeaves"] - 27
    seen: dict = {}

    def put(pos: tuple, line: str) -> None:
        seen.update(run_command(a, f"setblock {pos[0]} {pos[1]} {pos[2]} {line}")["blocks"])

    put((6, -60, 8), "oak_log")
    put((7, -60, 8), "oak_leaves")
    put((6, -60, 12), "oak_leaves")                          # nothing near it
    put((8, -60, 12), "oak_leaves[persistent=true]")

    def gone(ch: dict) -> bool:
        seen.update(ch)
        return seen.get((6, -60, 12)) == AIR
    until(a, gone, ticks=2000)
    assert seen.get((7, -60, 8)) == first + 3, seen.get((7, -60, 8))
    assert seen.get((8, -60, 12)) == mc.BLOCK["kOakLeaves"] - 2, seen.get((8, -60, 12))


@test()
def bone_meal_grows_a_tree(srv: Server):
    """Bone meal on a sapling: a stage older nearly every other time, which nobody is told, and at its second
    stage the tree - a trunk where the sapling stood, leaves on it. A dark oak alone takes none; four in a
    square grow into one tree. (No random ticks: what grows, grows by the bone meal.)"""
    a = srv.client()
    join(a, "Alice", view=2)
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    B = mc.BLOCK

    def put(pos: tuple, line: str) -> dict:
        return run_command(a, f"setblock {pos[0]} {pos[1]} {pos[2]} {line}")["blocks"]

    def meal(pos: tuple) -> tuple:
        meal.seq += 1
        events = len(a.level_events)
        click(a, pos, 1, seq=meal.seq)
        return collect(a), any(e[0] == 1505 and e[1] == pos and e[2] == 15 for e in a.level_events[events:])
    meal.seq = 0

    def grow(pos: tuple) -> dict:
        seen: dict = {}
        for clicks in range(60):
            changed, heard = meal(pos)
            seen.update(changed)
            if pos in seen and seen[pos] not in (B["kOakSapling"], B["kOakSapling"] + 1, B["kDarkOakSapling"], B["kDarkOakSapling"] + 1):
                return seen
            assert heard, "a sapling takes bone meal whether it helps or not"
        raise AssertionError("sixty bone meals and no tree")

    give(a, 36, I["kBoneMeal"], 64)
    oak = (8, -60, 8)
    assert put(oak, "oak_sapling").get(oak) == B["kOakSapling"]
    tree = grow(oak)
    assert tree[oak] == B["kOakLog"], tree[oak]
    # The leaves at a new tree's edge look at their neighbours again a tick later (LeavesBlock.updateShape, tick),
    # and what one of them makes of itself its neighbours hear a tick after that. A big oak - one sapling in ten -
    # is some ticks coming to rest, and a leaf of it may count seven from a log for a tick on the way: TreeFeature's
    # updateLeaves leaves some further from a log than they are, and the one beside such a leaf believes it.
    for _ in range(100):
        more = collect(a, ticks=2)
        if not more:
            break
        tree.update(more)
    else:
        raise AssertionError("the leaves of a new tree never came to rest")
    leaves = range(B["kOakLeaves"] - 27, B["kOakLeaves"] + 1)
    crown = [state for state in tree.values() if state in leaves]
    assert len(crown) > 20 and all((state - leaves[0]) % 4 == 3 for state in crown), len(crown)   # grown, dry
    far = sorted(pos for pos, state in tree.items() if state in leaves and (state - leaves[0]) // 4 >= 6)
    assert not far, f"every leaf of a new tree is near its log: {far} are not"
    assert tree.get((8, -59, 8)) == B["kOakLog"]
    assert tree.get((8, -61, 8)) == B["kDirt"], "the grass under a trunk is dirt"
    # A sapling the ground goes from under is gone.
    lone = (4, -60, 12)
    put(lone, "birch_sapling")
    assert put((4, -61, 12), "stone").get(lone) == AIR
    # One dark oak: no target. Four: one tree, a trunk of four.
    give(a, 36, I["kBoneMeal"], 64)
    dark = [(12, -60, 11), (13, -60, 11), (12, -60, 12), (13, -60, 12)]
    put(dark[3], "dark_oak_sapling")
    for _ in range(8):
        changed, heard = meal(dark[3])
        assert not heard and changed.get(dark[3], B["kDarkOakSapling"]) == B["kDarkOakSapling"]
    for pos in dark[:3]:
        put(pos, "dark_oak_sapling")
    tree = grow(dark[3])
    assert [tree.get(pos) for pos in dark] == [B["kDarkOakLog"]] * 4, [tree.get(pos) for pos in dark]


@test(random_tick_speed=4096, simulation_distance=2)
def a_sapling_grows_by_itself(srv: Server):
    """A sapling in the light grows into its tree by random ticks alone; the leaves of the tree stay."""
    a = srv.client()
    join(a, "Alice", view=2)
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    B = mc.BLOCK
    pos = (8, -60, 8)
    seen = dict(run_command(a, f"setblock {pos[0]} {pos[1]} {pos[2]} birch_sapling")["blocks"])

    def grown(ch: dict) -> bool:
        seen.update(ch)
        return seen.get(pos) == B["kBirchLog"]
    until(a, grown, ticks=2000)
    leaves = range(B["kBirchLeaves"] - 27, B["kBirchLeaves"] + 1)
    seen.update(collect(a, ticks=200))
    assert sum(1 for state in seen.values() if state in leaves) > 20, "the leaves of a tree do not go"


@test()
def a_propagule_hangs_and_stands(srv: Server):
    """Bone meal on mangrove leaves over air: a propagule hangs under them, and is an age older with each
    bone meal until it is grown; the leaves gone, it goes. One a hand plants stands, grown, on mud - and
    grows into a mangrove."""
    a = srv.client()
    join(a, "Alice", view=2)
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    B = mc.BLOCK
    first = B["kMangrovePropagule"] - 5        # age 0..4 (x 8), hanging true / false (x 4), stage 0 / 1 (x 2), waterlogged

    def put(pos: tuple, line: str) -> dict:
        return run_command(a, f"setblock {pos[0]} {pos[1]} {pos[2]} {line}")["blocks"]

    def meal(pos: tuple, face: int = 1) -> tuple:
        meal.seq += 1
        events = len(a.level_events)
        click(a, pos, face, seq=meal.seq)
        return collect(a), any(e[0] == 1505 and e[1] == pos and e[2] == 15 for e in a.level_events[events:])
    meal.seq = 0

    give(a, 36, I["kBoneMeal"], 64)
    leaves, under = (8, -57, 8), (8, -58, 8)
    put(leaves, "mangrove_leaves[persistent=true]")
    changed, heard = meal(leaves)
    assert heard and changed.get(under) == first + 1, changed
    for age in range(1, 5):
        changed, heard = meal(under, face=2)
        assert heard and changed.get(under) == first + age * 8 + 1, (age, changed)
    changed, heard = meal(under, face=2)
    assert not heard and changed.get(under, first + 33) == first + 33, "a grown propagule that hangs takes no more"
    assert not meal(leaves)[1], "nor do leaves with one under them"
    assert put(leaves, "air").get(under) == AIR
    # Planted: the last age, standing. On stone: not at all.
    give(a, 37, I["kMangrovePropagule"], 8)
    a.send("set_carried_item", struct.pack(">h", 1))
    put((12, -61, 8), "stone")
    click(a, (12, -61, 8), 1, seq=100)
    assert collect(a).get((12, -60, 8)) == AIR
    put((14, -61, 8), "mud")
    click(a, (14, -61, 8), 1, seq=101)
    planted = (14, -60, 8)
    assert collect(a).get(planted) == first + 4 * 8 + 4 + 1
    a.send("set_carried_item", struct.pack(">h", 0))
    seen: dict = {}
    for _ in range(60):
        changed, heard = meal(planted)
        seen.update(changed)
        if seen.get(planted) not in (None, first + 37, first + 39):
            break
        assert heard
    roots = (B["kMangroveRoots"] - 1, B["kMangroveRoots"], B["kMangroveLog"], B["kMuddyMangroveRoots"], AIR)
    assert seen.get(planted) in roots, seen.get(planted)
    assert B["kMangroveLog"] in seen.values()


@test()
def bone_meal_on_what_else_takes_it(srv: Server):
    """Bone meal on the blocks with a way of their own: roots under rooted dirt, short grass into tall, petals up
    to four, netherrack into the nylium beside it, moss spreading, grass and flowers on grass - and the big ones:
    a mushroom, a fungus on its nylium, an azalea. (No random ticks.)"""
    a = srv.client()
    join(a, "Alice", view=2)
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    B = mc.BLOCK

    def put(pos: tuple, line: str) -> dict:
        return run_command(a, f"setblock {pos[0]} {pos[1]} {pos[2]} {line}")["blocks"]

    def meal(pos: tuple, face: int = 1) -> tuple:
        meal.seq += 1
        events = len(a.level_events)
        click(a, pos, face, seq=meal.seq, cursor=(0.5, 1.0, 0.5) if face == 1 else (0.5, 0.5, 0.0))
        return collect(a), any(e[0] == 1505 and e[1] == pos and e[2] == 15 for e in a.level_events[events:])
    meal.seq = 0

    def until_grown(pos: tuple, sprout: int) -> dict:
        seen: dict = {}
        for _ in range(60):
            changed, heard = meal(pos, face=2)
            seen.update(changed)
            if seen.get(pos, sprout) != sprout:
                return seen
            assert heard
        raise AssertionError("sixty bone meals and nothing grew")

    give(a, 36, I["kBoneMeal"], 64)
    put((8, -58, 6), "rooted_dirt")
    changed, heard = meal((8, -58, 6), face=2)
    assert heard and changed.get((8, -59, 6)) == B["kHangingRoots"]
    assert not meal((8, -58, 6), face=2)[1], "roots hang there already"
    assert put((8, -58, 6), "air").get((8, -59, 6)) == AIR
    put((10, -60, 6), "short_grass")
    changed, heard = meal((10, -60, 6))
    assert heard and (changed.get((10, -60, 6)), changed.get((10, -59, 6))) == (B["kTallGrass"], B["kTallGrass"] - 1), changed
    put((6, -60, 6), "pink_petals")
    for amount in (1, 2, 3):
        assert meal((6, -60, 6))[0].get((6, -60, 6)) == B["kPinkPetals"] + amount
    changed, heard = meal((6, -60, 6))
    assert heard and changed.get((6, -60, 6), B["kPinkPetals"] + 3) == B["kPinkPetals"] + 3, "full: one is dropped"
    put((5, -61, 10), "crimson_nylium")
    put((6, -61, 10), "netherrack")
    assert meal((6, -61, 10))[0].get((6, -61, 10)) == B["kCrimsonNylium"]
    # The big ones: something else stands where the sprout stood. (The azalea first: its tree wants room.)
    give(a, 36, I["kBoneMeal"], 64)
    put((8, -60, 12), "azalea")
    grown = until_grown((8, -60, 12), B["kAzalea"])
    assert grown.get((8, -61, 12)) == B["kRootedDirt"] and grown.get((8, -60, 12)) == B["kOakLog"], grown.get((8, -60, 12))
    give(a, 36, I["kBoneMeal"], 64)
    put((5, -60, 10), "crimson_fungus")
    assert B["kCrimsonStem"] in until_grown((5, -60, 10), B["kCrimsonFungus"]).values()
    put((11, -61, 10), "podzol")
    put((11, -60, 10), "red_mushroom")
    grown = until_grown((11, -60, 10), B["kRedMushroom"])
    assert grown[(11, -60, 10)] not in (AIR, B["kRedMushroom"]) and len(grown) > 12, grown     # a stem, and a cap over it
    # Moss in stone, and grass: what is around changes.
    run_command(a, "fill 4 -61 2 8 -61 4 stone")
    put((6, -61, 3), "moss_block")
    changed, heard = meal((6, -61, 3))
    assert heard and changed.get((5, -61, 3)) == B["kMossBlock"] and changed.get((7, -61, 3)) == B["kMossBlock"], changed
    changed, heard = meal((12, -61, 4))
    assert heard and sum(1 for s in changed.values() if s == B["kShortGrass"]) > 5, changed
    assert not meal((12, -61, 4))[1], "grass stands on it now"


@test()
def a_flower_pot_takes_a_plant(srv: Server):
    """A plant's item goes into an empty pot and nothing into a full one; an empty hand takes it out again; a pick
    of a potted plant is the plant. Roots hang under a block and go with it."""
    a = srv.client()
    join(a, "Alice", view=2)
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    B = mc.BLOCK
    for slot, (item, count) in enumerate((("kFlowerPot", 1), ("kPoppy", 2), ("kStone", 1), ("kHangingRoots", 1))):
        give(a, 36 + slot, I[item], count)
    settle(a)
    change_mode(a, "gamemode survival")
    pot = (9, -60, 8)
    click(a, (9, -61, 8), 1, seq=1)
    assert collect(a).get(pot) == B["kFlowerPot"]
    hold(a, 1)
    click(a, pot, 1, seq=2)
    assert collect(a).get(pot) == B["kPottedPoppy"]
    assert server_menu(a)[37] == plain("kPoppy", 1), "one poppy went into the pot"
    click(a, pot, 1, seq=3)
    collect(a)
    assert server_menu(a)[37] == plain("kPoppy", 1), "a full pot takes no more"
    hold(a, 2)
    click(a, pot, 1, seq=4)
    assert collect(a).get((9, -59, 8), AIR) == AIR, "a stone is no plant, and is not set on the pot either"
    hold(a, 0)                                           # (empty: the pot was placed)
    click(a, pot, 1, seq=5)
    assert collect(a).get(pot) == B["kFlowerPot"]
    assert server_menu(a)[37] == plain("kPoppy", 2), "the poppy is back with the other"
    # Roots under a stone.
    run_command(a, "setblock 7 -58 8 stone")
    hold(a, 3)
    click(a, (7, -58, 8), 0, seq=6, cursor=(0.5, 0.0, 0.5))
    assert collect(a).get((7, -59, 8)) == B["kHangingRoots"]
    assert run_command(a, "setblock 7 -58 8 air")["blocks"].get((7, -59, 8)) == AIR


@test()
def a_pumpkin_is_carved(srv: Server):
    """Shears on a pumpkin: a carved one, its eyes on the face that was clicked - or, of its top, towards
    its carver - and the seeds fall out of that face; on two blocks of snow it is a golem at once."""
    a = srv.client()
    join(a, "Alice", view=2)
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    carved = mc.BLOCK["kCarvedPumpkin"]                  # (its default state faces north: the first of north, south, west, east)

    def put(pos: tuple, line: str) -> dict:
        return run_command(a, f"setblock {pos[0]} {pos[1]} {pos[2]} {line}")["blocks"]

    def seeds() -> list:
        return [e for e in a.entities.values() if e.type == mc.ENTITY_TYPE["kItem"]]

    put((8, -60, 6), "pumpkin")
    click(a, (8, -60, 6), 4, seq=1, cursor=(0.0, 0.5, 0.5))     # a bare hand: nothing
    assert collect(a).get((8, -60, 6)) in (None, mc.BLOCK["kPumpkin"]) and not seeds()
    give(a, 36, I["kShears"], 1)
    sounds = len(a.sounds)
    click(a, (8, -60, 6), 4, seq=2, cursor=(0.0, 0.5, 0.5))     # its west face
    assert collect(a).get((8, -60, 6)) == carved + 2
    (drop,) = seeds()
    assert drop.spawned[0] == (8.5 - 0.65, -60 + 0.1, 6.5), drop.spawned
    assert any(x[0] == mc.SOUND["kBlockPumpkinCarve"] for x in a.sounds[sounds:]), a.sounds[sounds:]
    click(a, (8, -60, 6), 4, seq=3, cursor=(0.0, 0.5, 0.5))     # a carved pumpkin is carved no further
    collect(a)
    assert len(seeds()) == 1
    # On snow: carved, and so a golem.
    put((8, -60, 10), "snow_block")
    put((8, -59, 10), "snow_block")
    put((8, -58, 10), "pumpkin")
    click(a, (8, -58, 10), 2, seq=4, cursor=(0.5, 0.5, 0.0))
    changes = collect(a)
    assert all(changes.get((8, y, 10)) == AIR for y in (-60, -59, -58)), changes
    assert [e for e in a.entities.values() if e.type == mc.ENTITY_TYPE["kSnowGolem"]]


@test(random_tick_speed=4096, simulation_distance=2)
def random_ticks(srv: Server):
    """Random ticks, a great many of them a tick so that nobody has to wait: grass takes bare
    dirt and dies under stone, copper weathers, amethyst buds."""
    a = srv.client()
    join(a, "Alice", view=2)
    a.send("player_loaded")
    settle(a)
    grass, dirt, stone = mc.BLOCK["kGrassBlock"], mc.BLOCK["kDirt"], mc.BLOCK["kStone"]
    settle(a, ticks=10)
    assert collect(a) == {}                              # a world of grass with nowhere to go: nothing happens
    # A hole in the grass: the dirt at its bottom is taken from all sides.
    dig(a, (8, -61, 12), seq=1)
    changes = until(a, lambda ch: ch.get((8, -62, 12)) == grass)
    assert changes == {(8, -61, 12): AIR, (8, -62, 12): grass}, changes
    # A stone on grass: dirt, under it.
    give(a, 36, I["kStone"], 4)
    give(a, 37, I["kDirt"], 4)
    give(a, 38, I["kCopperBlock"], 4)
    give(a, 39, I["kBuddingAmethyst"], 4)
    click(a, (10, -61, 12), 1, seq=2)
    changes = until(a, lambda ch: ch.get((10, -61, 12)) == dirt)
    assert shows(changes, {(10, -60, 12): stone, (10, -61, 12): dirt})
    # Dirt on grass: the grass under it dies, and the dirt on top is grass before long.
    a.send("set_carried_item", struct.pack(">h", 1))
    click(a, (6, -61, 12), 1, seq=3)
    until(a, lambda ch: ch.get((6, -61, 12)) == dirt and ch.get((6, -60, 12)) == grass)
    settle(a, ticks=10)
    assert collect(a) == {}                              # and then it is quiet again
    # Copper, by itself: stage by stage to the last. (Two random ticks may fall on it in one game
    # tick at this speed, so not every stage need be seen - but what is seen comes in order.)
    a.send("set_carried_item", struct.pack(">h", 2))
    click(a, (8, -61, 6), 1, seq=4)
    stages = [mc.BLOCK[k] for k in ("kCopperBlock", "kExposedCopper", "kWeatheredCopper", "kOxidizedCopper")]
    seen = []

    def weathered(ch: dict) -> bool:
        state = ch.get((8, -60, 6))
        if state is not None and state not in seen[-1:]:
            seen.append(state)
        return state == stages[-1]

    until(a, weathered, ticks=1200)
    assert seen == [s for s in stages if s in seen] and len(seen) >= 3, seen
    # Budding amethyst: small buds on its free sides, each facing away from it, and growing.
    a.send("set_carried_item", struct.pack(">h", 3))
    click(a, (11, -61, 6), 1, seq=5)
    # A state of the family: its block's first, + 2 x facing (north, east, south, west, up, down), + 1 when dry.
    facing = {(11, -60, 5): 0, (12, -60, 6): 1, (11, -60, 7): 2, (10, -60, 6): 3, (11, -59, 6): 4}
    buds = until(a, lambda ch: all(pos in ch for pos in facing), ticks=600)
    for pos, index in facing.items():
        kind = next(k for k in ("kSmallAmethystBud", "kMediumAmethystBud", "kLargeAmethystBud", "kAmethystCluster")
                    if 0 <= buds[pos] - (mc.BLOCK[k] - 9) < 12)
        # facing away from the block it grows on, and dry
        assert buds[pos] - (mc.BLOCK[kind] - 9) == index * 2 + 1, (pos, buds[pos], kind)


# ----------------------------------------------------------------------------- blocks whose state is their shape

# States of a family, counted from the block's default (mc.BLOCK) by the layout blocks.json gives
# its properties: in the report's order, the last one running fastest, `true` before `false`.
FACING4 = ("north", "south", "west", "east")
STAIR_SHAPES = ("straight", "inner_left", "inner_right", "outer_left", "outer_right")


def stairs(block: str, facing: str, half: str = "bottom", shape: str = "straight", wet: bool = False) -> int:
    """facing x half (top, bottom) x shape x waterlogged; the default is north, bottom, straight, dry."""
    return (mc.BLOCK[block] - 11 + FACING4.index(facing) * 20 + ("top", "bottom").index(half) * 10 +
            STAIR_SHAPES.index(shape) * 2 + (0 if wet else 1))


def slab(block: str, kind: str = "bottom", wet: bool = False) -> int:
    """type (top, bottom, double) x waterlogged; the default is the bottom half, dry."""
    return mc.BLOCK[block] - 3 + ("top", "bottom", "double").index(kind) * 2 + (0 if wet else 1)


def cross(block: str, arms: str = "", wet: bool = False) -> int:
    """A fence, bars, a pane: east, north, south, waterlogged, west; the default has no arms and is
    dry. `arms`: the letters of the sides that have one."""
    return (mc.BLOCK[block] - 31 + (0 if "e" in arms else 16) + (0 if "n" in arms else 8) + (0 if "s" in arms else 4) +
            (0 if wet else 2) + (0 if "w" in arms else 1))


def wall(block: str, up: bool = True, wet: bool = False, **sides: str) -> int:
    """east, north, south (none, low, tall) x up x waterlogged x west; the default is a post alone, dry."""
    def side(name: str) -> int:
        return ("none", "low", "tall").index(sides.get(name, "none"))
    return (mc.BLOCK[block] - 3 + side("east") * 108 + side("north") * 36 + side("south") * 12 + (0 if up else 6) +
            (0 if wet else 3) + side("west"))


def hold(c: Client, slot: int) -> None:
    c.send("set_carried_item", struct.pack(">h", slot))


def upper(face: int) -> tuple:
    """A click on the upper half of a side face."""
    return {2: (0.5, 0.75, 0.0), 3: (0.5, 0.75, 1.0), 4: (0.0, 0.75, 0.5), 5: (1.0, 0.75, 0.5)}[face]


def lower(face: int) -> tuple:
    return {2: (0.5, 0.25, 0.0), 3: (0.5, 0.25, 1.0), 4: (0.0, 0.25, 0.5), 5: (1.0, 0.25, 0.5)}[face]


@test()
def slabs(srv: Server):
    """A slab is the half that was clicked; the same slab into the free half makes one block of
    two, which drops two."""
    a, b = srv.client(), srv.client()
    join(a, "Alice")
    join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    settle(a, b)
    make_op(srv, a, "Alice")
    stone = mc.BLOCK["kStone"]
    oak = lambda kind="bottom": slab("kOakSlab", kind)   # noqa: E731
    give(a, 36, I["kStone"], 16)
    give(a, 37, I["kOakSlab"], 16)
    give(a, 38, I["kStoneSlab"], 16)
    # On the ground: the bottom half. On that half: the block is full.
    hold(a, 1)
    click(a, (8, -61, 11), 1, seq=1)
    assert shows(collect(a), {(8, -60, 11): oak()})
    click(a, (8, -60, 11), 1, seq=2, cursor=(0.5, 0.5, 0.5))
    assert shows(collect(a), {(8, -60, 11): oak("double")})
    assert collect(b) == {(8, -60, 11): oak("double")}
    # A double slab takes no more: the next one lies on it.
    click(a, (8, -60, 11), 1, seq=3)
    assert shows(collect(a), {(8, -60, 11): oak("double"), (8, -59, 11): oak()})
    # Against the side of a block: the half that was clicked. And against the same side again,
    # the other half: the slab that is there is filled (BlockPlaceContext.canPlace asks it).
    hold(a, 0)
    click(a, (10, -61, 11), 1, seq=4)
    hold(a, 1)
    click(a, (10, -60, 11), 4, seq=5, cursor=upper(4))
    assert shows(collect(a), {(10, -60, 11): stone, (9, -60, 11): oak("top")})
    click(a, (10, -60, 11), 4, seq=6, cursor=lower(4))
    assert shows(collect(a), {(9, -60, 11): oak("double")})
    # ...but a click on the half itself fills it only from where its free half is: on a top
    # slab's upper half the click is against its side, and the slab goes beside it.
    click(a, (10, -60, 11), 5, seq=7, cursor=upper(5))
    assert shows(collect(a), {(11, -60, 11): oak("top")})
    click(a, (11, -60, 11), 3, seq=8, cursor=upper(3))
    assert shows(collect(a), {(11, -60, 11): oak("top"), (11, -60, 12): oak("top")})
    click(a, (11, -60, 11), 3, seq=9, cursor=lower(3))
    assert shows(collect(a), {(11, -60, 11): oak("double")})
    # Under a block: the top half; and from below into that half.
    hold(a, 0)
    click(a, (6, -61, 11), 1, seq=10)
    click(a, (6, -60, 11), 1, seq=11)
    dig(a, (6, -60, 11), seq=12)
    hold(a, 1)
    click(a, (6, -59, 11), 0, seq=13, cursor=(0.5, 0.0, 0.5))
    assert shows(collect(a), {(6, -60, 11): oak("top")})
    click(a, (6, -60, 11), 0, seq=14, cursor=(0.5, 0.5, 0.5))
    assert shows(collect(a), {(6, -60, 11): oak("double")})
    # Another kind of slab is another block: it does not fill the half, it lies on it.
    click(a, (11, -61, 9), 1, seq=15)
    hold(a, 2)
    click(a, (11, -60, 9), 1, seq=16, cursor=(0.5, 0.5, 0.5))
    assert shows(collect(a), {(11, -60, 9): oak(), (11, -59, 9): slab("kStoneSlab")})
    collect(b)
    # What a double slab drops: two, as one stack. A half drops one.
    got = run_command(a, "setblock 9 -60 11 air destroy")
    assert got["blocks"] == {(9, -60, 11): AIR}, got
    got = run_command(a, "setblock 11 -60 12 air destroy")
    assert got["blocks"] == {(11, -60, 12): AIR}, got
    collect(b)
    for cl in (a, b):
        dropped = sorted(e.data[D_ITEM][1] for e in items_of(cl, "kOakSlab"))
        assert dropped == [plain("kOakSlab", 1), plain("kOakSlab", 2)], dropped
    # A command sets any of the three.
    got = run_command(a, "setblock 9 -60 11 oak_slab[type=double]")
    assert got["blocks"] == {(9, -60, 11): oak("double")}, got


@test()
def stairs_turn_corners(srv: Server):
    """Stairs face the way their player looks, upside down where the upper half was clicked, and
    turn a corner where the stairs behind or in front of them stand across - again whenever a
    block beside them changes."""
    a, b = srv.client(), srv.client()
    join(a, "Alice")
    join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    settle(a, b)
    oak = lambda *args: stairs("kOakStairs", *args)   # noqa: E731
    give(a, 36, I["kStone"], 16)
    give(a, 37, I["kOakStairs"], 16)
    hold(a, 1)
    look(a, 0.0, 0.0)                                   # south
    click(a, (8, -61, 5), 1, seq=1)
    assert shows(collect(a), {(8, -60, 5): oak("south")})
    # Stairs behind them (south of stairs that face south), across: an outer corner.
    look(a, -90.0, 0.0)                                 # east
    click(a, (8, -61, 6), 1, seq=2)
    changes = collect(a)
    assert shows(changes, {(8, -60, 6): oak("east"), (8, -60, 5): oak("south", "bottom", "outer_left")})
    assert collect(b) == {(8, -60, 6): oak("east"), (8, -60, 5): oak("south", "bottom", "outer_left")}
    # They go: straight again.
    dig(a, (8, -60, 6), seq=3)
    assert collect(a) == {(8, -60, 6): AIR, (8, -60, 5): oak("south")}
    # Stairs in front of them, across: an inner corner.
    look(a, 90.0, 0.0)                                  # west
    click(a, (8, -61, 4), 1, seq=4)
    assert shows(collect(a), {(8, -60, 4): oak("west"), (8, -60, 5): oak("south", "bottom", "inner_right")})
    # ...unless the stairs on that side of them go on as they do (canTakeShape): a straight run.
    look(a, 0.0, 0.0)
    click(a, (7, -61, 5), 1, seq=5)
    assert shows(collect(a), {(7, -60, 5): oak("south"), (8, -60, 5): oak("south")})
    dig(a, (7, -60, 5), seq=6)
    assert collect(a) == {(7, -60, 5): AIR, (8, -60, 5): oak("south", "bottom", "inner_right")}
    # Stairs that are placed into a corner take it at once: facing north, with the stairs that
    # face west in front of them (south of them).
    look(a, 180.0, 0.0)                                 # north
    dig(a, (8, -60, 5), seq=7)
    collect(a)
    click(a, (8, -61, 3), 1, seq=8)
    assert shows(collect(a), {(8, -60, 3): oak("north", "bottom", "inner_left")})
    # The upper half of a side, or the underside of a block: upside down. Halves do not corner each other.
    hold(a, 0)
    click(a, (10, -61, 11), 1, seq=9)
    hold(a, 1)
    look(a, 0.0, 0.0)
    click(a, (10, -60, 11), 5, seq=10, cursor=upper(5))
    assert shows(collect(a), {(11, -60, 11): oak("south", "top")})
    click(a, (10, -60, 11), 4, seq=11, cursor=lower(4))
    assert shows(collect(a), {(9, -60, 11): oak("south")})
    look(a, -90.0, 0.0)
    click(a, (11, -60, 11), 3, seq=12, cursor=lower(3))     # south of the upside-down ones, the right way up
    assert shows(collect(a), {(11, -60, 12): oak("east"), (11, -60, 11): oak("south", "top")})
    collect(b)
    assert not a.level_events and not of_type(b, "kItem")


@test()
def fences_panes_and_walls(srv: Server):
    """A fence, a pane and a wall reach for what stands beside them - a whole face, their own
    kind - and let go when it leaves; a wall's sides are tall under a block, and it has a post
    where it ends, turns, or carries something that wants one."""
    a, b = srv.client(), srv.client()
    join(a, "Alice")
    join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    settle(a, b)
    stone = mc.BLOCK["kStone"]
    fence = lambda arms="": cross("kOakFence", arms)                  # noqa: E731
    pane = lambda arms="": cross("kGlassPane", arms)                  # noqa: E731
    cobble = lambda **sides: wall("kCobblestoneWall", **sides)        # noqa: E731
    for slot, item in enumerate(("kStone", "kOakFence", "kNetherBrickFence", "kGlassPane", "kCobblestoneWall", "kTorch", "kIronBars")):
        give(a, 36 + slot, I[item], 16)
    click(a, (8, -61, 11), 1, seq=1)
    hold(a, 1)
    click(a, (9, -61, 11), 1, seq=2)
    assert shows(collect(a), {(8, -60, 11): stone, (9, -60, 11): fence("w")})
    click(a, (10, -61, 11), 1, seq=3)
    assert shows(collect(a), {(10, -60, 11): fence("w"), (9, -60, 11): fence("ew")})
    assert collect(b) == {(8, -60, 11): stone, (10, -60, 11): fence("w"), (9, -60, 11): fence("ew")}
    # A fence of brick and a fence of wood are not one fence.
    hold(a, 2)
    click(a, (11, -61, 11), 1, seq=4)
    changes = collect(a)
    assert shows(changes, {(11, -60, 11): cross("kNetherBrickFence")}) and (10, -60, 11) not in changes
    # Panes hold on to a whole face and to each other - not to a fence, nor a fence to them.
    hold(a, 3)
    click(a, (8, -61, 12), 1, seq=5)
    assert shows(collect(a), {(8, -60, 12): pane("n")})
    click(a, (9, -61, 12), 1, seq=6)
    changes = collect(a)
    assert shows(changes, {(9, -60, 12): pane("w"), (8, -60, 12): pane("en")}) and (9, -60, 11) not in changes
    hold(a, 6)                                               # iron bars are panes to a pane
    click(a, (10, -61, 12), 1, seq=7)
    assert shows(collect(a), {(10, -60, 12): cross("kIronBars", "w"), (9, -60, 12): pane("ew")})
    # A wall: beside a block, an end with a post; two walls; three - the middle one runs straight
    # and has no post.
    hold(a, 4)
    click(a, (8, -61, 10), 1, seq=8)
    assert shows(collect(a), {(8, -60, 10): cobble(south="low")})
    click(a, (7, -61, 10), 1, seq=9)
    assert shows(collect(a), {(7, -60, 10): cobble(east="low"), (8, -60, 10): cobble(south="low", west="low")})
    click(a, (6, -61, 10), 1, seq=10)
    assert shows(collect(a), {(6, -60, 10): cobble(east="low"), (7, -60, 10): cobble(up=False, east="low", west="low")})
    # A block on it: its sides are tall. A torch on it: a post. Neither: as before.
    hold(a, 0)
    click(a, (7, -60, 10), 1, seq=11)
    assert shows(collect(a), {(7, -59, 10): stone, (7, -60, 10): cobble(up=False, east="tall", west="tall")})
    dig(a, (7, -59, 10), seq=12)
    assert collect(a) == {(7, -59, 10): AIR, (7, -60, 10): cobble(up=False, east="low", west="low")}
    hold(a, 5)
    click(a, (7, -60, 10), 1, seq=13)
    assert shows(collect(a), {(7, -59, 10): mc.BLOCK["kTorch"], (7, -60, 10): cobble(east="low", west="low")})
    dig(a, (7, -59, 10), seq=14)
    assert collect(a) == {(7, -59, 10): AIR, (7, -60, 10): cobble(up=False, east="low", west="low")}
    # A wall under a wall with a post has one; a pane and a wall hold each other.
    hold(a, 4)
    click(a, (7, -60, 10), 1, seq=15)
    assert shows(collect(a), {(7, -59, 10): cobble(), (7, -60, 10): cobble(east="low", west="low")})
    hold(a, 3)
    click(a, (6, -61, 11), 1, seq=16)
    assert shows(collect(a), {(6, -60, 11): pane("n"), (6, -60, 10): cobble(east="low", south="low")})
    collect(b)
    # The stone goes: everything that held on to it lets go, and nothing breaks.
    dig(a, (8, -60, 11), seq=17)
    gone = {(8, -60, 11): AIR, (9, -60, 11): fence("e"), (8, -60, 12): pane("e"), (8, -60, 10): cobble(west="low")}
    assert collect(a) == gone
    assert collect(b) == gone
    # (Bob saw three blocks break under Alice's hand: the stone and the torch on the wall, and this one.)
    assert [e[:2] for e in b.level_events] == [(DESTROY_BLOCK, pos) for pos in ((7, -59, 10), (7, -59, 10), (8, -60, 11))]
    assert not of_type(b, "kItem")
    # A click on a fence is the fence's first (a lead would be tied to it): with nothing on a
    # lead it passes, and the block in hand is placed against it.
    hold(a, 0)
    click(a, (9, -60, 11), 2, seq=18, cursor=(0.5, 0.5, 0.375))
    assert shows(collect(a), {(9, -60, 10): stone, (9, -60, 11): fence("en"), (8, -60, 10): cobble(east="low", west="low", up=False)})


def gate(block: str, facing: str = "north", in_wall: bool = False, open: bool = False, powered: bool = False) -> int:
    """facing x in_wall x open x powered; the default is north, shut."""
    return (mc.BLOCK[block] - 7 + FACING4.index(facing) * 8 + (0 if in_wall else 4) + (0 if open else 2) +
            (0 if powered else 1))


def trapdoor(block: str, facing: str = "north", half: str = "bottom", open: bool = False, powered: bool = False,
             wet: bool = False) -> int:
    """facing x half (top, bottom) x open x powered x waterlogged; the default is north, bottom, shut, dry."""
    return (mc.BLOCK[block] - 15 + FACING4.index(facing) * 16 + ("top", "bottom").index(half) * 8 + (0 if open else 4) +
            (0 if powered else 2) + (0 if wet else 1))


def door(block: str, facing: str = "north", half: str = "lower", hinge: str = "left", open: bool = False,
         powered: bool = False) -> int:
    """facing x half (upper, lower) x hinge (left, right) x open x powered; the default is north, lower, left, shut."""
    return (mc.BLOCK[block] - 11 + FACING4.index(facing) * 16 + ("upper", "lower").index(half) * 8 +
            ("left", "right").index(hinge) * 4 + (0 if open else 2) + (0 if powered else 1))


def two_builders(srv: Server) -> tuple:
    a, b = srv.client(), srv.client()
    join(a, "Alice")
    join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    settle(a, b)
    return a, b


def heard(c: Client, since: int) -> list:
    """The sounds since: (sound, source, where) - and each at a pitch a door is heard at."""
    assert all(s[3] == 1.0 and f32(0.9) <= s[4] <= 1.0 for s in c.sounds[since:]), c.sounds[since:]
    return [s[:3] for s in c.sounds[since:]]


@test()
def gates_open(srv: Server):
    """A fence gate faces the way its player looks and opens away from who clicks it; it is low
    between walls, and open while a block of redstone is beside it. Who opens it hears nothing of
    the server - its client made the sound."""
    a, b = two_builders(srv)
    oak = lambda **kw: gate("kOakFenceGate", **kw)   # noqa: E731
    OPEN, SHUT = mc.SOUND["kBlockFenceGateOpen"], mc.SOUND["kBlockFenceGateClose"]
    for slot, item in enumerate(("kOakFenceGate", "kCobblestoneWall", "kRedstoneBlock")):
        give(a, 36 + slot, I[item], 16)
    pos, mid = (8, -60, 5), (8.5, -59.5, 5.5)
    hold(a, 0)
    look(a, 0.0, 0.0)                                   # south
    click(a, (8, -61, 5), 1, seq=1)
    assert shows(collect(a), {pos: oak(facing="south")})
    collect(b)
    own, others = len(a.sounds), len(b.sounds)
    click(a, pos, 2, seq=2)                             # open: it faced that way already
    assert shows(collect(a), {pos: oak(facing="south", open=True)})
    assert collect(b) == {pos: oak(facing="south", open=True)}
    assert heard(b, others) == [(OPEN, 4, mid)] and len(a.sounds) == own
    click(a, pos, 2, seq=3)
    assert shows(collect(a), {pos: oak(facing="south")})
    collect(b)
    assert heard(b, others) == [(OPEN, 4, mid), (SHUT, 4, mid)]
    look(a, 180.0, 0.0)                                 # from the other side: it turns round to open away
    click(a, pos, 2, seq=4)
    assert shows(collect(a), {pos: oak(facing="north", open=True)})
    click(a, pos, 2, seq=5)
    assert shows(collect(a), {pos: oak(facing="north")})
    # A wall on a side it joins: it sits low.
    hold(a, 1)
    click(a, (7, -61, 5), 1, seq=6)
    assert shows(collect(a), {pos: oak(facing="north", in_wall=True)})
    # A signal opens it, for everyone to hear, and shuts it as it goes.
    hold(a, 2)
    own = len(a.sounds)
    click(a, (9, -61, 5), 1, seq=7)
    assert shows(collect(a), {pos: oak(facing="north", in_wall=True, open=True, powered=True)})
    assert heard(a, own) == [(OPEN, 4, mid)]
    dig(a, (9, -60, 5), seq=8)
    assert shows(collect(a), {pos: oak(facing="north", in_wall=True)})
    assert heard(a, own) == [(OPEN, 4, mid), (SHUT, 4, mid)]
    # ...and one that is placed beside a signal is open from the first.
    click(a, (11, -61, 5), 1, seq=9)
    hold(a, 0)
    look(a, 0.0, 0.0)
    click(a, (12, -61, 5), 1, seq=10)
    assert shows(collect(a), {(12, -60, 5): oak(facing="south", open=True, powered=True)})


@test()
def trapdoors_open(srv: Server):
    """A trapdoor lies on the floor hinged towards its player, or hangs on the side that was
    clicked in the half that was clicked; a hand opens the wooden one and not the iron one, a
    signal both; in a source of water it is wet."""
    a, b = two_builders(srv)
    make_op(srv, a, "Alice")
    oak = lambda **kw: trapdoor("kOakTrapdoor", **kw)   # noqa: E731
    iron = lambda **kw: trapdoor("kIronTrapdoor", **kw)   # noqa: E731
    for slot, item in enumerate(("kOakTrapdoor", "kStone", "kIronTrapdoor", "kRedstoneBlock")):
        give(a, 36 + slot, I[item], 16)
    hold(a, 0)
    look(a, 0.0, 0.0)                                   # south
    click(a, (8, -61, 5), 1, seq=1)
    assert shows(collect(a), {(8, -60, 5): oak()})      # hinged on the north side: towards who looks south
    hold(a, 1)
    click(a, (10, -61, 5), 1, seq=2)
    hold(a, 0)
    click(a, (10, -60, 5), 4, seq=3, cursor=upper(4))
    assert shows(collect(a), {(9, -60, 5): oak(facing="west", half="top")})
    click(a, (10, -60, 5), 5, seq=4, cursor=lower(5))
    assert shows(collect(a), {(11, -60, 5): oak(facing="east")})
    collect(b)
    own, others = len(a.sounds), len(b.sounds)
    click(a, (8, -60, 5), 1, seq=5)
    assert shows(collect(a), {(8, -60, 5): oak(open=True)})
    collect(b)
    assert heard(b, others) == [(mc.SOUND["kBlockWoodenTrapdoorOpen"], 4, (8.5, -59.5, 5.5))] and len(a.sounds) == own
    click(a, (8, -60, 5), 1, seq=6)
    assert shows(collect(a), {(8, -60, 5): oak()})
    collect(b)
    assert heard(b, others)[1:] == [(mc.SOUND["kBlockWoodenTrapdoorClose"], 4, (8.5, -59.5, 5.5))]
    # Iron: no hand opens it (the click is the hand's, which holds nothing), a signal does.
    hold(a, 2)
    click(a, (8, -61, 3), 1, seq=7)
    assert shows(collect(a), {(8, -60, 3): iron()})
    hold(a, 8)
    click(a, (8, -60, 3), 1, seq=8)
    assert shows(collect(a), {(8, -60, 3): iron()})
    hold(a, 3)
    own = len(a.sounds)
    click(a, (9, -61, 3), 1, seq=9)
    assert shows(collect(a), {(8, -60, 3): iron(open=True, powered=True)})
    assert heard(a, own) == [(mc.SOUND["kBlockIronTrapdoorOpen"], 4, (8.5, -59.5, 3.5))]
    # Into a source of water.
    run_command(a, "setblock 6 -60 11 water")
    hold(a, 0)
    click(a, (6, -61, 11), 1, seq=10)
    assert shows(collect(a), {(6, -60, 11): oak(wet=True)})


@test()
def doors(srv: Server):
    """A door is two blocks: the lower half placed, the upper one after it, hinged by where it was
    clicked and by what stands beside it. Either half opens both, a signal at either half too.
    It goes with what it stands on, and leaves one door; a creative player's breaking leaves none."""
    a, b = two_builders(srv)
    make_op(srv, a, "Alice")
    OPEN, SHUT = mc.SOUND["kBlockWoodenDoorOpen"], mc.SOUND["kBlockWoodenDoorClose"]

    def both(block: str = "kOakDoor", **kw) -> tuple:
        return door(block, half="lower", **kw), door(block, half="upper", **kw)

    for slot, item in enumerate(("kOakDoor", "kStone", "kRedstoneBlock", "kIronDoor")):
        give(a, 36 + slot, I[item], 16)
    hold(a, 0)
    look(a, 0.0, 0.0)                                   # south
    lo, up = (8, -60, 5), (8, -59, 5)
    click(a, (8, -61, 5), 1, seq=1, cursor=(0.25, 1.0, 0.5))
    lower, upper_ = both(facing="south", hinge="right")  # (looking south, the west half of the block: on the right)
    assert shows(collect(a), {lo: lower, up: upper_})
    assert collect(b) == {lo: lower, up: upper_}
    # The door beside it is hinged on the other side, wherever it was clicked.
    click(a, (9, -61, 5), 1, seq=2, cursor=(0.25, 1.0, 0.5))
    lower2, upper2 = both(facing="south", hinge="left")
    assert shows(collect(a), {(9, -60, 5): lower2, (9, -59, 5): upper2})
    collect(b)
    # A click on either half opens both.
    own, others = len(a.sounds), len(b.sounds)
    click(a, up, 2, seq=3)
    lower, upper_ = both(facing="south", hinge="right", open=True)
    assert shows(collect(a), {lo: lower, up: upper_})
    assert collect(b) == {lo: lower, up: upper_}
    assert heard(b, others) == [(OPEN, 4, (8.5, -58.5, 5.5))] and len(a.sounds) == own
    click(a, lo, 2, seq=4)
    lower, upper_ = both(facing="south", hinge="right")
    assert shows(collect(a), {lo: lower, up: upper_})
    collect(b)
    assert heard(b, others)[1:] == [(SHUT, 4, (8.5, -59.5, 5.5))]
    # A signal beside the upper half opens both, and everyone hears it.
    lower, upper_ = both(facing="south", hinge="right", open=True, powered=True)
    assert shows(run_command(a, "setblock 7 -59 5 redstone_block")["blocks"], {lo: lower, up: upper_})
    assert heard(a, own) == [(OPEN, 4, (8.5, -58.5, 5.5))]
    lower, upper_ = both(facing="south", hinge="right")
    assert shows(run_command(a, "setblock 7 -59 5 air")["blocks"], {lo: lower, up: upper_})
    # Not where the block above does not give way.
    run_command(a, "setblock 12 -59 5 stone")
    click(a, (12, -61, 5), 1, seq=5)
    assert collect(a).get((12, -60, 5), AIR) == AIR
    # An iron door: no hand opens it.
    hold(a, 3)
    click(a, (5, -61, 5), 1, seq=6)
    lower3, upper3 = both("kIronDoor", facing="south", hinge="left")
    assert shows(collect(a), {(5, -60, 5): lower3, (5, -59, 5): upper3})
    hold(a, 8)
    click(a, (5, -60, 5), 2, seq=7)
    assert shows(collect(a), {(5, -60, 5): lower3})
    # What it stands on goes: so does the door, and leaves itself once.
    collect(b)
    dig(a, (8, -61, 5), seq=8)
    assert shows(collect(a), {lo: AIR, up: AIR})
    collect(b)
    assert [e.data[D_ITEM][1][1] for e in items_of(b, "kOakDoor")] == [1]
    # A creative player breaks the upper half: both are gone, seen and heard, and nothing drops.
    events = len(b.level_events)
    dig(a, (9, -59, 5), seq=9)
    assert shows(collect(a), {(9, -60, 5): AIR, (9, -59, 5): AIR})
    collect(b)
    assert len(items_of(b, "kOakDoor")) == 1
    assert (2001, (9, -60, 5), lower2, False) in b.level_events[events:], b.level_events[events:]


def bed(block: str, facing: str = "north", part: str = "foot", occupied: bool = False) -> int:
    """facing x occupied x part (head, foot); the default is north, empty, the foot."""
    return mc.BLOCK[block] - 3 + FACING4.index(facing) * 4 + (0 if occupied else 2) + ("head", "foot").index(part)


@test()
def beds(srv: Server):
    """A bed is two blocks: the foot where it is placed, the head beyond it the way its player looks -
    if what is there gives way. Each half is gone with the other; it is the head that drops the bed,
    and a creative player's breaking leaves none."""
    a, b = two_builders(srv)
    make_op(srv, a, "Alice")
    give(a, 36, I["kRedBed"], 1)
    give(a, 37, I["kStrawBed"], 16)
    hold(a, 0)
    look(a, 0.0, 0.0)                                   # south
    foot, head = (8, -60, 5), (8, -60, 6)
    click(a, (8, -61, 5), 1, seq=1)
    want = {foot: bed("kRedBed", "south"), head: bed("kRedBed", "south", "head")}
    assert shows(collect(a), want)
    assert collect(b) == want
    # Looking west, a bed of straw; and none where its head would lie in a block.
    hold(a, 1)
    look(a, 90.0, 0.0)
    click(a, (5, -61, 5), 1, seq=2)
    straw = {(5, -60, 5): bed("kStrawBed", "west"), (4, -60, 5): bed("kStrawBed", "west", "head")}
    assert shows(collect(a), straw)
    collect(b)
    run_command(a, "setblock 4 -60 8 stone")
    click(a, (5, -61, 8), 1, seq=3)
    assert collect(a).get((5, -60, 8), AIR) == AIR
    # A creative player breaks the foot: the head goes with it, seen and heard, and nothing drops.
    events = len(b.level_events)
    dig(a, foot, seq=4)
    assert shows(collect(a), {foot: AIR, head: AIR})
    collect(b)
    assert not items_of(b, "kRedBed")
    assert (2001, head, want[head], False) in b.level_events[events:], b.level_events[events:]
    # The foot breaks by itself: the head breaks with it - by a bed of straw's own event - and drops the bed.
    events = len(b.level_events)
    assert shows(run_command(a, "setblock 5 -60 5 air destroy")["blocks"], {(5, -60, 5): AIR, (4, -60, 5): AIR})
    collect(b)
    assert [e.data[D_ITEM][1][1] for e in items_of(b, "kStrawBed")] == [1]
    assert [ev[0] for ev in b.level_events[events:]] == [2014, 2014], b.level_events[events:]
    # A half that is set alone stays until something beside its other half's place changes.
    run_command(a, "setblock 12 -60 5 red_bed[part=head,occupied=true]")
    got = run_command(a, "setblock 12 -60 6 red_bed")["blocks"]         # (north: its head lies at z - 1)
    assert shows(got, {(12, -60, 6): bed("kRedBed", occupied=True)}), got


@test(gamemode="survival")
def a_night_is_slept_through(srv: Server):
    """A bed is lain down in when it is dark: its sleeper is put on it, sleeping, and the bed is
    occupied - which everyone sees. It is where its sleeper comes back to from the first click on,
    day or night. Nobody lies down with a monster near; a hit wakes; and when as many sleep as the
    rule asks, each for a hundred ticks of its own, it is morning and they stand beside the bed.
    What a vanilla server sends of all this is compared by tools/vanilla/command_probe.py (section sleep)."""
    a, b, ida, idb = hurt_start(srv)
    D_BED, BED_T = mc.DATA["kSleepingPos"], mc.SERIALIZER["kOptionalBlockPos"]
    x, y, z = int(SPAWN[0]) + 2, int(SPAWN[1]), int(SPAWN[2])      # Bob's block
    foot, head = (x, y, z + 2), (x, y, z + 3)
    overworld = mc.load_registry("world_clock").index("minecraft:overworld")

    def take(c: Client, ticks: int = 3) -> dict:
        """Server ticks pass: the block changes and the teleports they brought (answered); the rest is the model's."""
        out = {"blocks": {}, "teleports": [], "events": []}
        for i in range(ticks):
            c.send("ping_request", struct.pack(">q", 0x51EE00 + i))
            while True:
                name, r = c.recv()
                if name == "pong_response":
                    break
                if name == "block_update":
                    out["blocks"].update([mc.parse_block_update(r)])
                elif name == "section_blocks_update":
                    out["blocks"].update(mc.parse_section_blocks_update(r))
                elif name == "player_position":
                    tp = {"id": r.varint(), "pos": (r.f64(), r.f64(), r.f64()), "delta": (r.f64(), r.f64(), r.f64()),
                          "rot": (r.f32(), r.f32()), "relative": r.i32()}
                    out["teleports"].append(tp)
                    accept_teleport(c, tp)
                elif name == "game_event":
                    out["events"].append((r.u8(), r.f32()))
                elif name == "keep_alive":
                    c.send("keep_alive", r.take(8))
                else:
                    assert name in ("block_changed_ack", "light_update", "player_info_update"), f"unexpected {name}"
        return out

    def bar(c: Client, mark: int) -> list:
        return [m[1] for m in c.chat[mark:] if m[0] == "system" and m[2]]

    def click_bed(c: Client, pos: tuple, seq: int) -> None:
        click(c, pos, 1, seq=seq, cursor=(0.5, 0.5, 0.5))

    run_command(a, f"setblock {foot[0]} {foot[1]} {foot[2]} red_bed[facing=south]")
    run_command(a, f"setblock {head[0]} {head[1]} {head[2]} red_bed[facing=south,part=head]")
    take(b)
    # By day: the bed is Bob's place to come back to - told in the chat, once - and no place to sleep.
    run_command(a, "time set noon")
    mark = len(b.chat)
    click_bed(b, foot, 1)
    take(b)
    assert b.chat[mark:] == [("system", tr("block.minecraft.set_spawn"), False), ("system", tr("block.minecraft.bed.no_sleep"), True)]
    mark = len(b.chat)
    click_bed(b, head, 2)
    take(b)
    assert b.chat[mark:] == [("system", tr("block.minecraft.bed.no_sleep"), True)], b.chat[mark:]
    # At night, with a monster near: not safe. (A silverfish leaves nothing behind.)
    run_command(a, "time set midnight")
    run_command(a, f"summon silverfish {x + 5} {y} {z + 3} {{NoAI:1b,Silent:1b}}")
    mark = len(b.chat)
    click_bed(b, foot, 3)
    take(b)
    assert bar(b, mark) == [tr("block.minecraft.bed.not_safe")], b.chat[mark:]
    run_command(a, "kill @e[type=silverfish]", ticks=30)
    take(b)
    # Bob lies down: on the bed, asleep, the bed occupied; one of two sleeps.
    mark_a, mark_b = len(a.chat), len(b.chat)
    click_bed(b, foot, 4)
    got = take(b)
    occupied = {foot: bed("kRedBed", "south", occupied=True), head: bed("kRedBed", "south", "head", True)}
    assert shows(got["blocks"], occupied), got["blocks"]
    assert [tp["pos"] for tp in got["teleports"]] == [(head[0] + 0.5, head[1] + 0.5625 + 0.125, head[2] + 0.5)], got["teleports"]
    assert b.own_data[D_POSE] == (POSE_T, mc.POSE["kSleeping"]) and b.own_data[D_BED] == (BED_T, head), b.own_data
    assert shows(take(a)["blocks"], occupied)
    assert a.entities[idb].data[D_POSE] == (POSE_T, mc.POSE["kSleeping"]) and a.entities[idb].data[D_BED] == (BED_T, head)
    assert bar(a, mark_a) == bar(b, mark_b) == [tr("sleep.players_sleeping", 1, 2)], (a.chat[mark_a:], b.chat[mark_b:])
    # Alice finds the bed taken.
    mark = len(a.chat)
    click_bed(a, foot, 5)
    take(a)
    assert bar(a, mark) == [tr("block.minecraft.bed.occupied")]
    # A hit wakes: up, beside the bed and turned to it, and the bed is free.
    waves = len(a.animations)
    a.send("chat_command", mc.mc_str("damage Bob 1"))
    take(a)
    got = take(b)
    free ={foot: bed("kRedBed", "south"), head: bed("kRedBed", "south", "head")}
    assert shows(got["blocks"], free), got["blocks"]
    assert got["teleports"][-1]["pos"] == (head[0] - 0.5, float(y), head[2] + 0.5), got["teleports"]
    assert got["teleports"][-1]["rot"] == (-90.0, 0.0), got["teleports"]
    assert b.own_data[D_POSE] == (POSE_T, mc.POSE["kStanding"]) and b.own_data[D_BED] == (BED_T, None)
    assert (idb, 0) in a.animations[waves:] and (idb, 0) in b.animations, "everyone who sees it is shown it rise (WAKE_UP)"
    # Half of those who are there are enough now: Bob sleeps, deeply after a hundred ticks, and it is morning.
    assert said_one(a, "gamerule minecraft:players_sleeping_percentage 50") == tr(
        "commands.gamerule.set", "players_sleeping_percentage", "50")
    take(b)
    # (In the rain, which the morning ends.)
    assert said_one(a, "weather rain 1d") == tr("commands.weather.set.rain")
    take(a, ticks=110)
    take(b, ticks=110)
    assert a.rain_level == b.rain_level == 1.0
    mark = len(b.chat)
    click_bed(b, head, 6)
    got = take(b)
    assert bar(b, mark) == [tr("sleep.skipping_night")], b.chat[mark:]
    assert len(got["teleports"]) == 1
    woke = None
    for _ in range(60):
        woke = take(b, ticks=4)
        if woke["teleports"]:
            break
    assert woke and woke["teleports"], "the night did not pass"
    assert b.own_data[D_POSE] == (POSE_T, mc.POSE["kStanding"]) and b.own_data[D_BED] == (BED_T, None)
    assert b.clocks[overworld][0] % 24000 == 0, b.clocks[overworld]       # (the marker wake_up_from_sleep: the day's first tick)
    take(a)
    take(b, ticks=110)      # resetWeatherCycle: the rain is over, a hundredth a tick
    assert b.rain_level == 0.0 and (mc.STOP_RAINING, 0.0) in b.weather_log, b.weather_log[-4:]
    take(a, ticks=4)
    # Bob dies far from the bed and comes back beside it.
    run_command(a, f"tp Bob {x + 20} {y} {z}")
    take(b)
    run_command(a, "kill Bob")
    settle(a, b, ticks=24)
    back = come_back(b)
    assert back["teleport"]["pos"] == (head[0] - 0.5, float(y), head[2] + 0.5), back["teleport"]
    assert back["teleport"]["rot"] == (-90.0, 0.0)


@test()
def plants_of_two_blocks(srv: Server):
    """A tall flower is placed as two halves where both have room, on what a flower stands on; each
    half goes with the other and with the ground. A creative player's breaking leaves nothing; the
    ground going leaves the flower; shears take tall grass as grass."""
    a, b = two_builders(srv)
    make_op(srv, a, "Alice")
    SUN, GRASS, DRIP = mc.BLOCK["kSunflower"], mc.BLOCK["kTallGrass"], mc.BLOCK["kSmallDripleaf"]
    for slot, item in enumerate(("kSunflower", "kStone", "kPitcherPlant", "kSmallDripleaf", "kShears")):
        give(a, 36 + slot, I[item], 16 if item != "kShears" else 1)
    hold(a, 0)
    look(a, 0.0, 0.0)
    click(a, (8, -61, 12), 1, seq=1)
    assert shows(collect(a), {(8, -60, 12): SUN, (8, -59, 12): SUN - 1})
    assert collect(b) == {(8, -60, 12): SUN, (8, -59, 12): SUN - 1}
    # Not on stone, and not under a block.
    hold(a, 1)
    click(a, (10, -61, 12), 1, seq=2)
    hold(a, 0)
    click(a, (10, -60, 12), 1, seq=3)
    assert collect(a).get((10, -59, 12), AIR) == AIR
    run_command(a, "setblock 12 -59 12 stone")
    click(a, (12, -61, 12), 1, seq=4)
    assert collect(a).get((12, -60, 12), AIR) == AIR
    # A creative player's breaking: of the lower half, of the upper half - both go, nothing drops.
    collect(b)
    dig(a, (8, -60, 12), seq=5)
    assert shows(collect(a), {(8, -60, 12): AIR, (8, -59, 12): AIR})
    click(a, (8, -61, 12), 1, seq=6)
    collect(a)
    events = len(b.level_events)
    dig(a, (8, -59, 12), seq=7)
    assert shows(collect(a), {(8, -60, 12): AIR, (8, -59, 12): AIR})
    collect(b)
    assert not items_of(b, "kSunflower")
    assert (2001, (8, -60, 12), SUN, False) in b.level_events[events:], b.level_events[events:]
    # The ground goes: the flower with it, and lies there.
    click(a, (8, -61, 12), 1, seq=8)
    collect(a)
    dig(a, (8, -61, 12), seq=9)
    assert shows(collect(a), {(8, -60, 12): AIR, (8, -59, 12): AIR})
    collect(b)
    assert [e.data[D_ITEM][1][1] for e in items_of(b, "kSunflower")] == [1]
    # The pitcher plant's item is a plain block item: two halves all the same.
    hold(a, 2)
    click(a, (6, -61, 12), 1, seq=10)
    PITCHER = mc.BLOCK["kPitcherPlant"]
    assert shows(collect(a), {(6, -60, 12): PITCHER, (6, -59, 12): PITCHER - 1})
    # A small dripleaf wants clay (or water over soil), and faces who places it.
    hold(a, 3)
    click(a, (4, -61, 12), 1, seq=11)
    assert collect(a).get((4, -60, 12), AIR) == AIR
    run_command(a, "setblock 4 -61 12 clay")
    click(a, (4, -61, 12), 1, seq=12)
    # facing x half x waterlogged: the default is north, lower, dry; who looks south is faced north.
    assert shows(collect(a), {(4, -60, 12): DRIP, (4, -59, 12): DRIP - 2})
    # Who mines tall grass with shears gets grass of it - two, for the two halves - and no more of the other half.
    assert run_command(a, "setblock 8 -59 10 tall_grass[half=upper]")["blocks"] == {(8, -59, 10): GRASS - 1}
    assert run_command(a, "setblock 8 -60 10 tall_grass[half=lower]")["blocks"] == {(8, -60, 10): GRASS}
    change_mode(a, "gamemode survival")
    a.send("move_player_status_only", b"\x01")
    collect(a)
    hold(a, 4)
    mark = len(a.entity_log)
    dig(a, (8, -60, 10), seq=13)
    assert shows(collect(a), {(8, -60, 10): AIR, (8, -59, 10): AIR})
    assert items_at(a, (8, -60, 10), mark) == [(I["kShortGrass"], 2)]
    assert server_menu(a)[36 + 4] == (I["kShears"], 1, {"kDamage": 1})


@test()
def lanterns_chains_and_other_shapes(srv: Server):
    """A lantern hangs or stands by where its player looks and what is there to hold it, and
    breaks when that goes; a chain lies along the face it is put on, an end rod points out of
    it, glazed terracotta faces its player, a mushroom block has no skin towards its own kind."""
    a, b = srv.client(), srv.client()
    join(a, "Alice")
    join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    settle(a, b)
    standing = mc.BLOCK["kLantern"]
    hanging = standing - 2                                   # hanging (true, false) x waterlogged
    for slot, item in enumerate(("kStone", "kLantern", "kIronChain", "kEndRod", "kWhiteGlazedTerracotta", "kBrownMushroomBlock",
                                 "kWaxedCopperGrate", "kBarrier")):
        give(a, 36 + slot, I[item], 16)
    # A stone in the air, two above the ground.
    click(a, (10, -61, 11), 1, seq=1)
    click(a, (10, -60, 11), 1, seq=2)
    dig(a, (10, -60, 11), seq=3)
    collect(a)
    hold(a, 1)
    look(a, 0.0, 0.0)
    click(a, (10, -59, 11), 0, seq=4, cursor=(0.5, 0.0, 0.5))    # against its underside: up comes first, it hangs
    assert shows(collect(a), {(10, -60, 11): hanging})
    click(a, (8, -61, 11), 1, seq=5)                             # on the ground: it stands
    assert shows(collect(a), {(8, -60, 11): standing})
    # Against the stone's side, with nothing under and nothing over the place: it cannot be.
    click(a, (10, -59, 11), 5, seq=6, cursor=(1.0, 0.5, 0.5))
    assert collect(a).get((11, -59, 11), AIR) == AIR
    collect(b)
    # What it hangs from goes: it breaks, and drops.
    dig(a, (10, -59, 11), seq=7)
    assert collect(a) == {(10, -59, 11): AIR, (10, -60, 11): AIR}
    collect(b)
    assert a.level_events == [(DESTROY_BLOCK, (10, -60, 11), hanging, False)], a.level_events
    settle(a, b)
    assert [e.data[D_ITEM][1] for e in items_of(b, "kLantern")] == [plain("kLantern", 1)]
    dig(a, (8, -61, 11), seq=8)                                  # ...and the one that stands, with its ground
    assert collect(a) == {(8, -61, 11): AIR, (8, -60, 11): AIR}

    # A chain: along the axis of the face it is put on (x, y, z; then waterlogged).
    chain = mc.BLOCK["kIronChain"]                               # y, dry
    hold(a, 0)
    click(a, (10, -61, 9), 1, seq=9)
    hold(a, 2)
    click(a, (10, -60, 9), 1, seq=10)
    click(a, (10, -60, 9), 4, seq=11, cursor=(0.0, 0.5, 0.5))
    click(a, (10, -60, 9), 2, seq=12, cursor=(0.5, 0.5, 0.0))
    assert shows(collect(a), {(10, -59, 9): chain, (9, -60, 9): chain - 2, (10, -60, 8): chain + 2})
    # An end rod: out of the face - and on a rod that points that way, back at it.
    rod = mc.BLOCK["kEndRod"]                                    # facing: north, east, south, west, up, down
    hold(a, 3)
    click(a, (6, -61, 11), 1, seq=13)
    assert shows(collect(a), {(6, -60, 11): rod})
    click(a, (6, -60, 11), 1, seq=14)
    click(a, (10, -60, 9), 5, seq=15, cursor=(1.0, 0.5, 0.5))
    assert shows(collect(a), {(6, -59, 11): rod + 1, (11, -60, 9): rod - 3})
    # Glazed terracotta faces whoever places it.
    hold(a, 4)
    look(a, 0.0, 0.0)                                            # looking south: it faces north
    click(a, (6, -61, 9), 1, seq=16)
    look(a, -90.0, 0.0)                                          # looking east: west
    click(a, (6, -61, 8), 1, seq=17)
    glazed = mc.BLOCK["kWhiteGlazedTerracotta"]
    assert shows(collect(a), {(6, -60, 9): glazed, (6, -60, 8): glazed + 2})
    # Mushroom blocks: down, east, north, south, up, west - skin where no other of it is.
    cap = mc.BLOCK["kBrownMushroomBlock"]
    hold(a, 5)
    click(a, (8, -61, 5), 1, seq=18)
    click(a, (9, -61, 5), 1, seq=19)
    assert shows(collect(a), {(8, -60, 5): cap + 16, (9, -60, 5): cap + 1})
    dig(a, (9, -60, 5), seq=20)
    assert collect(a) == {(9, -60, 5): AIR}                      # (the skin does not grow back)
    # What is only ever dry or waterlogged: dry.
    hold(a, 6)
    click(a, (11, -61, 6), 1, seq=21)
    hold(a, 7)
    click(a, (11, -61, 7), 1, seq=22)
    assert shows(collect(a), {(11, -60, 6): mc.BLOCK["kWaxedCopperGrate"], (11, -60, 7): mc.BLOCK["kBarrier"]})


@test(random_tick_speed=4096, simulation_distance=2)
def copper_keeps_its_shape(srv: Server):
    """Copper that has a shape weathers like the block of it - and stays what it was: stairs
    upside down, facing east, are that at every stage."""
    a = srv.client()
    join(a, "Alice", view=2)
    a.send("player_loaded")
    settle(a)
    give(a, 36, I["kStone"], 4)
    give(a, 37, I["kCutCopperStairs"], 4)
    give(a, 38, I["kCutCopperSlab"], 4)
    give(a, 39, I["kWaxedCutCopperStairs"], 4)
    click(a, (8, -61, 6), 1, seq=1)
    hold(a, 1)
    look(a, -90.0, 0.0)
    click(a, (8, -60, 6), 5, seq=2, cursor=upper(5))
    stages = [stairs(k, "east", "top") for k in ("kCutCopperStairs", "kExposedCutCopperStairs", "kWeatheredCutCopperStairs",
                                                  "kOxidizedCutCopperStairs")]
    hold(a, 2)
    click(a, (8, -61, 11), 1, seq=3)
    click(a, (8, -60, 11), 1, seq=4, cursor=(0.5, 0.5, 0.5))     # a double slab of it
    hold(a, 3)
    click(a, (10, -61, 11), 1, seq=5)                            # waxed: it stays as it is
    seen = []

    def weathered(ch: dict) -> bool:
        state = ch.get((9, -60, 6))
        if state is not None and state not in seen[-1:]:
            seen.append(state)
        return state == stages[-1] and ch.get((8, -60, 11)) == slab("kOxidizedCutCopperSlab", "double")

    changes = until(a, weathered, ticks=2400)
    assert seen == [s for s in stages if s in seen] and len(seen) >= 3, (seen, stages)
    assert changes[(10, -60, 11)] == stairs("kWaxedCutCopperStairs", "east"), changes


@test()
def placed_in_water():
    """A block that can hold water holds the source it is placed into, and leaves it behind when it
    goes; flowing water is displaced. (The water is an imported world's, and the game stands still
    while it is built into: water that is touched flows - water_spreads and the scenarios after it.)"""
    world = tempfile.mkdtemp(prefix="world-water-")
    srv = None
    try:
        flowing = {"id": "minecraft:water", "properties": {"level": "3"}}
        anvil_world(world, extra={(x, 4, 8): "minecraft:water" for x in (2, 3, 4, 5, 6, 7)} | {(8, 4, 8): flowing})
        srv = Server(EXE, world=world, start_timeout=30)
        c = srv.client()
        join(c, "Alice", view=2)
        c.send("player_loaded")
        settle(c)
        make_op(srv, c, "Alice")
        assert run_command(c, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
        water = mc.BLOCK["kWater"]
        for slot, item in enumerate(("kOakSlab", "kOakStairs", "kOakFence", "kCobblestoneWall", "kLantern", "kIronChain", "kBarrier")):
            give(c, 36 + slot, I[item], 16)
        look(c, 0.0, 0.0)
        click(c, (2, -61, 8), 1, seq=1)                          # on the ground under the water: into it
        hold(c, 1)
        click(c, (3, -61, 8), 1, seq=2)
        hold(c, 2)
        click(c, (4, -61, 8), 1, seq=3)
        hold(c, 3)
        click(c, (5, -61, 8), 1, seq=4)
        hold(c, 4)
        click(c, (6, -61, 8), 1, seq=5)
        hold(c, 5)
        click(c, (7, -61, 8), 1, seq=6)
        hold(c, 6)
        click(c, (8, -61, 8), 1, seq=7)                          # water that flows is no source: dry
        wet = {(2, -60, 8): slab("kOakSlab", "bottom", True), (3, -60, 8): stairs("kOakStairs", "south", "bottom", "straight", True),
               (4, -60, 8): cross("kOakFence", "", True), (5, -60, 8): wall("kCobblestoneWall", True, True),
               (6, -60, 8): mc.BLOCK["kLantern"] - 1, (7, -60, 8): mc.BLOCK["kIronChain"] - 1, (8, -60, 8): mc.BLOCK["kBarrier"]}
        assert shows(collect(c), wet)
        # The second half of a slab drives the water out (SlabBlock.getStateForPlacement).
        hold(c, 0)
        click(c, (2, -60, 8), 1, seq=8, cursor=(0.5, 0.5, 0.5))
        assert shows(collect(c), {(2, -60, 8): slab("kOakSlab", "double")})
        # What goes leaves its water where it was (Level.removeBlock: the fluid's block).
        dig(c, (3, -60, 8), seq=9)
        dig(c, (4, -60, 8), seq=10)
        dig(c, (2, -60, 8), seq=11)
        dig(c, (8, -60, 8), seq=12)
        assert collect(c) == {(3, -60, 8): water, (4, -60, 8): water, (2, -60, 8): AIR, (8, -60, 8): AIR}
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


def use(c: Client, seq: int, yaw: float, pitch: float, hand: int = 0) -> None:
    """use_item: the right click on no block - with the way the client looks, which the server takes."""
    c.send("use_item", varint(hand) + varint(seq) + struct.pack(">ff", yaw, pitch))


@test()
def buckets(srv: Server):
    """A bucket is emptied where its holder looks, and filled from what it looks at (BucketItem.use
    over Item.getPlayerPOVHitResult: a look as far as the hand reaches, stopped by a block's
    outline - and, of an empty bucket's, by a source). The fluid goes against the side that was
    met; into the block itself if that holds water; into the place of what gives way to it,
    which breaks. Everyone is creative: a bucket stays what it is, and filling one puts a full
    one into the inventory if none is there. The game stands still, so what is set stays."""
    a, b = srv.client(), srv.client()
    ja = join(a, "Alice")
    join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    settle(a, b)
    make_op(srv, a, "Alice")
    assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
    settle(b)
    b.ignore = {"block_update", "section_blocks_update", "light_update", "system_chat"}
    ida = ja["login"]["entity_id"]
    water, lava = mc.BLOCK["kWater"], mc.BLOCK["kLava"]
    feet, DOWN_AT_FEET = (8, -60, 8), (0.0, 90.0)
    BLOCKS, PLAYERS = 4, 7              # SoundSource
    for slot, item in enumerate(("kWaterBucket", "kBucket", "kLavaBucket")):
        give(a, 36 + slot, I[item])
        a.slots[36 + slot] = plain(item)        # (a client knows what it put there)
    settle(a, b)

    def used(slot: int, seq: int, looks: tuple, hand: int = 0, ticks: int = 3) -> tuple:
        """Alice uses what is in that hotbar slot: the blocks that changed, what Bob heard, whether he saw her arm."""
        mark = len(b.entity_log)
        b.sounds.clear()
        hold(a, slot)
        use(a, seq, *looks, hand=hand)
        changed = collect(a, ticks=ticks)
        settle(b)
        swung = [what for name, e, what in b.entity_log[mark:] if name == "swing_animation" and e == ida]
        return changed, [(s[0], s[1], s[2]) for s in b.sounds], len(swung)

    # Water, looking at her feet: it is met by the ground, and goes on top of it - where she stands.
    assert used(0, 1, DOWN_AT_FEET) == ({feet: water}, [(mc.SOUND["kItemBucketEmpty"], BLOCKS, (8.5, -59.5, 8.5))], 1)
    assert a.slots[36] == plain("kWaterBucket")                      # still full
    # ...and once more into the source: nothing changes, and it sounds all the same.
    assert used(0, 2, DOWN_AT_FEET) == ({}, [(mc.SOUND["kItemBucketEmpty"], BLOCKS, (8.5, -59.5, 8.5))], 1)
    # The empty bucket: its look is stopped by the source. The water is gone; a full bucket is in the inventory already.
    assert used(1, 3, DOWN_AT_FEET) == ({feet: AIR}, [(mc.SOUND["kItemBucketFill"], PLAYERS, (8.5, -60.0, 8.5))], 1)
    assert a.slots[36:39] == [plain("kWaterBucket"), plain("kBucket"), plain("kLavaBucket")]
    # ...into the air, or at the ground: nothing to take, no arm.
    assert used(1, 4, (0.0, -90.0)) == ({}, [], 0)
    assert used(1, 5, DOWN_AT_FEET) == ({}, [], 0)
    # Lava. With no bucket of it left in the inventory, filling one puts one there.
    assert used(2, 6, DOWN_AT_FEET) == ({feet: lava}, [(mc.SOUND["kItemBucketEmptyLava"], BLOCKS, (8.5, -59.5, 8.5))], 1)
    a.send("set_creative_mode_slot", struct.pack(">h", 38) + mc.item_stack(0, 0))
    a.slots[38] = None
    assert used(1, 7, DOWN_AT_FEET) == ({feet: AIR}, [(mc.SOUND["kItemBucketFillLava"], PLAYERS, (8.5, -60.0, 8.5))], 1)
    assert a.slots[38] == plain("kLavaBucket") and a.slots[37] == plain("kBucket"), a.slots[36:40]

    # A slab east of her: water goes into it; an empty bucket takes it out again (its look meets the
    # water that stands over the slab's top); one who sneaks pours it on top instead.
    at_slab = (-90.0, 48.0)             # from her eyes down onto the slab's top
    assert run_command(a, "setblock 9 -60 8 oak_slab")["said"] == [tr("commands.setblock.success", 9, -60, 8)]
    assert used(0, 8, at_slab)[0] == {(9, -60, 8): slab("kOakSlab", "bottom", True)}
    assert used(1, 9, at_slab) == ({(9, -60, 8): slab("kOakSlab")}, [(mc.SOUND["kItemBucketFill"], PLAYERS, (8.5, -60.0, 8.5))], 1)
    a.send("player_input", bytes([0x20]))
    assert used(0, 10, at_slab)[0] == {(9, -59, 8): water}
    a.send("player_input", bytes([0x00]))
    settle(a, b)                        # (she stands up with her next tick: the look is from where her eyes are)
    assert used(1, 11, at_slab)[0] == {(9, -59, 8): AIR}

    # A torch south of her. A look that meets it puts the water against the side it met - back at her feet -
    # and leaves it be; a look past it at the ground under it puts the water in its place: it breaks, and drops.
    run_command(a, "setblock 8 -60 9 torch")
    assert used(0, 12, (0.0, 52.9))[0] == {feet: water}
    assert used(1, 13, DOWN_AT_FEET)[0] == {feet: AIR}
    assert not of_type(a, "kItem")
    assert used(0, 14, (-14.5, 49.3))[0] == {(8, -60, 9): water}
    assert [e.data[D_ITEM][1][0] for e in of_type(a, "kItem").values()] == [I["kTorch"]]


@test()
def imported_water_flows_on():
    """A vanilla world saved in the middle of a flow: the chunk's `fluid_ticks` are read with it
    (SavedTick: the fluid, where, the ticks until it is due), so the source that was about to
    spread spreads - that many ticks after its chunk ticks again - and one that nothing was
    scheduled for stands as it stood. (A tick of a fluid this server does not know, or outside
    the world, and the list is kept as the tag it is: nothing of it runs, nothing is lost.)"""
    world = tempfile.mkdtemp(prefix="world-ticks-")
    srv = None
    try:
        due, still = (12, -60, 12), (4, -60, 5)
        anvil_world(world, extra={(12, 4, 12): "minecraft:water", (4, 4, 5): "minecraft:water"},
                    fluid_ticks=[{"i": "minecraft:water", "x": 12, "y": -60, "z": 12, "t": 150, "p": 0},
                                 {"i": "minecraft:water", "x": 40, "y": -60, "z": 12, "t": 1, "p": 0}])      # (another chunk's: passed over)
        srv = Server(EXE, world=world, start_timeout=30)
        c = srv.client()
        join(c, "Alice", view=2)
        c.send("player_loaded")
        water = mc.BLOCK["kWater"]
        got = run_command(c, "list", ticks=175)["blocks"]       # 150 ticks, and five steps of water after them
        assert {pos: got.get(pos) for pos in ring(due, 1)} == {pos: water + 1 for pos in ring(due, 1)}, got
        assert {pos: got.get(pos) for pos in ring(due, 4)} == {pos: water + 4 for pos in ring(due, 4)}, got
        assert not any(pos in got for pos in ring(still, 1)), got
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


# ----------------------------------------------------------------------------- fluids

def step_game(c: Client, ticks: int) -> dict:
    """`/tick step` of a game that stands still: so many game ticks and no more - and the block
    changes they brought. (What a fluid does is counted in game ticks: a scenario that asks when
    freezes the game and steps it.)"""
    got = run_command(c, f"tick step {ticks}", ticks=ticks + 4)
    assert got["said"] == [tr("commands.tick.step.success", ticks)], got["said"]
    return got["blocks"]


def ring(centre: tuple, d: int) -> list:
    """The cells `d` steps from `centre` on its level: where a fluid is after d of its steps."""
    x, y, z = centre
    return sorted({(x + dx, y, z + dz) for dx in range(-d, d + 1) for dz in (d - abs(dx), abs(dx) - d)})


def wet_start(srv: Server) -> Client:
    """An operator in a game that stands still: what is set is ticked when the scenario says."""
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
    return a


@test()
def attributes_come_with_a_tag(srv: Server):
    """An entity's attributes (AttributeMap): the ones a tag gives it - read as a vanilla server
    reads them, which was recorded (tools/vanilla/command_probe.py, section attribute) - and the
    ones it comes to have by itself; a gravity of its own moves it, to the bit; its health is held
    to the most it may have; what `/data get` shows of all that is what it would save."""
    a = wet_start(srv)

    def said(line: str) -> dict:
        got = run_command(a, line)["said"]
        assert len(got) == 1, (line, got)
        return got[0]

    def data(selector: str, path: str) -> str:
        m = said(f"data get entity {selector} {path}")
        assert m.get("translate") == "commands.data.entity.query", m
        return shown(m["with"][-1])

    def summon(tag: str, at: str = "8.5 -60 12.5") -> None:
        assert said(f"summon pig {at} {tag}").get("translate") == "commands.summon.success", tag

    # A mob that a tag describes has what the tag says, and nothing yet by itself: an attribute is
    # there once it was asked for (AttributeMap.getInstance), and nobody has asked.
    summon('{Tags:["plain"]}', "8.5 -40 8.5")
    summon('{Tags:["light"],attributes:[{id:"minecraft:gravity",base:0.02d},{id:"minecraft:nonsense",base:1d},'
           '{id:"minecraft:attack_damage",base:5d},7,{id:5}]}', "10.5 -40 8.5")     # ...of what is one, and a pig has
    assert data("@e[tag=plain,limit=1]", "attributes") == "[]"
    assert data("@e[tag=light,limit=1]", "attributes") == '[{id: "minecraft:gravity", base: 0.02d}]'
    # Ten ticks of falling: LivingEntity.travelInAir moves it by its velocity, then takes its
    # gravity off that and nine hundred and eighty thousandths (a float) of the rest stay.
    step_game(a, 10)

    def fallen(gravity: float) -> float:
        y, vy = -40.0, 0.0
        for _ in range(10):
            y, vy = y + vy, (vy - gravity) * 0.9800000190734863
        return y

    assert tag_numbers(data("@e[tag=plain,limit=1]", "Pos[1]")) == [fallen(0.08)]
    assert tag_numbers(data("@e[tag=light,limit=1]", "Pos[1]")) == [fallen(0.02)]
    # ...and its first tick asked for its speed (LivingEntity.aiStep: removeFrost).
    assert data("@e[tag=plain,limit=1]", "attributes") == '[{id: "minecraft:movement_speed", base: 0.25d}]'
    assert data("@e[tag=light,limit=1]", "attributes") == ('[{id: "minecraft:gravity", base: 0.02d}, '
                                                           '{id: "minecraft:movement_speed", base: 0.25d}]')
    run_command(a, "kill @e[type=pig]")

    # The tag, as DataFixerUpper takes it: a base that is missing or no number is 0, a modifier
    # that is not whole is left out and the others stay, an attribute named twice has the later
    # base and the modifiers of both.
    def made(attributes: str) -> str:
        summon(f'{{Tags:["probe"],attributes:{attributes}}}')
        shown_now = data("@e[tag=probe,limit=1]", "attributes")
        run_command(a, "kill @e[tag=probe]")
        return shown_now

    gravity = lambda rest: f'[{{id: "minecraft:gravity", {rest}}}]'    # noqa: E731
    assert made('[{id:"gravity",base:0.03d}]') == gravity("base: 0.03d")
    assert made('[{id:"minecraft:gravity"}]') == gravity("base: 0.0d")
    assert made('[{id:"minecraft:gravity",base:"heavy"}]') == gravity("base: 0.0d")
    assert made('[{id:"minecraft:gravity",base:1}]') == gravity("base: 1.0d")
    assert made('[{id:"Minecraft:Gravity",base:1d},{base:0.5d}]') == "[]"
    assert made('{}') == "[]" and made('5') == "[]" and made('[5]') == "[]"
    assert made('[{id:"minecraft:gravity",base:0.02d,modifiers:[{id:"probe:a",amount:0.01d,operation:"add_value"},'
                '{id:"probe:b",amount:1d,operation:"nonsense"},{id:"probe:c",amount:0.03d,operation:"add_value"},'
                '{id:"probe:d",amount:"much",operation:"add_value"},{amount:1d,operation:"add_value"}]}]') == gravity(
        'modifiers: [{amount: 0.01d, id: "probe:a", operation: "add_value"}, '
        '{amount: 0.03d, id: "probe:c", operation: "add_value"}], base: 0.02d')
    assert made('[{id:"minecraft:armor",base:1d,modifiers:[{id:"probe:x",amount:2d,operation:"add_value"}]},'
                '{id:"minecraft:armor",base:3d,modifiers:[{id:"y",amount:0.5f,operation:"add_multiplied_total"}]}]') == (
        '[{id: "minecraft:armor", modifiers: [{amount: 2.0d, id: "probe:x", operation: "add_value"}, '
        '{amount: 0.5d, id: "minecraft:y", operation: "add_multiplied_total"}], base: 3.0d}]')

    # Health: all it may have where the tag names none, and never more than that.
    def health(tag: str) -> str:
        summon(f'{{Tags:["probe"],{tag}}}')
        shown_now = data("@e[tag=probe,limit=1]", "Health")
        run_command(a, "kill @e[tag=probe]")
        return shown_now

    assert health('NoAI:1b') == "10.0f"
    assert health('attributes:[{id:"minecraft:max_health",base:40d}]') == "40.0f"
    assert health('attributes:[{id:"minecraft:max_health",base:40d}],Health:30f') == "30.0f"
    assert health('attributes:[{id:"minecraft:max_health",base:40d}],Health:50f') == "40.0f"
    assert health('attributes:[{id:"minecraft:max_health",base:4d}]') == "4.0f"
    assert health('attributes:[{id:"minecraft:max_health",base:4d}],Health:9f') == "4.0f"
    assert health('attributes:[{id:"minecraft:max_health",base:-60d}],Health:9f') == "1.0f"      # no attribute is less than its least

    # An entity of another size is not moved as one here: refused, as a baby is. A size of one is none.
    for scale in ('[{id:"minecraft:scale",base:2d}]', '[{id:"minecraft:scale",base:0.5d}]',
                  '[{id:"minecraft:scale",base:1d,modifiers:[{id:"probe:big",amount:1d,operation:"add_value"}]}]'):
        assert said(f"summon pig 8.5 -60 12.5 {{attributes:{scale}}}") == failure(
            "Entities of another size are not supported by this server yet"), scale
    assert made('[{id:"minecraft:scale",base:1d}]') == '[{id: "minecraft:scale", base: 1.0d}]'
    many = ",".join(f'{{id:"probe:a_modifier_with_a_long_name_{i}",amount:1d,operation:"add_value"}}' for i in range(150))
    assert said(f'summon pig 8.5 -60 12.5 {{attributes:[{{id:"minecraft:armor",modifiers:[{many}]}}]}}') == failure(
        "Entities with that many attribute modifiers are not supported by this server yet")

    # A mob that no tag describes was made as Mob.finalizeSpawn makes it: it follows a little
    # further, or less far, than its kind - by a modifier that is kept.
    assert said("summon pig 8.5 -60 12.5").get("translate") == "commands.summon.success"
    step_game(a, 1)
    drawn = re.fullmatch(r'\[\{id: "minecraft:follow_range", modifiers: \[\{amount: (-?[0-9.E-]+)d, id: "minecraft:random_spawn_bonus", '
                         r'operation: "add_multiplied_base"\}\], base: 16\.0d\}, \{id: "minecraft:movement_speed", base: 0\.25d\}\]',
                         data("@e[type=pig,limit=1]", "attributes"))
    assert drawn and abs(float(drawn.group(1))) < 0.11485000000000001, data("@e[type=pig,limit=1]", "attributes")
    run_command(a, "kill @e[type=pig]")

    # A player: its speed since its first tick, and how far it reaches and is seen since its own
    # tick looked (ServerPlayer.updatePlayerAttributes) - the bases alone: what a creative player
    # reaches further by is a modifier that is not kept.
    assert data("@s", "attributes") == ('[{id: "minecraft:block_interaction_range", base: 4.5d}, '
                                        '{id: "minecraft:entity_interaction_range", base: 3.0d}, '
                                        '{id: "minecraft:movement_speed", base: 0.10000000149011612d}, '
                                        '{id: "minecraft:waypoint_transmit_range", base: 6.0E7d}]')


@test()
def attributes_are_told(srv: Server):
    """update_attributes: a player is told its own attributes - all that clients are told of at
    all - with the update after they changed; who merely sees an entity is told the ones a
    client reads of what it sees (its size, how far its name shows, the most health it may have,
    how far it reaches with a brush), with the entity as it appears and when they change; and
    who looks through an entity is told what the entity's own client is."""
    A = mc.ATTRIBUTE
    SPEED, BLOCK_RANGE, ENTITY_RANGE, MAX_HEALTH = A["kMovementSpeed"], A["kBlockInteractionRange"], A["kEntityInteractionRange"], A["kMaxHealth"]
    walk = 0.10000000149011612
    sprint = ("minecraft:sprinting", 0.30000001192092896, 2)
    a = srv.client()
    ja = join(a, "Alice")
    a.send("player_loaded")
    ida = ja["login"]["entity_id"]
    settle(a, ticks=6)
    # Its first ticks: how far a creative player reaches (ServerPlayer.updatePlayerAttributes) and
    # its speed (LivingEntity.aiStep) - one packet, with its next update. What it transmits to a
    # locator bar is no client's business.
    creative = {SPEED: (walk, []), BLOCK_RANGE: (4.5, [("minecraft:creative_mode_block_range", 0.5, 0)]),
                ENTITY_RANGE: (3.0, [("minecraft:creative_mode_entity_range", 2.0, 0)])}
    assert a.attribute_log == [(ida, creative, False)], a.attribute_log
    assert a.own_attributes == creative

    # Bob comes: Alice appears to him with the one of those a client reads of another player.
    b = srv.client()
    jb = join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    idb = jb["login"]["entity_id"]
    settle(a, b, ticks=6)
    shown_range = {BLOCK_RANGE: creative[BLOCK_RANGE]}
    assert b.entities[ida].attributes == shown_range and a.entities[idb].attributes == shown_range
    assert b.attribute_log[0] == (ida, shown_range, True), b.attribute_log        # ...in the bundle she comes in
    assert [told for told in b.attribute_log if told[0] == idb] == [(idb, creative, False)]
    # (He appeared to her as he joined, before a tick of his had asked for any attribute: told since.)
    assert [told for told in a.attribute_log if told[0] == idb] == [(idb, shown_range, False)], a.attribute_log

    # Sprinting: a modifier on her speed, told to her - and to nobody else, who sees her sprint by her flags.
    def sprints(c: Client, eid: int, on: bool) -> None:
        c.send("player_command", varint(eid) + varint(1 if on else 2) + varint(0))

    mark_a, mark_b = len(a.attribute_log), len(b.attribute_log)
    sprints(a, ida, True)
    settle(a, b, ticks=4)
    assert a.attribute_log[mark_a:] == [(ida, {SPEED: (walk, [sprint])}, False)], a.attribute_log[mark_a:]
    assert b.attribute_log[mark_b:] == [] and b.entities[ida].data[D_FLAGS] == (BYTE, 0x08)
    sprints(a, ida, True)                     # again: setSprinting takes the modifier off and puts it on, and says so
    settle(a, b, ticks=4)
    sprints(a, ida, False)
    settle(a, b, ticks=4)
    assert a.attribute_log[mark_a + 1:] == [(ida, {SPEED: (walk, [sprint])}, False), (ida, {SPEED: (walk, [])}, False)]
    assert b.attribute_log[mark_b:] == []

    # Another game mode: she reaches less far, and both are told what each of them reads.
    mark_a, mark_b = len(a.attribute_log), len(b.attribute_log)
    def mode(line: str) -> None:        # (camera_packets: ticks that may bring what a game mode brings)
        srv.console(line)
        srv.wait_log("game mode to", since=len(srv.read_log()))
        for cl in (a, b):
            camera_packets(cl, 6)

    mode("gamemode survival Alice")
    assert a.attribute_log[mark_a:] == [(ida, {BLOCK_RANGE: (4.5, []), ENTITY_RANGE: (3.0, [])}, False)], a.attribute_log[mark_a:]
    assert b.attribute_log[mark_b:] == [(ida, {BLOCK_RANGE: (4.5, [])}, False)], b.attribute_log[mark_b:]
    mode("gamemode creative Alice")
    assert a.own_attributes == creative and b.entities[ida].attributes == shown_range

    # Mobs. One that is what its kind is puts no attribute on the wire; one with more health than
    # its kind appears with the most it may have and the health it has - and not with its gravity,
    # which nobody who sees it needs.
    mark_a = len(a.attribute_log)
    srv.console("summon pig 9.5 -60 9.5 {NoAI:1b}")
    srv.console('summon cow 11.5 -60 9.5 {NoAI:1b,attributes:[{id:"minecraft:max_health",base:40d},{id:"minecraft:gravity",base:0.02d}]}')
    settle(a, b, ticks=8)
    (pig,), (cow,) = of_type(a, "kPig"), of_type(a, "kCow")
    # (Twice, as from a vanilla server: with the cow as it appears - every attribute it has - and
    # with its next update, for the tag that made it left them changed.)
    assert a.attribute_log[mark_a:] == [(cow, {MAX_HEALTH: (40.0, [])}, True), (cow, {MAX_HEALTH: (40.0, [])}, False)], a.attribute_log[mark_a:]
    assert a.entities[cow].data[mc.DATA["kHealth"]] == (FLOAT, 40.0) and mc.DATA["kHealth"] not in a.entities[pig].data

    # Who looks through her - a spectator that clicked her - is told the rest at once, and from
    # then on what she is: her speed is what the field of view of such a camera is made of.
    mode("gamemode spectator Bob")
    mark_b = len(b.attribute_log)
    b.send("spectator_action", varint(ida + 1))
    camera_packets(b)
    settle(a, b, ticks=3)
    assert b.attribute_log[mark_b:] == [(ida, {SPEED: (walk, []), ENTITY_RANGE: creative[ENTITY_RANGE]}, False)], b.attribute_log[mark_b:]
    sprints(a, ida, True)
    settle(a, b, ticks=4)
    assert b.attribute_log[mark_b + 1:] == [(ida, {SPEED: (walk, [sprint])}, False)], b.attribute_log[mark_b + 1:]
    assert b.entities[ida].attributes[SPEED] == (walk, [sprint])
    # ...until he has his own eyes again.
    b.send("player_input", bytes([0x20]))
    camera_packets(b)
    b.send("player_input", bytes([0]))
    settle(a, b, ticks=3)
    mark_b = len(b.attribute_log)
    sprints(a, ida, False)
    settle(a, b, ticks=4)
    assert b.attribute_log[mark_b:] == [] and a.own_attributes[SPEED] == (walk, [])


@test()
def effects_are_given_and_taken(srv: Server):
    """/effect (EffectCommands) and what follows from an effect: the entity's own client is told
    of it (update_mob_effect, remove_mob_effect) and of the attributes it changes; whoever sees
    the entity is shown its particles, its glow and that it is not seen - by its data, nothing
    else; a stronger and shorter one lies over a weaker one and gives way to it; poison takes
    health tick by tick and regeneration gives it back. What a vanilla server sends for every
    way of writing the command is compared by tools/vanilla/command_probe.py."""
    E, A, D = mc.EFFECT, mc.ATTRIBUTE, mc.DATA
    SPEED = A["kMovementSpeed"]
    walk = 0.10000000149011612
    a, b = srv.client(), srv.client()
    a.ignore = b.ignore = {"player_info_update"}
    ja = join(a, "Alice")
    join(b, "Bob")
    a.send("player_loaded")
    b.send("player_loaded")
    settle(a, b, ticks=6)
    make_op(srv, a, "Alice")
    ida = ja["login"]["entity_id"]
    alice = player_name("Alice")

    def said(line: str, ticks: int = 3) -> dict:
        got = run_command(a, line, ticks=ticks)["said"]
        assert len(got) == 1, (line, got)
        return got[0]

    # Speed II for thirty seconds: her client is told of the effect (and that it is new: it fades
    # in), and of what it makes of her speed - a modifier the effect names, twice its amount.
    speed = tr("effect.minecraft.speed")
    assert said("effect give @s minecraft:speed 30 1") == tr("commands.effect.give.success.single", speed, alice, 30)
    settle(a, b, ticks=3)
    assert a.effect_log[0] == ("update", ida, E["kSpeed"], 1, 600, 2 | 4 | 8), a.effect_log
    amplifier, duration, flags = a.effects[ida][E["kSpeed"]]
    assert (amplifier, flags) == (1, 6) and duration == 600
    assert a.own_attributes[SPEED] == (walk, [("minecraft:effect.speed", 0.20000000298023224 * 2, 2)]), a.own_attributes[SPEED]
    # Bob is told nothing of her effects - he sees the swirl: one particle an effect, in its colour.
    assert b.effect_log == []
    assert b.entities[ida].data[D["kEffectParticles"]] == (mc.SERIALIZER["kParticles"], [(E["kColouredParticle"], 0xFF33EBFF)])
    # A shorter one of the same strength changes nothing: what she has outlasts it.
    assert said("effect give @s minecraft:speed 20 1") == failure(tr("commands.effect.give.failed"))
    # A stronger one for a shorter time lies over it; the weaker one comes back when that is over.
    mark = len(a.effect_log)
    assert said("effect give @s speed 1 3") == tr("commands.effect.give.success.single", speed, alice, 1)
    assert a.effect_log[mark] == ("update", ida, E["kSpeed"], 3, 20, 6)
    until(a, lambda _: a.effects[ida][E["kSpeed"]][0] == 1, ticks=60)
    assert 500 < a.effects[ida][E["kSpeed"]][1] < 600
    settle(a, b, ticks=3)
    assert a.own_attributes[SPEED][1] == [("minecraft:effect.speed", 0.20000000298023224 * 2, 2)]
    # Hidden particles hide the icon too; what glows glows for everyone, what is invisible is not seen.
    assert said("effect give @s glowing infinite 0 true") == tr("commands.effect.give.success.single", tr("effect.minecraft.glowing"), alice, 0)
    assert a.effects[ida][E["kGlowing"]] == (0, -1, 0)
    assert said("effect give @s invisibility 10").get("translate") == "commands.effect.give.success.single"
    settle(a, b, ticks=3)
    assert b.entities[ida].data[D_FLAGS][1] & 0x60 == 0x60
    assert [p for p, _ in b.entities[ida].data[D["kEffectParticles"]][1]] == [E["kColouredParticle"]] * 2   # (not the glow's: hidden)
    # One effect taken off, then all of them: the modifier goes with the effect, the flags with theirs.
    assert said("effect clear @s minecraft:invisibility") == tr("commands.effect.clear.specific.success.single", tr("effect.minecraft.invisibility"), alice)
    assert said("effect clear @s minecraft:invisibility") == failure(tr("commands.effect.clear.specific.failed"))
    assert said("effect clear") == tr("commands.effect.clear.everything.success.single", alice)
    settle(a, b, ticks=3)
    assert a.effects[ida] == {} and a.own_attributes[SPEED] == (walk, [])
    assert b.entities[ida].data[D_FLAGS][1] & 0x60 == 0 and b.entities[ida].data[D["kEffectParticles"]][1] == []
    assert said("effect clear @s") == failure(tr("commands.effect.clear.everything.failed"))
    wrong = run_command(a, "effect give @s minecraft:flying")["said"]
    assert wrong[0]["extra"][0] == tr("argument.resource.not_found", "minecraft:flying", "minecraft:mob_effect"), wrong

    # A mob: poison takes a point every twenty-fifth tick down to one, regeneration gives them back.
    srv.console("summon pig 9.5 -60 9.5 {NoAI:1b}")
    settle(a, b, ticks=8)
    (pig,) = of_type(a, "kPig")
    assert said("effect give @e[type=pig] poison 4 4").get("translate") == "commands.effect.give.success.single"
    until(a, lambda _: D_HEALTH in a.entities[pig].data and a.entities[pig].data[D_HEALTH][1] < 10.0, ticks=120)
    assert a.entities[pig].data[D["kEffectParticles"]][1] == [(E["kColouredParticle"], 0xFF87A363)]
    until(a, lambda _: a.entities[pig].data[D["kEffectParticles"]][1] == [], ticks=200)
    low = a.entities[pig].data[D_HEALTH][1]
    assert 1.0 <= low < 10.0, low
    assert said("effect give @e[type=pig] regeneration 5 5").get("translate") == "commands.effect.give.success.single"
    until(a, lambda _: a.entities[pig].data[D_HEALTH][1] == 10.0, ticks=200)
    # What it has is what it saves: the effect as a tag.
    assert said("effect give @e[type=pig] minecraft:slowness infinite 2 true").get("translate") == "commands.effect.give.success.single"
    got = said("data get entity @e[type=pig,limit=1] active_effects")
    assert "minecraft:slowness" in mc.snbt(got) or "slowness" in str(got), got
    # ...and an instant one is over with its tick.
    assert said("effect clear @e[type=pig] regeneration").get("translate") == "commands.effect.clear.specific.success.single"
    assert said("effect give @e[type=pig] instant_damage").get("translate") == "commands.effect.give.success.single"
    settle(a, b, ticks=10)
    assert a.entities[pig].data[D_HEALTH][1] == 4.0, a.entities[pig].data


@test()
def attribute_command(srv: Server):
    """/attribute (AttributeCommand): a base that is set, modifiers that are added and taken off,
    what each is worth - told to its own client as it changes, reached as far as it says, kept
    with the player when it leaves (but for the base of its speed, which is its abilities' again
    with every visit, as on a vanilla server). What a vanilla server answers to every way of
    writing it, right and wrong, is compared by tools/vanilla/command_probe.py."""
    A = mc.ATTRIBUTE
    SPEED, BLOCK_RANGE, LUCK = A["kMovementSpeed"], A["kBlockInteractionRange"], A["kLuck"]
    walk = 0.10000000149011612
    a = srv.client()
    ja = join(a, "Alice")
    a.send("player_loaded")
    settle(a, ticks=6)
    make_op(srv, a, "Alice")
    alice, speed = player_name("Alice"), tr("attribute.name.movement_speed")

    def said(line: str) -> dict:
        got = run_command(a, line)["said"]
        assert len(got) == 1, (line, got)
        return got[0]

    # How fast she is: the base, as it is given and as her client is told.
    assert said("attribute @s minecraft:movement_speed get") == tr("commands.attribute.value.get.success", speed, alice, walk)
    assert said("attribute @s minecraft:movement_speed base set 0.3") == tr("commands.attribute.base_value.set.success", speed, alice, 0.3)
    assert a.own_attributes[SPEED] == (0.3, [])
    assert said("attribute @s movement_speed get 10") == tr("commands.attribute.value.get.success", speed, alice, 0.3)
    # A modifier - permanent: kept with her - and what the attribute is worth with it.
    fast = ("probe:fast", 1.0, 2)
    assert said("attribute @s minecraft:movement_speed modifier add probe:fast 1 add_multiplied_total") == tr(
        "commands.attribute.modifier.add.success", "probe:fast", speed, alice)
    assert a.own_attributes[SPEED] == (0.3, [fast])
    assert said("attribute @s minecraft:movement_speed get") == tr("commands.attribute.value.get.success", speed, alice, 0.6)
    assert said("attribute @s minecraft:movement_speed modifier add probe:fast 2 add_value") == failure(
        tr("commands.attribute.failed.modifier_already_present", "probe:fast", speed, alice))
    assert said("attribute @s minecraft:movement_speed modifier value get probe:fast 3") == tr(
        "commands.attribute.modifier.value.get.success", "probe:fast", speed, alice, 1.0)
    assert said("attribute @s minecraft:movement_speed modifier remove probe:slow") == failure(
        tr("commands.attribute.failed.no_modifier", speed, alice, "probe:slow"))
    assert said("attribute @s minecraft:movement_speed base reset") == tr("commands.attribute.base_value.reset.success", speed, alice, walk)
    assert a.own_attributes[SPEED] == (walk, [fast])
    # What a player is not: a mob that follows.
    assert said("attribute @s minecraft:follow_range get") == failure(
        tr("commands.attribute.failed.no_attribute", alice, tr("attribute.name.follow_range")))
    assert run_command(a, "attribute @s minecraft:nonsense get")["said"][0] == failure(
        tr("argument.resource.not_found", "minecraft:nonsense", "minecraft:attribute"))
    # ...and what this server would only half do, it does not do.
    assert said("attribute @s minecraft:scale base set 2") == failure("Entities of another size are not supported by this server yet")
    assert said("attribute @s minecraft:scale modifier add probe:tall 1 add_value") == failure(
        "Entities of another size are not supported by this server yet")
    assert said("attribute @s minecraft:scale base set 1") == tr("commands.attribute.base_value.set.success", tr("attribute.name.scale"), alice, 1.0)
    # The most a player may have of health is an attribute like any other: more of it heals nothing,
    # less cuts what it has (LivingEntity.onAttributeUpdated, with its next tick).
    health = tr("attribute.name.max_health")
    assert said("attribute @s minecraft:max_health base set 40") == tr("commands.attribute.base_value.set.success", health, alice, 40.0)
    settle(a)
    assert a.health == 20.0
    assert said("attribute @s minecraft:max_health base set 12") == tr("commands.attribute.base_value.set.success", health, alice, 12.0)
    settle(a)
    assert a.health == 12.0
    for i in range(200):        # (no end of modifiers: one packet names them all)
        line = f"attribute @s minecraft:luck modifier add probe:a_modifier_with_a_long_name_{i} 1 add_value"
        if said(line) != tr("commands.attribute.modifier.add.success", f"probe:a_modifier_with_a_long_name_{i}", tr("attribute.name.luck"), alice):
            assert said(line) == failure("An entity cannot carry that many attribute modifiers on this server")
            break
    else:
        raise AssertionError("no end to the modifiers of one entity")
    assert 100 < i < 200 and len(a.own_attributes[LUCK][1]) == i

    # How far she reaches is the attribute's to say (ServerGamePacketListenerImpl.handleUseItemOn:
    # within blockInteractionRange() and one block more): a creative player's, five blocks.
    give(a, 36, I["kStone"], 64)
    a.send("move_player_pos_rot", struct.pack(">dddffB", 8.5, -60.0, 8.5, 0.0, 0.0, 1))
    settle(a)
    click(a, (8, -61, 13), 1, seq=1)                 # five blocks off: within reach
    assert collect(a).get((8, -60, 13)) == mc.BLOCK["kStone"]
    assert said("attribute @s minecraft:block_interaction_range base set 1") == tr(
        "commands.attribute.base_value.set.success", tr("attribute.name.block_interaction_range"), alice, 1.0)
    assert a.own_attributes[BLOCK_RANGE] == (1.0, [("minecraft:creative_mode_block_range", 0.5, 0)])
    click(a, (8, -61, 14), 1, seq=2)                 # ...and no more
    assert (8, -60, 14) not in collect(a)
    assert said("attribute @s minecraft:block_interaction_range base set 12") == tr(
        "commands.attribute.base_value.set.success", tr("attribute.name.block_interaction_range"), alice, 12.0)
    click(a, (8, -61, 19), 1, seq=3)                 # eleven blocks off
    assert collect(a).get((8, -60, 19)) == mc.BLOCK["kStone"]

    # A mob: its health under the most it may have, once it has ticked (LivingEntity.onAttributeUpdated).
    run_command(a, 'summon pig 10.5 -60 8.5 {Tags:["probe"],' + NO_SPEED + '}')
    pig, health = "@e[tag=probe,limit=1]", tr("attribute.name.max_health")
    assert said(f"attribute {pig} minecraft:max_health base set 4")["translate"] == "commands.attribute.base_value.set.success"
    settle(a, ticks=3)
    (pig_id,) = of_type(a, "kPig")
    assert a.entities[pig_id].attributes[A["kMaxHealth"]] == (4.0, []) and a.entities[pig_id].data[D_HEALTH] == (FLOAT, 4.0)
    assert said(f"attribute {pig} minecraft:max_health base set 40")["with"][0] == health
    settle(a, ticks=3)
    assert a.entities[pig_id].attributes[A["kMaxHealth"]] == (40.0, []) and a.entities[pig_id].data[D_HEALTH] == (FLOAT, 4.0)
    assert said("attribute @e[type=item,limit=1] minecraft:gravity get") == failure(tr("argument.entity.notfound.entity"))

    # She leaves and comes back: the modifiers that were hers are hers, the base of her speed is
    # her abilities' again - and of what she reaches by, her own.
    a.close()
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a, ticks=6)
    assert a.own_attributes[SPEED] == (walk, [fast]), a.own_attributes[SPEED]
    assert a.own_attributes[BLOCK_RANGE] == (12.0, [("minecraft:creative_mode_block_range", 0.5, 0)])
    assert len(a.own_attributes[LUCK][1]) == i


@test()
def water_spreads(srv: Server):
    """Water flows (FlowingFluid.tick): from a source a block every five game ticks, a level less
    each block, seven blocks far on flat ground - a diamond of 113 cells. With the source gone it
    drains, every cell finding in its turn that nothing feeds it."""
    a = wet_start(srv)
    water, source = mc.BLOCK["kWater"], (8, -60, 12)
    got = run_command(a, "setblock 8 -60 12 water")
    assert got["said"] == [tr("commands.setblock.success", 8, -60, 12)] and got["blocks"] == {source: water}, got
    assert step_game(a, 4) == {}                    # WaterFluid.getTickDelay: five ticks a step
    assert step_game(a, 1) == {pos: water + 1 for pos in ring(source, 1)}
    for d in range(2, 8):
        assert step_game(a, 5) == {pos: water + d for pos in ring(source, d)}, d
    assert step_game(a, 20) == {}                   # one level left gives none away: it ends there
    # /fill sets water as /setblock does, and water set beside water is water: nothing to flow.
    assert run_command(a, "fill 8 -60 12 8 -60 12 water")["said"] == [failure(tr("commands.fill.failed"))]
    # The source goes: what it fed sinks and dries up, from the middle outwards - the middle
    # last, into which the water beside it flows back until that is gone too.
    assert run_command(a, "setblock 8 -60 12 air")["blocks"] == {source: AIR}
    wet = {pos for d in range(0, 8) for pos in ring(source, d)}
    drained = step_game(a, 150)
    assert drained == {pos: AIR for pos in wet}, {p: s for p, s in drained.items() if s != AIR}
    assert step_game(a, 20) == {}


@test()
def water_finds_the_hole(srv: Server):
    """Water goes to the nearest way down within its reach, and nowhere else (FlowingFluid.getSpread);
    over the hole it falls - a falling column, which is not a source - and does not spread from there."""
    a = wet_start(srv)
    water = mc.BLOCK["kWater"]
    run_command(a, "setblock 11 -61 12 air")        # a hole in the ground, three blocks east
    run_command(a, "setblock 8 -60 12 water")
    assert step_game(a, 5) == {(9, -60, 12): water + 1}
    assert step_game(a, 5) == {(10, -60, 12): water + 2}
    assert step_game(a, 5) == {(11, -60, 12): water + 3}
    assert step_game(a, 5) == {(11, -61, 12): water + 8}    # down: level 8 is "falling"
    assert step_game(a, 30) == {}
    # The hole is filled in under it: now the water spreads as on flat ground, from where it stands.
    assert run_command(a, "setblock 11 -61 12 stone")["blocks"] == {(11, -61, 12): mc.BLOCK["kStone"]}
    got = step_game(a, 5)
    assert got == {(12, -60, 12): water + 4, (11, -60, 11): water + 4, (11, -60, 13): water + 4}, got


def water_between_two_sources(srv: Server, converts: bool) -> None:
    a = wet_start(srv)
    water = mc.BLOCK["kWater"]
    run_command(a, "setblock 8 -60 12 water")
    run_command(a, "setblock 10 -60 12 water")
    between = water if converts else water + 1
    assert step_game(a, 5) == {(9, -60, 12): between} | {
        pos: water + 1 for pos in ((8, -60, 11), (8, -60, 13), (7, -60, 12), (10, -60, 11), (10, -60, 13), (11, -60, 12))}
    # What lies beside the cell between them is fed by a source - or is two blocks from one.
    got = step_game(a, 5)
    assert (got[(9, -60, 11)], got[(9, -60, 13)]) == ((water + 1,) * 2 if converts else (water + 2,) * 2), got


@test()
def water_makes_a_source(srv: Server):
    """Between two sources, over solid ground, water becomes a source itself (FlowingFluid.getNewLiquid)."""
    water_between_two_sources(srv, True)


@test(water_source_conversion="false")
def water_source_conversion_off(srv: Server):
    """water-source-conversion=false (the game rule of that name): it flows, and is no source."""
    water_between_two_sources(srv, False)


@test()
def water_washes_away(srv: Server):
    """What gives way to a fluid is washed away by it: it drops what it would to an empty hand, with
    no sound and no particles of a block breaking (WaterFluid.beforeDestroyingBlock) - a torch, a
    flower, petals. A slab holds its ground, and stays dry."""
    a = wet_start(srv)
    water = mc.BLOCK["kWater"]
    for line in ("setblock 9 -60 12 torch", "setblock 7 -60 12 dandelion", "setblock 8 -60 11 pink_petals[flower_amount=3]",
                 "setblock 8 -60 13 oak_slab"):
        run_command(a, line)
    run_command(a, "setblock 8 -60 12 water")
    assert step_game(a, 5) == {(9, -60, 12): water + 1, (7, -60, 12): water + 1, (8, -60, 11): water + 1}
    a.ticks(3)
    dropped = sorted((e.data[D_ITEM][1][0], e.data[D_ITEM][1][1]) for e in of_type(a, "kItem").values())
    assert dropped == sorted([(I["kTorch"], 1), (I["kDandelion"], 1), (I["kPinkPetals"], 3)]), dropped
    assert not a.level_events
    # On: round the slab, not into it.
    got = step_game(a, 5)
    assert (8, -60, 13) not in got and got[(9, -60, 13)] == water + 2 and got[(7, -60, 13)] == water + 2, got


@test()
def waterlogged_water_flows(srv: Server):
    """The water in a block that holds it (SimpleWaterloggedBlock) is a source where the block
    stands: it is ticked when the block's shape is asked, flows out where the block's shape lets
    it - a bottom slab to its sides, a top slab downwards too - and what a broken block leaves is
    water that flows. Where a source would form, a dry block that can hold one is waterlogged."""
    a = wet_start(srv)
    water = mc.BLOCK["kWater"]
    # A wet fence, broken at once: its water is left, and flows.
    fence = (9, -60, 9)
    assert run_command(a, "setblock 9 -60 9 oak_fence[waterlogged=true]")["blocks"] == {fence: cross("kOakFence", "", True)}
    dig(a, fence, seq=1)
    assert collect(a) == {fence: water}
    assert step_game(a, 5) == {pos: water + 1 for pos in ring(fence, 1)}
    # A wet bottom slab, set by a command: the water leaves it sideways, and the slab stays wet.
    at = (-10, -60, 12)
    assert run_command(a, "setblock -10 -60 12 oak_slab[waterlogged=true]")["blocks"] == {at: slab("kOakSlab", "bottom", True)}
    got = step_game(a, 5)
    assert at not in got and all(got[pos] == water + 1 for pos in ring(at, 1)), got
    # A wet top slab a block up: its water falls out of it, and spreads where it lands.
    run_command(a, "setblock 20 -59 0 oak_slab[type=top,waterlogged=true]")
    got = step_game(a, 5)
    assert got[(20, -60, 0)] == water + 8 and not any(pos in got for pos in ring((20, -59, 0), 1)), got
    got = step_game(a, 5)
    assert all(got[pos] == water + 1 for pos in ring((20, -60, 0), 1)), got
    # Dry stairs between two sources: the source that would form there is in the stairs.
    for line in ("setblock 21 -60 20 oak_stairs", "setblock 20 -60 20 water", "setblock 22 -60 20 water"):
        run_command(a, line)
    got = step_game(a, 5)
    assert got[(21, -60, 20)] == stairs("kOakStairs", "north", "bottom", "straight", True), got
    # ...and what /fill sets wet is wet.
    got = run_command(a, "fill -20 -60 -20 -19 -60 -20 oak_slab[waterlogged=true]")
    assert got["said"] == [tr("commands.fill.success", 2)], got
    assert got["blocks"] == {(-20, -60, -20): slab("kOakSlab", "bottom", True), (-19, -60, -20): slab("kOakSlab", "bottom", True)}


@test()
def sponge_absorbs(srv: Server):
    """A sponge takes up the water around it when it is placed and when water comes beside it
    (SpongeBlock.tryAbsorbWater), and is a wet sponge then - with the sound of it. With no
    water in reach it stays what it is."""
    a = wet_start(srv)
    water, sponge, wet = mc.BLOCK["kWater"], mc.BLOCK["kSponge"], mc.BLOCK["kWetSponge"]
    absorb = mc.SOUND["kBlockSpongeAbsorb"]
    assert run_command(a, "setblock 8 -60 12 sponge")["blocks"] == {(8, -60, 12): sponge}
    assert not a.sounds
    # Water set beside it: gone the moment it comes.
    got = run_command(a, "setblock 9 -60 12 water")
    assert got["said"] == [tr("commands.setblock.success", 9, -60, 12)], got
    assert got["blocks"] == {(8, -60, 12): wet, (9, -60, 12): AIR}, got
    assert a.sounds == [(absorb, 4, (8.5, -59.5, 12.5), 1.0, 1.0)], a.sounds
    # A wet sponge takes nothing more.
    assert run_command(a, "setblock 8 -60 13 water")["blocks"] == {(8, -60, 13): water}
    run_command(a, "setblock 8 -60 13 air")
    # A sponge set over a trench of three sources, with a wet slab at its end: all of it, and the slab is dry.
    for line in ("fill 0 -61 14 2 -61 14 water", "setblock 3 -61 14 oak_slab[waterlogged=true]"):
        run_command(a, line)
    got = run_command(a, "setblock 1 -60 14 sponge")
    assert got["blocks"] == {(1, -60, 14): wet, (0, -61, 14): AIR, (1, -61, 14): AIR, (2, -61, 14): AIR,
                             (3, -61, 14): slab("kOakSlab", "bottom", False)}, got
    assert [snd[:3] for snd in a.sounds[1:]] == [(absorb, 4, (1.5, -59.5, 14.5))], a.sounds
    assert step_game(a, 12) == {}                   # nothing is left to flow


@test()
def corals_live_in_water(srv: Server):
    """A coral lives while water touches it - in its block or beside it - and is its dead block three to five
    seconds after the last of it went (CoralBlock, BaseCoralPlantTypeBlock.tryScheduleDieTick). The plant and the
    fan stand on a whole face and are wet where they are put into water; a fan's item hangs it on a wall."""
    a = wet_start(srv)
    B = mc.BLOCK

    def put(pos: tuple, line: str) -> dict:
        return run_command(a, f"setblock {pos[0]} {pos[1]} {pos[2]} {line}")["blocks"]

    def dies(pos: tuple, dead: int) -> None:      # "60 + random.nextInt(40)" ticks on
        assert step_game(a, 59) == {}
        assert step_game(a, 41) == {pos: dead}

    # A block of coral in the dry.
    assert put((8, -60, 12), "tube_coral_block") == {(8, -60, 12): B["kTubeCoralBlock"]}
    dies((8, -60, 12), B["kDeadTubeCoralBlock"])
    # One beside water (a source in the ground, which goes nowhere) lives - until the water is gone.
    put((12, -61, 12), "water")
    put((13, -61, 12), "brain_coral_block")
    assert step_game(a, 120) == {}
    put((12, -61, 12), "stone")
    dies((13, -61, 12), B["kDeadBrainCoralBlock"])
    # By hand, in the dry: the plant stands on the grass, not wet (`waterlogged`: true, false), and dies so.
    give(a, 36, I["kFireCoral"], 8)
    give(a, 37, I["kHornCoralFan"], 8)
    give(a, 38, I["kTubeCoralBlock"], 8)
    click(a, (8, -61, 14), 1, seq=1)
    assert shows(collect(a), {(8, -60, 14): B["kFireCoral"] + 1})
    dies((8, -60, 14), B["kDeadFireCoral"] + 1)
    # ...and into a source of water: wet, and alive.
    put((10, -61, 12), "water")
    click(a, (10, -62, 12), 1, seq=2)
    assert shows(collect(a), {(10, -61, 12): B["kFireCoral"]})
    assert step_game(a, 120) == {}
    # Nothing holds a coral on a coral.
    click(a, (8, -60, 14), 1, seq=3)
    assert collect(a).get((8, -59, 14), AIR) == AIR
    # A fan: on the ground it stands; against the side of a stone it is the wall fan, turned away from the stone
    # (`facing`: north, south, west, east). Both die where they are, the wall fan turned as it was.
    put((8, -60, 10), "stone")
    a.send("set_carried_item", struct.pack(">h", 1))
    click(a, (6, -61, 12), 1, seq=4)
    click(a, (8, -60, 10), 5, seq=5, cursor=(1.0, 0.5, 0.5))
    wall = B["kHornCoralWallFan"] + 3 * 2 + 1
    assert shows(collect(a), {(6, -60, 12): B["kHornCoralFan"] + 1, (9, -60, 10): wall})
    got = step_game(a, 59)
    assert got == {}, got
    assert step_game(a, 41) == {(6, -60, 12): B["kDeadHornCoralFan"] + 1, (9, -60, 10): B["kDeadHornCoralWallFan"] + 3 * 2 + 1}
    # The stone goes: the dead wall fan breaks, seen and heard.
    events = len(a.level_events)
    assert put((8, -60, 10), "air") == {(8, -60, 10): AIR, (9, -60, 10): AIR}
    assert a.level_events[events:] == [(DESTROY_BLOCK, (9, -60, 10), B["kDeadHornCoralWallFan"] + 3 * 2 + 1, False)]
    # A block of coral placed by hand asks for its tick before it is there (CoralBlock.getStateForPlacement).
    a.send("set_carried_item", struct.pack(">h", 2))
    click(a, (6, -61, 10), 1, seq=6)
    assert shows(collect(a), {(6, -60, 10): B["kTubeCoralBlock"]})
    dies((6, -60, 10), B["kDeadTubeCoralBlock"])


@test()
def seagrass_and_sea_pickles(srv: Server):
    """Seagrass is planted only in water that fills its place, and bone meal makes it the tall one; sea pickles
    lie up to four in a block, wet in a source of water - and bone meal on a wet one on coral makes four of it
    and more around. Bone meal on the ground under water grows seagrass (BoneMealItem.growWaterPlant)."""
    a = wet_start(srv)
    B = mc.BLOCK

    def put(pos: tuple, line: str) -> dict:
        return run_command(a, f"setblock {pos[0]} {pos[1]} {pos[2]} {line}")["blocks"]

    give(a, 36, I["kSeagrass"], 8)
    give(a, 37, I["kSeaPickle"], 8)
    give(a, 38, I["kBoneMeal"], 64)
    # Seagrass: not in the dry; into a source in the ground.
    click(a, (8, -61, 14), 1, seq=1)
    assert collect(a).get((8, -60, 14), AIR) == AIR
    put((8, -61, 12), "water")
    click(a, (8, -62, 12), 1, seq=2)
    assert shows(collect(a), {(8, -61, 12): B["kSeagrass"]})
    # Bone meal: nothing without water on it; with it, the tall one (`half`: upper, lower).
    a.send("set_carried_item", struct.pack(">h", 2))
    click(a, (8, -61, 12), 1, seq=3)
    assert collect(a).get((8, -61, 12), B["kSeagrass"]) == B["kSeagrass"] and not a.level_events
    put((8, -60, 12), "water")
    click(a, (8, -61, 12), 1, seq=4)
    assert shows(collect(a), {(8, -61, 12): B["kTallSeagrass"], (8, -60, 12): B["kTallSeagrass"] - 1})
    assert a.level_events == [(1505, (8, -61, 12), 15, False)], a.level_events
    # What it stood on goes: both halves, and water is left where they were.
    got = put((8, -62, 12), "air")
    assert got[(8, -61, 12)] == B["kWater"] and got[(8, -60, 12)] == B["kWater"], got
    for line in ("fill 8 -62 12 8 -60 12 stone", "fill 8 -61 12 8 -60 12 air", "setblock 8 -61 12 grass_block"):
        run_command(a, line)

    # Sea pickles (`pickles` 1..4, `waterlogged`: true, false): one, and three more onto it; a fifth goes nowhere.
    a.send("set_carried_item", struct.pack(">h", 1))
    pickle = B["kSeaPickle"]
    click(a, (10, -61, 12), 1, seq=5)
    assert shows(collect(a), {(10, -60, 12): pickle + 1})
    for more in (1, 2, 3):
        click(a, (10, -60, 12), 1, seq=5 + more)
        assert shows(collect(a), {(10, -60, 12): pickle + 2 * more + 1})
    click(a, (10, -60, 12), 1, seq=9)
    got = collect(a)
    assert got.get((10, -60, 12), pickle + 7) == pickle + 7 and got.get((10, -59, 12), AIR) == AIR, got
    # Into a source: wet.
    put((6, -61, 12), "water")
    click(a, (6, -62, 12), 1, seq=10)
    assert shows(collect(a), {(6, -61, 12): pickle})
    # Bone meal on a wet one on a block of coral, in a pool over coral: four, and more of them around.
    run_command(a, "fill 6 -62 8 10 -62 10 tube_coral_block")
    run_command(a, "fill 6 -61 8 10 -61 10 water")
    put((8, -61, 9), "sea_pickle")
    a.send("set_carried_item", struct.pack(">h", 2))
    events = len(a.level_events)
    click(a, (8, -61, 9), 1, seq=11)
    got = collect(a)
    assert got.pop((8, -61, 9)) == pickle + 6 and got.pop((8, -60, 9), AIR) == AIR, got   # (the click's two blocks, told anew)
    assert a.level_events[events:] == [(1505, (8, -61, 9), 15, False)]
    assert all(abs(x - 8) + abs(z - 9) <= 2 and y == -61 and state in (pickle, pickle + 2, pickle + 4, pickle + 6)
               for (x, y, z), state in got.items()), got
    # A dry one takes none.
    events = len(a.level_events)
    click(a, (10, -60, 12), 1, seq=12)
    assert collect(a).get((10, -60, 12), pickle + 7) == pickle + 7 and len(a.level_events) == events

    # Bone meal on the ground under water: seagrass where it was used, and around (the plains make no coral).
    run_command(a, "fill 4 -62 2 12 -62 6 stone")
    run_command(a, "fill 4 -61 2 12 -61 6 water")
    events = len(a.level_events)
    click(a, (8, -62, 5), 1, seq=13)
    got = collect(a)
    assert got.get((8, -61, 5)) == B["kSeagrass"] and got.pop((8, -62, 5)) == B["kStone"], got
    assert all(state == B["kSeagrass"] for state in got.values()) and len(got) > 3, got
    assert a.level_events[events:] == [(1505, (8, -61, 5), 15, False)]


@test()
def bubble_columns(srv: Server):
    """A source of water over soul sand is a column of bubbles a second on, and so is every source over it; the
    column is what the block under it makes it - five ticks after that changed: bubbles that drag down over
    magma, water again over stone (LiquidBlock.tick, BubbleColumnBlock.updateColumn)."""
    a = wet_start(srv)
    B = mc.BLOCK
    up, down, water = B["kBubbleColumn"] + 1, B["kBubbleColumn"], B["kWater"]      # `drag`: true, false
    shaft = [(8, y, 12) for y in (-60, -59, -58)]
    for line in ("fill 7 -60 11 9 -58 13 stone", "setblock 8 -61 12 soul_sand", "fill 8 -60 12 8 -58 12 water"):
        run_command(a, line)
    assert step_game(a, 19) == {}
    assert step_game(a, 1) == {pos: up for pos in shaft}
    assert step_game(a, 40) == {}
    run_command(a, "setblock 8 -61 12 magma_block")
    assert step_game(a, 4) == {}
    assert step_game(a, 1) == {pos: down for pos in shaft}
    # A source set onto the column is of it five ticks on; water that is no source is not.
    run_command(a, "setblock 8 -57 12 stone")
    assert run_command(a, "setblock 8 -57 12 water")["blocks"] == {(8, -57, 12): water}
    got = step_game(a, 5)
    assert got.get((8, -57, 12)) == down, got
    run_command(a, "fill 7 -57 11 9 -57 13 stone")
    run_command(a, "setblock 8 -61 12 stone")
    assert step_game(a, 4) == {}
    assert step_game(a, 1) == {pos: water for pos in shaft}
    assert step_game(a, 40) == {}
    # /setblock sets one anywhere; where nothing makes bubbles it is water five ticks after it hears of a change.
    assert run_command(a, "setblock 8 -60 12 bubble_column[drag=false]")["blocks"] == {(8, -60, 12): up}
    run_command(a, "setblock 8 -61 12 dirt")
    assert step_game(a, 5) == {(8, -60, 12): water}


@test()
def frosted_ice_melts(srv: Server):
    """Frosted ice is an age older every second or two where it is light, and water after its fourth; one that
    hears the ice beside it go, with fewer than two of its kind left around it, melts at once (FrostedIceBlock.tick,
    neighborChanged)."""
    a = wet_start(srv)
    B = mc.BLOCK
    ice, water = B["kFrostedIce"], B["kWater"]
    run_command(a, "time set 6000")
    at = (8, -61, 12)                                   # in the ground: the water it leaves stays where it is
    assert run_command(a, "setblock 8 -61 12 frosted_ice")["blocks"] == {at: ice}
    assert step_game(a, 59) == {}                       # "Mth.nextInt(random, 60, 120)" until its first tick
    ages = []
    for _ in range(40):
        got = step_game(a, 10)
        assert set(got) <= {at}, got
        ages += list(got.values())
        if water in ages:
            break
    assert ages == [ice + 1, ice + 2, ice + 3, water], ages
    assert step_game(a, 60) == {}
    # One that hears the ice beside it go, with fewer than two of its kind left around it, melts at once. A change
    # is "the block beside you is now this" from /setblock and /fill, as in vanilla: the second of two set side
    # by side melts the first, which melts the second - and a row that is filled is water as it is filled.
    assert run_command(a, "setblock 4 -61 9 frosted_ice")["blocks"] == {(4, -61, 9): ice}
    assert run_command(a, "setblock 5 -61 9 frosted_ice")["blocks"] == {(4, -61, 9): water, (5, -61, 9): water}
    assert run_command(a, "fill 10 -61 9 12 -61 9 frosted_ice")["blocks"] == {(x, -61, 9): water for x in (10, 11, 12)}
    # Two by two it stands (each has two of its kind beside it) until its ticks take it.
    plate = {(x, -61, z): ice for x in (3, 4) for z in (4, 5)}
    assert run_command(a, "fill 3 -61 4 4 -61 5 frosted_ice")["blocks"] == plate
    seen: dict = {}
    for _ in range(12):
        seen.update(step_game(a, 100))
        if all(seen.get(pos) == water for pos in plate):
            break
    else:
        raise AssertionError(f"twelve hundred ticks and ice is left: {seen}")
    # In the dark it stays as it is: under a roof, at night.
    run_command(a, "time set 18000")
    run_command(a, "fill 11 -60 11 13 -60 13 stone")
    assert run_command(a, "setblock 12 -61 12 frosted_ice")["blocks"] == {(12, -61, 12): ice}
    assert step_game(a, 150) == {}


@test()
def powder_snow(srv: Server):
    """Powder snow is placed out of its bucket (SolidBucketItem) with the bucket's own sound. To an armor stand it
    is nothing - it sinks to the ground under it - but one in leather boots stands on it, and so does a block that
    falls (PowderSnowBlock.getCollisionShape: who asks; the unit test replays a vanilla server's recording of it)."""
    a, b = srv.client(), srv.client()
    join(a, "Alice")
    jb = join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    walk(b, jb, 8.5, 20.5, 10)
    settle(a, b)
    make_op(srv, a, "Alice")
    assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
    snow = mc.BLOCK["kPowderSnow"]
    give(a, 36, I["kPowderSnowBucket"])
    click(a, (8, -61, 12), 1, seq=1)
    assert shows(collect(a), {(8, -60, 12): snow})
    assert collect(b) == {(8, -60, 12): snow, (8, -61, 12): mc.BLOCK["kGrassBlock"] - 1}     # (and the grass under it is snowy)
    settle(a, b)
    # ("level.playSound(player, pos, getPlaceSound(state), BLOCKS, (volume + 1) / 2, pitch * 0.8)": to the others)
    assert [snd[:2] + snd[3:] for snd in b.sounds] == [(mc.SOUND["kItemBucketEmptyPowderSnow"], 4, 1.0, 0.800000011920929)], b.sounds
    assert not a.sounds
    # A drift of it two deep, and above it: an armor stand, one in leather boots, sand.
    run_command(a, "fill 2 -60 2 6 -59 6 powder_snow")

    def said(line: str) -> dict:
        got = run_command(a, line)["said"]
        assert len(got) == 1, (line, got)
        return got[0]

    def height(tag: str) -> float:
        m = said(f"data get entity @e[tag={tag},limit=1] Pos[1]")
        assert m.get("translate") == "commands.data.entity.query", m
        return tag_numbers(shown(m["with"][-1]))[0]

    for line in ('summon armor_stand 3.5 -57.5 3.5 {Tags:["bare"]}',
                 'summon armor_stand 5.5 -57.5 5.5 {Tags:["shod"],equipment:{feet:{id:"minecraft:leather_boots",count:1}}}',
                 "setblock 3 -56 5 sand"):
        run_command(a, line)
    blocks = step_game(a, 100)
    assert height("bare") == -60.0, "it sank through two blocks of snow to the grass"
    assert height("shod") == -58.0, "it stands on the snow"
    assert blocks.get((3, -58, 5)) == mc.BLOCK["kSand"] and (3, -59, 5) not in blocks, blocks


@test()
def conduit():
    """A conduit in water, inside a ring of prismarine, wakes at its next look - every fortieth tick of the game -
    and gives those in the water conduit power; inside all three rings it hunts what is hostile and in the water:
    four points of magic a look, and whom it hunts is what it tells its viewers and what it keeps
    (ConduitBlockEntity.serverTick). Without water all about it, it sleeps again."""
    world = tempfile.mkdtemp(prefix="world-conduit-")
    srv = None
    try:
        srv = Server(EXE, world=world)
        a = srv.client()
        ja = join(a, "Alice", view=3)
        a.send("player_loaded")
        settle(a)
        make_op(srv, a, "Alice")
        assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
        S, at, middle = mc.SOUND, (16, -54, 16), (16.5, -53.5, 16.5)

        def said(line: str) -> dict:
            got = run_command(a, line)["said"]
            assert len(got) == 1, (line, got)
            return got[0]

        def heard(since: int) -> list:
            return [snd[0] for snd in a.sounds[since:] if snd[1] == 4 and snd[2] == middle and snd[3:] == (1.0, 1.0)]

        def ring(axis: int) -> None:      # the sixteen blocks two away from it, around one axis
            for u in range(-2, 3):
                for v in range(-2, 3):
                    if max(abs(u), abs(v)) == 2:
                        pos = [at[0], at[1], at[2]]
                        pos[(axis + 1) % 3] += u
                        pos[(axis + 2) % 3] += v
                        run_command(a, "setblock %d %d %d prismarine" % tuple(pos))

        # A tank of glass full of water, the conduit in the middle of it: nothing, until it has a ring.
        for line in ("fill 12 -59 12 20 -49 20 glass", "fill 13 -58 13 19 -50 19 water"):
            run_command(a, line)
        assert run_command(a, "setblock 16 -54 16 conduit")["blocks"] == {at: mc.BLOCK["kConduit"]}
        mark = len(a.sounds)
        step_game(a, 40)
        assert heard(mark) == []
        ring(0)
        mark = len(a.sounds)
        step_game(a, 40)
        assert S["kBlockConduitActivate"] in heard(mark) and S["kBlockConduitAmbientShort"] in heard(mark), a.sounds[mark:]
        # Alice in the water: conduit power, thirteen seconds of it, ambient. A zombie in the water: left alone,
        # with one ring.
        assert len(run_command(a, "tp 16.5 -57.5 18.5", ticks=6)["teleports"]) == 1
        # (A zombie thinks: one that is to stay where the conduit finds it has no speed.)
        run_command(a, "summon zombie 16.5 -58 14.5 {" + NO_SPEED + "}")
        step_game(a, 40)
        amplifier, duration, flags = a.effects[ja["login"]["entity_id"]][mc.EFFECT["kConduitPower"]]
        assert amplifier == 0 and 200 < duration <= 260 and flags == 1 | 2 | 4, (amplifier, duration, flags)
        health = lambda: tag_numbers(shown(said("data get entity @e[type=zombie,limit=1] Health")["with"][-1]))[0]
        assert health() == 20.0
        assert "Target" not in shown(said("data get block 16 -54 16")["with"][-1])
        # All three rings - forty-two blocks: it hunts.
        ring(1)
        ring(2)
        mark = len(a.sounds)
        step_game(a, 40)
        assert health() == 16.0
        assert any(snd[0] == S["kBlockConduitAttackTarget"] and snd[1] == 4 for snd in a.sounds[mark:]), a.sounds[mark:]
        hunted = shown(said("data get block 16 -54 16")["with"][-1])
        assert re.search(r"Target: \[I; -?\d+, -?\d+, -?\d+, -?\d+\]", hunted) and 'id: "minecraft:conduit"' in hunted, hunted
        step_game(a, 40)
        assert health() == 12.0

        # It is kept with whom it hunts, and hunts on.
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = Server(EXE, world=world)
        c = srv.client()
        join(c, "Carol", view=3)
        c.send("player_loaded")
        settle(c, ticks=4)
        mark = len(srv.read_log())
        srv.console("data get block 16 -54 16")
        kept = srv.wait_log("16, -54, 16 has the following block data", since=mark)[mark:]
        assert re.search(r"Target: \[I; -?\d+", kept), kept
        make_op(srv, c, "Carol")
        a = c
        until(c, lambda _: health() < 12.0, ticks=200)
        # A stone in the water about it: at its next look it is asleep, and hunts nobody.
        run_command(c, "tick freeze")
        run_command(c, "setblock 16 -53 16 stone")
        mark = len(c.sounds)
        step_game(c, 40)
        assert S["kBlockConduitDeactivate"] in heard(mark), c.sounds[mark:]
        left = health()
        step_game(c, 80)
        assert health() == left
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


LAVA_FIZZ = 1501    # LevelEvent.LAVA_FIZZ


@test()
def lava_flows(srv: Server):
    """Lava is water at a pace of its own (LavaFluid): a block every thirty game ticks, two levels
    less each block - three blocks from its source, and no further."""
    a = wet_start(srv)
    lava, source = mc.BLOCK["kLava"], (8, -60, 12)
    got = run_command(a, "setblock 8 -60 12 lava")
    assert got["said"] == [tr("commands.setblock.success", 8, -60, 12)] and got["blocks"] == {source: lava}, got
    assert step_game(a, 29) == {}
    assert step_game(a, 1) == {pos: lava + 2 for pos in ring(source, 1)}
    for d in (2, 3):
        assert step_game(a, 30) == {pos: lava + 2 * d for pos in ring(source, d)}, d
    assert step_game(a, 45) == {}                   # two levels left give none away
    assert not a.level_events


@test()
def lava_meets_water(srv: Server):
    """Lava that has water beside it or on it is stone of a kind where it stands - obsidian if it
    was a source, cobblestone if it flowed (LiquidBlock.shouldSpreadLiquid: the lava's answer, in
    the tick the water comes); lava that comes down on water makes stone of the water
    (LavaFluid.spreadTo); over soul soil and beside blue ice it is basalt. Each with a hiss."""
    a = wet_start(srv)
    water, lava = mc.BLOCK["kWater"], mc.BLOCK["kLava"]
    # What takes thirty ticks first: lava that is to flow, and lava over a pit of water.
    run_command(a, "setblock -10 -60 12 lava")
    for line in ("setblock 8 -61 -10 water", "setblock 8 -60 -10 lava"):
        run_command(a, line)
    got = step_game(a, 30)
    assert got == {pos: lava + 2 for pos in ring((-10, -60, 12), 1)} | {(8, -61, -10): mc.BLOCK["kStone"]}, got
    assert a.level_events == [(LAVA_FIZZ, (8, -61, -10), 0, False)], a.level_events
    # Water beside lava that flowed: cobblestone, at once.
    got = run_command(a, "setblock -8 -60 12 water")
    assert got["blocks"] == {(-8, -60, 12): water, (-9, -60, 12): mc.BLOCK["kCobblestone"]}, got
    # ...beside a source: obsidian. And on one.
    run_command(a, "setblock 8 -60 12 lava")
    got = run_command(a, "setblock 9 -60 12 water")
    assert got["blocks"] == {(9, -60, 12): water, (8, -60, 12): mc.BLOCK["kObsidian"]}, got
    run_command(a, "setblock 20 -60 12 lava")
    got = run_command(a, "setblock 20 -59 12 water")
    assert got["blocks"] == {(20, -59, 12): water, (20, -60, 12): mc.BLOCK["kObsidian"]}, got
    # Water under lava is nothing to the lava where it stands (it looks up and around).
    run_command(a, "setblock 20 -61 0 water")
    assert run_command(a, "setblock 20 -60 0 lava")["blocks"] == {(20, -60, 0): lava}
    # Over soul soil, beside blue ice: basalt.
    for line in ("setblock -10 -61 -10 soul_soil", "setblock -9 -60 -10 blue_ice"):
        run_command(a, line)
    got = run_command(a, "setblock -10 -60 -10 lava")
    assert got["said"] == [tr("commands.setblock.success", -10, -60, -10)] and got["blocks"] == {(-10, -60, -10): mc.BLOCK["kBasalt"]}, got
    assert a.level_events[1:] == [(LAVA_FIZZ, pos, 0, False) for pos in ((-9, -60, 12), (8, -60, 12), (20, -60, 12), (-10, -60, -10))]


def tag_numbers(shown_tag: str) -> list:
    """The numbers of a tag as /data get shows it - "[-8.5d, 1.0E-4d]", "300s" - as Python has them."""
    return [float(n) if any(ch in n for ch in ".E") else int(n) for n in re.findall(r"(-?[0-9][0-9.E-]*)[dfsbL]?", shown_tag)]


@test()
def afloat(srv: Server):
    """What is in water and lava moves as on a vanilla server - to the bit: three things out of
    the recording the unit test replays (tools/vanilla/physics_probe.py: fluid_item_pool_bottom,
    fluid_stand_channel, fluid_item_lava_pool), built here where they were recorded, ticked by
    the game itself and read back with /data get. An item floats up from the bottom of a pool; a
    current pushes an armor stand along a channel; an item that falls into lava is lit, has one
    point of its five left and is gone a tick later. (Three that never lie on the ground: an item
    that does moves every fourth tick, and which is its entity id's to say.) Then a pig: in lava
    it burns, for everyone to see, and lives (nothing takes damage here); in water it is put out."""
    a = wet_start(srv)
    got = run_command(a, "tp -996.5 -45 1004.5", ticks=40)      # in the air between the fixtures: within hearing of each
    assert len(got["teleports"]) == 1, got
    item = '{Item:{id:"minecraft:stone",count:1},PickupDelay:32767s}'
    ITEM_POS, ITEM_MOTION = [-1000.7, -45.36049717167888, 992.6], [0.0, 0.01720995705604936, 0.0]     # after sixty ticks
    lines = [
        # a pool of water, three by three and two deep, in a wall of stone
        "fill -1004 -47 989 -998 -47 995 stone", "fill -1003 -46 990 -999 -45 994 stone", "fill -1002 -46 991 -1000 -45 993 water",
        # a channel: a source, and the water as it stands once it has run to the wall, a level less each block
        "fill -1004 -33 1005 -998 -33 1011 stone", "fill -1004 -32 1007 -998 -32 1009 stone",
        *[f"setblock {-1003 + i} -32 1008 water[level={i}]" for i in range(5)],
        # a pit of lava
        "fill -996 -47 1013 -990 -47 1019 stone", "fill -995 -46 1014 -991 -45 1018 stone", "fill -994 -46 1015 -992 -45 1017 lava",
        f"summon item -1000.7 -46.0 992.6 {item}", "summon armor_stand -1002.5 -32.0 1008.5 {OnGround:1b}",
    ]
    for line in lines:
        said = run_command(a, line)["said"]
        assert len(said) == 1 and said[0].get("translate", "").endswith(".success"), (line, said)

    def data(selector: str, path: str) -> list:
        said = run_command(a, f"data get entity {selector} {path}")["said"]
        assert len(said) == 1 and "with" in said[0], (selector, path, said)
        return tag_numbers(shown(said[0]["with"][-1]))

    # Sixty ticks: nothing of the fixtures flows (they are what a flow leaves), and the two are
    # where the vanilla server had them - every bit of every double.
    assert step_game(a, 60) == {}
    assert data("@e[type=item,limit=1]", "Pos") == ITEM_POS
    assert data("@e[type=item,limit=1]", "Motion") == ITEM_MOTION
    assert data("@e[type=armor_stand,limit=1]", "Pos") == [-998.5799993581122, -32.0, 1008.5]
    assert data("@e[type=armor_stand,limit=1]", "Motion") == [0.055999918352491976, -0.005, 0.0]
    seen = next(iter(of_type(a, "kItem").values()))
    assert abs(seen.pos[1] - ITEM_POS[1]) < 1e-3 and abs(seen.pos[0] - ITEM_POS[0]) < 1e-3, seen.pos    # ...and Alice was told as much

    # Lava: the item falls for five ticks, is in it in the sixth - lit, four of its five points gone - and burns up in the seventh.
    run_command(a, "kill @e[type=item]")
    run_command(a, f"summon item -992.5 -43.5 1016.5 {item}")
    step_game(a, 5)
    assert data("@e[type=item,limit=1]", "Pos") == [-992.5, -44.08423810120649, 1016.5]
    assert (data("@e[type=item,limit=1]", "Fire"), data("@e[type=item,limit=1]", "Health")) == ([0], [5])
    step_game(a, 1)
    assert data("@e[type=item,limit=1]", "Pos") == [-992.5, -44.312553350325814, 1016.5]
    assert (data("@e[type=item,limit=1]", "Fire"), data("@e[type=item,limit=1]", "Health")) == ([300], [1])
    assert not a.sounds                     # (lava that hurts an item is heard as it burns up, and every tenth tick of its life)
    step_game(a, 1)
    assert not of_type(a, "kItem")
    AMBIENT, NEUTRAL = 8, 6                 # SoundSource: an item's sounds, a pig's
    assert [(s[0], s[1]) for s in a.sounds] == [(mc.SOUND["kEntityGenericBurn"], AMBIENT)], a.sounds
    assert abs(a.sounds[0][3] - 0.4) < 1e-6 and 2.0 <= a.sounds[0][4] <= 2.4 and abs(a.sounds[0][2][1] - -44.5) < 0.2, a.sounds
    a.sounds.clear()
    assert run_command(a, "data get entity @e[type=item,limit=1]")["said"] == [failure(tr("argument.entity.notfound.entity"))]
    # ...but not what is of netherite (ItemStack.canBeHurtBy: its damage_resistant): it floats.
    run_command(a, 'summon item -992.5 -43.5 1016.5 {Item:{id:"minecraft:netherite_ingot",count:1},PickupDelay:32767s}')
    step_game(a, 40)
    assert (data("@e[type=item,limit=1]", "Fire"), data("@e[type=item,limit=1]", "Health")) == ([0], [5])
    assert -46.0 <= data("@e[type=item,limit=1]", "Pos")[1] < -44.1

    # A pig in the lava: it burns - the flag everyone is shown - and goes on burning; in the water it is put out.
    # (One that nothing hurts: what the lava takes of a pig is the_world_hurts' to tell.)
    run_command(a, "summon pig -992.5 -45.0 1016.5 {Invulnerable:1b," + NO_SPEED + "}")
    step_game(a, 3)
    pig = next(iter(of_type(a, "kPig").values()))
    assert pig.data[D_FLAGS] == (BYTE, 0x01) and data("@e[type=pig,limit=1]", "Fire") == [300], (pig.data, data("@e[type=pig,limit=1]", "Fire"), data("@e[type=pig,limit=1]", "Pos"))
    step_game(a, 40)
    # (It keeps itself up - FloatGoal - and a jump may have it out of the lava for a tick or two: its fire is the
    # three hundred ticks the lava lit it for, or a few less.)
    assert 280 <= data("@e[type=pig,limit=1]", "Fire")[0] <= 300 and of_type(a, "kPig")
    assert not a.sounds
    run_command(a, "tp @e[type=pig] -1000.5 -44.5 992.5")
    step_game(a, 2)
    assert data("@e[type=pig,limit=1]", "Fire") == [0] and pig.data[D_FLAGS] == (BYTE, 0), pig.data
    # ...with a splash as it finds itself in it, and the hiss of its fire.
    assert [(s[0], s[1]) for s in a.sounds] == [(mc.SOUND["kEntityGenericSplash"], NEUTRAL),
                                                (mc.SOUND["kEntityGenericExtinguishFire"], NEUTRAL)], a.sounds
    assert abs(a.sounds[1][3] - 0.7) < 1e-6 and 1.2 <= a.sounds[1][4] <= 2.0, a.sounds


@test()
def a_player_swims(srv: Server):
    """A player that sprints with its eyes under water swims: the flag and the pose others are
    shown (Entity.updateSwimming, Player.updatePlayerPose - the server's to say, from where the
    player is). It swims on for as long as it sprints in water, and not at all while it flies."""
    a, b = srv.client(), srv.client()
    join(a, "Alice")
    jb = join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    settle(a, b)
    make_op(srv, a, "Alice")
    idb = jb["login"]["entity_id"]
    eb = a.entities[idb]
    x, y, z = (int(math.floor(v)) for v in jb["teleport"]["pos"])
    for cl in (a, b):       # (the tank's blocks are not what this is about)
        cl.ignore = {"block_update", "section_blocks_update", "light_update"}
    SPRINTING, SWIMMING = 0x08, 0x10

    def sprint(on: bool) -> None:
        b.send("player_command", varint(idb) + varint(1 if on else 2) + varint(0))
        settle(b, a, ticks=3)

    # On dry land a sprint is a sprint.
    sprint(True)
    assert eb.data[D_FLAGS] == (BYTE, SPRINTING) and eb.data.get(D_POSE, (POSE_T, mc.POSE["kStanding"]))[1] == mc.POSE["kStanding"]
    sprint(False)
    # A tank of glass around Bob, full of water: his eyes are under it.
    run_command(a, f"fill {x - 2} {y - 1} {z - 2} {x + 2} {y + 3} {z + 2} glass")
    run_command(a, f"fill {x - 1} {y} {z - 1} {x + 1} {y + 2} {z + 1} water")
    settle(b, a, ticks=3)
    assert eb.data[D_FLAGS] == (BYTE, 0)                 # in water, and not swimming: nobody sprints
    sprint(True)
    assert eb.data[D_FLAGS] == (BYTE, SPRINTING | SWIMMING) and eb.data[D_POSE] == (POSE_T, mc.POSE["kSwimming"]), eb.data
    assert b.own_data[D_POSE] == (POSE_T, mc.POSE["kSwimming"])                                 # Bob is told too
    sprint(False)
    assert eb.data[D_FLAGS] == (BYTE, 0) and eb.data[D_POSE] == (POSE_T, mc.POSE["kStanding"]), eb.data
    # Only his feet in water: he sprints, and swims no more than on land.
    run_command(a, f"fill {x - 1} {y + 1} {z - 1} {x + 1} {y + 2} {z + 1} air")
    settle(b, a, ticks=3)
    sprint(True)
    assert eb.data[D_FLAGS] == (BYTE, SPRINTING) and eb.data[D_POSE] == (POSE_T, mc.POSE["kStanding"]), eb.data
    # Under water again while he sprints: he swims - and stops when the water is gone from around him.
    run_command(a, f"fill {x - 1} {y + 1} {z - 1} {x + 1} {y + 2} {z + 1} water")
    settle(b, a, ticks=4)
    assert eb.data[D_FLAGS] == (BYTE, SPRINTING | SWIMMING) and eb.data[D_POSE] == (POSE_T, mc.POSE["kSwimming"]), eb.data
    run_command(a, f"fill {x - 1} {y} {z - 1} {x + 1} {y + 2} {z + 1} air")
    settle(b, a, ticks=4)
    assert eb.data[D_FLAGS] == (BYTE, SPRINTING) and eb.data[D_POSE] == (POSE_T, mc.POSE["kStanding"]), eb.data
    # One who flies does not swim (Player.updateSwimming).
    sprint(False)
    run_command(a, f"fill {x - 1} {y} {z - 1} {x + 1} {y + 2} {z + 1} water")
    b.send("player_abilities", b"\x02")
    sprint(True)
    assert eb.data[D_FLAGS] == (BYTE, SPRINTING) and eb.data[D_POSE] == (POSE_T, mc.POSE["kStanding"]), eb.data


@test()
def water_flows_on_after_a_restart():
    """A fluid's tick waits with its chunk as a block's does, a restart long if need be: water set
    four chunks off - outside what a player simulates - stands until somebody comes nearer, and
    then flows as if it had just been set."""
    world = tempfile.mkdtemp(prefix="world-water-ticks-")
    srv = None
    water, far = mc.BLOCK["kWater"], (72, -60, 8)       # in chunk 4; the players stand in chunk 0 and simulate two around it
    try:
        srv = Server(EXE, world=world, simulation_distance=2)
        a = srv.client()
        join(a, "Alice", view=6)
        a.send("player_loaded")
        settle(a)
        make_op(srv, a, "Alice")
        got = run_command(a, "setblock 72 -60 8 water", ticks=20)
        assert got["said"] == [tr("commands.setblock.success", 72, -60, 8)] and got["blocks"] == {far: water}, got
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)

        srv = Server(EXE, world=world, simulation_distance=2)
        c = srv.client()
        join(c, "Carol", view=6)
        c.send("player_loaded")
        settle(c, ticks=20)                     # (a block that changed would have been said)
        make_op(srv, c, "Carol")
        got = run_command(c, "tp 40 -60 12", ticks=80)      # into chunk 2: the tick the water was saved with is due
        assert got["blocks"] == {pos: water + d for d in range(1, 8) for pos in ring(far, d)}, got["blocks"]
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def falling_block_survives_a_restart():
    """A block that is falling when the server stops is falling when it starts again, and lands."""
    world = tempfile.mkdtemp(prefix="world-falling-")
    srv = None
    try:
        srv = Server(EXE, world=world)
        a = srv.client()
        join(a, "Alice", view=3)
        a.send("player_loaded")
        settle(a)
        make_op(srv, a, "Alice")
        # High up: the server ticks on while it stops and while Carol joins (some twenty ticks of it
        # at a hundred a second), and sand falls two blocks a tick.
        out = run_command(a, "setblock 8 300 12 minecraft:sand")
        assert out["said"] == [tr("commands.setblock.success", 8, 300, 12)], out["said"]
        for _ in range(20):
            settle(a, ticks=2)
            if of_type(a, "kFallingBlock"):
                break
        (eid, e), = of_type(a, "kFallingBlock").items()
        assert e.object_data == mc.BLOCK["kSand"] and e.spawned[0] == (8.5, 300.0, 12.5)
        settle(a, ticks=8)
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)

        srv = Server(EXE, world=world)
        c = srv.client()
        join(c, "Carol", view=3)
        c.send("player_loaded")
        settle(c, ticks=6)
        (eid, e), = of_type(c, "kFallingBlock").items()
        assert e.object_data == mc.BLOCK["kSand"] and 20.0 < e.pos[1] < 300.0, e.pos
        assert mc.FALLING_DATA["kStartPos"] not in e.data      # where it began is not kept (vanilla does not either)
        changes = until(c, lambda ch: ch.get((8, -60, 12)) == mc.BLOCK["kSand"], ticks=600)
        assert changes == {(8, -60, 12): mc.BLOCK["kSand"]}, changes
        collect(c)
        assert not of_type(c, "kFallingBlock") and c.transient_blocks == [((8, -60, 12), mc.BLOCK["kSand"])]
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def a_tick_waits_for_its_chunk():
    """Scheduled ticks run where blocks tick - within the simulation distance of a player and one
    chunk beyond - and wait elsewhere, a restart long if need be: sand set into the air four chunks
    off hangs there until somebody comes nearer; three chunks off its tick runs at once."""
    world = tempfile.mkdtemp(prefix="world-ticks-")
    srv = None
    sand = mc.BLOCK["kSand"]
    near, far = (56, -50, 8), (72, -50, 8)      # in chunks 3 and 4; the players stand in chunk 0 and simulate two around it
    try:
        srv = Server(EXE, world=world, simulation_distance=2)
        a = srv.client()
        join(a, "Alice", view=6)
        a.send("player_loaded")
        settle(a)
        make_op(srv, a, "Alice")
        got = run_command(a, "setblock 72 -50 8 minecraft:sand", ticks=12)
        assert got["said"] == [tr("commands.setblock.success", 72, -50, 8)] and got["blocks"] == {far: sand}, got
        assert not of_type(a, "kFallingBlock")
        # (What becomes of the entity out there is another matter: vanilla ticks entities a chunk
        # less far than blocks, this server wherever a chunk ticks - here it has landed by the end.)
        got = run_command(a, "setblock 56 -50 8 minecraft:sand", ticks=60)
        assert got["blocks"][near] == AIR, got
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)

        srv = Server(EXE, world=world, simulation_distance=2)
        c = srv.client()
        join(c, "Carol", view=6)
        c.send("player_loaded")
        settle(c, ticks=12)                     # (a block that changed would have been said)
        assert not of_type(c, "kFallingBlock")
        make_op(srv, c, "Carol")
        got = run_command(c, "tp 40 -60 12", ticks=60)      # into chunk 2: the tick the sand was saved with is due
        assert got["blocks"] == {far: AIR, (72, -60, 8): sand}, got
        assert not of_type(c, "kFallingBlock") and c.transient_blocks == [((72, -60, 8), sand)]
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


# ----------------------------------------------------------------------------- commands

def run_command(c: Client, line: str, ticks: int = 3) -> dict:
    """Type a command and let `ticks` server ticks pass. What came of it: {"said": the system
    messages (text components as values), "blocks": {pos: state}, "teleports": [...], "spawns":
    what it was told of the world's spawn}; a teleport is accepted, the chunks of a new view are
    taken. Entities, sounds and menus go into the client's model as always."""
    out = {"said": [], "blocks": {}, "teleports": [], "looks": [], "spawns": []}
    mark = len(c.chat)
    c.send("chat_command", mc.mc_str(line))
    for i in range(ticks):
        token = 0xC0DE00 + i
        c.send("ping_request", struct.pack(">q", token))
        while True:
            name, r = c.recv()
            if name == "pong_response":
                assert r.i64() == token
                break
            if name == "player_position":
                tp = {"id": r.varint(), "pos": (r.f64(), r.f64(), r.f64()), "delta": (r.f64(), r.f64(), r.f64()),
                      "rot": (r.f32(), r.f32()), "relative": r.i32()}
                r.done()
                out["teleports"].append(tp)
                accept_teleport(c, tp)
            elif name == "player_look_at":
                look = {"from": r.varint(), "pos": (r.f64(), r.f64(), r.f64())}
                if r.bool():
                    look["entity"], look["to"] = r.varint(), r.varint()
                r.done()
                out["looks"].append(look)
            elif name == "block_update":
                pos, state = mc.parse_block_update(r)
                out["blocks"][pos] = state
            elif name == "section_blocks_update":
                out["blocks"].update(mc.parse_section_blocks_update(r))
            elif name == "set_default_spawn_position":
                out["spawns"].append(spawn_told(r))
            elif name == "keep_alive":
                c.send("keep_alive", r.take(8))
            else:
                assert name in ("block_changed_ack", "light_update", "player_info_update", "player_info_remove", "set_chunk_cache_center",
                                "chunk_batch_start", "level_chunk_with_light", "chunk_batch_finished", "forget_level_chunk"), \
                    f"unexpected {name} after /{line}"
    assert all(m[0] != "system" or m[2] is False for m in c.chat[mark:])     # nothing on the action bar
    out["said"] = c.said(mark)
    c.mark_chat_read()
    return out


def tr(key: str, *args) -> dict:
    """Component.translatable(key, args) as it arrives."""
    return {"translate": key, "with": list(args)} if args else {"translate": key}


def failure(message) -> dict:
    """CommandSourceStack.sendFailure: the message inside an empty red text."""
    return {"text": "", "extra": [message], "color": "red"}


def here(line: str, cursor: int) -> dict:
    """Commands.finishParsing: the line with the place of the error marked."""
    parts = (["..."] if cursor > 10 else []) + ([line[max(0, cursor - 10):cursor]] if cursor else [])
    if cursor < len(line):
        parts.append({"text": line[cursor:], "color": "red", "underlined": mc.Byte(1)})
    parts.append({"translate": "command.context.here", "color": "red", "italic": mc.Byte(1)})
    return failure({"text": "", "color": "gray", "extra": parts,
                    "click_event": {"action": "suggest_command", "command": "/" + line}})


def player_name(name: str) -> dict:
    """Player.getDisplayName: a click suggests a whisper, pointing shows the entity."""
    raw = bytes.fromhex(mc.offline_uuid(name))
    return {"text": name, "insertion": name, "click_event": {"action": "suggest_command", "command": f"/tell {name} "},
            "hover_event": {"action": "show_entity", "id": "minecraft:player", "name": name,
                            "uuid": mc.IntArray(struct.unpack(">4i", raw))}}


def item_name(item: str, count: int = 1, block: bool = False, color: str = "white") -> dict:
    """ItemStack.getDisplayName of a stack without components."""
    hover = {"action": "show_item", "id": "minecraft:" + item}
    if count != 1:
        hover["count"] = count
    return {"translate": "chat.square_brackets", "color": color, "hover_event": hover,
            "with": [{"text": "", "extra": [tr(("block" if block else "item") + ".minecraft." + item)]}]}


def admin(who, message) -> dict:
    """CommandSourceStack.broadcastToAdmins: what the other operators read."""
    return {"translate": "chat.type.admin", "with": [who, message], "color": "gray", "italic": mc.Byte(1)}


def make_op(srv: Server, c: Client, name: str) -> None:
    """`op` on the console; the client is told its new level and sent the tree that goes with it."""
    srv.console(f"op {name}")
    srv.wait_log(f"Made {name} a server operator")
    # An operator by the time the console's answer goes round: it is the first thing it reads as one.
    assert c.recv_pending_chat() == [admin("Server", tr("commands.op.success", name))]
    assert c.permission_level == 4, c.permission_level


@test(level_seed=20261123)
def command_tree_and_operators(srv: Server):
    """Who may run what: the tree a client is sent, the console, /op and /deop, what the other
    operators are told."""
    a, b = srv.client(), srv.client()
    join(a, "Alice")
    join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    settle(a, b)

    # Nobody is an operator: level 0, and a tree of the commands anyone may use.
    assert a.permission_level == 0 and sorted(a.commands["children"]) == ["help", "list", "me", "msg", "teammsg", "tell", "tm", "w"], \
        a.commands["children"].keys()
    lst = a.commands["children"]["list"]
    assert lst["executable"] and not lst["restricted"] and list(lst["children"]) == ["uuids"] and lst["children"]["uuids"]["executable"]
    assert a.commands["children"]["help"]["children"]["command"]["properties"] == {"type": "greedy"}
    # What is not in the tree is not a command, for this player.
    line = "setblock 8 -60 12 stone"
    got = run_command(a, line)
    assert got["said"] == [failure(tr("command.unknown.command")), here(line, 0)] and not got["blocks"], got
    assert run_command(a, "list")["said"] == [tr("commands.list.players", 2, 500, {"text": "", "extra": [
        player_name("Alice"), {"text": ", ", "color": "gray"}, player_name("Bob")]})]
    assert run_command(a, "help")["said"] == ["/me <action>", "/help [<command>]", "/list [uuids]", "/msg <targets> <message>",
                                              "/tell -> msg", "/w -> msg", "/teammsg <message>", "/tm -> teammsg"]

    # The console makes Alice an operator: entity event 28, the whole tree, a line in ops.json.
    make_op(srv, a, "Alice")
    tree = a.commands["children"]
    assert sorted(tree) == ["attribute", "clear", "damage", "data", "defaultgamemode", "deop", "difficulty", "effect", "experience", "fill", "gamemode", "gamerule",
                            "give", "help", "kick", "kill", "list", "locate", "me", "msg",
                            "op", "playsound", "say", "seed", "setblock", "setworldspawn", "spawnpoint", "stop", "stopsound", "summon", "teammsg", "teleport", "tell",
                            "tellraw", "tick", "time", "tm", "tp", "w", "weather", "xp"], sorted(tree)
    # /experience (ExperienceCommand): three ways, the amount an int - of at least nothing where it is set - with
    # "points" or "levels" behind it or neither; whose it asks about is one player. /xp is the same node.
    xp = tree["experience"]["children"]
    assert list(xp) == ["add", "set", "query"] and tree["xp"]["redirect"] == "experience", (list(xp), tree["xp"])
    add, put = xp["add"]["children"]["target"], xp["set"]["children"]["target"]
    assert (add["parser"], add["properties"]) == ("kEntity", {"amount": "multiple", "type": "players"})
    assert (add["children"]["amount"]["properties"], put["children"]["amount"]["properties"]) == ({}, {"min": 0})
    assert add["children"]["amount"]["executable"] and list(add["children"]["amount"]["children"]) == ["points", "levels"]
    who = xp["query"]["children"]["target"]
    assert who["properties"] == {"amount": "single", "type": "players"} and not who["executable"] and list(who["children"]) == ["points", "levels"]
    # /seed (SeedCommand): the world's seed - this server was started with one - in brackets, green,
    # copied by a click (ComponentUtils.copyOnClickText).
    assert run_command(a, "seed")["said"] == [tr("commands.seed.success", tr("chat.square_brackets", {
        "text": "20261123", "color": "green", "insertion": "20261123",
        "click_event": {"action": "copy_to_clipboard", "value": "20261123"},
        "hover_event": {"action": "show_text", "value": {"translate": "chat.copy.click"}}}))]
    # /locate (LocateCommand): a structure is named by a key of a registry the client has not got - or by "#" and a
    # tag of it - so its node says nothing of suggestions and the client asks; a biome and a point of interest are
    # named as vanilla names them. This world is flat and has no structures: a search is over at once.
    locate = tree["locate"]["children"]
    assert list(locate) == ["structure", "biome", "poi"] and tree["locate"]["restricted"] and not tree["locate"]["executable"]
    structure = locate["structure"]["children"]["structure"]
    assert (structure["parser"], structure["properties"], structure.get("suggestions"), structure["executable"]) == \
        ("kResourceOrTagKey", {"registry": "minecraft:worldgen/structure"}, None, True)
    assert [(n["parser"], n["properties"]) for n in (locate["biome"]["children"]["biome"], locate["poi"]["children"]["poi"])] == [
        ("kResourceOrTag", {"registry": "minecraft:worldgen/biome"}), ("kResourceOrTag", {"registry": "minecraft:point_of_interest_type"})]
    assert run_command(a, "locate structure village_plains")["said"] == [failure(tr("commands.locate.structure.not_found", "minecraft:village_plains"))]
    assert run_command(a, "locate structure #village")["said"] == [failure(tr("commands.locate.structure.not_found", "#minecraft:village"))]
    assert run_command(a, "locate structure castle")["said"] == [failure(tr("commands.locate.structure.invalid", "minecraft:castle"))]
    assert run_command(a, "locate structure #castles")["said"] == [failure(tr("commands.locate.structure.invalid", "#minecraft:castles"))]
    line = "locate structure #a:b:c"       # no identifier: the error stands behind the '#'
    assert run_command(a, line)["said"] == [failure(tr("argument.id.invalid")), here(line, 18)]
    assert run_command(a, "locate biome #minecraft:is_ocean")["said"] == [failure("This server cannot search for a biome yet")]
    assert run_command(a, "locate poi minecraft:home")["said"] == [failure("This server has no points of interest to search for yet")]
    a.send("command_suggestion", mc.varint(7) + mc.mc_str("/locate structure #minecraft:o"))
    r = a.expect("command_suggestions")
    assert (r.varint(), r.varint(), r.varint()) == (7, 18, 12)       # the id, and what is replaced: from 18, 12 long
    offered = []
    for _ in range(r.varint()):
        offered.append(r.str())
        assert not r.bool()             # no tooltip
    r.done()
    assert offered[:2] == ["#minecraft:ocean_ruin", "#minecraft:on_abandoned_camp_bamboo_jungle"] and "#minecraft:on_treasure_maps" in offered \
        and len(offered) == 24, offered
    assert tree["setblock"]["restricted"] and not tree["setblock"]["executable"] and not tree["list"]["restricted"]
    pos = tree["setblock"]["children"]["pos"]
    assert pos["parser"] == "kBlockPos" and not pos["executable"]
    block = pos["children"]["block"]
    assert block["parser"] == "kBlockState" and block["executable"] and list(block["children"]) == ["destroy", "keep", "replace", "strict"]
    targets = tree["give"]["children"]["targets"]
    assert targets["properties"] == {"amount": "multiple", "type": "players"}
    count = targets["children"]["item"]["children"]["count"]
    assert (count["parser"], count["properties"], count["executable"]) == ("kInteger", {"min": 1}, True)
    sound = tree["playsound"]["children"]["sound"]
    assert (sound["parser"], sound["suggestions"]) == ("kResourceLocation", "minecraft:available_sounds")
    assert list(sound["children"]) == ["master", "music", "record", "weather", "block", "hostile", "neutral", "player", "ambient", "voice", "ui"]
    pitch = sound["children"]["block"]["children"]["targets"]["children"]["pos"]["children"]["volume"]["children"]["pitch"]
    assert pitch["properties"] == {"min": 0.0, "max": 2.0}
    entity = tree["summon"]["children"]["entity"]
    assert (entity["parser"], entity["properties"], entity["suggestions"]) == ("kResource", {"registry": "minecraft:entity_type"}, "minecraft:summonable_entities")
    # /attribute: the attribute is one of a registry the client has (it completes it itself); the
    # modifier that is taken off or asked about is the server's to suggest, the one that is added nobody's.
    attribute = tree["attribute"]["children"]["target"]["children"]["attribute"]
    assert (attribute["parser"], attribute["properties"], attribute.get("suggestions")) == ("kResource", {"registry": "minecraft:attribute"}, None)
    assert list(attribute["children"]) == ["get", "base", "modifier"] and attribute["children"]["get"]["executable"]
    assert list(attribute["children"]["base"]["children"]) == ["set", "get", "reset"]
    modifier = attribute["children"]["modifier"]["children"]
    assert list(modifier) == ["add", "remove", "value"]
    assert (modifier["remove"]["children"]["id"]["parser"], modifier["remove"]["children"]["id"]["suggestions"]) == ("kResourceLocation", "minecraft:ask_server")
    assert modifier["add"]["children"]["id"].get("suggestions") is None
    value = modifier["add"]["children"]["id"]["children"]["value"]
    assert (value["parser"], value["properties"]) == ("kDouble", {}) and list(value["children"]) == ["add_value", "add_multiplied_base", "add_multiplied_total"]
    assert tree["tp"]["redirect"] == "teleport" and not tree["tp"]["children"] and tree["tp"]["restricted"]
    assert list(tree["teleport"]["children"]) == ["location", "destination", "targets"]
    assert tree["teleport"]["children"]["destination"]["properties"] == {"amount": "single", "type": "entities"}
    ops = json.load(open(srv.ops_file))
    dashed = mc.offline_uuid("Alice")
    dashed = "-".join((dashed[:8], dashed[8:12], dashed[12:16], dashed[16:20], dashed[20:]))
    assert ops == [{"uuid": dashed, "name": "Alice", "level": 4, "bypassesPlayerLimit": False}], ops
    assert b.permission_level == 0 and sorted(b.commands["children"]) == ["help", "list", "me", "msg", "teammsg", "tell", "tm", "w"]

    # Alice ops Bob: both read it - Alice as the answer, Bob as what an operator did.
    got = run_command(a, "op Bob")
    done = tr("commands.op.success", "Bob")
    assert got["said"] == [done], got
    assert b.recv_pending_chat() == [admin(player_name("Alice"), done)]
    assert b.permission_level == 4 and "setblock" in b.commands["children"]
    assert run_command(a, "op Bob")["said"] == [failure(tr("commands.op.failed"))]
    assert "[Alice: Made Bob a server operator]" in srv.read_log()
    # What Bob does now, Alice is told about; what only answers a question (list) she is not.
    got = run_command(b, "setblock 8 -60 12 stone")
    changed = tr("commands.setblock.success", 8, -60, 12)
    assert got["said"] == [changed] and got["blocks"] == {(8, -60, 12): mc.BLOCK["kStone"]}, got
    run_command(b, "list")
    assert a.recv_pending_chat() == [admin(player_name("Bob"), changed)]

    # /deop: back to level 0 and the small tree; a third time there is nobody to deop.
    assert run_command(a, "deop Bob")["said"] == [tr("commands.deop.success", "Bob")]
    settle(b)
    assert b.permission_level == 0 and sorted(b.commands["children"]) == ["help", "list", "me", "msg", "teammsg", "tell", "tm", "w"]
    assert run_command(a, "deop Bob")["said"] == [failure(tr("commands.deop.failed"))]
    assert [o["name"] for o in json.load(open(srv.ops_file))] == ["Alice"]
    # A name nobody has: in offline mode it is a profile all the same (and can be opped ahead of joining).
    assert run_command(a, "op Carol")["said"] == [tr("commands.op.success", "Carol")]
    c = srv.client()
    join(c, "Carol")
    assert c.permission_level == 4 and "stop" in c.commands["children"]

    # The console is a source too: it runs everything, and reads the answers in its log.
    srv.console("list")
    srv.wait_log("There are 3 of a max of 500 players online: Alice, Bob, Carol")
    srv.console("/setblock 8 -60 13 glowstone")
    srv.wait_log("Changed the block at 8, -60, 13")
    srv.console("nonsense")
    srv.wait_log("nonsense<--[HERE]")
    srv.console("kill")
    srv.wait_log("An entity is required to run this command here")


@test()
def command_blocks(srv: Server):
    """/setblock and /fill: the modes, what they answer, what they refuse."""
    a, b = srv.client(), srv.client()
    join(a, "Alice")
    join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    settle(a, b)
    make_op(srv, a, "Alice")
    stone, glow, chest_state = mc.BLOCK["kStone"], mc.BLOCK["kGlowstone"], mc.BLOCK["kChest"]

    # Relative to where Alice stands (8.5, -60, 8.5): "~ ~ ~3" is the block (8, -60, 11).
    at = (8, -60, 11)
    got = run_command(a, "setblock ~ ~ ~3 stone")
    assert got["said"] == [tr("commands.setblock.success", *at)] and got["blocks"] == {at: stone}, got
    assert collect(b)[at] == stone
    assert run_command(a, "setblock ~ ~ ~3 minecraft:stone")["said"] == [failure(tr("commands.setblock.failed"))]   # no change
    assert run_command(a, "setblock 8 -60 11 glowstone keep")["said"] == [failure(tr("commands.setblock.failed"))]  # not air
    assert run_command(a, "setblock 8 -60 11 glowstone replace")["blocks"] == {at: glow}
    # destroy: the old block breaks first and drops what it drops - glowstone dust.
    got = run_command(a, "setblock 8 -60 11 air destroy")
    assert got["said"] == [tr("commands.setblock.success", *at)] and got["blocks"] == {at: AIR}
    dust = [e for e in of_type(a, "kItem").values() if e.data[D_ITEM][1][0] == I["kGlowstoneDust"]]
    assert len(dust) == 1 and all(lo <= v < lo + 1 for v, lo in zip(dust[0].pos, at)), [e.pos for e in dust]
    # Properties: a chest facing east, the right half of a pair; `strict` leaves the neighbours alone.
    first = chest_state - 1
    got = run_command(a, "setblock 8 -60 11 chest[facing=east]")
    assert got["blocks"] == {at: first + 3 * 6 + 1}, got
    got = run_command(a, "setblock 8 -60 12 chest[facing=east,type=right] strict")
    assert got["blocks"] == {(8, -60, 12): first + 3 * 6 + 4 + 1}, got
    # Without `strict` the neighbours take their shape: the single chest joins the half beside it.
    got = run_command(a, "setblock 8 -60 12 chest[facing=east,type=right]")
    assert got["said"] == [failure(tr("commands.setblock.failed"))]             # it is that already
    got = run_command(a, "setblock 8 -60 12 chest[facing=east,type=right,waterlogged=false] destroy")
    assert got["blocks"] == {(8, -60, 12): first + 3 * 6 + 4 + 1, at: first + 3 * 6 + 2 + 1}, got    # ...as the left half
    # What a command replaces is not spilled: the chest's contents go with it.
    give(a, 36, I["kStone"], 20)
    click(a, at, 1, seq=1)
    collect(a), collect(b)
    assert a.window and a.window["type"] == "kGeneric9x6"
    menu_click(a, 54 + 27, 0, QUICK_MOVE)
    settle(a)
    mark = len(a.menu_log)
    got = run_command(a, "fill 8 -60 11 8 -60 12 air")
    assert got["said"] == [tr("commands.fill.success", 2)] and got["blocks"] == {at: AIR, (8, -60, 12): AIR}, got
    settle(a)
    collect(b)
    assert a.window is None and ("container_close", 1) in a.menu_log[mark:]    # the screen closes with its chest
    # (Not a count of the items lying about: the chests the commands above broke are among them,
    # and whether Bob has walked into one of those by now is chance.)
    assert not [e for e in of_type(b, "kItem").values() if e.data[D_ITEM][0] == STACK and e.data[D_ITEM][1][0] == I["kStone"]]

    # What is not a block, what a block does not have, what this server cannot simulate yet.
    line = "setblock 8 -60 11 nonsense"
    assert run_command(a, line)["said"] == [failure(tr("argument.block.id.invalid", "minecraft:nonsense")), here(line, 18)]
    line = "setblock 8 -60 11 chest[facing=up]"
    assert run_command(a, line)["said"] == [failure(tr("argument.block.property.invalid", "minecraft:chest", "up", "facing")), here(line, 31)]
    line = "setblock 8 -60"
    assert run_command(a, line)["said"] == [failure(tr("argument.pos3d.incomplete")), here(line, 9)]
    line = "setblock 8 -60 11 stone now"
    assert run_command(a, line)["said"] == [failure(tr("command.unknown.argument")), here(line, 24)]
    assert run_command(a, "setblock 8 -60 11")["said"] == [failure(tr("command.unknown.command")), here("setblock 8 -60 11", 17)]
    assert run_command(a, "setblock 8 999 11 stone")["said"] == [failure(tr("argument.pos.outofworld"))]
    assert run_command(a, "setblock 100000 -60 11 stone")["said"] == [failure(tr("argument.pos.unloaded"))]
    got = run_command(a, "setblock 8 -60 11 bell")
    assert got["said"] == [failure("The block minecraft:bell is not supported by this server yet")] and not got["blocks"]

    # /fill: a 5 x 3 x 3 box, east of Alice.
    lo, hi = (10, -60, 10), (14, -58, 12)
    box = [(x, y, z) for x in range(lo[0], hi[0] + 1) for y in range(lo[1], hi[1] + 1) for z in range(lo[2], hi[2] + 1)]
    shell = [p for p in box if any(v in (l, h) for v, l, h in zip(p, lo, hi))]
    got = run_command(a, "fill 10 -60 10 14 -58 12 stone")
    assert got["said"] == [tr("commands.fill.success", 45)] and got["blocks"] == {p: stone for p in box}
    assert collect(b) == got["blocks"]
    got = run_command(a, "fill 14 -58 12 10 -60 10 glowstone hollow")      # the corners in the other order
    assert got["said"] == [tr("commands.fill.success", 45)] and len(shell) == 42
    assert got["blocks"] == {p: (glow if p in shell else AIR) for p in box}
    got = run_command(a, "fill 10 -60 10 14 -58 12 stone outline")
    assert got["said"] == [tr("commands.fill.success", 42)] and got["blocks"] == {p: stone for p in shell}
    got = run_command(a, "fill 10 -60 10 14 -58 12 oak_planks keep")       # only where there is air: the inside
    assert got["said"] == [tr("commands.fill.success", 3)] and set(got["blocks"]) == set(box) - set(shell)
    got = run_command(a, "fill 10 -60 10 14 -58 12 glowstone replace #minecraft:planks")
    assert got["said"] == [tr("commands.fill.success", 3)] and got["blocks"] == {p: glow for p in set(box) - set(shell)}
    got = run_command(a, "fill 10 -60 10 14 -58 12 glowstone replace stone strict")
    assert got["said"] == [tr("commands.fill.success", 42)]
    assert run_command(a, "fill 10 -60 10 14 -58 12 glowstone")["said"] == [failure(tr("commands.fill.failed"))]   # nothing to change
    assert run_command(a, "fill 10 -60 10 14 -58 12 stone replace stone")["said"] == [failure(tr("commands.fill.failed"))]
    got = run_command(a, "fill 0 -60 0 40 -30 40 stone")
    assert got["said"] == [failure(tr("commands.fill.toobig", 32768, mc.Long(41 * 31 * 41)))] and not got["blocks"]
    assert run_command(a, "fill 10 -60 10 14 -58 12 air")["said"] == [tr("commands.fill.success", 45)]

    # TNT beside a block of redstone: set by a command it goes off (onPlace) - unless `strict`.
    run_command(a, "setblock 12 -60 10 redstone_block")
    got = run_command(a, "setblock 13 -60 10 tnt strict")
    assert got["blocks"] == {(13, -60, 10): mc.BLOCK["kTnt"]} and not of_type(a, "kTnt")
    got = run_command(a, "setblock 11 -60 10 tnt")
    assert got["said"] == [tr("commands.setblock.success", 11, -60, 10)] and len(of_type(a, "kTnt")) == 1
    # ...and the one set strictly hears of the next change beside it.
    run_command(a, "setblock 13 -59 10 stone")
    assert len(of_type(a, "kTnt")) == 2
    run_command(a, "kill @e[type=tnt]")
    collect(b)
    assert not of_type(a, "kTnt") and not of_type(b, "kTnt")


def plain_text(component) -> str:
    return shown(component)


def shown(component) -> str:
    """Component.getString of literal text: a text and its children."""
    if isinstance(component, str):
        return component
    return str(component.get("text", "")) + "".join(shown(x) for x in component.get("extra", []))


@test()
def command_data_and_tellraw(srv: Server):
    """Tags as text, out and in: /data get of a block entity, an entity and a storage, with a
    path and a scale; an entity selector's nbt=; /tellraw. (What a vanilla server answers to the
    same lines is compared by tools/vanilla/command_probe.py.)"""
    a, b = srv.client(), srv.client()
    join(a, "Alice")
    join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    settle(a, b)
    make_op(srv, a, "Alice")
    alice = player_name("Alice")

    def data(line: str):
        """A /data get that works: its key, the arguments in front of the tag, the tag as it reads."""
        said = run_command(a, line)["said"]
        assert len(said) == 1 and "with" in said[0], said
        return said[0]["translate"], said[0]["with"][:-1], shown(said[0]["with"][-1])

    # A block entity: what it saves, its entries in the order of vanilla's HashMap.
    run_command(a, "setblock 8 -60 12 chest")
    assert data("data get block 8 -60 12") == ("commands.data.block.query", [8, -60, 12],
                                               '{components: {}, x: 8, y: -60, Items: [], z: 12, id: "minecraft:chest"}')
    # ...shown token by token: names aqua, numbers gold, strings green between plain quotes.
    tag = run_command(a, "data get block 8 -60 12")["said"][0]["with"][3]
    assert tag["extra"][:6] == ["{", "", {"text": "components", "color": "aqua"}, ":", " ", "{"], tag["extra"][:6]
    assert {"text": "-60", "color": "gold"} in tag["extra"] and {"text": "minecraft:chest", "color": "green"} in tag["extra"]
    run_command(a, "setblock 8 -60 12 furnace")
    assert data("data get block 8 -60 12")[2] == (
        '{lit_total_time: 0, components: {}, cooking_time_spent: 0, speed_multiplier: 1.0f, x: 8, y: -60, cooking_total_time: 0, '
        'Items: [], z: 12, id: "minecraft:furnace", lit_time_remaining: 0, RecipesUsed: {}}')
    # A path names one tag in it; with a scale, a number times it, floored ("%.2f" of the scale).
    assert data("data get block 8 -60 12 id") == ("commands.data.block.query", [8, -60, 12], '"minecraft:furnace"')
    assert run_command(a, "data get block 8 -60 12 z 2.5")["said"] == [tr("commands.data.block.get", "z", 8, -60, 12, "2.50", 30)]
    assert run_command(a, "data get block 8 -60 12 y 0.125")["said"] == [tr("commands.data.block.get", "y", 8, -60, 12, "0.13", -8)]
    assert run_command(a, "data get block 8 -60 12 id 2")["said"] == [failure(tr("commands.data.get.invalid", "id"))]
    assert run_command(a, "data get block 8 -60 12 Items[0]")["said"] == [failure(tr("arguments.nbtpath.nothing_found", "Items[0]"))]
    assert run_command(a, "data get block 8 -60 12 nope.deeper")["said"] == [failure(tr("arguments.nbtpath.nothing_found", "nope"))]
    assert run_command(a, "data get block 8 -60 13")["said"] == [failure(tr("commands.data.block.invalid"))]
    run_command(a, "setblock 8 -60 12 air")

    # An entity: a player's place, what it holds, what it has - by path, by index, by what an element holds.
    run_command(a, "give @s diamond 3")
    assert data("data get entity @s Pos") == ("commands.data.entity.query", [alice], "[8.5d, -60.0d, 8.5d]")
    assert data("data get entity @s SelectedItem") == ("commands.data.entity.query", [alice], '{count: 3, id: "minecraft:diamond"}')
    assert data("data get entity @s Inventory[{Slot:0b}].count")[2] == "3"
    assert data("data get entity @s UUID[0]")[2] == str(struct.unpack(">i", bytes.fromhex(mc.offline_uuid("Alice"))[:4])[0])
    assert run_command(a, "data get entity @s Pos[1] 10")["said"] == [tr("commands.data.entity.get", "Pos[1]", alice, "10.00", -600)]
    assert run_command(a, "data get entity @s Pos[]")["said"] == [failure(tr("commands.data.get.multiple"))]
    assert run_command(a, "data get entity @a")["said"][0] == failure(tr("argument.entity.toomany"))
    whole = data("data get entity @s")[2]
    for part in ("Health: 20.0f", "Air: 300s", "playerGameType: 1", 'Dimension: "minecraft:overworld"',
                 "SelectedItemSlot: 0", 'Inventory: [{count: 3, Slot: 0b, id: "minecraft:diamond"}]', "Brain: {memories: {}}"):
        assert part in whole, (part, whole)
    # A stack with components: each as its Codec writes it, under its name.
    a.send("set_creative_mode_slot", struct.pack(">h", 37) + mc.item_stack(I["kStone"], 1, {
        "kCustomName": mc.nbt({"text": "Named", "color": "red"}), "kDamage": varint(3), "kUnbreakable": b""}))
    settle(a)
    assert data("data get entity @s Inventory[{Slot:1b}]")[2] == (
        '{components: {"minecraft:damage": 3, "minecraft:unbreakable": {}, "minecraft:custom_name": {color: "red", text: "Named"}}, '
        'count: 1, Slot: 1b, id: "minecraft:stone"}')
    assert data("data get entity @s Inventory[{components:{\"minecraft:damage\":3}}].id")[2] == '"minecraft:stone"'
    assert run_command(a, "kill @e[nbt={Inventory:[{components:{\"minecraft:damage\":4}}]}]")["said"] == [
        failure(tr("argument.entity.notfound.entity"))]
    a.send("set_creative_mode_slot", struct.pack(">h", 37) + mc.item_stack(0, 0))
    settle(a)

    # A storage: nothing writes one here, and one nobody wrote to is empty.
    assert data("data get storage some:where") == ("commands.data.storage.query", ["some:where"], "{}")
    assert run_command(a, "data get storage some:where a.b")["said"] == [failure(tr("arguments.nbtpath.nothing_found", "a"))]

    # nbt= in a selector: who saves what the tag asks for.
    run_command(a, "summon armor_stand 10 -60 10")
    run_command(b, "list")      # (takes the block changes Bob was sent meanwhile)
    settle(a, b)
    stand = [e for e in a.entities.values() if e.type == mc.ENTITY_TYPE["kArmorStand"]]
    assert len(stand) == 1
    assert run_command(a, "kill @e[type=armor_stand,nbt={Small:1b}]")["said"] == [failure(tr("argument.entity.notfound.entity"))]
    assert run_command(a, "kill @e[nbt={Small:0b,Pose:{}},nbt=!{Invisible:1b}]")["said"][0]["translate"] == "commands.kill.success.single"
    assert run_command(a, "tp @s[nbt={SelectedItem:{id:\"minecraft:diamond\",count:3}}] ~ ~ ~")["said"][0]["translate"] == \
        "commands.teleport.success.location.single"
    assert run_command(a, "tp @s[nbt={SelectedItem:{count:4}}] ~ ~ ~")["said"] == [failure(tr("argument.entity.notfound.entity"))]
    line = "tp @s[nbt={Pos:[1.0d,}] ~ ~ ~"   # read by three ways of writing /tp, wrong in each: no one error
    assert run_command(a, line)["said"] == [failure(tr("command.unknown.argument")), here(line, 3)]

    # /tellraw: a component as SNBT, in vanilla's form to whoever is named.
    mark = len(b.chat)
    assert run_command(a, "tellraw @a {text:'hi',color:\"red\",extra:[{text:\" there\",bold:true},\"!\"]}")["said"] == [
        {"text": "hi", "color": "red", "extra": [{"text": " there", "bold": mc.Byte(1)}, "!"]}]
    settle(a, b)
    assert b.said(mark) == [{"text": "hi", "color": "red", "extra": [{"text": " there", "bold": mc.Byte(1)}, "!"]}]
    assert run_command(a, "tellraw @s plain")["said"] == ["plain"]
    assert run_command(a, "tellraw Nobody \"x\"")["said"] == [failure(tr("argument.entity.notfound.player"))]
    line = "tellraw @s [300b]"
    assert run_command(a, line)["said"] == [
        failure(tr("snbt.parser.number_parse_failure", 'Value out of range. Value:"300" Radix:10')), here(line, 16)]
    line = "tellraw @s {text:\"a\""
    assert run_command(a, line)["said"] == [failure(tr("argument.literal.incorrect", ",")), here(line, 20)]
    assert run_command(b, "tellraw @s \"x\"")["said"][0] == failure(tr("command.unknown.command"))   # not an operator's


@test()
def command_teleport_give_summon(srv: Server):
    """/tp, /give, /summon, /kill: what moves, what appears, what everyone is told."""
    a, b = srv.client(), srv.client()
    ja = join(a, "Alice")
    jb = join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    settle(a, b)
    make_op(srv, a, "Alice")
    ida, idb = ja["login"]["entity_id"], jb["login"]["entity_id"]
    alice, bob = player_name("Alice"), player_name("Bob")

    # Relative: the client is sent offsets and told which parts are such (X Y Z, both angles,
    # and the velocity along each axis: 0xFF); the others see her five blocks up.
    got = run_command(a, "tp ~ ~5 ~")
    assert got["said"] == [tr("commands.teleport.success.location.single", alice, "8.500000", "-55.000000", "8.500000")], got
    assert got["teleports"] == [{"id": 2, "pos": (0.0, 5.0, 0.0), "delta": (0.0, 0.0, 0.0), "rot": (0.0, 0.0), "relative": 0xFF}]
    settle(a, b)
    assert b.entities[ida].pos == (8.5, -55.0, 8.5), b.entities[ida].pos
    # Absolute, with a rotation; a whole number is the middle of its block.
    got = run_command(a, "tp @s 10 -60 9 90 45")
    assert got["said"] == [tr("commands.teleport.success.location.single", alice, "10.500000", "-60.000000", "9.500000")]
    assert got["teleports"] == [{"id": 3, "pos": (10.5, -60.0, 9.5), "delta": (0.0, 0.0, 0.0), "rot": (90.0, 45.0), "relative": 0}]
    settle(a, b)
    e = b.entities[ida]
    assert e.pos == (10.5, -60.0, 9.5) and (e.yaw, e.pitch) == (90.0, 45.0), (e.pos, e.yaw, e.pitch)
    # Others: Bob to Alice, then everyone to a place - and each is told where it now is.
    got = run_command(a, "teleport Bob Alice")
    assert got["said"] == [tr("commands.teleport.success.entity.single", bob, alice)] and not got["teleports"]
    tp = run_command(b, "list")["teleports"]
    assert len(tp) == 1 and (tp[0]["pos"], tp[0]["rot"], tp[0]["relative"]) == ((10.5, -60.0, 9.5), (90.0, 45.0), 0), tp
    got = run_command(a, "tp @a 8.5 -60 8.5")
    assert got["said"] == [tr("commands.teleport.success.location.multiple", 2, "8.500000", "-60.000000", "8.500000")]
    assert got["teleports"][0]["relative"] == 0x18      # the rotation was not given: it stays (Y_ROT | X_ROT)
    run_command(b, "list")
    settle(a, b)
    assert a.entities[idb].pos == (8.5, -60.0, 8.5) and b.entities[ida].pos == (8.5, -60.0, 8.5)
    # Facing: a teleport that leaves the rotation be, then the place to turn to - told to her
    # (from her feet: anchor 0), for her client to turn itself. Or an entity, by its eyes: the
    # place is those. (What the others see of her is what her client then says - this one nothing.)
    got = run_command(a, "tp @s 8.5 -60 8.5 facing 8.5 -60 18.5")
    assert got["said"] == [tr("commands.teleport.success.location.single", alice, "8.500000", "-60.000000", "8.500000")]
    assert got["teleports"][0]["relative"] == 0x18 and got["looks"] == [{"from": 0, "pos": (8.5, -60.0, 18.5)}], got
    got = run_command(a, "tp @s 4.5 -60 8.5 facing entity Bob eyes")
    eyes = -60.0 + struct.unpack(">f", struct.pack(">f", 1.62))[0]
    assert got["looks"] == [{"from": 0, "pos": (8.5, eyes, 8.5), "entity": idb, "to": 1}], got
    assert run_command(a, "tp @s ~ ~ ~ facing entity Nobody")["said"] == [failure(tr("argument.entity.notfound.entity"))]
    run_command(a, "tp @s 8.5 -60 8.5")
    # Far away: the view follows, and the place is as real as any (a block can be set there).
    got = run_command(a, "tp 1000 -60 1000", ticks=6)
    assert got["teleports"][0]["pos"] == (1000.5, -60.0, 1000.5)
    a.sync_chunks(2, (62, 62))     # (made by the workers, in their own time: so many ticks are no measure of it)
    got = run_command(a, "setblock ~ ~ ~1 stone")
    assert got["blocks"] == {(1000, -60, 1001): mc.BLOCK["kStone"]}, got
    settle(a, b)
    assert ida not in b.entities                        # out of Bob's sight
    run_command(a, "tp Bob", ticks=6)
    settle(a, b)
    assert b.entities[ida].pos == (8.5, -60.0, 8.5)
    # What cannot be: outside the world, nobody of that name, a selector that does not parse.
    assert run_command(a, "tp 0 30000000 0")["said"] == [failure(tr("commands.teleport.invalidPosition"))]
    assert run_command(a, "tp Nobody")["said"] == [failure(tr("argument.entity.notfound.entity"))]
    line = "kill @e[type=nonsense]"
    assert run_command(a, line)["said"] == [failure(tr("argument.entity.options.type.invalid", "minecraft:nonsense")), here(line, 13)]
    line = "give @e stone"
    assert run_command(a, line)["said"] == [failure(tr("argument.player.entities")), here(line, 0)]

    # /give: into the inventory, with the sound and the item that flies in - there for one tick.
    sounds, log = len(b.sounds), len(b.entity_log)
    got = run_command(a, "give @s diamond 3")
    assert got["said"] == [tr("commands.give.success.single", 3, item_name("diamond"), alice)], got
    assert a.slots[36] == plain("kDiamond", 3) and server_menu(a)[36] == plain("kDiamond", 3)
    settle(b)
    sound, source, where, volume, pitch = b.sounds[sounds]
    assert (sound, source, where) == (mc.SOUND["kEntityItemPickup"], 7, (8.5, -60.0, 8.5)), b.sounds[sounds]
    assert abs(volume - 0.2) < 1e-6 and 0.6 <= pitch <= 3.4, (volume, pitch)
    flown = [(n, w) for n, eid, w in b.entity_log[log:] if n in ("add_entity", "remove_entities")]
    assert [n for n, w in flown] == ["add_entity", "remove_entities"] and not of_type(b, "kItem"), flown
    got = run_command(a, "give @a stone 130")           # more than a stack: three of them
    assert got["said"] == [tr("commands.give.success.multiple", 130, item_name("stone", block=True), 2)]
    assert [a.slots[i] for i in (37, 38, 39)] == [plain("kStone", 64), plain("kStone", 64), plain("kStone", 2)]
    settle(b)
    assert b.slots[36] == plain("kStone", 64) and b.slots[38] == plain("kStone", 2)
    assert run_command(a, "give Bob enchanted_golden_apple")["said"] == [
        tr("commands.give.success.single", 1, item_name("enchanted_golden_apple", color="aqua"), bob)]
    got = run_command(a, "give @s ender_pearl 1601")    # a hundred stacks is the most
    assert got["said"] == [failure(tr("commands.give.failed.toomanyitems", 1600, item_name("ender_pearl")))]
    line = "give @s stone 0"
    assert run_command(a, line)["said"] == [failure(tr("argument.integer.low", 1, 0)), here(line, 14)]
    # With components: each a tag as text, read by the component's Codec. The answer shows the
    # stack as it is - its own name in italics, the colour of its rarity (an enchantment raises
    # it), and under the pointer the item with its components, in the order of vanilla's HashMap.
    got = run_command(a, "give @s diamond_sword[custom_name='Sting',enchantments={sharpness:5},damage=7]")
    shown = got["said"][0]["with"][1]
    assert got["said"][0]["translate"] == "commands.give.success.single" and shown["color"] == "aqua", got
    assert shown["with"] == [{"text": "", "extra": ["Sting"], "italic": mc.Byte(1)}], shown
    assert shown["hover_event"] == {"action": "show_item", "id": "minecraft:diamond_sword", "components": {
        "minecraft:damage": 7, "minecraft:enchantments": {"minecraft:sharpness": 5}, "minecraft:custom_name": "Sting"}}, shown
    settle(a)
    sword = next(s for s in a.slots if s and s[0] == I["kDiamondSword"])
    assert set(sword[2]) == {"kCustomName", "kEnchantments", "kDamage"} and mc.nbt(sword[2]["kCustomName"]) == mc.nbt("Sting"), sword
    line = "give @s diamond[damage=-1]"
    assert run_command(a, line)["said"] == [
        failure(tr("arguments.item.component.malformed", "minecraft:damage", "Not a valid value of this component")), here(line, 23)]
    line = "give @s diamond[damage=1,damage=2]"
    assert run_command(a, line)["said"] == [failure(tr("arguments.item.component.repeated", "minecraft:damage"))]
    line = "give @s diamond[food={}]"
    assert run_command(a, line)["said"] == [
        failure("Items with the component minecraft:food are not supported by this server yet"), here(line, 16)]
    assert run_command(a, "give @s diamond_sword[max_stack_size=16]")["said"] == [
        failure(tr("arguments.item.malformed", "Item cannot be both damageable and stackable"))]
    assert run_command(a, "give Nobody stone")["said"] == [failure(tr("argument.entity.notfound.player"))]

    # /summon: an entity like any other - shown, selected, killed. It has no mind of its own:
    # it stands where it is put, and falls when that is in the air.
    before = set(a.entities)
    got = run_command(a, "summon armor_stand ~2 ~ ~")
    (eid,) = set(a.entities) - before
    stand = a.entities[eid]
    assert stand.type == mc.ENTITY_TYPE["kArmorStand"] and stand.pos == (10.5, -60.0, 8.5), (stand.type, stand.pos)
    uuid = "-".join((stand.uuid[:8], stand.uuid[8:12], stand.uuid[12:16], stand.uuid[16:20], stand.uuid[20:]))
    shown = {"translate": "entity.minecraft.armor_stand", "insertion": uuid,
             "hover_event": {"action": "show_entity", "id": "minecraft:armor_stand", "name": tr("entity.minecraft.armor_stand"),
                             "uuid": mc.IntArray(struct.unpack(">4i", bytes.fromhex(stand.uuid)))}}
    assert got["said"] == [tr("commands.summon.success", shown)], got
    settle(b)
    assert b.entities[eid].pos == stand.pos
    run_command(a, "summon minecraft:armor_stand 12 -60 8")
    run_command(a, "summon cow")
    assert len(of_type(a, "kArmorStand")) == 2 and len(of_type(a, "kCow")) == 1
    # Selectors: the nearest stand; then by a box, by distance, by what they are not.
    mark = len(b.entity_log)
    got = run_command(a, "tp @e[type=armor_stand,sort=nearest,limit=1] ~ ~3 ~")
    assert got["said"] == [tr("commands.teleport.success.location.single", shown, "8.500000", "-57.000000", "8.500000")], got
    # Three blocks up it does not stay: it falls as a living thing does, and ten ticks later it
    # stands on the ground again - under where it was put, and the players it lands among do
    # not push it (ArmorStand.isPushable).
    settle(a, b, ticks=16)
    heard = [what[1] for name, what in log_of(b, eid, mark) if name in ("move_entity_pos", "entity_position_sync")]
    # (Nobody is told of the teleport itself: a stand's viewers hear where it is every third tick.)
    assert heard[0][0] == 8.5 and heard[0][2] == 8.5 and -57.5 < heard[0][1] <= -57.0, heard
    for cl in (a, b):
        assert cl.entities[eid].pos == (8.5, -60.0, 8.5) and cl.entities[eid].on_ground, cl.entities[eid].pos
    # Facing: what is no player is turned by the server (Entity.lookAt) - to the north-east, and up.
    got = run_command(a, "tp @e[type=armor_stand,sort=nearest,limit=1] ~ ~ ~ facing ~4 ~4 ~-4")
    assert not got["looks"]
    settle(a, b, ticks=4)
    e = b.entities[eid]
    assert e.pos == (8.5, -60.0, 8.5) and abs(e.yaw + 135) < 1.5 and abs(e.pitch + 35.26) < 1.5, (e.pos, e.yaw, e.pitch)
    assert run_command(a, "kill @e[type=!player,type=!cow,type=!armor_stand,distance=..2]")["said"] == [failure(tr("argument.entity.notfound.entity"))]
    got = run_command(a, "kill @e[type=armor_stand,x=8,dx=0,y=-60,dy=1]")
    assert got["said"] == [tr("commands.kill.success.single", shown)] and eid not in a.entities
    got = run_command(a, "kill @e[type=!player]")
    # (The stand is gone at once; the cow dies of it, as of any hit - twenty ticks: a_mob_dies.)
    assert got["said"] == [tr("commands.kill.success.multiple", 2)] and not of_type(a, "kArmorStand")
    settle(a, b, ticks=24)
    # (What the cow left lies where it died - it may have walked off since it was summoned, out of the players' reach.)
    left = {e.type for e in b.entities.values() if e.id != ida}
    assert not of_type(a, "kCow") and left <= {mc.ENTITY_TYPE["kItem"], mc.ENTITY_TYPE["kExperienceOrb"]}, left
    line = "summon nonsense"
    assert run_command(a, line)["said"] == [failure(tr("argument.resource.not_found", "minecraft:nonsense", "minecraft:entity_type")), here(line, 15)]
    assert run_command(a, "summon player")["said"] == [failure(tr("entity.not_summonable", "minecraft:player"))]
    assert run_command(a, "summon cow 0 30000000 0")["said"] == [failure(tr("commands.summon.invalidPosition"))]
    # A summoned TNT is a primed one: it falls, and its fuse burns down from 80.
    run_command(a, "summon tnt ~ ~4 ~3")
    settle(a, ticks=12)
    ((tid, tnt),) = of_type(a, "kTnt").items()
    assert tnt.pos[1] < -56.0 and 60 <= tnt.data[mc.TNT_DATA["kFuse"]][1] < 80, (tnt.pos, tnt.data)
    # A client lets a primed TNT fall by itself between the server's updates, so when a command
    # moves one, whoever sees it is told at once (teleport_entity; a stand's viewers were not):
    # where it is now, and that a place given outright leaves it no velocity.
    mark = len(b.entity_log)
    run_command(a, "tp @e[type=tnt] 8.5 -40 14.5")
    settle(b, ticks=1)
    moved = [what for name, what in log_of(b, tid, mark) if name == "teleport_entity"]
    assert len(moved) == 1 and moved[0][0] == (8.5, -40.0, 14.5) and moved[0][1] == (0.0, 0.0, 0.0), log_of(b, tid, mark)
    run_command(a, "kill @e[type=tnt]")


def tick_stats(srv: Server) -> list:
    """The server's own account of its ticks (--debug, one line every 100 ticks): per line
    (ms avg, ms worst, ms entity tracker, ms entities' ticks, ms flush, KiB/tick, players, entities, at rest)."""
    return re.findall(r"tick: ([\d.]+) ms avg, ([\d.]+) ms worst, ([\d.]+) ms of it the entity tracker, ([\d.]+) ms the entities' own "
                      r"ticks, ([\d.]+) ms flush, [\d.]+ ms block ticks; ([\d.]+) KiB/tick sent; (\d+) players, (\d+) entities "
                      r"\((\d+) at rest\)", srv.read_log())


F32_098 = struct.unpack(">f", struct.pack(">f", 0.98))[0]      # (double) 0.98f


def living_fall(y: float, ground: float, ticks: int) -> list:
    """Where a living entity that nobody steers is after each tick of a fall onto flat ground:
    LivingEntity.aiStep and travelInAir, written out for one axis. [0] is where it starts.

    A tick: a velocity under 0.003 is dropped; the entity moves by its velocity, as far as the
    ground lets it (Entity.move keeps the position when it was stopped within 1e-7 of nothing);
    stopped, the velocity is gone; then gravity, 0.08, and the drag on what is left, 0.98f."""
    vy, out = 0.0, [y]
    for _ in range(ticks):
        if abs(vy) < 0.003:
            vy = 0.0
        moved = max(vy, ground - y) if vy < 0 else vy
        if moved * moved > 1.0e-7 or vy * vy - moved * moved < 1.0e-7:
            y = y + moved
        if moved != vy:
            vy = 0.0
        vy = (vy - 0.08) * F32_098
        out.append(y)
    return out


@test()
def things_fall(srv: Server):
    """What is in the air falls, what is thrown flies, what is walked into gives way - tick for
    tick as on a vanilla server (the arithmetic is tested against one in tests/unit/physics_test.cpp;
    this is that it runs, and that clients hear of it)."""
    a, b = srv.client(), srv.client()
    ja = join(a, "Alice")
    jb = join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    settle(a, b)
    make_op(srv, a, "Alice")

    # ---- an armor stand put ten blocks up. Bob is told where it is every third tick, each time
    # with the ticks that passed (a living entity's path), in steps of 1/4096 of a block - and
    # exactly when it lands. Every one of those positions is on the path the model above takes.
    before = set(b.entities)
    run_command(a, "summon armor_stand 8.5 -50 12.5")
    settle(a, b, ticks=40)
    (eid,) = set(b.entities) - before
    stand = b.entities[eid]
    assert stand.spawned[0] == (8.5, -50.0, 12.5) and stand.pos == (8.5, -60.0, 12.5) and stand.on_ground, (stand.spawned, stand.pos)
    steps = list(stand.steps)
    told = [(name, what[1], steps.pop(0) if what[0] else 0)           # ...a step of so many ticks, or just a place
            for name, what in log_of(b, eid) if name in ("move_entity_pos", "move_entity_pos_rot", "entity_position_sync")]
    assert not steps and len(told) >= 6, (told, stand.steps)
    path = living_fall(-50.0, -60.0, 60)

    def on_path(first: int) -> bool:
        tick = first
        for name, pos, step in told:
            tick += step
            if not 0 <= tick < len(path) or (pos[0], pos[2]) != (8.5, 12.5):
                return False
            if abs(pos[1] - path[tick]) > (0.0 if name == "entity_position_sync" else 1 / 8192 + 1e-12):
                return False
        return True

    assert [first for first in range(-3, 4) if on_path(first)], (told, path[:30])
    assert told[-1][:2] == ("entity_position_sync", (8.5, -60.0, 12.5))   # the landing: on the ground, to the last bit

    # ---- a stone thrown straight ahead: three tenths of a block a tick the way Bob looks (+z),
    # a tenth up give or take a tenth, a fiftieth of anything; it lands three to five blocks off,
    # slides a little and lies there, on the ground to the last bit.
    look(b, 0.0, 0.0)
    give(b, 36, I["kStone"], 1)
    action(b, DROP_ONE)
    settle(a, b, ticks=60)
    (item,) = of_type(a, "kItem").values()
    where, (vx, vy, vz) = item.spawned
    assert where == (SPAWN[0], DROP_Y, SPAWN[2]), where
    assert abs(vx) < 0.0201 and -0.0001 < vy < 0.2001 and 0.2799 < vz < 0.3201, item.spawned
    x, y, z = item.pos
    assert y == SPAWN[1] and item.on_ground and abs(x - SPAWN[0]) < 0.6 and 2.5 < z - SPAWN[2] < 5.5, item.pos
    assert of_type(b, "kItem")[item.id].pos == item.pos

    # ---- a cow put where the two of them stand, a little to the side: each of them pushes it
    # (and it pushes itself off them) until nothing touches - a cow is 0.9 wide, a player 0.6.
    before = set(a.entities)
    run_command(a, "summon cow 8.9 -60 8.5 {" + NO_SPEED + "}")
    settle(a, b, ticks=40)
    (eid,) = set(a.entities) - before
    x, y, z = a.entities[eid].pos
    assert 9.2499 <= x < 10.5 and y == -60.0 and abs(z - 8.5) < 1e-9, (x, y, z)
    assert b.entities[eid].pos == (x, y, z)

    # ---- at rest. Seven seconds on, the three of them lie and stand still, and the server has
    # stopped ticking them in full (its own account of it, every five seconds, says so) - which
    # nobody can tell from outside: the item's viewers hear of it as often as ever.
    mark = len(a.entity_log)
    settle(a, b, ticks=140)
    assert int(tick_stats(srv)[-1][8]) == 3, tick_stats(srv)[-1]
    # (An item at rest falls for three ticks and is stopped by the ground in the fourth, and its
    # velocity is sent whenever it is found changed: at its update every 20 ticks - 0.04, 0.08 or
    # 0.12 down, by where in that round the update falls - and when the ground has stopped it
    # again. Unless its update falls on that very tick: then there is never anything to say.)
    heard = [what for name, what in log_of(a, item.id, mark) if name == "set_entity_motion"]
    assert not heard or (len(heard) >= 12 and {round(v[1] / -0.04) for v in heard} in ({0, 1}, {0, 2}, {0, 3})), heard
    # What wakes them: the ground going from under them...
    ix, iz = math.floor(item.pos[0]), math.floor(item.pos[2])
    run_command(a, f"fill {ix - 1} -61 {iz - 1} {ix + 1} -61 {iz + 1} air")
    run_command(a, "fill 8 -61 12 8 -61 12 air")
    collect(a, ticks=12)        # (the holes and their light, to both)
    collect(b, ticks=12)
    assert a.entities[item.id].pos[1] == -61.0 and a.entities[item.id].on_ground, a.entities[item.id].pos
    assert a.entities[stand.id].pos == (8.5, -61.0, 12.5) and b.entities[stand.id].pos == (8.5, -61.0, 12.5)
    # ...and somebody walking into them: Bob steps into the cow, and it gives way again.
    walk(b, jb, x - 0.3, 8.5, 10)
    settle(a, b, ticks=30)
    assert a.entities[eid].pos[0] > x + 0.3 and a.entities[eid].pos[1] == -60.0, (a.entities[eid].pos, x)


@test()
def setworldspawn_command(srv: Server):
    """/setworldspawn (SetWorldSpawnCommand, MinecraftServer.setRespawnData): where the world begins
    and the way one faces there. Everyone is told where it changed (a compass points at it); a
    newcomer appears there turned so, and so does one that comes back from the dead with no place of
    its own. What a vanilla server answers is compared by tools/vanilla/command_probe.py (section
    spawn)."""
    a, b = srv.client(), srv.client()
    ja = join(a, "Alice")
    join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    settle(a, b)
    # A flat world has none of its own: what a client is told is where players appear, facing south.
    assert ja["spawn"] == ("minecraft:overworld", (8, -60, 8), 0.0, 0.0), ja["spawn"]
    make_op(srv, a, "Alice")

    def told(line: str, x: int, y: int, z: int, yaw: float, pitch: float) -> list:
        got = run_command(a, line)
        assert got["said"] == [tr("commands.setworldspawn.success", x, y, z, mc.Float(yaw), mc.Float(pitch), "minecraft:overworld")], got["said"]
        return got["spawns"]

    # The yaw wrapped, the pitch held within [-90, 90] (RespawnData.of) - and Bob is told as well.
    assert told("setworldspawn 20 -60 4 450 -100", 20, -60, 4, 90.0, -90.0) == [("minecraft:overworld", (20, -60, 4), 90.0, -90.0)]
    assert spawn_told(b.expect("set_default_spawn_position")) == ("minecraft:overworld", (20, -60, 4), 90.0, -90.0)
    assert told("setworldspawn 20 -60 4 90 -90", 20, -60, 4, 90.0, -90.0) == [], "the same again: nobody is told"
    # Without a place: the block Alice is in, turned to no side whichever way she looks; "~" turns from where she looks.
    look(a, 30.0, 15.0)
    assert told("setworldspawn", 8, -60, 8, 0.0, 0.0) == [("minecraft:overworld", (8, -60, 8), 0.0, 0.0)]
    b.expect("set_default_spawn_position")
    assert told("setworldspawn ~12 ~ ~-4 ~60 ~", 20, -60, 4, 90.0, 15.0) == [("minecraft:overworld", (20, -60, 4), 90.0, 15.0)]
    b.expect("set_default_spawn_position")
    assert run_command(a, "setworldspawn 0 0 30000000")["said"] == [failure(tr("argument.pos.outofbounds"))]

    # Bob dies, and comes back where the world begins now, turned as it says: he has no place of his own.
    got = run_command(a, "kill Bob")["said"]
    assert got[-1] == tr("commands.kill.success.single", player_name("Bob")), got
    settle(a, b)
    b.recv_pending_chat()
    back = come_back(b)
    assert back["teleport"]["pos"] == (20.5, -60.0, 4.5) and back["teleport"]["rot"] == (90.0, 15.0), back["teleport"]
    settle(a, b)
    # A newcomer appears there, turned so, and is told where the world begins.
    c = srv.client()
    jc = join(c, "Carol")
    a.expect("player_info_update")
    b.expect("player_info_update")
    assert jc["teleport"]["pos"] == (20.5, -60.0, 4.5) and jc["teleport"]["rot"] == (90.0, 15.0), jc["teleport"]
    assert jc["spawn"] == ("minecraft:overworld", (20, -60, 4), 90.0, 15.0), jc["spawn"]
    # Far away, where no chunk is loaded: the spawn's column is read as it is set, and the next newcomer stands on it.
    c.send("player_loaded")
    assert told("setworldspawn 2000 -60 -3000", 2000, -60, -3000, 0.0, 0.0) == [("minecraft:overworld", (2000, -60, -3000), 0.0, 0.0)]
    for cl in (b, c):
        assert spawn_told(cl.expect("set_default_spawn_position")) == ("minecraft:overworld", (2000, -60, -3000), 0.0, 0.0)
    d = srv.client()
    jd = join(d, "Dave")
    for cl in (a, b, c):
        cl.expect("player_info_update")
    assert jd["teleport"]["pos"] == (2000.5, -60.0, -2999.5) and jd["teleport"]["rot"] == (0.0, 0.0), jd["teleport"]


@test()
def clear_command(srv: Server):
    """/clear (ClearInventoryCommands, Inventory.clearOrCountMatchingItems): what matches in a
    player's inventory - its 43 slots in their order - its crafting grid and on its cursor, counted
    or taken away, so many at the most. The slots that changed go out, then the grid's result
    (inventoryMenu.slotsChanged), whether anything was found or not; a cell of the grid that is
    emptied tells its result at once. What a vanilla server answers is compared by
    tools/vanilla/command_probe.py (section clear)."""
    a, b = srv.client(), srv.client()
    join(a, "Alice")
    join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    settle(a, b)
    make_op(srv, a, "Alice")
    alice, bob = player_name("Alice"), player_name("Bob")
    give(b, 36, I["kStone"], 10)  # the hotbar's first slot: the inventory's first
    give(b, 9, I["kStone"], 64)
    give(b, 10, I["kDirt"], 5)
    give(b, 5, I["kIronHelmet"])  # the head
    give(b, 45, I["kStone"], 2)   # the off hand
    give(b, 1, I["kStone"], 3)    # a cell of the crafting grid, which makes a button of it
    settle(a, b)
    assert b.slots[0] == plain("kStoneButton"), b.slots[0]

    def clear(line: str) -> tuple:
        mark = len(b.menu_log)
        said = run_command(a, line)["said"]
        settle(b)
        return said, b.menu_log[mark:]

    def slot(n: int, item: str | None = None, count: int = 1) -> tuple:
        return ("container_set_slot", n, plain(item, count) if item else None)

    assert clear("clear Bob stone 0") == ([tr("commands.clear.test.single", 79, bob)], []), "counted: nothing changes"
    assert clear("clear Bob stone 12") == ([tr("commands.clear.success.single", 12, bob)],
                                           [slot(9, "kStone", 62), slot(36), slot(0, "kStoneButton")])
    assert clear("clear Bob minecraft:stone") == ([tr("commands.clear.success.single", 67, bob)],
                                                  [slot(0), slot(1), slot(9), slot(45), slot(0)])
    assert clear("clear Bob #dirt 2") == ([tr("commands.clear.success.single", 2, bob)], [slot(10, "kDirt", 3), slot(0)])
    # On the cursor too (Bob's own guess at the click is right: nothing is sent for it).
    give(b, 9, I["kStone"], 5)
    settle(b)
    menu_click(b, 9, 0, PICKUP, changed={9: None}, carried=(I["kStone"], 5))
    settle(b)
    assert clear("clear Bob") == ([tr("commands.clear.success.single", 9, bob)],
                                  [slot(5), slot(10), ("set_cursor_item", None), slot(0)])
    # Nothing found: an error that names him where he was the only one - the result is sent all the same.
    assert clear("clear Bob") == ([failure(tr("clear.failed.single", bob))], [slot(0)])
    assert clear("clear @a") == ([failure(tr("clear.failed.multiple", 2))], [slot(0)])
    assert clear("clear Bob  stone 0")[0] == [failure(tr("clear.failed.single", bob))], "whitespace before a predicate"
    # Several: the one something was found on is named, more are counted.
    give(a, 36, I["kDirt"], 4)
    give(b, 36, I["kDirt"], 1)
    settle(a, b)
    assert clear("clear @a dirt 0")[0] == [tr("commands.clear.test.multiple", 5, 2)]
    assert clear("clear @a coarse_dirt")[0] == [failure(tr("clear.failed.multiple", 2))]
    assert clear("clear @a *")[0] == [tr("commands.clear.success.multiple", 5, 2)]
    give(a, 36, I["kDirt"], 4)
    settle(a)
    assert clear("clear @a")[0] == [tr("commands.clear.success.single", 4, alice)]
    # What a predicate cannot name: an item or a tag that is not there, behind the name (ItemPredicateArgument) - a
    # name of no characters, in front of where it would be (Identifier.readNonEmpty).
    for line, message, cursor in (("clear Bob nonsense", tr("argument.item.id.invalid", "minecraft:nonsense"), 18),
                                  ("clear Bob #nonsense", tr("arguments.item.tag.unknown", "minecraft:nonsense"), 19),
                                  ("clear Bob Stone", tr("argument.id.invalid"), 10), ("clear Bob #", tr("argument.id.invalid"), 11)):
        assert run_command(a, line)["said"] == [failure(message), here(line, cursor)], line
    # The console is nobody's inventory.
    srv.console("clear")
    srv.wait_log("A player is required to run this command here")


@test()
def command_sounds_kick_stop(srv: Server):
    """/playsound and /stopsound, /kick, the limit on commands in a row, and /stop."""
    a, b = srv.client(), srv.client()
    join(a, "Alice")
    join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    settle(a, b)
    make_op(srv, a, "Alice")
    alice, bob = player_name("Alice"), player_name("Bob")
    harp = "minecraft:block.note_block.harp"

    # A sound by its name - whatever the name: the client looks it up, not the server.
    n = len(a.sounds)
    got = run_command(a, "playsound block.note_block.harp")
    assert got["said"] == [tr("commands.playsound.success.single", harp, alice)], got
    assert a.sounds[n:] == [(harp, 0, (8.5, -60.0, 8.5), 1.0, 1.0)] and len(b.sounds) == 0     # to herself, as "master"
    got = run_command(a, "playsound some:thing voice @a ~ ~2 ~ 0.5 2")
    assert got["said"] == [tr("commands.playsound.success.multiple", "some:thing", 2)]
    settle(b)
    assert a.sounds[-1] == ("some:thing", 9, (8.5, -58.0, 8.5), 0.5, 2.0) and b.sounds[-1] == a.sounds[-1]
    # Out of earshot nothing is sent - unless a least volume is given: then from two blocks away.
    assert run_command(a, "playsound some:thing block Bob ~ ~100 ~")["said"] == [failure(tr("commands.playsound.failed"))]
    got = run_command(a, "playsound some:thing block Bob ~ ~100 ~ 1 1 0.25")
    assert got["said"] == [tr("commands.playsound.success.single", "some:thing", bob)]
    settle(b)
    assert b.sounds[-1] == ("some:thing", 4, (8.5, -58.0, 8.5), 0.25, 1.0), b.sounds[-1]
    line = "playsound some:thing block @a ~ ~ ~ 1 3"
    assert run_command(a, line)["said"] == [failure(tr("argument.float.big", mc.Float(2.0), mc.Float(3.0))), here(line, 38)]
    line = "playsound Some:Thing"     # an identifier has no capitals: it ends before the first, empty
    assert run_command(a, line)["said"] == [failure(tr("command.expected.separator")), here(line, 10)]

    assert run_command(a, "stopsound @a")["said"] == [tr("commands.stopsound.success.sourceless.any")]
    assert run_command(a, "stopsound @a music")["said"] == [tr("commands.stopsound.success.source.any", "music")]
    assert run_command(a, "stopsound Bob * block.note_block.harp")["said"] == [tr("commands.stopsound.success.sourceless.sound", harp)]
    assert run_command(a, "stopsound Bob ui block.note_block.harp")["said"] == [tr("commands.stopsound.success.source.sound", harp, "ui")]
    settle(b)
    assert a.stopped_sounds == [(None, None), (1, None)] and b.stopped_sounds == [(None, None), (1, None), (None, harp), (10, harp)]

    # Twelve commands in a row are two too many for someone who is not an operator.
    for _ in range(12):
        b.send("chat_command", mc.mc_str("list"))
    name, r = b.recv()
    assert name == "disconnect" and r.nbt() == tr("disconnect.spam"), name
    b.expect_closed()
    for _ in range(12):                                   # an operator may
        a.send("chat_command", mc.mc_str("list"))
    assert len(a.recv_pending_chat()) == 12

    # /kick: with the default reason, and with one given; everyone left reads who went.
    c, d = srv.client(), srv.client()
    join(c, "Carol")
    join(d, "Dave")
    got = run_command(a, "kick Carol")
    reason = tr("multiplayer.disconnect.kicked")
    assert got["said"] == [tr("commands.kick.success", player_name("Carol"), reason)], got

    def kicked(cl: Client):
        """The reason this client is thrown out with (after whatever it was still to read)."""
        while True:
            name, r = cl.recv()
            if name == "disconnect":
                why = r.nbt()
                cl.expect_closed()
                return why

    assert kicked(c) == reason
    got = run_command(a, "kick Dave that is довольно")
    assert got["said"] == [tr("commands.kick.success", player_name("Dave"), "that is довольно")]
    assert kicked(d) == "that is довольно"
    assert run_command(a, "kick Nobody")["said"] == [failure(tr("argument.entity.notfound.player"))]
    # A section sign may not travel in chat: the one who types it is thrown out.
    e = srv.client()
    join(e, "Erin")
    e.send("chat_command", mc.mc_str("list §c"))
    assert kicked(e) == tr("multiplayer.disconnect.illegal_characters")

    # /stop: said, logged, done - the server ends by itself, cleanly.
    mark = len(a.chat)
    a.send("chat_command", mc.mc_str("stop"))
    while a.recv()[0] != "disconnect":
        pass
    assert a.said(mark) == [tr("commands.stop.stopping")], a.said(mark)
    assert srv.proc.wait(timeout=5) == 0
    assert "[Alice: Stopping the server]" in srv.read_log()


# ----------------------------------------------------------------------------- chat

CHAT_TYPE = {name.split(":")[1]: i for i, name in enumerate(mc.load_registry("chat_type"))}
A_SIGNATURE = bytes(range(256))


def last_seen(offset: int = 0, bits: int = 0, checksum: int = 0) -> bytes:
    """LastSeenMessages.Update: how far the window moved, which of its 20 were seen, a checksum."""
    return varint(offset) + bits.to_bytes(3, "little") + bytes([checksum])


def chat_body(message: str, signature: bytes | None = None, seen: bytes | None = None, stamp: int = 5, salt: int = 7) -> bytes:
    """ServerboundChatPacket: the message, when it was typed, a salt, a signature or none, what was seen."""
    return mc.mc_str(message) + struct.pack(">qq", stamp, salt) + (b"\x01" + signature if signature else b"\x00") + \
        (last_seen() if seen is None else seen)


def signed_command(line: str, signatures: dict | None = None, seen: bytes | None = None) -> bytes:
    """ServerboundChatCommandSignedPacket: the line, time and salt, a signature for each message
    argument a client with a key signed, what was seen."""
    sigs = signatures or {}
    return mc.mc_str(line) + struct.pack(">qq", 5, 7) + varint(len(sigs)) + \
        b"".join(mc.mc_str(k) + v for k, v in sigs.items()) + (last_seen() if seen is None else seen)


def announced(what: str, name: str) -> tuple:
    """"Steve joined the game" / "Steve left the game", as it stands in a client's chat."""
    return ("system", {"translate": "multiplayer.player." + what, "with": [player_name(name)], "color": "yellow"}, False)


def spoken(c: Client, since: int = 0) -> list:
    """What was said - by players and for them - in c.chat[since:], without the time it was said
    at (the server's own: checked here to be now)."""
    out = []
    for kind, m in ((e[0], e[1]) for e in c.chat[since:] if e[0] != "system"):
        m = dict(m)
        if kind == "player":
            assert abs(m.pop("timestamp") - time.time() * 1000) < 60_000, "a message carries the server's time"
        out.append((kind, m))
    return out


def by_player(name: str, content: str, kind: str = "chat", unsigned=None, target=None) -> tuple:
    """A message as its sender typed it: PlayerChatMessage.unsigned - the sender, no signature,
    the first of no session, nothing seen."""
    return ("player", {"sender": mc.offline_uuid(name), "index": 0, "signature": None, "content": content, "salt": 0,
                       "last_seen": [], "unsigned": unsigned, "type": CHAT_TYPE[kind], "name": player_name(name),
                       "target": target})


def disguised(name, message, kind: str, target=None) -> tuple:
    """A message that is nobody's: what the console says, what a command says for a player."""
    return ("disguised", {"message": message, "type": CHAT_TYPE[kind], "name": name, "target": target})


@test()
def chat(srv: Server):
    """What one player types, the others read - those who show the chat: it goes out as vanilla
    sends the message of a player without a chat session. Who comes and who goes is said to
    everyone. What does not belong in chat puts its sender out."""
    a, b, c, d = srv.client(), srv.client(), srv.client(), srv.client()
    join(a, "Alice")
    assert a.chat == []                              # nobody is told that it has come itself
    join(b, "Bob")
    join(c, "Carol", chat=1)                         # system messages only
    join(d, "Dave", chat=2)                          # nothing at all
    skip_tab_updates(a, 3)
    skip_tab_updates(b, 2)
    skip_tab_updates(c, 1)
    settle(a, b, c, d)
    assert a.chat == [announced("joined", n) for n in ("Bob", "Carol", "Dave")], a.chat
    assert b.chat == [announced("joined", n) for n in ("Carol", "Dave")] and c.chat == [announced("joined", "Dave")]
    assert d.chat == []
    log = srv.read_log()
    assert "Bob joined the game" in log, log[-600:]

    def say(who: Client, *args, **kw) -> list:
        """Send a chat packet; what everyone was then sent of chat, by client."""
        marks = [len(x.chat) for x in (a, b, c, d)]
        who.send("chat", chat_body(*args, **kw))
        settle(a, b, c, d)
        return [x.chat[m:] and spoken(x, m) + [e for e in x.chat[m:] if e[0] == "system"] for x, m in zip((a, b, c, d), marks)]

    # ---- a message: to the two who show chat, the sender among them; the first, index 0, for both.
    hello = by_player("Alice", "hello there")
    assert say(a, "hello there") == [[hello], [hello], [], []]
    assert a.chat_index == 1 and b.chat_index == 1 and c.chat_index == 0
    assert "[Not Secure] <Alice> hello there" in srv.read_log()
    # A signature, a time and a salt of the client's own change nothing: there is no session to
    # check them against, and the message goes out as unsigned as the first.
    signed = by_player("Bob", "мир, 世界 & \U0001F600")
    assert say(b, "мир, 世界 & \U0001F600", signature=A_SIGNATURE, stamp=123456789, salt=-1) == [[signed], [signed], [], []]
    # 256 characters are a message.
    long = by_player("Alice", "x" * 256)
    assert say(a, "x" * 256) == [[long], [long], [], []]
    # Carol does not show what players say - nor what she says herself. The others read her.
    carol = by_player("Carol", "anyone?")
    assert say(c, "anyone?") == [[carol], [carol], [], []]
    # Dave has the chat off: he is told so, in red, and nobody reads him.
    off = ("system", {"translate": "chat.disabled.options", "color": "red"}, False)
    assert say(d, "hello?") == [[], [], [], [off]]
    # ...and nothing a command answers reaches him either.
    assert run_command(d, "list")["said"] == [] and len(run_command(b, "list")["said"]) == 1
    # He turns it on (client_information in play): now he reads, and his count begins.
    d.send("client_information", mc.mc_str("en_us") + struct.pack(">b", 10) + varint(0) + b"\x01" + b"\x7f" + varint(1) +
           b"\x00\x01" + varint(0))
    dave = by_player("Dave", "there you are")
    assert say(d, "there you are") == [[dave], [dave], [], [dave]]
    assert (a.chat_index, b.chat_index, c.chat_index, d.chat_index) == (5, 5, 0, 1)

    # ---- what a client says about what it has seen: nothing, as nothing it is sent is signed.
    # The checksum of nothing is 1, and 0 is "not checked"; a chat_ack of 0 moves nothing.
    b.send("chat_ack", varint(0))
    b.send("chat_session_update", bytes(16) + struct.pack(">q", 1 << 41) + varint(294) + bytes(294) + varint(512) + bytes(512))
    fine = by_player("Bob", "fine")
    assert say(b, "fine", seen=last_seen(0, 0, 1)) == [[fine], [fine], [], [fine]]
    # Anything else is out of step with a server that keeps no window - and is put out.
    for i, (name, packet) in enumerate([("chat", chat_body("x", seen=last_seen(1, 0, 0))),
                                        ("chat", chat_body("x", seen=last_seen(0, 1 << 19, 0))),
                                        ("chat", chat_body("x", seen=last_seen(0, 1 << 20, 0))),
                                        ("chat", chat_body("x", seen=last_seen(0, 0, 2))),
                                        ("chat_command_signed", signed_command("list", seen=last_seen(3, 0, 0))),
                                        ("chat_ack", varint(1))]):
        mark = len(a.chat)
        e = srv.client()
        join(e, f"Eve{i}")
        e.send(name, packet)
        got, r = e.recv()
        assert got == "disconnect" and r.nbt() == tr("multiplayer.disconnect.chat_validation_failed"), (name, got)
        e.expect_closed()
        skip_tab_updates(a, 1)
        a.expect("player_info_remove")
        assert a.chat[mark:] == [announced("joined", f"Eve{i}"), announced("left", f"Eve{i}")], a.chat[mark:]   # and nothing it said
    for cl in (b, c, d):
        cl.ignore = {"player_info_update", "player_info_remove"}
    # A section sign, a control character: out.
    e = srv.client()
    join(e, "Mallory")
    e.send("chat", chat_body("a §c b"))
    got, r = e.recv()
    assert got == "disconnect" and r.nbt() == tr("multiplayer.disconnect.illegal_characters"), got
    e.expect_closed()
    skip_tab_updates(a, 1)
    a.expect("player_info_remove")
    settle(a, b, c, d)
    assert c.chat[-2:] == [announced("joined", "Mallory"), announced("left", "Mallory")], c.chat[-2:]
    assert d.chat[-2:] == [announced("joined", "Mallory"), announced("left", "Mallory")]
    assert "Mallory left the game" in srv.read_log()

    # ---- ten messages at once are one too many for someone who is not an operator: the tenth
    # still goes out, then its sender does.
    mark = len(a.chat)
    b.send_together(*[("chat", chat_body(f"spam {i}")) for i in range(12)])
    got, r = b.recv()
    assert got == "disconnect" and r.nbt() == tr("disconnect.spam"), got
    b.expect_closed()
    a.expect("player_info_remove")
    settle(a)
    assert spoken(a, mark) == [by_player("Bob", f"spam {i}") for i in range(10)], spoken(a, mark)
    make_op(srv, a, "Alice")
    mark = len(a.chat)
    a.send_together(*[("chat", chat_body(f"news {i}")) for i in range(12)])
    settle(a, d)
    assert spoken(a, mark) == [by_player("Alice", f"news {i}") for i in range(12)]
    assert spoken(d)[-1] == by_player("Alice", "news 11")


@test()
def chat_commands(srv: Server):
    """/say, /me, /msg and its other names, /teammsg: a player's own words where its client
    vouches for the line (chat_command_signed), somebody's otherwise; selectors in them are
    names for who may use selectors."""
    a, b, c = srv.client(), srv.client(), srv.client()
    join(a, "Alice")
    join(b, "Bob")
    join(c, "Carol")
    skip_tab_updates(a, 2)
    skip_tab_updates(b, 1)
    for cl in (a, b, c):
        cl.send("player_loaded")
    settle(a, b, c)
    make_op(srv, a, "Alice")
    alice, bob, carol = player_name("Alice"), player_name("Bob"), player_name("Carol")

    def typed(who: Client, line: str, signed: bool = True, **kw) -> list:
        """A command line as a client sends one with message arguments; what all three read."""
        marks = [len(x.chat) for x in (a, b, c)]
        who.send("chat_command_signed", signed_command(line, **kw)) if signed else who.send("chat_command", mc.mc_str(line))
        settle(a, b, c)
        return [spoken(x, m) + [e[1] for e in x.chat[m:] if e[0] == "system"] for x, m in zip((a, b, c), marks)]

    # ---- /me: anyone may. From a client the action is the player's own; a line that came as a
    # plain chat_command is said for it, by nobody.
    waves = by_player("Bob", "waves", "emote_command")
    assert typed(b, "me waves") == [[waves]] * 3
    for_bob = disguised(bob, "waves", "emote_command")
    assert typed(b, "me waves", signed=False) == [[for_bob]] * 3
    log = srv.read_log()
    assert "[Not Secure] * Bob waves" in log, log[-600:]
    # Bob may not use selectors: his "@a" is two characters.
    at = by_player("Bob", "greets @a", "emote_command")
    assert typed(b, "me greets @a") == [[at]] * 3
    # ...and not /say: it is not a command to him.
    assert typed(b, "say hi")[1] == [failure(tr("command.unknown.command")), here("say hi", 0)]

    # ---- /say, by an operator: selectors become names - shown in place of what was typed.
    shown = {"text": "hello ", "extra": [alice, "!"]}
    says = by_player("Alice", "hello @s!", "say_command", unsigned=shown)
    assert typed(a, "say hello @s!") == [[says]] * 3
    everyone = {"text": "", "extra": [alice, {"text": ", ", "color": "gray"}, bob, {"text": ", ", "color": "gray"}, carol]}
    all_of_you = by_player("Alice", "@a: tea?", "say_command", unsigned={"text": "", "extra": [everyone, ": tea?"]})
    assert typed(a, "say @a: tea?") == [[all_of_you]] * 3
    plain = by_player("Alice", "just this", "say_command")
    assert typed(a, "say just this") == [[plain]] * 3
    assert typed(a, "say hello @s!", signed=False) == [[disguised(alice, shown, "say_command")]] * 3
    # A selector that is wrong is the line's mistake; an '@' that is none is a character.
    line = "say hi @e[type=nothing]"
    got = typed(a, line)[0]
    assert got == [failure(tr("argument.entity.options.type.invalid", "minecraft:nothing")), here(line, 15)], got
    assert typed(a, "say a@b @ @x") == [[by_player("Alice", "a@b @ @x", "say_command")]] * 3
    # More than 256 characters are no message.
    assert typed(a, "say " + "x" * 257)[0] == [failure(tr("argument.message.too_long", 257, 256))]
    assert typed(a, "say " + "x" * 256)[2] == [by_player("Alice", "x" * 256, "say_command")]

    # ---- a client with a key signs its message arguments and names them: those and no others.
    assert typed(a, "say signed", signatures={"message": A_SIGNATURE}) == [[by_player("Alice", "signed", "say_command")]] * 3
    bad = {"text": "", "extra": [tr("chat.disabled.invalid_command_signature")], "color": "red"}
    assert typed(a, "say signed", signatures={"reason": A_SIGNATURE}) == [[bad], [], []]
    assert typed(a, "say signed", signatures={"message": A_SIGNATURE, "other": A_SIGNATURE}) == [[bad], [], []]
    assert typed(a, "list", signatures={"message": A_SIGNATURE}) == [[bad], [], []]

    # ---- /msg, /tell, /w: the one it is for reads it, the one who wrote it reads it back.
    for word in ("msg", "tell", "w"):
        got = typed(b, f"{word} Alice psst")
        assert got == [[by_player("Bob", "psst", "msg_command_incoming")],
                       [by_player("Bob", "psst", "msg_command_outgoing", target=alice)], []], got
    got = typed(a, "msg @a all of you")      # to each of three: three echoes, hers among what she is sent
    out = [by_player("Alice", "all of you", "msg_command_outgoing", target=t) for t in (alice, bob, carol)]
    into = by_player("Alice", "all of you", "msg_command_incoming")
    assert got == [[out[0], into, out[1], out[2]], [into], [into]], got
    assert typed(b, "msg Nobody hi")[1] == [failure(tr("argument.entity.notfound.player"))]
    assert typed(b, "msg Alice", signed=False)[1][0] == failure(tr("command.unknown.command"))
    assert typed(b, "msg Carol pst", signed=False) == [[], [disguised(bob, "pst", "msg_command_outgoing", target=carol)],
                                                       [disguised(bob, "pst", "msg_command_incoming")]]

    # ---- /teammsg: there are no teams to be in.
    assert typed(b, "teammsg hello")[1] == [failure(tr("commands.teammsg.failed.noteam"))]
    assert typed(b, "tm hello")[1] == [failure(tr("commands.teammsg.failed.noteam"))]

    # ---- the console: nobody's words, under the name "Server".
    marks = [len(x.chat) for x in (a, b, c)]
    srv.console("say backup in five @a")
    srv.wait_log("[Not Secure] [Server] backup in five Alice, Bob, Carol")
    srv.console("me yawns")
    srv.wait_log("[Not Secure] * Server yawns")
    srv.console("msg Bob you there?")
    srv.wait_log("You whisper to Bob: you there?")
    srv.console("teammsg hi")
    srv.wait_log("An entity is required to run this command here")
    settle(a, b, c)
    backup = disguised("Server", {"text": "backup in five ", "extra": [everyone]}, "say_command")
    yawns = disguised("Server", "yawns", "emote_command")
    assert spoken(a, marks[0]) == [backup, yawns] and spoken(c, marks[2]) == [backup, yawns]
    assert spoken(b, marks[1]) == [backup, yawns, disguised("Server", "you there?", "msg_command_incoming")]

    # ---- /kick's reason is a message too: with names for selectors.
    mark = len(a.chat)
    a.send("chat_command_signed", signed_command("kick Carol enough, says @s"))
    got, r = c.recv()
    assert got == "disconnect" and r.nbt() == {"text": "enough, says ", "extra": [alice]}, got
    c.expect_closed()


# ----------------------------------------------------------------------------- time

CLOCK = {name.split(":")[1]: i for i, name in enumerate(mc.load_registry("world_clock"))}
OVERWORLD, THE_END = CLOCK["overworld"], CLOCK["the_end"]


def suggestions(c: Client, line: str, request: int = 1) -> tuple:
    """command_suggestion for a line as typed (with its slash); the answer: (start, length, texts)."""
    c.send("command_suggestion", varint(request) + mc.mc_str(line))
    r = c.expect("command_suggestions")
    assert r.varint() == request
    start, length = r.varint(), r.varint()
    texts = []
    for _ in range(r.varint()):
        texts.append(r.str())
        assert not r.bool(), "a tooltip"
    r.done()
    return start, length, texts


@test()
def tick_command(srv: Server):
    """/tick: the rate, which everyone is told; a game that stands still - its time, a fuse, what
    falls - while its players go on; steps of it; a sprint, which is so many ticks with no wait
    between them and then the game as it was. What the server suggests for a rate and a time."""
    a, b = srv.client(), srv.client()
    join(a, "Alice")
    join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    settle(a, b)
    assert (a.tick_rate, a.tick_frozen, a.tick_steps) == (float(TICK_RATE), False, 0)
    line = "tick freeze"
    assert run_command(b, line)["said"] == [failure(tr("command.unknown.command")), here(line, 0)]   # an admin's
    make_op(srv, a, "Alice")
    tree = a.commands["children"]["tick"]["children"]
    assert list(tree) == ["query", "rate", "step", "sprint", "unfreeze", "freeze"], list(tree)
    rate = tree["rate"]["children"]["rate"]
    assert rate["properties"] == {"min": 1.0, "max": 10000.0} and rate["suggestions"] == "minecraft:ask_server", rate
    assert list(tree["step"]["children"]) == ["stop", "time"] and tree["step"]["executable"]
    assert list(tree["sprint"]["children"]) == ["stop", "time"] and not tree["sprint"]["executable"]
    for word in ("step", "sprint"):
        time_node = tree[word]["children"]["time"]
        assert time_node["properties"] == {"min": 1} and time_node["suggestions"] == "minecraft:ask_server", time_node

    def tick(line: str) -> list:
        """Run a /tick line as Alice: what she is told. Bob has been told the same of the ticks."""
        said = run_command(a, "tick " + line)["said"]
        settle(b)
        assert (b.tick_rate, b.tick_frozen, b.tick_steps) == (a.tick_rate, a.tick_frozen, a.tick_steps), "Bob was told otherwise"
        return said

    def game_time() -> int:
        (said,) = run_command(a, "time query gametime")["said"]
        return int(said["with"][0])

    # rate: told to everyone, said as Java's "%.1f" says it (a half goes up).
    assert tick("rate 1000.25") == [tr("commands.tick.rate.success", "1000.3")] and a.tick_rate == 1000.25
    assert tick(f"rate {TICK_RATE}") == [tr("commands.tick.rate.success", f"{TICK_RATE}.0")] and a.tick_rate == float(TICK_RATE)
    line = "tick rate 0.5"
    assert tick("rate 0.5") == [failure(tr("argument.float.low", mc.Float(1.0), mc.Float(0.5))), here(line, 10)]
    # A game that runs has nothing to step, and nothing to stop.
    assert tick("step") == [failure(tr("commands.tick.step.fail"))]
    assert tick("step stop") == [failure(tr("commands.tick.step.stop.fail"))]
    assert tick("sprint stop") == [failure(tr("commands.tick.sprint.stop.fail"))]

    # ---- freeze: the game's time stands, a primed TNT hangs where it was with its fuse as it was.
    fuse_of = mc.TNT_DATA["kFuse"]
    run_command(a, "summon tnt ~ ~4 ~3")
    assert tick("freeze") == [tr("commands.tick.status.frozen")] and a.tick_frozen is True
    a.ticks(12)     # (where it was is told every tenth tick of the tracker, which goes on)
    ((tid, tnt),) = of_type(a, "kTnt").items()
    at, fuse, t0 = tnt.pos, tnt.data[fuse_of][1], game_time()
    assert at[1] < -56.0 and fuse < 80, (at, fuse)      # it had begun to fall
    a.ticks(25)
    assert (tnt.pos, tnt.data[fuse_of][1], game_time()) == (at, fuse, t0)
    # ...while a player is no part of what stands still: Alice walks, and Bob sees her.
    a.send("move_player_pos", struct.pack(">dddB", 9.5, SPAWN[1], 8.5, 1))
    settle(a, b)
    assert b.entities[a.entity_id].pos == (9.5, SPAWN[1], 8.5), b.entities[a.entity_id].pos
    # Whoever joins is told that it stands.
    c = srv.client()
    assert join(c, "Carol")["ticking"] == (float(TICK_RATE), True, 0)
    for cl in (a, b):
        cl.expect("player_info_update")
    c.close()
    for cl in (a, b):
        cl.expect("player_info_remove")
    settle(a, b)
    a.mark_chat_read()

    # ---- step: so many ticks all the same - of a frozen game only - and no more.
    assert tick("step 3") == [tr("commands.tick.step.success", 3)] and a.tick_steps == 3
    a.ticks(12)
    assert (game_time(), tnt.data[fuse_of][1]) == (t0 + 3, fuse - 3)
    assert tick("step stop") == [failure(tr("commands.tick.step.stop.fail"))]       # they are done
    assert tick("step") == [tr("commands.tick.step.success", 1)] and a.tick_steps == 1
    a.ticks(3)
    assert game_time() == t0 + 4
    assert tick("step 1d") == [tr("commands.tick.step.success", 24000)] and a.tick_steps == 24000
    assert tick("step stop") == [tr("commands.tick.step.stop.success")] and a.tick_steps == 0
    t1 = game_time()
    assert t0 + 4 < t1 < t0 + 4 + 60, (t0, t1)
    a.ticks(5)
    assert game_time() == t1
    run_command(a, "kill @e[type=tnt]")

    # ---- sprint: the ticks asked for, one after the other without a wait - and one before them
    # at the usual pace, the tick that takes the game out of its freeze - then frozen as before.
    # The server says how fast it was, to its log and to the operators.
    def sprint(line: str) -> tuple:
        """Run a /tick line that ends a sprint, now or soon: what Alice is told besides the
        server's report, and the report - which may come before her answer, or ticks after it."""
        def is_report(m) -> bool:
            return m.get("translate") == "chat.type.admin" and m["with"][0] == "Server" and \
                m["with"][1]["translate"] == "commands.tick.sprint.report"
        said = run_command(a, "tick " + line)["said"]
        end = time.time() + 30
        while not any(is_report(m) for m in said):
            assert time.time() < end, f"the sprint did not end: {said}"
            said += a.recv_pending_chat()
        settle(a, b)
        assert (b.tick_rate, b.tick_frozen, b.tick_steps) == (a.tick_rate, a.tick_frozen, a.tick_steps), "Bob was told otherwise"
        (done,) = [m["with"][1] for m in said if is_report(m)]
        assert len(done["with"]) == 2 and re.fullmatch(r"\d+\.\d\d", done["with"][1]), done
        return [m for m in said if not is_report(m)], done

    said, done = sprint("sprint 200")
    assert said == [tr("commands.tick.status.sprinting")], said
    per_second, ms_per_tick = done["with"]
    assert per_second > 2 * TICK_RATE, done     # not at the pace of the clock
    srv.wait_log(f"Sprint completed with {per_second} ticks per second, or {ms_per_tick} ms per tick")
    assert a.tick_frozen is True
    assert game_time() == t1 + 201
    # A sprint is stopped by hand, or by the next one - after which "before" was a sprint, not a freeze.
    assert tick("sprint 100d") == [tr("commands.tick.status.sprinting")] and a.tick_frozen is False
    assert sprint("sprint stop")[0] == [tr("commands.tick.sprint.stop.success")] and a.tick_frozen is True
    assert tick("sprint 100d") == [tr("commands.tick.status.sprinting")]
    assert sprint("sprint 5")[0] == [tr("commands.tick.sprint.stop.success"), tr("commands.tick.status.sprinting")]
    assert a.tick_frozen is False
    # freeze ends a sprint too.
    assert tick("sprint 100d") == [tr("commands.tick.status.sprinting")]
    assert sprint("freeze")[0] == [tr("commands.tick.status.frozen")] and a.tick_frozen is True
    assert tick("unfreeze") == [tr("commands.tick.status.running")] and a.tick_frozen is False

    # ---- query: what it is doing, the rate with the time a tick takes and may take, and where
    # the last hundred ticks lie.
    said = tick("query")
    assert len(said) == 3 and said[0]["translate"] in ("commands.tick.status.running", "commands.tick.status.lagging"), said
    assert said[1]["translate"] == "commands.tick.query.rate.running" and said[1]["with"][0] == f"{TICK_RATE}.0" and \
        said[1]["with"][2] == f"{1000 / TICK_RATE:.1f}", said
    assert said[2]["translate"] == "commands.tick.query.percentiles" and said[2]["with"][3] == 100 and \
        all(re.fullmatch(r"\d+\.\d", v) for v in said[1]["with"][1:2] + said[2]["with"][:3]), said

    # ---- what the server suggests: TickCommand's own lists, not the units of a time.
    assert suggestions(a, "/tick rate ") == (11, 0, ["20"])
    assert suggestions(a, "/tick step ") == (11, 0, ["1s", "1t", "stop"])
    assert suggestions(a, "/tick step 1") == (11, 1, ["1s", "1t"])
    assert suggestions(a, "/tick sprint ") == (13, 0, ["1d", "3d", "60s", "stop"])
    assert suggestions(b, "/tick rate ") == (0, 0, [])


@test()
def time_of_day(srv: Server):
    """The world's clocks: everyone is told all of them on joining, the game time every twentieth
    tick, and a clock at once when /time changes it - set, moved on to a time marker, added to,
    paused, run faster. What the server suggests for the arguments it is asked about."""
    a, b = srv.client(), srv.client()
    join(a, "Alice")
    join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    settle(a, b)
    # Joining: one packet with both clocks. In a new world they have run as long as the world has.
    first, clocks = a.time_log[0]
    assert clocks == {OVERWORLD: (first, 0.0, 1.0), THE_END: (first, 0.0, 1.0)}, a.time_log[0]
    assert b.time_log[0][1].keys() == {OVERWORLD, THE_END} and b.time_log[0][0] >= first
    # Then, every twentieth tick, the game time and no clock.
    a.ticks(45)
    beats = a.time_log[1:]
    assert len(beats) >= 2 and all(not named for _, named in beats), a.time_log
    assert all(later[0] - earlier[0] == 20 for earlier, later in zip(beats, beats[1:])), beats
    # /time is a gamemaster's.
    line = "time set day"
    assert run_command(b, line)["said"] == [failure(tr("command.unknown.command")), here(line, 0)]
    make_op(srv, a, "Alice")
    tree = a.commands["children"]["time"]["children"]
    assert list(tree) == ["set", "add", "pause", "resume", "rate", "query", "of"], list(tree)
    assert list(tree["set"]["children"]) == ["time", "timemarker"] and list(tree["query"]["children"]) == ["time", "timeline", "gametime"]
    assert tree["set"]["children"]["time"]["properties"] == {"min": 0}
    assert tree["add"]["children"]["time"]["properties"] == {"min": -2147483648}
    assert tree["set"]["children"]["timemarker"]["suggestions"] == "minecraft:ask_server"
    assert tree["query"]["children"]["timeline"]["suggestions"] == "minecraft:ask_server"
    clock = tree["of"]["children"]["clock"]
    assert clock["properties"] == {"registry": "minecraft:world_clock"} and "suggestions" not in clock
    assert list(clock["children"]) == ["set", "add", "pause", "resume", "rate", "query"] and \
        list(clock["children"]["query"]["children"]) == ["time", "timeline"]

    def time(line: str) -> tuple:
        """Run a /time line as Alice: what she is told, and the clocks everyone was told of."""
        marks = len(a.time_log), len(b.time_log)
        said = run_command(a, "time " + line)["said"]
        settle(b)
        told = [named for _, named in a.time_log[marks[0]:] if named]
        assert told == [named for _, named in b.time_log[marks[1]:] if named], "Bob was told otherwise"
        return said, told

    ow, end = "minecraft:overworld", "minecraft:the_end"
    # A clock that stands still, so that it is where it was put: to a client, one with rate 0.
    said, told = time("pause")
    assert said == [tr("commands.time.pause", ow)] and len(told) == 1 and told[0][OVERWORLD][2] == 0.0, (said, told)
    assert time("pause") == ([failure(tr("commands.time.pause.already_paused", ow))], [])
    # set <ticks>: there, whichever way that is.
    assert time("set 1000") == ([tr("commands.time.set.absolute", ow, 1000)], [{OVERWORLD: (1000, 0.0, 0.0)}])
    assert time("set 1000") == ([failure(tr("commands.time.set.already_at_time", ow, 1000))], [])
    assert time("set 50s") == ([failure(tr("commands.time.set.already_at_time", ow, 1000))], [])
    # set <marker>: on to the next time it is that time of day. (The clock is sent whatever comes of it.)
    at = [{OVERWORLD: (1000, 0.0, 0.0)}]
    assert time("set day") == ([failure(tr("commands.time.set.already_at_time_marker", ow, "minecraft:day"))], at)
    assert time("set noon") == ([tr("commands.time.set.time_marker", ow, "minecraft:noon")], [{OVERWORLD: (6000, 0.0, 0.0)}])
    assert time("set minecraft:night") == ([tr("commands.time.set.time_marker", ow, "minecraft:night")], [{OVERWORLD: (13000, 0.0, 0.0)}])
    assert time("set day") == ([tr("commands.time.set.time_marker", ow, "minecraft:day")], [{OVERWORLD: (25000, 0.0, 0.0)}])
    assert time("set teatime") == ([failure(tr("commands.time.no_time_marker_found", "minecraft:teatime", ow))], [{OVERWORLD: (25000, 0.0, 0.0)}])
    # add: by so much, never to before the beginning.
    assert time("add 2s") == ([tr("commands.time.set.absolute", ow, mc.Long(25040))], [{OVERWORLD: (25040, 0.0, 0.0)}])
    assert time("add -1d") == ([tr("commands.time.set.absolute", ow, mc.Long(1040))], [{OVERWORLD: (1040, 0.0, 0.0)}])
    assert time("add -100000") == ([tr("commands.time.set.absolute", ow, mc.Long(0))], [{OVERWORLD: (0, 0.0, 0.0)}])
    assert time("set 3.5d") == ([tr("commands.time.set.absolute", ow, 84000)], [{OVERWORLD: (84000, 0.0, 0.0)}])
    # query: the clock, a timeline of it (where in its period, how many periods), the level's ticks.
    assert time("query time") == ([tr("commands.time.query.absolute", ow, mc.Long(84000))], [])
    assert time("add 6000") == ([tr("commands.time.set.absolute", ow, mc.Long(90000))], [{OVERWORLD: (90000, 0.0, 0.0)}])
    assert time("query day") == ([tr("commands.time.query.timeline", "minecraft:day", mc.Long(18000))], [])
    assert time("query day repetition") == ([tr("commands.time.query.timeline.repetitions", "minecraft:day", mc.Long(3))], [])
    assert time("query minecraft:moon") == ([tr("commands.time.query.timeline", "minecraft:moon", mc.Long(90000))], [])
    assert time("query early_game repetition") == ([tr("commands.time.query.timeline.repetitions", "minecraft:early_game", mc.Long(0))], [])
    said, told = time("query gametime")
    assert told == [] and len(said) == 1 and said[0]["translate"] == "commands.time.query.gametime", said
    # (A set_time of the command's tick, or of one of the three after it, may have come before the
    # answer was read: it tells a time a little later.)
    assert isinstance(said[0]["with"][0], mc.Long) and a.game_time - 4 <= said[0]["with"][0] <= a.game_time + 40, (said, a.game_time)
    line = "time query week"
    assert time("query week")[0] == [failure(tr("argument.resource.not_found", "minecraft:week", "minecraft:timeline")), here(line, 15)]
    # of <clock>: another clock. The end's has run all the while; the day is not its timeline.
    said, told = time("of the_end query time")
    assert said[0]["with"][1] > first and told == []
    assert time("of the_end query day") == ([failure(tr("commands.time.wrong_timeline_for_clock", "minecraft:day", end))], [])
    assert time("of minecraft:the_end set 5") == ([tr("commands.time.set.absolute", end, 5)], [{THE_END: (5, 0.0, 1.0)}])
    assert time("of the_end set noon")[0] == [failure(tr("commands.time.no_time_marker_found", "minecraft:noon", end))]
    assert time("of overworld query time") == ([tr("commands.time.query.absolute", ow, mc.Long(90000))], [])
    # rate: how fast a clock runs - told at once, used once it runs again.
    assert time("rate 2.5") == ([tr("commands.time.rate", ow, mc.Float(2.5))], [{OVERWORLD: (90000, 0.0, 0.0)}])
    assert time("rate 2.5") == ([failure(tr("commands.time.rate.already_same", ow, mc.Float(2.5)))], [])
    line = "time rate 1001"
    assert time("rate 1001")[0] == [failure(tr("argument.float.big", mc.Float(1000.0), mc.Float(1001.0))), here(line, 10)]
    said, told = time("resume")
    assert said == [tr("commands.time.resume", ow)] and told[0][OVERWORLD][2] == 2.5, (said, told)
    assert time("resume") == ([failure(tr("commands.time.pause.already_running", ow))], [])
    a.ticks(21)
    said, told = time("pause")
    ticks, partial, rate = told[0][OVERWORLD]
    assert 90000 + 50 <= ticks <= 90000 + 150 and partial in (0.0, 0.5) and rate == 0.0, told

    # ---- suggestions, for the arguments the tree says to ask the server about.
    assert suggestions(a, "/time set ") == (10, 0, ["minecraft:day", "minecraft:midnight", "minecraft:night", "minecraft:noon"])
    assert suggestions(a, "/time set n") == (10, 1, ["minecraft:night", "minecraft:noon"])
    assert suggestions(a, "/time set mid") == (10, 3, ["minecraft:midnight"])
    assert suggestions(a, "/time set 5") == (11, 0, ["d", "s", "t"])
    assert suggestions(a, "time query ") == (11, 0, ["gametime", "minecraft:day", "minecraft:early_game", "minecraft:moon",
                                                    "minecraft:villager_schedule", "time"])
    assert suggestions(a, "/time of the_end set ") == (0, 0, [])     # the end's clock has no markers
    assert suggestions(a, "/time of the_end query ") == (23, 0, ["time"])
    assert suggestions(a, "/time set x", request=77) == (0, 0, [])
    assert suggestions(b, "/time set ") == (0, 0, [])           # not Bob's command: nothing
    assert suggestions(b, "/t") == (1, 1, ["teammsg", "tell", "tm"])
    # One answer a tick, to the latest question.
    a.send_together(("command_suggestion", varint(1) + mc.mc_str("/time set d")), ("command_suggestion", varint(2) + mc.mc_str("/time set m")))
    r = a.expect("command_suggestions")
    assert r.varint() == 2
    settle(a)

    # ---- someone who joins now is told the clocks as they are.
    c = srv.client()
    join(c, "Carol")
    assert c.time_log[0][1] == {OVERWORLD: (ticks, partial, 0.0), THE_END: (c.time_log[0][1][THE_END][0], 0.0, 1.0)}, c.time_log[0]


@test(advance_time="false")
def time_that_stands_still(srv: Server):
    """advance-time=false (the game rule advance_time): no clock runs; the level's ticks do."""
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    assert a.time_log[0][1] == {OVERWORLD: (0, 0.0, 0.0), THE_END: (0, 0.0, 0.0)}, a.time_log[0]
    a.ticks(45)
    assert a.game_time >= a.time_log[0][0] + 20 and all(not named for _, named in a.time_log[1:])   # the level's ticks go on
    make_op(srv, a, "Alice")
    assert run_command(a, "time query time")["said"] == [tr("commands.time.query.absolute", "minecraft:overworld", mc.Long(0))]
    mark = len(a.time_log)
    assert run_command(a, "time set 500")["said"] == [tr("commands.time.set.absolute", "minecraft:overworld", 500)]
    assert [named for _, named in a.time_log[mark:] if named] == [{OVERWORLD: (500, 0.0, 0.0)}]
    a.ticks(25)
    assert run_command(a, "time query time")["said"] == [tr("commands.time.query.absolute", "minecraft:overworld", mc.Long(500))]


def weather_levels(start: float, steps: int, on: bool) -> list:
    """Level.rainLevel over so many ticks: a hundredth a tick towards all or none, summed as floats."""
    f32 = lambda v: struct.unpack(">f", struct.pack(">f", v))[0]
    out, level = [], f32(start)
    for _ in range(steps):
        level = min(max(f32(level + f32(0.01)) if on else f32(level - f32(0.01)), 0.0), 1.0)
        out.append(level)
    return out


@test()
def the_weather_turns(srv: Server):
    """/weather: the sky follows it a hundredth a tick, and everyone is told each step - how much it
    rains, how much it thunders - and, when that makes it rain (more than a fifth) or stop, that
    too, with both levels once more. Someone who joins in the rain is told so; under a clear sky
    nothing. The game rule advance_weather. Ticks are counted: the game stands still and is stepped."""
    RAIN, THUNDER, START, STOP = mc.RAIN_LEVEL_CHANGE, mc.THUNDER_LEVEL_CHANGE, mc.START_RAINING, mc.STOP_RAINING
    a = wet_start(srv)
    b = srv.client()
    a.ignore = b.ignore = {"player_info_update"}    # (who comes and goes)
    join(b, "Bob")
    b.send("player_loaded")
    settle(a, b)
    assert a.weather_log == b.weather_log == []        # a clear sky: nothing on joining, nothing since

    def told(ticks: int) -> list:
        """What so many game ticks tell everyone of the weather."""
        marks = len(a.weather_log), len(b.weather_log)
        step_game(a, ticks)
        settle(b)
        assert a.weather_log[marks[0]:] == b.weather_log[marks[1]:], "Bob was told otherwise"
        return a.weather_log[marks[0]:]

    tree = a.commands["children"]["weather"]["children"]
    assert list(tree) == ["clear", "rain", "thunder"], list(tree)
    for kind in tree.values():
        assert kind["executable"] and list(kind["children"]) == ["duration"] and kind["children"]["duration"]["properties"] == {"min": 1}
    assert "weather" not in b.commands["children"]         # a gamemaster's
    assert run_command(a, "weather rain 0")["said"][0] == failure(tr("argument.time.tick_count_too_low", 1, 0))

    # Rain: nothing until a tick passes; then a step a tick, and with the twentieth it rains.
    assert run_command(a, "weather rain 1000")["said"] == [tr("commands.weather.set.rain")]
    up = weather_levels(0.0, 101, True)
    assert up[19] > 0.2 >= up[18] and up[99] < 1.0 == up[100]
    assert told(19) == [(RAIN, level) for level in up[:19]]
    assert told(1) == [(RAIN, up[19]), (START, 0.0), (RAIN, up[19]), (THUNDER, 0.0)]
    # Carol comes into the rain: that it rains, and how much.
    c = srv.client()
    join(c, "Carol")
    c.send("player_loaded")
    settle(c)
    assert c.weather_log == [(START, 0.0), (RAIN, up[19]), (THUNDER, 0.0)], c.weather_log
    # Thunder (which is rain too): both levels a tick, the rain's first; the thunder's is told as it is,
    # not by the rain. The rain is whole with its hundred-and-first step, and then only thunder is told.
    assert run_command(a, "weather thunder 1d")["said"] == [tr("commands.weather.set.thunder")]
    assert told(81) == [step for pair in zip([(RAIN, level) for level in up[20:]], [(THUNDER, level) for level in up[:81]]) for step in pair]
    assert told(20) == [(THUNDER, level) for level in up[81:]]
    assert told(5) == [] and (a.rain_level, a.thunder_level) == (1.0, 1.0)
    # Dave comes into the storm.
    d = srv.client()
    join(d, "Dave")
    d.send("player_loaded")
    settle(d)
    assert d.weather_log == [(START, 0.0), (RAIN, 1.0), (THUNDER, 1.0)], d.weather_log
    # Rain alone again: the thunder goes, a step a tick.
    assert run_command(a, "weather rain 1d")["said"] == [tr("commands.weather.set.rain")]
    down = weather_levels(1.0, 101, False)
    assert down[79] > 0.2 >= down[80] and down[99] > 0.0 == down[100]
    assert told(101) == [(THUNDER, level) for level in down] and told(3) == []
    # A clear sky: with the eighty-first step it rains no more, with the hundred-and-first there is none.
    assert run_command(a, "weather clear 1d")["said"] == [tr("commands.weather.set.clear")]
    assert told(80) == [(RAIN, level) for level in down[:80]]
    assert told(1) == [(RAIN, down[80]), (STOP, 0.0), (RAIN, down[80]), (THUNDER, 0.0)]
    assert told(20) == [(RAIN, level) for level in down[81:]]
    assert told(5) == [] and (a.rain_level, a.thunder_level) == (0.0, 0.0)
    # Without a duration it is drawn (not seen from here); the answer is the same.
    assert run_command(a, "weather clear")["said"] == [tr("commands.weather.set.clear")]
    # The game rule: without it the weather stands as it was set - a rain of one tick goes on.
    rule = "gamerule minecraft:advance_weather"
    assert run_command(a, rule)["said"] == [tr("commands.gamerule.query", "advance_weather", "true")]
    assert run_command(a, rule + " false")["said"] == [tr("commands.gamerule.set", "advance_weather", "false")]
    assert run_command(a, rule + " false")["said"] == [failure(tr("commands.gamerule.not_set", "advance_weather", "false"))]
    assert run_command(a, "weather rain 1")["said"] == [tr("commands.weather.set.rain")]
    assert told(30)[-1] == (RAIN, up[29])
    # ...and with it the tick is over at once: the rain's timer runs out, and down it goes - while the
    # thunder's, which /weather set with it, runs out too and turns a thunder that was off on (vanilla's own).
    assert run_command(a, rule + " true")["said"] == [tr("commands.gamerule.set", "advance_weather", "true")]
    falls = weather_levels(up[29], 2, False)
    assert told(2) == [(RAIN, falls[0]), (THUNDER, up[0]), (RAIN, falls[1]), (THUNDER, up[1])]


@test()
def the_weather_is_kept():
    """A world that is left in a thunderstorm is in one when it is opened again - in all of it."""
    world = tempfile.mkdtemp(prefix="world-weather-")
    srv = None
    try:
        srv = Server(EXE, world=world)
        a = srv.client()
        join(a, "Alice")
        a.send("player_loaded")
        settle(a)
        make_op(srv, a, "Alice")
        assert run_command(a, "weather thunder 1d")["said"] == [tr("commands.weather.set.thunder")]
        settle(a, ticks=8)
        assert 0.0 < a.rain_level < 0.5, a.rain_level
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        with open(os.path.join(world, "world.json")) as f:
            kept = json.load(f)["weather"]
        assert kept["raining"] is True and kept["thundering"] is True and kept["clear_weather_time"] == 0, kept
        assert 24000 - 200 < kept["rain_time"] == kept["thunder_time"] < 24000, kept

        srv = Server(EXE, world=world)
        c = srv.client()
        join(c, "Carol")
        c.send("player_loaded")
        settle(c)
        assert c.weather_log == [(mc.START_RAINING, 0.0), (mc.RAIN_LEVEL_CHANGE, 1.0), (mc.THUNDER_LEVEL_CHANGE, 1.0)], c.weather_log
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test(random_tick_speed=4096, simulation_distance=2)
def grass_sleeps_at_night(srv: Server):
    """Grass spreads where the light above it is 9 or more - the sky's light less what the time
    of day takes from it: none at noon, eleven levels at midnight."""
    a = srv.client()
    join(a, "Alice", view=2)
    a.send("player_loaded")
    settle(a)
    grass, dirt = mc.BLOCK["kGrassBlock"], mc.BLOCK["kDirt"]
    srv.console("time pause")
    srv.console("time set midnight")
    srv.wait_log("to time marker minecraft:midnight")
    settle(a, ticks=3)
    assert a.clocks[OVERWORLD] == (18000, 0.0, 0.0), a.clocks
    # A hole in the grass, at midnight: the dirt at its bottom stays dirt.
    dig(a, (8, -61, 12), seq=1)
    changes = collect(a, ticks=40)
    assert changes == {(8, -61, 12): AIR}, changes
    # Dusk, as long as the sky still gives nine levels: at tick 13014 of the day it is 15 - 6.
    srv.console("time set 13015")
    srv.wait_log("to 13015 tick")
    changes = collect(a, ticks=40)
    assert changes == {}, changes
    srv.console("time set 37014")
    srv.wait_log("to 37014 tick")
    changes = until(a, lambda ch: ch.get((8, -62, 12)) == grass)
    assert changes == {(8, -62, 12): grass}, changes
    # ...and a torch does what the sun does not: light of its own is not the sky's to take.
    mark = len(srv.read_log())     # (it said "midnight" once already)
    srv.console("time set midnight")
    srv.wait_log("to time marker minecraft:midnight", since=mark)
    dig(a, (11, -61, 12), seq=2)
    changes = collect(a, ticks=40)
    assert changes == {(11, -61, 12): AIR}, changes
    give(a, 36, I["kTorch"])
    click(a, (12, -61, 12), 1, seq=3)
    changes = until(a, lambda ch: ch.get((11, -62, 12)) == grass)
    assert changes.get((11, -62, 12)) == grass and dirt not in changes.values(), changes


def join_many(srv: Server, n: int, view: int, online: bool = False) -> list:
    """n bots joined at once, a thread each; returns their clients in order."""
    errors, clients = [], [None] * n

    def one(i):
        try:
            c = srv.client(timeout=60)
            j = join(c, f"Bot{i:03d}", online=online, view=view)
            assert set(j["chunks"]) == mc.view_chunks(*j["center"], j["view"])
            clients[i] = c
        except Exception as e:  # noqa: BLE001
            errors.append(f"Bot{i:03d}: {e!r}")

    threads = [threading.Thread(target=one, args=(i,)) for i in range(n)]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    assert not errors, errors[:5]
    return clients


# (A hundred Python clients: a core of their own, of the eight the pool leaves free. What it asserts
# is what they are shown, not how long the server took.)
@test(max_players=100, view_distance=2, tick_rate=20)
def crowd(srv: Server):
    """60 players on one spot: everyone is shown everyone, and everyone's picture of the others is exact."""
    n = 60
    clients = join_many(srv, n, view=2)
    ids = [c.entity_id for c in clients]
    assert len(set(ids)) == n
    for c in clients:
        c.ignore = {"player_info_update"}  # the tab-list entries of those who joined later
    settle(*clients)
    for c in clients:
        assert set(c.entities) == set(ids) - {c.entity_id}, f"{len(c.entities)} of {n - 1} others"
    # Everyone walks to a place of its own, in a few steps; all stay within sight of each other.
    where = {}
    for step in range(1, 5):
        for i, c in enumerate(clients):
            where[c.entity_id] = (SPAWN[0] - 4.0 + (i % 8) * step * 0.25, SPAWN[1], SPAWN[2] - 4.0 + (i // 8) * step * 0.25)
            c.send("move_player_pos_rot", struct.pack(">dddffB", *where[c.entity_id], float(i * 5 % 360), 0.0, 1))
        settle(*clients, ticks=1)
    settle(*clients)
    for i, c in enumerate(clients):
        for eid, e in c.entities.items():
            assert e.pos == where[eid], f"Bot{i:03d} has entity {eid} at {e.pos}, it is at {where[eid]}"
        assert len(c.entities) == n - 1
    # One leaves: everyone else is told once.
    clients[0].close()
    for c in clients[1:]:
        c.expect("player_info_remove")
        assert set(c.entities) == set(ids[1:]) - {c.entity_id}


def crowd_load(srv: Server, n: int, seconds: int, online: bool) -> None:
    """n players within sight of each other, all walking and turning 20 times a second. Reports
    what a tick costs; three of them check that what they decode is where everyone is."""
    import select
    watchers = 3
    t0 = time.time()
    clients = join_many(srv, n, view=2, online=online)
    print(f"    {n} joins in {time.time() - t0:.1f}s (client-side Python is the bottleneck)")
    ids = [c.entity_id for c in clients]
    assert len(set(ids)) == n and max(ids) == n  # ids are slots: dense, small
    watch, rest = clients[:watchers], clients[watchers:]
    for c in watch:
        c.pump(1.0)
        assert len(c.entities) == n - 1, len(c.entities)

    stop = threading.Event()

    def drain():  # the other 497 only have to keep their sockets empty
        socks = [c.sock for c in rest]
        while not stop.is_set():
            ready, _, _ = select.select(socks, [], [], 0.05)
            for sk in ready:
                try:
                    sk.recv(1 << 18)
                except OSError:
                    pass
    threading.Thread(target=drain, daemon=True).start()

    # Everyone walks a circle of its own inside a 16 x 16 block square: always within 32 blocks of
    # everyone else. Coordinates are multiples of 1/64, so what a watcher decodes must be exact.
    where = {}
    cpu0, t1 = srv.cpu_seconds(), time.time()
    ticks = seconds * 20
    for tick in range(ticks):
        for i, c in enumerate(clients):
            ang = (tick * 9 + i * 37) % 360
            x = SPAWN[0] - 8 + (i % 23) * 0.6875 + round(math.cos(math.radians(ang)) * 64) / 64
            z = SPAWN[2] - 8 + (i // 23) * 0.6875 + round(math.sin(math.radians(ang)) * 64) / 64
            where[c.entity_id] = (x, SPAWN[1], z)
            c.send("move_player_pos_rot", struct.pack(">dddffB", x, SPAWN[1], z, float(ang), 0.0, 1))
        for c in watch:
            c.pump(0.0)
        time.sleep(max(0.0, t1 + (tick + 1) * 0.05 - time.time()))
    wall = time.time() - t1
    cpu = srv.cpu_seconds() - cpu0
    for c in watch:
        c.pump(0.6)
    for c in watch:
        assert len(c.entities) == n - 1
        for eid, e in c.entities.items():
            assert e.pos == where[eid], f"entity {eid} is seen at {e.pos}, it is at {where[eid]}"
    stop.set()
    full = [s for s in tick_stats(srv) if int(s[6]) == n]
    print(f"    {n} players x 20 moves/s for {wall:.1f}s, each seeing {n - 1}, {'encrypted' if online else 'plain'}: "
          f"server used {100 * cpu / wall:.0f}% of one core (all threads)")
    for avg, worst, ent, _, flush, kib, *_ in full[-2:]:
        print(f"    tick thread: {avg} ms avg, {worst} ms worst per tick - {ent} ms the entity tracker, {flush} ms the flush "
              f"(encryption + hand-over); {kib} KiB sent per tick")
    assert full, "no tick statistics in the server log"
    # The average must fit a tick with room to spare. The worst tick is only held to that without
    # encryption: with it, this scenario is bound by AES on the tick thread (see "What a tick of
    # this costs" in docs/architecture.md), and the bots share the machine's cores with it.
    assert all(float(s[0]) < 40.0 for s in full[-2:]), "ticks are taking too long on average"
    assert online or all(float(s[1]) < 50.0 for s in full[-2:]), "a tick took longer than a tick"
    for c in clients:
        c.close()


@test(alone=True, slow=True, max_players=200, view_distance=2, debug="true", tick_rate=20)
def ten_thousand_at_rest(srv: Server):
    """What a tick costs with ten thousand things lying about and nobody there: 150 bots each
    walk a row and drop a stone every block and a half - 68 of them, nothing near enough to
    anything to merge with it - and leave; then as many armor stands are summoned from the
    console. The layout is the one tools/vanilla/physics_probe.py perf gives a vanilla server;
    this prints the server's own account of its ticks, for docs/architecture.md to set the two
    side by side."""
    bots, each = 150, 68
    errors = []

    def listen(c: Client, seconds: float) -> bool:
        """Read and drop what arrives for a while, answering what a client must: a keep-alive,
        and a teleport - true if there was one."""
        asked, until = False, time.time() + seconds
        while True:
            if time.time() >= until:        # (not "until nothing comes": with thousands of items in sight something always does)
                c.sock.settimeout(60)
                return asked
            c.sock.settimeout(max(until - time.time(), 0.001))
            try:
                name, r = c.recv_any()
            except (socket.timeout, BlockingIOError, TimeoutError):
                c.sock.settimeout(60)
                return asked
            if name == "player_position":
                tid, where = r.varint(), (r.f64(), r.f64(), r.f64())
                r.take(24)
                c.send("accept_teleportation", varint(tid) + struct.pack(">dddff", *where, r.f32(), r.f32()))
                asked = True
            elif name == "keep_alive":
                c.send("keep_alive", r.take(8))

    def one(i):
        try:
            c = srv.client(timeout=60)
            join(c, f"Bot{i:03d}", view=2)
            c.send("player_loaded")
            # To the start of a row of its own, well away from where the later bots join (they
            # would pick the items up). A server that still waits for a teleport to be confirmed
            # ignores moves: answer, should it ask again, and go again.
            z = 8.5 + 1.5 * i
            for _ in range(40):
                c.send("move_player_pos_rot", struct.pack(">dddffB", 40.5, SPAWN[1], z, 0.0, DOWN, 1))
                if not listen(c, 0.4):
                    break
            for k in range(each):                # along the row: a step, a stone at its feet
                c.send("move_player_pos", struct.pack(">dddB", 40.5 + 1.5 * k, SPAWN[1], z, 1))
                c.send("set_creative_mode_slot", struct.pack(">h", -1) + mc.item_stack(I["kStone"], 1))
            # ...and away again at once: two seconds on, an item can be picked up, and a slow bot is still there.
            c.send("move_player_pos", struct.pack(">dddB", SPAWN[0], SPAWN[1], SPAWN[2], 1))
            listen(c, 0.3)
            c.close()
        except Exception as e:  # noqa: BLE001
            errors.append(f"Bot{i:03d}: {e!r}")

    for first in range(0, bots, 30):         # thirty at a time: more and the bots starve each other
        threads = [threading.Thread(target=one, args=(i,)) for i in range(first, min(first + 30, bots))]
        for t in threads:
            t.start()
        for t in threads:
            t.join()
    assert not errors, errors[:5]

    def account(what: str, entities: int) -> None:
        time.sleep(16)      # they fall, slide, lie - and three of the server's accounts go by
        # (Give or take a few: two stones that landed within reach of each other are one stack now.)
        quiet = [st for st in tick_stats(srv) if int(st[6]) == 0 and abs(int(st[7]) - entities) <= entities // 100]
        assert quiet, tick_stats(srv)[-3:]
        avg, worst, tracker, ticks, flush, _, _, count, rest = quiet[-1]
        print(f"    {what}: {count} entities, {rest} of them at rest - a tick takes {avg} ms: {tracker} ms the entity tracker, "
              f"{ticks} ms the entities' own ticks ({float(ticks) * 1e6 / int(count):.1f} ns each)")
        assert int(rest) >= int(count) * 0.98 and float(avg) < 5.0, quiet[-1]

    account("items", bots * each)
    for i in range(100):                     # (a hundred lines at a time: the console's ring is not endless)
        for k in range(100):
            srv.console(f"summon armor_stand {40.5 + i * 0.9} -60 {12.5 + k * 0.9}")
        time.sleep(0.06)
    account("items and armor stands", bots * each + 10000)


@test(alone=True, slow=True, max_players=500, view_distance=2, debug="true", tick_rate=20)
def crowd_500(srv: Server):
    """The worst case the server is built for, without encryption (offline mode)."""
    crowd_load(srv, 500, 11, online=False)


@test(alone=True, slow=True)
def crowd_500_online():
    """The same crowd in online mode: every byte of it goes through AES-CFB8 in the flush."""
    mock = MockSessionServer()
    srv = Server(EXE, online_mode="true", session_server=mock.url, max_players=500, view_distance=2, debug="true", tick_rate=20)
    try:
        crowd_load(srv, 500, 11, online=True)
    finally:
        code = srv.stop()
        mock.stop()
        assert code == 0, f"server exit code {code}\n{srv.read_log()[-2000:]}"


# (As crowd: the server's cost is printed, not asserted.) Out of the pool: two hundred clients in Python
# are a core for six seconds by themselves and were forty-six beside fifteen other scenarios - longer than
# the server waits for a keep-alive's answer, so the first of them were gone when the last had joined.
@test(heavy=True, max_players=400, tick_rate=20)
def many_players(srv: Server):
    n = 200
    errors = []
    clients = [None] * n

    def one(i):
        try:
            c = srv.client(timeout=30)
            j = join(c, f"Bot{i:03d}", view=5)
            assert set(j["chunks"]) == mc.view_chunks(*j["center"], 5)
            clients[i] = c
        except Exception as e:  # noqa: BLE001
            errors.append(f"Bot{i:03d}: {e!r}")

    t0 = time.time()
    threads = [threading.Thread(target=one, args=(i,)) for i in range(n)]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    assert not errors, errors[:5]
    c = srv.client()
    c.handshake(1)
    c.send("status_request")
    assert json.loads(c.expect("status_response").str())["players"]["online"] == n
    print(f"    {n} concurrent joins in {time.time() - t0:.2f}s (client-side Python is the bottleneck)")

    # Steady state: every client moves 20 times a second for a second. Report what that costs the server.
    cpu0, t1 = srv.cpu_seconds(), time.time()
    for tick in range(20):
        for i, cl in enumerate(clients):
            cl.send("move_player_pos_rot", struct.pack(">dddffB", 8.5 + (tick % 5) * 0.1, 64.0, 8.5, float(i), 0.0, 1))
        time.sleep(max(0.0, t1 + (tick + 1) * 0.05 - time.time()))
    wall = time.time() - t1
    print(f"    {n} players x 20 moves/s: server used {100 * (srv.cpu_seconds() - cpu0) / wall:.1f}% of one core")
    for cl in clients:
        cl.close()
    deadline = time.time() + 5
    while True:
        c = srv.client()
        c.handshake(1)
        c.send("status_request")
        online = json.loads(c.expect("status_response").str())["players"]["online"]
        if online == 0:
            break
        assert time.time() < deadline, f"{online} players still online after everyone left"
        time.sleep(0.05)


@test(slow=True)
def keepalive(srv: Server):
    c = srv.client(timeout=20)
    join(c, "Patient")
    t0 = time.time()
    ka = c.expect("keep_alive").i64()
    assert 13 < time.time() - t0 < 17, time.time() - t0
    c.send("keep_alive", struct.pack(">q", ka))
    c.expect("keep_alive")  # still connected one interval later


@test(slow=True)
def keepalive_timeout_kicks(srv: Server):
    c = srv.client(timeout=50)
    join(c, "Silent")
    c.expect("keep_alive")  # never answered
    assert c.expect("disconnect").nbt_text() == "Timed out"
    c.expect_closed()


# ----------------------------------------------------------------------------- runner

EXE = ""


# ----------------------------------------------------------------------------- the world's life cycle

def build_something(a: Client) -> dict:
    """Alice leaves her mark near the spawn: a chest with twenty stone in it, a stone on the
    ground, a glowstone at the edge of the chunk (its light crosses into the next). Returns where."""
    chest, glow = (8, -60, 10), (15, -60, 8)
    give(a, 36, I["kChest"])
    give(a, 37, I["kStone"], 21)
    give(a, 38, I["kGlowstone"])
    click(a, (8, -61, 10), 1, seq=1)
    assert collect(a)[chest] == mc.BLOCK["kChest"]
    click(a, chest, 1, seq=2)
    collect(a)
    assert a.window and a.window["type"] == "kGeneric9x3"
    a.send("set_carried_item", struct.pack(">h", 1))
    menu_click(a, 55, 0, QUICK_MOVE)        # the stone into the chest...
    settle(a)
    assert a.window["slots"][0] == plain("kStone", 21)
    menu_click(a, 0, 1, PICKUP)             # ...and (right click: half, rounded up) eleven of it out again,
    menu_click(a, 55, 1, PICKUP)            # one of them back into the hand
    menu_click(a, 0, 0, PICKUP)             # and the other ten back
    settle(a)
    assert a.window["slots"][0] == plain("kStone", 20) and a.window["slots"][55] == plain("kStone", 1), a.window["slots"][:1]
    close_window(a)
    settle(a)
    a.send("move_player_pos", struct.pack(">dddB", 13.5, SPAWN[1], 8.5, 1))   # within reach of the chunk's edge
    a.send("set_carried_item", struct.pack(">h", 2))
    click(a, (15, -61, 8), 1, seq=3)
    assert collect(a, ticks=6)[glow] == mc.BLOCK["kGlowstone"]
    a.send("set_carried_item", struct.pack(">h", 1))
    look(a, 0.0, DOWN)
    action(a, DROP_ONE)                     # the one stone, at her feet - and away from it before it can be taken again
    settle(a)
    a.send("move_player_pos", struct.pack(">dddB", 9.5, SPAWN[1], 8.5, 1))
    return {"chest": chest, "glow": glow}


def build_more(a: Client) -> dict:
    """...and, after build_something (Alice looks down): a smoker that burns coal, full of beef, and
    a barrel with twenty stone in it. Returns where."""
    smoker, barrel = (10, -60, 10), (11, -60, 7)
    for slot, (item, count) in enumerate((("kSmoker", 1), ("kBeef", 64), ("kCoal", 1), ("kBarrel", 1), ("kStone", 20))):
        give(a, 39 + slot, I[item], count)
    a.send("set_carried_item", struct.pack(">h", 3))
    click(a, (10, -61, 10), 1, seq=4)
    a.send("set_carried_item", struct.pack(">h", 6))
    click(a, (11, -61, 7), 1, seq=5)
    up = mc.BLOCK["kBarrel"] + 8                # its mouth towards Alice: up
    assert shows(collect(a), {smoker: mc.BLOCK["kSmoker"], barrel: up})
    click(a, smoker, 1, seq=6)
    collect(a)
    menu_click(a, 34, 0, QUICK_MOVE)
    menu_click(a, 35, 0, QUICK_MOVE)
    changes = collect(a, ticks=4)
    assert changes[smoker] == mc.BLOCK["kSmoker"] - 1 and a.window["data"][1] == 800 and a.window["data"][3] == 100, a.window["data"]
    close_window(a)
    settle(a)
    click(a, barrel, 1, seq=7)
    collect(a)
    menu_click(a, 61, 0, QUICK_MOVE)
    settle(a)
    assert a.window["slots"][0] == plain("kStone", 20)
    close_window(a)
    assert collect(a)[barrel] == up             # shut again: that is how it is saved
    return {"smoker": smoker, "barrel": barrel}


def near(p: tuple, q: tuple) -> bool:
    """The same place, give or take what a watcher does not know: an item's last slide before it
    lay still reaches a client with its next update, a second later, and rounded to 1 / 4096."""
    return all(abs(u - v) < 0.02 for u, v in zip(p, q))


def frames(c: Client) -> dict:
    """The chunks a client holds, as the bytes they came as."""
    return {pos: c.chunks.raw(pos) for pos in c.chunks}


def the_stone(c: Client):
    lying = list(of_type(c, "kItem").values())
    assert len(lying) == 1, [e.data for e in lying]
    assert lying[0].data[D_ITEM] == (STACK, plain("kStone", 1)), lying[0].data
    return lying[0]


def open_and_check_chest(c: Client, pos: tuple, seq: int) -> None:
    click(c, pos, 1, seq=seq)
    collect(c)
    assert c.window and c.window["type"] == "kGeneric9x3", c.window
    assert c.window["slots"][0] == plain("kStone", 20) and c.window["slots"][1:27] == [None] * 26, c.window["slots"][:3]
    close_window(c)
    settle(c)


def player_file(name: str) -> str:
    """The file an offline player's state is kept in: its UUID, dashed."""
    h = mc.offline_uuid(name)
    return f"{h[:8]}-{h[8:12]}-{h[12:16]}-{h[16:20]}-{h[20:]}.bin"


def as_shown(degrees: float) -> float:
    """An angle as a watcher has it: Mth.packDegrees - 256ths of a turn, rounded down."""
    return (math.floor(degrees * 256 / 360) + 128) % 256 * 360 / 256 - 180


@test()
def a_player_comes_back(srv: Server):
    """Whoever leaves is the same when it is back: where it stood and how it looked about, whether
    it flew, what it had and which slot was in hand, what it wore - which others see again. What
    was on its cursor it has dropped: it lies where it left. And a login from another place gets
    what the first one had at that moment."""
    a, b = srv.client(), srv.client()
    join(a, "Alice")
    jb = join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    settle(a, b)
    sword = (I["kDiamondSword"], 1, {"kDamage": 300})
    give(b, 36, I["kStone"], 64)
    b.send("set_creative_mode_slot", struct.pack(">h", 37) + mc.item_stack(I["kDiamondSword"], 1, {"kDamage": varint(300)}))
    give(b, 20, I["kDirt"], 3)
    give(b, 5, I["kDiamondHelmet"])
    give(b, 45, I["kShield"])
    for slot, stack in {36: plain("kStone", 64), 37: sword, 20: plain("kDirt", 3), 5: plain("kDiamondHelmet"), 45: plain("kShield")}.items():
        b.slots[slot] = stack              # a client knows what it put there
    b.send("set_carried_item", struct.pack(">h", 1))
    b.send("player_abilities", b"\x02")    # flying
    where, looks = (3.25, -55.5, 12.75), (123.5, -30.25)
    b.send("move_player_pos_rot", struct.pack(">dddffB", *where, *looks, 0))
    settle(a, b)
    # The dirt onto the cursor: it is neither in the inventory nor saved - it falls as Bob goes.
    menu_click(b, 20, 0, PICKUP)
    settle(a, b, ticks=2)
    assert b.cursor == plain("kDirt", 3) and b.slots[20] is None
    had = list(b.slots)
    assert not of_type(a, "kItem")
    # ...and how much health it has left: three points less than all of it.
    srv.console("damage Bob 3 minecraft:out_of_world")
    srv.wait_log("Applied 3.0 damage to Bob")
    settle(a, b)
    assert b.health == 17.0
    # ...and its effects: strength for ever, four hits in store for ten minutes.
    srv.console("effect give Bob minecraft:strength infinite 1")
    srv.console("effect give Bob minecraft:absorption 600")
    srv.wait_log("Applied effect Absorption to Bob")
    settle(a, b)
    assert b.own_data[mc.DATA["kPlayerAbsorption"]] == (mc.SERIALIZER["kFloat"], 4.0)
    # ...and its experience: a hundred points are seven levels (7 + 9 + ... + 19 = 91) and nine of the twenty-one the
    # eighth takes - and its score, which is what it was ever given.
    assert b.xp == (0.0, 0, 0)
    srv.console("experience add Bob 100")
    srv.wait_log("Gave 100 experience points to Bob")
    settle(a, b)
    assert b.xp[1:] == (100, 7) and abs(b.xp[0] - 9 / 21) < 1e-5, b.xp
    progress = b.xp[0]
    assert a.entities[jb["login"]["entity_id"]].data[mc.DATA["kScore"]] == (mc.SERIALIZER["kInt"], 100)
    # ...and where it comes back to when it dies: a place a command said.
    srv.console("spawnpoint Bob 4 -60 6 45 10")
    srv.wait_log("Set spawn point to 4, -60, 6")
    # ...and a pearl of his in the air (it hangs there: nothing pulls it down). It leaves with him.
    whose = a.entities[jb["login"]["entity_id"]].uuid
    ints = struct.unpack(">iiii", bytes.fromhex(whose))
    srv.console(f"summon ender_pearl 20.5 -40 20.5 {{Owner:[I;{','.join(map(str, ints))}],NoGravity:1b,LeftOwner:1b}}")
    settle(a, b, ticks=3)
    (pearl,) = of_type(a, "kEnderPearl").values()
    assert pearl.object_data == jb["login"]["entity_id"] and pearl.pos == (20.5, -40.0, 20.5), (pearl.object_data, pearl.pos)
    pearl_uuid = pearl.uuid
    b.close()
    a.expect("player_info_remove")
    settle(a, ticks=6)
    assert not of_type(a, "kEnderPearl")
    dropped = list(of_type(a, "kItem").values())
    assert [e.data[D_ITEM] for e in dropped] == [(STACK, plain("kDirt", 3))], [e.data for e in dropped]
    assert not of_type(a, "kPlayer")

    # ---- back again, in the same run of the server.
    b = srv.client()
    jb = join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    settle(a, b)
    assert jb["teleport"]["pos"] == where and jb["teleport"]["rot"] == looks, jb["teleport"]
    assert jb["teleport"]["id"] == 1 and jb["teleport"]["relative"] == 0
    assert b.health == 17.0 and a.entities[jb["login"]["entity_id"]].data[D_HEALTH] == (mc.SERIALIZER["kFloat"], 17.0)
    # What it had of effects it has: told as it joined (and not as something new: nothing fades in),
    # shown to Alice by its particles - and the hits it had in store are still there.
    bob = jb["login"]["entity_id"]
    strength, absorption = mc.EFFECT["kStrength"], mc.EFFECT["kAbsorption"]
    assert [(what, effect, flags) for what, _, effect, _, _, flags in b.effect_log] == [("update", strength, 6), ("update", absorption, 6)]
    assert b.effects[bob][strength] == (1, -1, 6) and b.effects[bob][absorption][0] == 0
    assert 11000 < b.effects[bob][absorption][1] < 12000, b.effects[bob]
    assert b.own_data[mc.DATA["kPlayerAbsorption"]] == (mc.SERIALIZER["kFloat"], 4.0)
    assert b.xp == (progress, 100, 7) and b.xp_log == [b.xp], b.xp_log      # ...and its experience, told once
    # ...and his pearl is in the air again, where it was, and his.
    (pearl,) = of_type(a, "kEnderPearl").values()
    assert pearl.uuid == pearl_uuid and pearl.object_data == bob and pearl.pos == (20.5, -40.0, 20.5), (pearl.object_data, pearl.pos)
    srv.console("kill @e[type=ender_pearl]")
    assert a.entities[bob].data[mc.DATA["kScore"]] == (mc.SERIALIZER["kInt"], 100)
    assert len(a.entities[bob].data[mc.DATA["kEffectParticles"]][1]) == 2
    assert jb["abilities"][0] == 0x01 | 0x02 | 0x04 | 0x08, jb["abilities"]     # ...and flying
    assert jb["center"] == (0, 0)
    assert b.menu_log[:2] == [("set_held_slot", 1), ("container_set_content", 1)], b.menu_log[:2]
    assert b.held_slot == 1 and b.cursor is None
    assert b.slots == had, (b.slots, had)
    assert server_menu(b) == had
    srv.console("data get entity Bob respawn")
    srv.wait_log('{pos: [I; 4, -60, 6], forced: 1b, pitch: 10.0f, dimension: "minecraft:overworld", yaw: 45.0f}')   # (in the order of vanilla's map)
    # Alice is shown him where he is, with what he holds and wears, in the bundle he comes in.
    seen = a.entities[jb["login"]["entity_id"]]
    assert seen.pos == where and (seen.yaw, seen.pitch) == (as_shown(looks[0]), as_shown(looks[1])), (seen.pos, seen.yaw, seen.pitch)
    assert seen.equipment == {MAINHAND: sword, OFFHAND: plain("kShield"), HEAD: plain("kDiamondHelmet")} and seen.bundled, seen.equipment

    # ---- a second login under the same name: the first is put out, and the second has what the
    # first had when that happened - not what was last written.
    give(b, 38, I["kGlowstone"], 7)
    b.slots[38] = plain("kGlowstone", 7)
    there = (5.5, -60.0, 2.5)
    b.send("move_player_pos_rot", struct.pack(">dddffB", *there, 10.0, 20.0, 1))
    b.send("player_abilities", b"\x00")
    settle(a, b)
    had = list(b.slots)
    b2 = srv.client()
    jb2 = join(b2, "Bob")
    expect_kick(b, "a second login under the same name")
    a.expect("player_info_remove")
    a.expect("player_info_update")
    assert jb2["teleport"]["pos"] == there and jb2["teleport"]["rot"] == (10.0, 20.0), jb2["teleport"]
    assert jb2["abilities"][0] == 0x01 | 0x04 | 0x08, jb2["abilities"]
    assert b2.slots == had and b2.held_slot == 1
    # A newcomer is new: the world's spawn, empty hands.
    c = srv.client()
    check_join(join(c, "Carol"), "Carol")
    assert c.slots == [None] * 46
    # Bob's file is there; Alice's and Carol's come when they leave, or with the next autosave.
    assert os.listdir(os.path.join(srv.world, "playerstate")) == [player_file("Bob")]


@test(gamemode="survival")
def a_newcomer_has_the_servers_game_mode(srv: Server):
    """`gamemode` is what a player who was not here before is: the login says so, the abilities are
    that mode's, the tab list shows it - and who may not fly is not taken at its word when it says
    it does (handlePlayerAbilities)."""
    a = srv.client()
    ja = join(a, "Alice")
    assert ja["login"]["game_mode"] == 0 and ja["login"]["previous_game_mode"] == -1, ja["login"]
    assert ja["abilities"] == (0, 0.05000000074505806, 0.10000000149011612), ja["abilities"]
    assert [e["game_mode"] for e in ja["tab"]] == [0], ja["tab"]
    a.send("player_loaded")
    a.send("player_abilities", b"\x02")    # "flying"
    settle(a)
    a.close()
    b = srv.client()
    jb = join(b, "Bob")
    assert [e["game_mode"] for e in jb["tab"]] == [0], jb["tab"]
    b.close()
    time.sleep(0.05)
    a = srv.client()
    ja = join(a, "Alice")
    assert ja["login"]["game_mode"] == 0 and ja["abilities"][0] == 0, (ja["login"], ja["abilities"])


def mode_packets(c: Client, ticks: int = 3) -> list:
    """Let `ticks` server ticks pass; what they brought of a game mode, in order: ("abilities",
    flags), ("tab", uuid, mode) - a player_info_update with UPDATE_GAME_MODE alone - and
    ("event", type, param). Chat goes into the client's model."""
    out = []
    for i in range(ticks):
        c.send("ping_request", struct.pack(">q", 0x90DE + i))
        while True:
            name, r = c.recv()
            if name == "pong_response":
                assert r.i64() == 0x90DE + i
                break
            if name == "player_abilities":
                flags, fly, walk = r.u8(), r.f32(), r.f32()
                assert (round(fly, 4), round(walk, 4)) == (0.05, 0.1)
                out.append(("abilities", flags))
            elif name == "player_info_update":
                assert (r.u8(), r.varint()) == (0b100, 1)
                out.append(("tab", r.uuid(), r.varint()))
            elif name == "game_event":
                out.append(("event", r.u8(), r.f32()))
            else:
                raise AssertionError(f"unexpected {name}")
            r.done()
    return out


def mode_change(who: str, mode: int, flags: int) -> list:
    """ServerPlayer.setGameMode, as its own client is told: the abilities, the tab list's entry,
    the game event, the abilities once more."""
    return [("abilities", flags), ("tab", mc.offline_uuid(who), mode), ("event", 3, float(mode)), ("abilities", flags)]


@test()
def game_modes_change(srv: Server):
    """/gamemode, /defaultgamemode and the game mode switcher: who is told what in which order
    (ServerPlayer.setGameMode), what is said, what becomes of flying, and that both modes are
    there when the player is back."""
    a, b = srv.client(), srv.client()
    join(a, "Alice")
    jb = join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    settle(a, b)
    make_op(srv, a, "Alice")
    node = a.commands["children"]["gamemode"]["children"]["gamemode"]
    assert node["parser"] == "kGamemode" and node["executable"] and list(node["children"]) == ["target"], node
    INVULNERABLE, FLYING, MAY_FLY, INSTABUILD = 1, 2, 4, 8
    survival = tr("gameMode.survival")

    def command(line):
        mark = len(a.chat)
        a.send("chat_command", mc.mc_str(line))
        got = mode_packets(a)
        return got, a.said(mark)

    # Alice herself: to survival. Bob, no operator, sees her entry change and reads nothing.
    mark_b = len(b.chat)
    assert command("gamemode survival") == (mode_change("Alice", 0, 0), [tr("commands.gamemode.success.self", survival)])
    assert mode_packets(b) == [("tab", mc.offline_uuid("Alice"), 0)] and b.said(mark_b) == []
    # The mode she is in: nothing happens and nothing is said.
    assert command("gamemode survival") == ([], [])
    line = "gamemode sideways"
    assert command(line) == ([], [failure(tr("argument.gamemode.invalid", "sideways")), here(line, len(line))])

    # Bob, by Alice: he is told so, she is told that she did it. A spectator flies.
    spectator = INVULNERABLE | FLYING | MAY_FLY
    got, said = command("gamemode spectator Bob")
    assert got == [("tab", mc.offline_uuid("Bob"), 3)], got
    assert said == [tr("commands.gamemode.success.other", player_name("Bob"), tr("gameMode.spectator"))], said
    assert mode_packets(b) == mode_change("Bob", 3, spectator)
    assert b.said(mark_b) == [tr("gameMode.changed", tr("gameMode.spectator"))], b.said(mark_b)
    # Back to creative on the ground: who flew comes down (isInRangeOfGround)...
    command("gamemode creative Bob")
    assert mode_packets(b) == mode_change("Bob", 1, INVULNERABLE | MAY_FLY | INSTABUILD)
    # ...and goes on flying in the air.
    command("gamemode spectator Bob")
    mode_packets(b)
    b.send("move_player_pos", struct.pack(">dddB", SPAWN[0], SPAWN[1] + 10, SPAWN[2], 0))
    settle(b)
    command("gamemode creative Bob")
    assert mode_packets(b) == mode_change("Bob", 1, INVULNERABLE | FLYING | MAY_FLY | INSTABUILD)
    command("gamemode adventure Bob")
    assert mode_packets(b) == mode_change("Bob", 2, 0)

    # The game mode switcher (F3 + F4): the command, for who may use it.
    mark = len(a.chat)
    a.send("change_game_mode", varint(1))
    assert mode_packets(a) == mode_change("Alice", 1, INVULNERABLE | MAY_FLY | INSTABUILD)
    assert a.said(mark) == [tr("commands.gamemode.success.self", tr("gameMode.creative"))]
    b.send("change_game_mode", varint(1))
    assert mode_packets(b) == [("tab", mc.offline_uuid("Alice"), 1)] and mode_packets(a) == []

    # Bob comes back as he left: an adventurer who was creative before.
    b.close()
    a.expect("player_info_remove")
    b = srv.client()
    jb = join(b, "Bob")
    assert (jb["login"]["game_mode"], jb["login"]["previous_game_mode"]) == (2, 1), jb["login"]
    assert jb["abilities"][0] == 0 and [e["game_mode"] for e in jb["tab"]] == [1, 2], (jb["abilities"], jb["tab"])
    a.expect("player_info_update")

    # /defaultgamemode: what a newcomer is from now on. Nobody who is here changes.
    got, said = command("defaultgamemode spectator")
    assert got == [] and said == [tr("commands.defaultgamemode.success", tr("gameMode.spectator"))], (got, said)
    c = srv.client()
    jc = join(c, "Carol")
    assert jc["login"]["game_mode"] == 3 and jc["abilities"][0] == spectator, (jc["login"], jc["abilities"])


def change_mode(c: Client, line: str) -> None:
    """A /gamemode line of an operator's, and the ticks that tell of it."""
    c.send("chat_command", mc.mc_str(line))
    assert mode_packets(c), line


@test()
def a_survivor_uses_up_what_it_uses(srv: Server):
    """Who is not creative has one less of what it used (ItemStack.consume): a block that was
    placed, an egg; a bucket becomes the other bucket (ItemUtils.createFilledResult). It makes no
    stacks (set_creative_mode_slot is passed over) and reaches half a block less."""
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    stone, water, air = mc.BLOCK["kStone"], mc.BLOCK["kWater"], 0
    for slot, (item, count) in enumerate((("kStone", 2), ("kWaterBucket", 1), ("kBucket", 2), ("kPigSpawnEgg", 1))):
        give(a, 36 + slot, I[item], count)
    settle(a)
    change_mode(a, "gamemode survival")
    feet, DOWN_AT_FEET = (8, -60, 8), (0.0, 90.0)

    # Two stones, placed: one less each time, and then there is nothing to place.
    collect(a)
    click(a, (10, -61, 8), 1, seq=1)
    assert collect(a)[(10, -60, 8)] == stone
    assert server_menu(a)[36] == plain("kStone", 1)
    click(a, (10, -60, 8), 1, seq=2)
    assert collect(a)[(10, -59, 8)] == stone
    assert server_menu(a)[36] is None
    click(a, (10, -59, 8), 1, seq=3)
    assert collect(a)[(10, -58, 8)] == air
    give(a, 36, I["kStone"], 1)        # passed over: it has no end of nothing
    settle(a)
    assert server_menu(a)[36] is None
    # (What it breaks, it mines: a_survivor_mines.)

    # The bucket of water, emptied: an empty bucket in the hand.
    hold(a, 1)
    use(a, 6, *DOWN_AT_FEET)
    assert collect(a, ticks=2) == {feet: water}
    assert server_menu(a)[37] == plain("kBucket")
    # One of two buckets, filled: one is left in the hand, the full one goes where there is room.
    hold(a, 2)
    use(a, 7, *DOWN_AT_FEET)
    assert collect(a)[feet] == air     # (and what had begun to flow from it)
    collect(a, ticks=12)               # (...the rest of which dries up a few ticks later: not while the menu is asked for)
    menu = server_menu(a)
    assert menu[38] == plain("kBucket") and menu[36] == plain("kWaterBucket"), menu[36:40]
    # The egg: a pig, and no egg.
    hold(a, 3)
    click(a, (8, -61, 10), 1, seq=8)
    collect(a)
    assert len(of_type(a, "kPig")) == 1 and server_menu(a)[39] is None

    # /give: what the inventory has no room for lies at its feet (and is not shown flying in).
    filled = sum(s is not None for s in server_menu(a)[9:45])
    got = run_command(a, "give @s diamond_sword 40")
    assert [m["translate"] for m in got["said"]] == ["commands.give.success.single"], got["said"]
    settle(a)
    menu = server_menu(a)
    assert sum(s == plain("kDiamondSword") for s in menu[9:45]) == 36 - filled, menu
    lying = [e for e in of_type(a, "kItem").values() if e.data[D_ITEM][1] == plain("kDiamondSword")]
    assert len(lying) == 40 - (36 - filled), len(lying)


START_DESTROY, ABORT_DESTROY, STOP_DESTROY = 0, 2, 3     # ServerboundPlayerActionPacket.Action
ENCHANTMENT = {name: i for i, name in enumerate(mc.load_registry("enchantment"))}   # minecraft:enchantment ids
MINING_EVENTS = (2019, 2020)    # LevelEvent.PARTICLES_DESTROY_PROGRESS, ...AND_SOUND_...: one a tick of mining, to the miner too


def mining_ticks(c: Client, pos: tuple, since: int = 0) -> int:
    return sum(1 for kind, at, _, _ in c.level_events[since:] if kind in MINING_EVENTS and at == pos)


def mine_for(c: Client, pos: tuple, ticks: int, limit: int = 2000) -> dict:
    """Hold on until the server has counted `ticks` ticks of mining at `pos` since now. The block
    changes that came meanwhile."""
    since, changes = len(c.level_events), {}
    for _ in range(limit):
        if mining_ticks(c, pos, since) >= ticks:
            return changes
        changes.update(collect(c, ticks=1))
    raise AssertionError(f"{mining_ticks(c, pos, since)} ticks of mining at {pos}, {ticks} were to come")


def items_at(c: Client, pos: tuple, since: int = 0) -> list:
    """The stacks that were dropped in a block's cell, as this client was shown them: (item, count).
    Read off what it was sent (from entry `since` of its log on), so an item that has merged with
    another since, or was picked up, still counts - and an entity id that came round again counts twice."""
    stacks: dict = {}
    for name, eid, what in c.entity_log[since:]:
        if name == "add_entity" and all(pos[i] <= what[i] < pos[i] + 1 for i in range(3)):
            stacks[eid] = None
        elif name == "remove_entities":
            if eid in stacks and stacks[eid] is not None:
                stacks[(eid, len(stacks))] = stacks[eid]     # (kept, under a key no entity has)
            stacks.pop(eid, None)
        elif name == "set_entity_data" and stacks.get(eid, 0) is None and what.get(mc.ITEM_DATA["kItem"], (None,))[0] == STACK:
            stacks[eid] = what[mc.ITEM_DATA["kItem"]][1]        # (an item: an orb appears there too, and has a number)
    return sorted((stack[0], stack[1]) for stack in stacks.values() if stack is not None)


def orbs_at(c: Client, pos: tuple, since: int = 0) -> list:
    """The experience orbs that appeared in a block's cell, as this client was shown them: what one of each is worth.
    (How many an orb counts for is the server's own: what an award merged into another is seen as one.)"""
    INT, orbs = mc.SERIALIZER["kInt"], {}
    for name, eid, what in c.entity_log[since:]:
        if name == "add_entity" and all(pos[i] <= what[i] < pos[i] + 1 for i in range(3)):
            orbs[(eid, len(orbs))] = None
            last = (eid, len(orbs) - 1)
        elif name == "set_entity_data" and orbs and last[0] == eid and orbs[last] is None and what.get(mc.ORB_DATA["kValue"], (None,))[0] == INT:
            orbs[last] = what[mc.ORB_DATA["kValue"]][1]
    return sorted(v for v in orbs.values() if v is not None)


def xp_total(c: Client, at_least: int, limit: int = 3000) -> int:
    """Hold on until this client has been told it has `at_least` points of experience in all; how many it has then.
    (An orb hops as it appears - up to five blocks off - and from six blocks it is drawn in at a crawl: the limit
    is of the slowest. Most are there within a second.)"""
    for _ in range(limit):
        if c.xp and c.xp[1] >= at_least:
            return c.xp[1]
        settle(c, ticks=1)
    raise AssertionError(f"{c.xp}: {at_least} points of experience were to come")


def gather(c: Client, limit: int = 3000) -> int:
    """Hold on until every orb this client sees is gone - taken, where somebody stands near: what it has of
    experience then."""
    for _ in range(limit):
        if not of_type(c, "kExperienceOrb"):
            settle(c, ticks=2)
            if not of_type(c, "kExperienceOrb"):
                return c.xp[1]
        settle(c, ticks=1)
    raise AssertionError(f"{len(of_type(c, 'kExperienceOrb'))} orbs lie about still")


@test()
def what_flies(srv: Server):
    """A projectile out of a tag: an arrow falls, stays in what it hits - shown as in the ground - and falls out when
    that is gone; a snowball is shown as the item it is, breaks where it hits (entity event 3) and is gone; a pearl
    nobody threw just goes. An arrow hits what is in its way as hard as it is fast, and is gone; what it cannot hurt
    sends it back. What `/data get` shows of each is what it would save."""
    a = wet_start(srv)      # an operator, creative, in a game that stands still
    BOOL, BYTE, STACK = mc.SERIALIZER["kBoolean"], mc.SERIALIZER["kByte"], mc.SERIALIZER["kItemStack"]
    IN_GROUND, FLAGS, ITEM = mc.ARROW_DATA["kInGround"], mc.ARROW_DATA["kIdFlags"], mc.THROWN_DATA["kItemStack"]
    x, y, z = SPAWN

    def said(line: str, ticks: int = 3) -> dict:
        return said_one(a, line, ticks)

    def number(line: str) -> str:
        return said(line)["with"][-1]["extra"][0]["text"]

    def seen(kind: str) -> dict:
        settle(a, ticks=2)
        return of_type(a, kind)

    def events(eid: int, since: int) -> list:
        return [what for name, i, what in a.entity_log[since:] if name == "entity_event" and i == eid]

    # ---- an arrow, three blocks up: it falls, and stays in the ground - a twentieth of a block out of it.
    assert said("summon arrow ~3 ~3 ~ {crit:1b,pickup:1b}")["translate"] == "commands.summon.success"
    (arrow,) = seen("kArrow")
    e = a.entities[arrow]
    assert e.pos == (x + 3, y + 3, z) and e.object_data == 0 and e.data == {FLAGS: (BYTE, 1)}, (e.pos, e.object_data, e.data)
    one = "@e[type=arrow,limit=1]"
    shown = [number(f"data get entity {one} {key}") for key in ("inGround", "crit", "pickup", "damage", "life", "HasBeenShot")]
    assert shown == ["0", "1", "1", "2.0", "0", "0"], shown
    step_game(a, 1)
    assert number(f"data get entity {one} Motion[1]") == "-0.05" and number(f"data get entity {one} HasBeenShot") == "1"
    for _ in range(40):
        if a.entities[arrow].data.get(IN_GROUND) == (BOOL, True):
            break
        step_game(a, 1)
    e = a.entities[arrow]
    assert e.data[IN_GROUND] == (BOOL, True) and e.data[FLAGS] == (BYTE, 0), e.data       # (and it is critical no more)
    assert number(f"data get entity {one} Pos[1]") == str(y + 0.05000000074505806) and number(f"data get entity {one} shake") == "7"
    assert a.sounds[-1][0] == mc.SOUND["kEntityArrowHit"], a.sounds[-1]
    assert "minecraft:grass_block" in json.dumps(said(f"data get entity {one} inBlockState"))
    step_game(a, 3)
    assert number(f"data get entity {one} shake") == "4" and number(f"data get entity {one} life") == "3"
    # ...and when the block it is in is gone, it falls on.
    below = (int(x + 3), int(y) - 1, int(z))
    said(f"setblock {below[0]} {below[1]} {below[2]} air")
    step_game(a, 1)
    assert a.entities[arrow].data[IN_GROUND] == (BOOL, False) and number(f"data get entity {one} life") == "0"
    step_game(a, 12)
    assert a.entities[arrow].data[IN_GROUND] == (BOOL, True) and float(number(f"data get entity {one} Pos[1]")) < y - 0.9
    said(f"setblock {below[0]} {below[1]} {below[2]} grass_block")
    said("kill @e[type=arrow]")
    assert not seen("kArrow")

    # ---- a snowball: shown as the item it is; where it hits it breaks, and is gone.
    said("summon snowball ~3 ~2 ~ {Motion:[0.0d,-0.1d,0.0d]}")
    (ball,) = seen("kSnowball")
    e = a.entities[ball]
    assert e.data[ITEM][0] == STACK and e.data[ITEM][1][:2] == (mc.ITEM["kSnowball"], 1), e.data
    assert e.spawned[0] == (x + 3, y + 2, z) and abs(e.spawned[1][1] + 0.1) < 1e-4, e.spawned     # (a velocity is packed: LpVec3)
    mark = len(a.entity_log)
    for _ in range(30):
        step_game(a, 1)
        if ball not in a.entities:
            break
    assert ball not in a.entities and events(ball, mark) == [3], events(ball, mark)
    # ...an egg likewise; a pearl that nobody threw is gone without a word.
    said("summon egg ~3 ~0.5 ~ {Motion:[0.0d,-0.5d,0.0d]}")
    said("summon ender_pearl ~4 ~0.5 ~ {Motion:[0.0d,-0.5d,0.0d]}")
    (egg,), (pearl,) = seen("kEgg"), seen("kEnderPearl")
    assert a.entities[pearl].data[ITEM][1][:2] == (mc.ITEM["kEnderPearl"], 1)
    mark = len(a.entity_log)
    step_game(a, 3)
    assert egg not in a.entities and pearl not in a.entities and events(egg, mark) == [3] and not events(pearl, mark)
    run_command(a, "kill @e[type=chicken]")     # (one egg in eight leaves a chick: things_are_thrown looks at those)
    step_game(a, 22)

    # ---- an arrow and what stands in its way: a pig two blocks off, hit in the arrow's second tick - as hard as
    # the arrow is fast then: ceil(|(1.485, -0.05, 0)| * 2) = 3 of its ten.
    said("summon pig ~5 ~ ~ {" + NO_SPEED + "}")
    (pig,) = seen("kPig")
    said("summon arrow ~3 ~0.5 ~ {Motion:[1.5d,0.0d,0.0d]}")
    (arrow,) = seen("kArrow")
    assert abs(a.entities[arrow].spawned[1][0] - 1.5) < 1e-3, a.entities[arrow].spawned
    hits = len(a.damage_events)
    step_game(a, 1)
    assert arrow in a.entities and not a.damage_events[hits:]
    step_game(a, 1)
    settle(a, ticks=2)
    assert arrow not in a.entities and a.damage_events[-1] == (pig, mc.DAMAGE_TYPE["minecraft:arrow"], arrow, arrow, None), a.damage_events
    assert number("data get entity @e[type=pig,limit=1] Health") == "7.0"
    assert a.sounds[-1][0] in (mc.SOUND["kEntityArrowHit"], mc.SOUND["kEntityPigHurt"]), a.sounds[-3:]
    # ...thrown the way the arrow flew (Projectile.calculateHorizontalHurtKnockbackDirection): east.
    step_game(a, 2)
    assert float(number("data get entity @e[type=pig,limit=1] Pos[0]")) > x + 5.05
    # A snowball takes nothing of it, and throws it all the same.
    said("kill @e[type=pig]")
    step_game(a, 25)
    said("summon pig ~5 ~ ~ {" + NO_SPEED + "}")
    said("summon snowball ~3 ~0.5 ~ {Motion:[1.5d,0.0d,0.0d]}")
    (pig,), (ball,) = seen("kPig"), seen("kSnowball")
    step_game(a, 2)
    settle(a, ticks=2)
    assert ball not in a.entities and a.damage_events[-1] == (pig, mc.DAMAGE_TYPE["minecraft:thrown"], None, ball, None), a.damage_events[-1]
    assert number("data get entity @e[type=pig,limit=1] Health") == "10.0"

    # ---- a chicken - which nothing here moves: it stands where it is put - is found all the same.
    said("summon chicken ~5 ~ ~6")
    said("summon arrow ~3 ~0.3 ~6 {Motion:[1.5d,0.0d,0.0d]}")
    (hen,), (arrow,) = seen("kChicken"), seen("kArrow")
    step_game(a, 2)
    settle(a, ticks=2)
    assert arrow not in a.entities and a.damage_events[-1][:2] == (hen, mc.DAMAGE_TYPE["minecraft:arrow"]), a.damage_events[-1]
    assert number("data get entity @e[type=chicken,limit=1] Health") == "1.0"
    said("kill @e[type=chicken]")

    # ---- what an arrow cannot hurt sends it back, a tenth as fast: a primed TNT.
    said("kill @e[type=pig]")
    said("summon tnt ~5 ~ ~ {fuse:200s,NoGravity:1b}")
    said("summon arrow ~3 ~0.5 ~ {Motion:[1.5d,0.0d,0.0d]}")
    (arrow,) = seen("kArrow")
    step_game(a, 2)
    back = float(number(f"data get entity {one} Motion[0]"))
    assert -0.16 < back < -0.14, back      # 1.485 * -0.1, then a tick of drag
    said("kill @e[type=!player]")


@test(gamemode="survival")
def things_are_thrown(srv: Server):
    """SnowballItem, EggItem, EnderpearlItem.use: thrown the way its holder looks, from a tenth of a block under its
    eyes, at a block and a half a tick; heard and seen by the others, whose arm swings; one less in the hand. A
    pearl takes who threw it to where it lands, for five points, and is not thrown again for a second. An egg may
    hatch a chick of its own variant - a baby, which grows up. Who may not build may throw; a spectator may not."""
    a, b, ida, idb = hurt_start(srv)
    a.ignore = b.ignore = {"block_changed_ack", "block_update", "section_blocks_update", "light_update"}
    BOOL, STACK, VARIANT = mc.SERIALIZER["kBoolean"], mc.SERIALIZER["kItemStack"], mc.SERIALIZER["kChickenVariant"]
    ITEM, BABY, CHICKEN_VARIANT = mc.THROWN_DATA["kItemStack"], mc.AGEABLE_DATA["kBaby"], mc.AGEABLE_DATA["kVariant"]
    HOTBAR = 36
    bx, by, bz = SPAWN[0] + 2, SPAWN[1], SPAWN[2]
    seq = [500]

    def throw(yaw: float = 0.0, pitch: float = 0.0, hand: int = 0) -> None:
        seq[0] += 1
        use(b, seq[0], yaw, pitch, hand)

    def number(line: str) -> str:
        return said_one(a, line)["with"][-1]["extra"][0]["text"]

    def step(ticks: int) -> None:
        step_game(a, ticks)
        settle(b, ticks=2)

    for line in ("give Bob snowball 16", "give Bob ender_pearl 2", "give Bob blue_egg 64"):
        said_one(a, line)
    settle(a, b)
    assert said_one(a, "tick freeze") == tr("commands.tick.status.frozen")
    # (Bob stands: a client tick in which he did not move, and what he is known to move by is nothing - it was the
    # two blocks he came here by, which a throw would have had added to it: Projectile.shootFromRotation.)
    b.send("client_tick_end")
    b.send("client_tick_end")
    settle(a, b)

    # ---- a snowball, east and a little up: it is Bob's, appears a tenth of a block under his eyes, and flies the
    # way he looks at a block and a half a tick - but for the little that is drawn (0.0172275 an axis, at most).
    heard, shown = len(a.sounds), len(a.entity_log)
    throw(yaw=-90.0, pitch=-20.0)
    settle(a, b, ticks=3)
    (ball,) = of_type(a, "kSnowball")
    e = a.entities[ball]
    eyes = by + struct.unpack(">f", struct.pack(">f", 1.62))[0] - 0.10000000149011612
    assert e.object_data == idb and e.spawned[0] == (bx, eyes, bz), (e.object_data, e.spawned)
    want = (1.5 * math.cos(math.radians(20)), 1.5 * math.sin(math.radians(20)), 0.0)
    assert all(abs(got - w) < 1.5 * 0.0172275 + 1e-3 for got, w in zip(e.spawned[1], want)), (e.spawned[1], want)
    assert e.data[ITEM][0] == STACK and e.data[ITEM][1][:2] == (mc.ITEM["kSnowball"], 1), e.data
    (thrown,) = [x for x in a.sounds[heard:] if x[0] == mc.SOUND["kEntitySnowballThrow"]]
    assert thrown[1] == 6 and thrown[2] == (bx, by, bz) and thrown[3] == 0.5 and 0.4 / 1.2 - 1e-6 <= thrown[4] <= 0.5 + 1e-6, thrown
    assert any(x[0] == mc.SOUND["kEntitySnowballThrow"] for x in b.sounds), "who throws hears it too (playSound(null, ...))"
    assert ("swing_animation", idb) in [(name, eid) for name, eid, _ in a.entity_log[shown:]], a.entity_log[shown:]
    assert server_menu(b)[HOTBAR] == plain("kSnowball", 15)
    # The game stands: it hangs where it appeared. A tick, and it has gone the way it was thrown.
    step(1)
    flown = [float(number(f"data get entity @e[type=snowball,limit=1] Pos[{i}]")) for i in range(3)]
    assert flown[0] > bx + 1.3 and flown[1] > eyes + 0.4, flown
    said_one(a, "kill @e[type=snowball]")

    # ---- a pearl, thrown down before his feet: where it lands he is, five points the worse - and no second one
    # follows it for a second.
    b.send("set_carried_item", struct.pack(">h", 1))
    settle(a, b)
    hits = len(a.damage_events)
    throw(yaw=-90.0, pitch=30.0)
    settle(a, b, ticks=2)
    (pearl,) = of_type(a, "kEnderPearl")
    assert a.entities[pearl].object_data == idb and b.cooldowns == [("minecraft:ender_pearl", 20)], b.cooldowns
    throw(yaw=-90.0, pitch=30.0)
    settle(a, b, ticks=2)
    assert len(of_type(a, "kEnderPearl")) == 1 and server_menu(b)[HOTBAR + 1] == plain("kEnderPearl", 1), "on its cooldown: not thrown"
    moved = []
    for _ in range(12):
        step_game(a, 1)
        b.send("ping_request", struct.pack(">q", 9))
        while True:
            name, r = b.recv()
            if name == "pong_response":
                break
            if name == "player_position":
                moved.append(r)
        if moved:
            break
    assert len(moved) == 1 and pearl not in a.entities, "the pearl landed, and took Bob with it"
    r = moved[0]
    tid, x, y, z = r.varint(), r.f64(), r.f64(), r.f64()
    delta, rot, relative = (r.f64(), r.f64(), r.f64()), (r.f32(), r.f32()), r.i32()
    assert bx + 1.0 < x < bx + 4.0 and by <= y < by + 1.0 and abs(z - bz) < 0.2, (x, y, z)
    assert delta == (0.0, 0.0, 0.0) and rot == (0.0, 0.0) and relative == 8 | 16, (delta, rot, relative)   # still, and turned as he was
    b.send("accept_teleportation", varint(tid) + struct.pack(">dddff", x, y, z, -90.0, 30.0))
    settle(a, b, ticks=3)
    assert b.health == 15.0 and a.damage_events[hits:] == [(idb, mc.DAMAGE_TYPE["minecraft:ender_pearl"], None, None, None)], (
        b.health, a.damage_events[hits:])
    assert any(s_[0] == mc.SOUND["kEntityPlayerTeleport"] and s_[1] == 7 for s_ in a.sounds), "heard where he is now"
    for _ in range(40):
        if len(b.cooldowns) == 2:
            break
        settle(a, b, ticks=1)
    assert b.cooldowns[1] == ("minecraft:ender_pearl", 0), b.cooldowns
    bx, by, bz = x, y, z

    # ---- eggs, at his feet: one in eight hatches - a chick, of the egg's variant (a blue egg's is cold), a day from
    # grown; or four of them.
    b.send("set_carried_item", struct.pack(">h", 2))
    settle(a, b)
    eggs = 0
    while not of_type(a, "kChicken"):
        assert eggs < 64, "sixty-four eggs, and not a chick"
        if eggs % 16 == 0:          # (sixteen to a stack: the next one)
            b.send("set_carried_item", struct.pack(">h", 2 + eggs // 16))
        throw(yaw=0.0, pitch=90.0)
        eggs += 1
        settle(a, b, ticks=2)
        step(3)
    left = sum(stack[1] for stack in server_menu(b)[HOTBAR + 2:HOTBAR + 6] if stack)
    assert not of_type(a, "kEgg") and left == 64 - eggs, (of_type(a, "kEgg"), left, eggs)
    chicks = of_type(a, "kChicken")
    assert len(chicks) in (1, 4), chicks
    for chick in chicks.values():
        assert chick.data[BABY] == (BOOL, True) and chick.data[CHICKEN_VARIANT] == (VARIANT, mc.load_registry("chicken_variant").index("minecraft:cold")), chick.data
        assert abs(chick.pos[0] - bx) < 0.5 and abs(chick.pos[2] - bz) < 0.5, chick.pos
    one = "@e[type=chicken,limit=1]"
    assert -24000 <= int(number(f"data get entity {one} Age")) <= -23990
    assert "minecraft:cold" in json.dumps(said_one(a, f"data get entity {one} variant"))
    said_one(a, "kill @e[type=chicken]") if len(chicks) == 1 else run_command(a, "kill @e[type=chicken]")
    step(22)

    # ---- a baby grows up: three ticks from grown, three ticks later it is.
    said_one(a, "summon chicken ~ ~ ~6 {Age:-3}")
    settle(a, b)
    (hen,) = of_type(a, "kChicken")
    assert a.entities[hen].data[BABY] == (BOOL, True)
    step(2)
    assert number(f"data get entity {one} Age") == "-1" and a.entities[hen].data[BABY] == (BOOL, True)
    step(1)
    assert number(f"data get entity {one} Age") == "0" and a.entities[hen].data[BABY] == (BOOL, False)

    # ---- who may not build throws all the same; a spectator throws nothing.
    b.ignore |= {"player_abilities", "game_event", "player_info_update"}
    a.ignore |= {"player_abilities", "game_event", "player_info_update"}
    b.send("set_carried_item", struct.pack(">h", 0))
    said_one(a, "gamemode adventure Bob")
    settle(a, b)
    throw(yaw=-90.0, pitch=-20.0)
    settle(a, b, ticks=3)
    assert len(of_type(a, "kSnowball")) == 1 and server_menu(b)[HOTBAR] == plain("kSnowball", 14)
    said_one(a, "kill @e[type=snowball]")
    said_one(a, "gamemode spectator Bob")
    settle(a, b)
    throw(yaw=-90.0, pitch=-20.0)
    settle(a, b, ticks=3)
    assert not of_type(a, "kSnowball") and server_menu(b)[HOTBAR] == plain("kSnowball", 14)


@test(gamemode="survival")
def a_bow_shoots(srv: Server):
    """BowItem: drawn while the button is down, by who has an arrow to shoot; let go, it shoots one - as hard as it
    was drawn, critical at full draw - is heard and wears. The arrow is its shooter's, hurts what it hits as hard as
    it is fast, sticks in what it hurt for a while, stays in a block and is picked up there. Power, punch, flame and
    infinity do what they say; an arrow with a potion gives it, a spectral one a glow."""
    a, b, ida, idb = hurt_start(srv)
    a.ignore = b.ignore = {"block_changed_ack", "block_update", "section_blocks_update", "light_update", "game_event"}
    BOOL, BYTE, INT = mc.SERIALIZER["kBoolean"], mc.SERIALIZER["kByte"], mc.SERIALIZER["kInt"]
    USING, ARROWS, FLAGS = mc.DATA["kLivingEntityFlags"], mc.DATA["kArrowCount"], mc.DATA["kSharedFlags"]
    IN_GROUND, ARROW_FLAGS, COLOR = mc.ARROW_DATA["kInGround"], mc.ARROW_DATA["kIdFlags"], mc.ARROW_DATA["kIdEffectColor"]
    HOTBAR = 36
    bx, by, bz = SPAWN[0] + 2, SPAWN[1], SPAWN[2]
    seq = [700]

    def number(line: str) -> str:
        return said_one(a, line)["with"][-1]["extra"][0]["text"]

    def step(ticks: int) -> None:
        step_game(a, ticks)
        settle(b, ticks=2)

    def draw(pitch: float = 0.0) -> None:
        seq[0] += 1
        use(b, seq[0], -90.0, pitch, 0)

    def let_go() -> None:
        b.send("player_action", varint(6) + mc.pack_block_pos(0, 0, 0) + b"\x00" + varint(0))     # RELEASE_USE_ITEM

    def shoot(ticks: int, pitch: float = 0.0) -> None:
        """The bow drawn for so many of Bob's ticks - a player ticks once a loop, in a game that stands too - and let go.
        (`pitch`: twenty degrees down is at a pig three blocks off.)"""
        draw(pitch)
        settle(a, b, ticks=ticks)
        assert using() & 1, "Alice sees him draw"
        let_go()
        settle(a, b, ticks=3)
        assert using() & 1 == 0

    def using() -> int:
        return a.entities[idb].data.get(USING, (BYTE, 0))[1]

    def arrows() -> dict:
        return {**of_type(a, "kArrow"), **of_type(a, "kSpectralArrow")}

    def pig(extra: str = "") -> int:
        run_command(a, "kill @e[type=pig]")
        step(22)
        said_one(a, f'summon pig {bx + 3} {by} {bz} {{Health:100f,attributes:[{{id:"minecraft:max_health",base:100d}},{NO_SPEED_ATTRIBUTE}]{extra}}}')
        settle(a, b)
        (pig,) = of_type(a, "kPig")
        return pig

    def health() -> float:
        return float(number("data get entity @e[type=pig,limit=1] Health"))

    assert said_one(a, "tick freeze") == tr("commands.tick.status.frozen")
    b.send("client_tick_end")
    b.send("client_tick_end")
    # A wall six blocks east of Bob, for what he shoots to stay in.
    wall = int(bx) + 6
    said_one(a, f"fill {wall} {int(by)} {int(bz) - 1} {wall} {int(by) + 3} {int(bz) + 1} stone")
    said_one(a, "give Bob bow")
    settle(a, b)

    # ---- no arrow: not drawn at all.
    draw()
    settle(a, b, ticks=4)
    assert using() == 0
    said_one(a, "give Bob arrow 16")
    settle(a, b)
    # ---- drawn and let go at once: less than a tenth of its strength - nothing, and not a sound.
    heard = len(a.sounds)
    draw()
    let_go()
    settle(a, b, ticks=3)
    assert using() == 0 and not arrows() and len(a.sounds) == heard and server_menu(b)[HOTBAR + 1] == plain("kArrow", 16)
    # ---- drawn in full: an arrow at three blocks a tick, critical, Bob's; heard; one arrow less, the bow one use worn.
    shoot(25)
    (arrow,) = arrows()
    e = a.entities[arrow]
    assert e.object_data == idb and e.data.get(ARROW_FLAGS) == (BYTE, 1), (e.object_data, e.data)
    eyes = by + struct.unpack(">f", struct.pack(">f", 1.62))[0] - 0.10000000149011612
    assert e.spawned[0] == (bx, eyes, bz) and all(abs(got - want) < 3 * 0.0172275 + 1e-3 for got, want in zip(e.spawned[1], (3.0, 0.0, 0.0))), e.spawned
    (shot,) = [x for x in a.sounds[heard:] if x[0] == mc.SOUND["kEntityArrowShoot"]]
    assert shot[1] == 7 and shot[3] == 1.0 and 1 / 1.6 + 0.5 - 1e-6 <= shot[4] <= 1 / 1.2 + 0.5 + 1e-6, shot
    menu = server_menu(b)
    assert menu[HOTBAR + 1] == plain("kArrow", 15) and menu[HOTBAR] == (I["kBow"], 1, {"kDamage": 1}), menu[HOTBAR:HOTBAR + 2]
    # It flies into the wall and stays there, critical no more; seven ticks later it has done shaking, and Bob,
    # who goes there, has it again: whoever sees it is shown him taking it.
    step(3)
    e = a.entities[arrow]
    assert e.data[IN_GROUND] == (BOOL, True) and e.data[ARROW_FLAGS] == (BYTE, 0) and abs(e.pos[0] - (wall - 0.05)) < 0.01, (e.data, e.pos)
    step(8)
    mark = len(a.entity_log)
    b.send("move_player_pos", struct.pack(">dddB", wall - 1.2, by, bz, 1))
    settle(a, b, ticks=3)
    assert not arrows() and [what for name, eid, what in a.entity_log[mark:] if name == "take_item_entity"] == [(idb, 1)]
    assert server_menu(b)[HOTBAR + 1] == plain("kArrow", 16)
    b.send("move_player_pos", struct.pack(">dddB", bx, by, bz, 1))
    b.send("client_tick_end")
    b.send("client_tick_end")
    settle(a, b, ticks=3)

    # ---- a weak shot: five to seven ticks of draw are "(t * t + 2 t) / 3", t in twentieths, of its strength - a
    # fifth to a quarter - and no critical one.
    draw()
    settle(a, b, ticks=5)
    let_go()
    settle(a, b, ticks=3)
    (arrow,) = arrows()
    e = a.entities[arrow]
    assert e.data.get(ARROW_FLAGS) is None and 0.5 < e.spawned[1][0] < 0.9, (e.data, e.spawned)
    run_command(a, "kill @e[type=arrow]")

    # ---- what it hits: as hard as it is fast - three blocks a tick, twice that in points, and up to half of that
    # and one more for being critical. An arrow sticks in what it hurt, and falls out after a while.
    hog = pig()
    shoot(25, 20.0)
    (arrow,) = arrows()
    hits = len(a.damage_events)
    step(1)
    settle(a, b, ticks=2)
    assert not arrows() and a.damage_events[hits:] == [(hog, mc.DAMAGE_TYPE["minecraft:arrow"], idb, arrow, None)], a.damage_events[hits:]
    # (Three blocks a tick and what is drawn: six points or - a hair faster - seven, and up to four more.)
    assert 100 - 11 <= health() <= 100 - 6 and a.entities[hog].data[ARROWS] == (INT, 1), (health(), a.entities[hog].data)
    step(20 * 29 - 2)
    assert a.entities[hog].data[ARROWS] == (INT, 1)
    step(3)
    assert a.entities[hog].data[ARROWS] == (INT, 0)

    # ---- power II: half as much again and one - "ceil(3 * (2 + 1.5))" is eleven, and up to six more.
    b.send("set_carried_item", struct.pack(">h", 2))
    said_one(a, 'give Bob bow[enchantments={"minecraft:power":2,"minecraft:punch":2,"minecraft:flame":1}]')
    settle(a, b)
    hog = pig()
    shoot(25, 20.0)
    (arrow,) = arrows()
    assert number("data get entity @e[type=arrow,limit=1] Fire") == "2000", "flame: it burns from the moment it is there"
    was = float(number("data get entity @e[type=pig,limit=1] Pos[0]"))
    step(1)
    settle(a, b, ticks=2)
    assert 100 - 18 <= health() <= 100 - 10, health()
    # ...flame: what it hits burns; punch II: and is thrown east by more than a hit throws.
    step(2)
    assert float(number("data get entity @e[type=pig,limit=1] Fire")) > 60
    assert float(number("data get entity @e[type=pig,limit=1] Pos[0]")) > was + 0.5

    # ---- infinity: the arrow stays in the quiver, and what was shot is nobody's to pick up.
    b.send("set_carried_item", struct.pack(">h", 3))
    said_one(a, 'give Bob bow[enchantments={"minecraft:infinity":1}]')
    settle(a, b)
    run_command(a, "kill @e[type=pig]")
    step(22)
    count = server_menu(b)[HOTBAR + 1][1]
    shoot(25)
    assert server_menu(b)[HOTBAR + 1] == plain("kArrow", count)
    assert number("data get entity @e[type=arrow,limit=1] pickup") == "2"
    run_command(a, "kill @e[type=arrow]")

    # ---- an arrow with a potion: its colour, and its effects for an eighth of the time (a tipped arrow's
    # potion_duration_scale); a spectral arrow: its own kind, and a glow for ten seconds. Each from the off hand,
    # which is asked first.
    def into_off_hand(what: str) -> None:
        """One of it is given - into the first slot that is free, the fifth - and changes hands (the F key)."""
        said_one(a, f"give Bob {what}")
        b.send("set_carried_item", struct.pack(">h", 4))
        b.send("player_action", varint(7) + mc.pack_block_pos(0, 0, 0) + b"\x00" + varint(0))     # SWAP_ITEM_WITH_OFFHAND
        b.send("set_carried_item", struct.pack(">h", 0))
        settle(a, b)

    into_off_hand('tipped_arrow[potion_contents={potion:"minecraft:slowness"}]')
    hog = pig()
    shoot(25, 20.0)
    (arrow,) = arrows()
    assert a.entities[arrow].data[COLOR] == (INT, 0xFF8BAFE0 - (1 << 32)), a.entities[arrow].data
    step(1)
    settle(a, b, ticks=2)
    slowed = said_one(a, "data get entity @e[type=pig,limit=1] active_effects")
    assert "minecraft:slowness" in json.dumps(slowed), slowed
    assert 220 <= int(re.search(r"duration[^0-9]+(\d+)", json.dumps(slowed)).group(1)) <= 225, slowed      # 1800 ticks, an eighth
    into_off_hand("spectral_arrow")
    hog = pig()
    shoot(25, 20.0)
    assert len(of_type(a, "kSpectralArrow")) == 1
    step(1)
    settle(a, b, ticks=3)
    assert a.entities[hog].data[FLAGS][1] & 0x40, "it glows"
    assert server_menu(b)[45] is None and server_menu(b)[HOTBAR + 1] == plain("kArrow", count)

    # ---- an arrow that hits a player: who shot it hears it (game event 6), and it sticks in the other.
    run_command(a, "kill @e[type=pig]")
    step(22)
    b.ignore = b.ignore - {"game_event"}
    a.send("move_player_pos", struct.pack(">dddB", bx + 3, by, bz, 1))
    settle(a, b, ticks=3)
    shoot(25)
    hits = len(a.damage_events)
    step_game(a, 1)
    told = []
    b.send("ping_request", struct.pack(">q", 11))
    while True:
        name, r = b.recv()
        if name == "pong_response":
            break
        if name == "game_event":
            told.append((r.u8(), r.f32()))
    assert told == [(6, 0.0)], told
    b.ignore = b.ignore | {"game_event"}
    settle(a, b, ticks=3)
    # (Six points of a full draw - seven where what is drawn for its aim left it a little faster than three blocks
    # a tick: the damage is the ceiling of twice its speed - and up to four more for a critical one.)
    assert a.damage_events[hits:][0][:3] == (ida, mc.DAMAGE_TYPE["minecraft:arrow"], idb) and 9.0 <= a.health <= 14.0, (a.damage_events[hits:], a.health)
    assert a.own_data[ARROWS] == (INT, 1) and b.entities[ida].data[ARROWS] == (INT, 1)


@test()
def a_survivor_mines(srv: Server):
    """ServerPlayerGameMode: a survivor's client says where it began and when it thinks it is done,
    and the server counts the ticks between. The others are shown the cracks, stage by stage, and
    hear the block go; the miner is told nothing but the ack - and the block, where the server does
    not agree. A block gives what its loot table gives the hand that broke it."""
    a, b = srv.client(), srv.client()
    join(a, "Alice")
    join(b, "Bob")
    a.expect("player_info_update")
    for c in (a, b):
        c.send("player_loaded")
    settle(a, b)
    make_op(srv, a, "Alice")
    give(a, 36, I["kIronPickaxe"])
    settle(a)
    change_mode(a, "gamemode survival")
    hold(a, 8)      # an empty hand
    # A client says whether it stands on something whenever that changes, and where it is once a
    # second at least: the server has it from there (off the ground a block takes five times as long).
    a.send("move_player_status_only", b"\x01")
    collect(a)
    collect(b)
    alice = next(iter(b.entities.values())).id
    grass, stone, air = mc.BLOCK["kGrassBlock"], mc.BLOCK["kStone"], 0
    seq = iter(range(1, 100))

    def ticks(n: int = 4) -> dict:
        """What the next ticks tell Alice of blocks; Bob keeps up."""
        told = collect(a, n)
        collect(b, n)
        return told

    # The ground beside it, by hand: 0.6 to break, an 18th a tick. Bob sees it crack from the
    # first packet on, both are told of every tick, and when the client says "done" after
    # twenty of them the block goes, drops its dirt, and the cracks with it.
    pos = (10, -61, 8)
    dig(a, pos, next(seq))
    assert mine_for(a, pos, 20) == {}
    collect(b)
    assert b.crack_log[0] == (alice, pos, 0) and not a.crack_log, (b.crack_log[:2], a.crack_log)
    assert mining_ticks(b, pos) >= 20 and all(data == 1 for kind, _, data, _ in b.level_events if kind in MINING_EVENTS)
    stages = [stage for eid, at, stage in b.crack_log if at == pos]
    assert stages == sorted(stages) and stages[0] == 0 and stages[-1] >= 9, stages
    events = len(b.level_events)
    dig(a, pos, next(seq), STOP_DESTROY)
    assert ticks() == {pos: air}
    assert alice not in b.cracks and b.crack_log[-1] == (alice, pos, 255), b.crack_log[-3:]
    assert (2001, pos, grass, False) in b.level_events[events:] and all(kind != 2001 for kind, *_ in a.level_events)
    assert items_at(a, pos) == items_at(b, pos) == [(I["kDirt"], 1)], (items_at(a, pos), items_at(b, pos))
    assert not a.cracks and not a.crack_log

    # Given up: the cracks go, the block stays.
    pos = (10, -61, 10)
    dig(a, pos, next(seq))
    mine_for(a, pos, 4)
    collect(b)
    assert b.cracks[alice][0] == pos
    dig(a, pos, 0, ABORT_DESTROY, face=0)
    assert ticks() == {} and alice not in b.cracks
    quiet = mining_ticks(a, pos)
    assert ticks(6) == {} and mining_ticks(a, pos) == quiet, "a block that was given up is still being mined"

    # Called done in the tick it was begun: too early, and the client's block is not taken back
    # by word - the server goes on counting by itself (with the tick it began at where the
    # ticks spent are meant: vanilla's slip), and the block goes a tick later.
    dig(a, pos, next(seq))
    dig(a, pos, next(seq), STOP_DESTROY)
    assert ticks() == {pos: air}
    assert items_at(a, pos) == [(I["kDirt"], 1)] and alice not in b.cracks

    # What takes no time goes with the first packet: a torch.
    torch = (11, -60, 10)
    run_command(a, "setblock 11 -60 10 minecraft:torch")
    dig(a, torch, next(seq))
    assert ticks() == {torch: air}
    assert items_at(a, torch) == [(I["kTorch"], 1)] and mining_ticks(a, torch) == 0

    # Stone wants a pickaxe: the hand breaks it and gets nothing, the pickaxe gets cobblestone.
    rock = (11, -60, 7)
    # (A 150th a tick by hand, two fifteenths with the pickaxe; 0.7 of the block is enough.)
    for slot, wait, drops in ((8, 110, []), (0, 6, [(I["kCobblestone"], 1)])):
        run_command(a, "setblock 11 -60 7 minecraft:stone")
        hold(a, slot)
        dig(a, rock, next(seq))
        mine_for(a, rock, wait)
        collect(b)
        dig(a, rock, next(seq), STOP_DESTROY)
        assert ticks() == {rock: air}, slot
        assert items_at(a, rock) == drops, (slot, items_at(a, rock))
    hold(a, 8)

    # Off the ground a block takes five times as long (Player.getDestroySpeed): stone by hand
    # is at the first stage of its cracks after fifteen ticks, and after seventy-five in the air.
    run_command(a, "setblock 11 -60 7 minecraft:stone")
    for ground, least, most in ((True, 12, 18), (False, 70, 80)):
        a.send("move_player_status_only", bytes([1 if ground else 0]))
        ticks()
        mark, since = len(b.crack_log), len(a.level_events)
        dig(a, rock, next(seq))
        for _ in range(400):
            ticks(1)
            if any(stage == 1 for _, _, stage in b.crack_log[mark:]):
                break
        took = mining_ticks(a, rock, since)
        assert least <= took <= most, (ground, took)
        dig(a, rock, 0, ABORT_DESTROY, face=0)
        ticks()
    a.send("move_player_status_only", bytes([1]))

    # A second block begun while the first is counted: the client is told the first is still
    # there, and the cracks move.
    dig(a, rock, next(seq))
    mine_for(a, rock, 3)
    other = (10, -61, 7)
    dig(a, other, next(seq))
    assert ticks() == {rock: stone}
    assert b.cracks[alice][0] == other
    dig(a, other, 0, ABORT_DESTROY, face=0)
    assert ticks() == {}

    # Out of reach: not a word - the ack alone takes the client's guess back.
    dig(a, (40, -61, 8), next(seq))
    assert ticks() == {}
    # A creative player breaks at once, and gets nothing for it.
    change_mode(a, "gamemode creative")
    dig(a, rock, next(seq))
    assert ticks() == {rock: air}
    assert items_at(a, rock) == [(I["kCobblestone"], 1)]     # (the one from before: nothing new)
    # ...but not with a sword in hand: the block is told again.
    run_command(a, "setblock 11 -60 7 minecraft:stone")
    give(a, 37, I["kIronSword"])
    hold(a, 1)
    dig(a, rock, next(seq))
    assert ticks() == {rock: stone}


def enchantments(**levels) -> dict:
    """An ENCHANTMENTS component for item_stack(): ItemEnchantments.STREAM_CODEC, a map of enchantment to level."""
    ids = sorted((ENCHANTMENT["minecraft:" + name], level) for name, level in levels.items())
    return {"kEnchantments": varint(len(ids)) + b"".join(varint(i) + varint(level) for i, level in ids)}


def give_stack(c: Client, slot: int, item: str, components: dict) -> None:
    c.send("set_creative_mode_slot", struct.pack(">h", slot) + mc.item_stack(I[item], 1, components))


@test()
def what_a_mined_block_gives(srv: Server):
    """Block.getDrops for the tool in the miner's hand (server/loot.cpp runs the jar's tables): silk
    touch takes the block as it is, shears the grass, the wrong tool nothing; a double slab is two,
    a chest keeps its name - and the classes with a word of their own to say when a player has
    broken them: ice leaves water, an infested stone a silverfish."""
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    PICK, SILK, SHEARS, HAND = 0, 1, 2, 8
    give(a, 36 + PICK, I["kIronPickaxe"])
    give_stack(a, 36 + SILK, "kIronPickaxe", enchantments(silk_touch=1))
    give(a, 36 + SHEARS, I["kShears"])
    settle(a)
    change_mode(a, "gamemode survival")
    a.send("move_player_status_only", b"\x01")
    collect(a)
    air, seq = 0, iter(range(1, 200))
    # Two rows, far enough from Alice that what drops there is not picked up; each spot is air again when its turn comes.
    spot = itertools.cycle([(x, -60, z) for z in (4, 12) for x in range(5, 12)])
    mark = [0]

    def mined(what: str, slot: int, wait: int) -> tuple:
        """A block of `what` set and mined with hotbar `slot`: where it was, and what Alice was told
        of blocks afterwards. `wait`: the ticks to hold on for - 0 for what goes at once."""
        pos = next(spot)
        mark[0] = len(a.entity_log)
        run_command(a, f"setblock {pos[0]} {pos[1]} {pos[2]} minecraft:{what}")
        hold(a, slot)
        dig(a, pos, next(seq))
        if wait:
            mine_for(a, pos, wait)
            dig(a, pos, next(seq), STOP_DESTROY)
        return pos, collect(a)

    def gave(what: str, slot: int, wait: int) -> list:
        pos, told = mined(what, slot, wait)
        assert told == {pos: air}, (what, told)
        return items_at(a, pos, mark[0])

    # Stone is a tenth of a block a tick to a pickaxe (0.7 of it is enough), glass a ninth to anything.
    assert gave("stone", PICK, 6) == [(I["kCobblestone"], 1)]
    assert gave("stone", SILK, 6) == [(I["kStone"], 1)]
    # ...and a tool wears by a point a block (ItemStack.hurtAndBreak), whatever the block gave it.
    assert server_menu(a)[36 + PICK] == (I["kIronPickaxe"], 1, {"kDamage": 1})
    assert gave("glass", PICK, 7) == []
    assert server_menu(a)[36 + PICK][2] == {"kDamage": 2}
    assert gave("glass", SILK, 7) == [(I["kGlass"], 1)]
    assert gave("short_grass", SHEARS, 0) == [(I["kShortGrass"], 1)]
    assert gave("stone_slab[type=double]", PICK, 12) == [(I["kStoneSlab"], 2)]
    assert gave("pink_petals[flower_amount=3]", HAND, 0) == [(I["kPinkPetals"], 3)]
    assert gave("diamond_ore", PICK, 12) == [(I["kDiamond"], 1)]
    # ...and its experience (DropExperienceBlock.spawnAfterBreak: three to seven points, as orbs out of the middle of the
    # block), which is Alice's when the orbs have come to her. Not for silk touch: it takes the block, experience and all.
    spots = [(x, -60, z) for z in (4, 12) for x in range(5, 12)]
    assert a.xp == (0.0, 0, 0), a.xp
    ore = [p for p in spots if orbs_at(a, p, mark[0])]
    assert len(ore) == 1 and 3 <= sum(orbs_at(a, ore[0], mark[0])) <= 7, [orbs_at(a, p, mark[0]) for p in ore]
    assert 3 <= gather(a) <= 7, a.xp
    had = a.xp
    assert gave("diamond_ore", SILK, 12) == [(I["kDiamondOre"], 1)]
    assert not any(orbs_at(a, p, mark[0]) for p in spots)
    settle(a, ticks=10)
    assert a.xp == had and not of_type(a, "kExperienceOrb")
    # A chest that was given a name drops as a chest of that name.
    pos = next(spot)
    mark[0] = len(a.entity_log)
    run_command(a, f"setblock {pos[0]} {pos[1]} {pos[2]} minecraft:chest{{CustomName:Loot}}")
    hold(a, HAND)
    dig(a, pos, next(seq))
    mine_for(a, pos, 60)        # 2.5 to break: a 75th a tick by hand
    dig(a, pos, next(seq), STOP_DESTROY)
    assert collect(a) == {pos: air}
    assert items_at(a, pos, mark[0]) == [(I["kChest"], 1)]
    stack = [e for e in of_type(a, "kItem").values() if e.data[mc.ITEM_DATA["kItem"]][1][0] == I["kChest"]][0].data[mc.ITEM_DATA["kItem"]][1]
    assert stack[:2] == (I["kChest"], 1) and plain_text(stack[2]["kCustomName"]) == "Loot", stack

    # An infested stone drops nothing and lets a silverfish out - but not to silk touch.
    # (What silk touch takes of it is the stone it looks like.)
    assert gave("infested_stone", SILK, 17) == [(I["kStone"], 1)] and not of_type(a, "kSilverfish")
    assert gave("infested_stone", HAND, 17) == [] and len(of_type(a, "kSilverfish")) == 1

    # What breaks at once wears no tool but shears (Item.mineBlock, ShearsItem.mineBlock); what does
    # not wear at all does not (UNBREAKABLE); and a tool at its last point is gone with the block.
    assert server_menu(a)[36 + SHEARS][2] == {"kDamage": 1}       # (the grass, above)
    wear = server_menu(a)[36 + PICK][2]["kDamage"]
    assert gave("torch", PICK, 0) == [(I["kTorch"], 1)] and server_menu(a)[36 + PICK][2] == {"kDamage": wear}
    change_mode(a, "gamemode creative")
    give_stack(a, 36 + 3, "kIronPickaxe", {"kUnbreakable": b""})
    give_stack(a, 36 + 4, "kIronPickaxe", {"kDamage": varint(249)})       # of 250
    give(a, 36 + 5, I["kIronAxe"])
    give(a, 36 + 6, I["kFlintAndSteel"])
    collect(a)
    # (A creative player's tool stays whole.)
    assert gave("stone", 4, 0) == [] and server_menu(a)[36 + 4][2] == {"kDamage": 249}
    change_mode(a, "gamemode survival")
    collect(a)
    assert gave("stone", 3, 6) == [(I["kCobblestone"], 1)] and server_menu(a)[36 + 3][2] == {"kUnbreakable": True}
    assert gave("stone", 4, 6) == [(I["kCobblestone"], 1)] and server_menu(a)[36 + 4] is None
    # What a stack's enchantments give the hand that holds it (EnchantmentHelper.forEachModifier):
    # efficiency V is 26 on mining_efficiency while the pickaxe is in the main hand, and no longer.
    change_mode(a, "gamemode creative")
    give_stack(a, 36 + 7, "kDiamondPickaxe", enchantments(efficiency=5))
    change_mode(a, "gamemode survival")
    efficiency = lambda: run_command(a, "attribute @s minecraft:mining_efficiency get")["said"][-1]["with"][-1]   # noqa: E731
    hold(a, 7)
    collect(a)
    assert efficiency() == 26.0, efficiency()
    hold(a, HAND)
    collect(a)
    assert efficiency() == 0.0, efficiency()
    # The axe wears by what its transform says (BlockTransformer: one a log stripped), flint and steel by one a TNT lit.
    pos = next(spot)
    run_command(a, f"setblock {pos[0]} {pos[1]} {pos[2]} minecraft:oak_log")
    hold(a, 5)
    click(a, pos, 1, next(seq))
    assert collect(a)[pos] == mc.BLOCK["kStrippedOakLog"] and server_menu(a)[36 + 5][2] == {"kDamage": 1}
    pos = next(spot)
    run_command(a, f"setblock {pos[0]} {pos[1]} {pos[2]} minecraft:tnt")
    hold(a, 6)
    click(a, pos, 1, next(seq))
    assert collect(a)[pos] == air and server_menu(a)[36 + 6][2] == {"kDamage": 1}
    run_command(a, "kill @e[type=minecraft:tnt]")

    # (Last, for the water runs.) Ice gives nothing and leaves water where it stood on something; silk touch takes the ice.
    assert gave("ice", SILK, 12) == [(I["kIce"], 1)]
    pos, told = mined("ice", HAND, 12)
    assert told[pos] == mc.BLOCK["kWater"] and items_at(a, pos, mark[0]) == [], told


@test()
def who_may_not_build_builds_nothing(srv: Server):
    """An adventurer and a spectator place nothing, break nothing and pour nothing out
    (ItemStack.useOn and Player.mayUseItemAt: mayBuild; Player.blockActionRestricted), and keep
    what they held."""
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    for slot, item in enumerate(("kStone", "kWaterBucket", "kPigSpawnEgg")):
        give(a, 36 + slot, I[item])
    settle(a)
    grass = mc.BLOCK["kGrassBlock"]
    for mode in ("adventure", "spectator"):
        change_mode(a, f"gamemode {mode}")
        hold(a, 0)
        click(a, (10, -61, 8), 1, seq=1)
        assert collect(a) == {(10, -61, 8): grass, (10, -60, 8): 0}, mode
        dig(a, (10, -61, 8), seq=2)
        assert collect(a) == {(10, -61, 8): grass}, mode
        hold(a, 1)
        use(a, 3, 0.0, 90.0)
        assert collect(a) == {}, mode
        hold(a, 2)
        click(a, (8, -61, 10), 1, seq=4)
        collect(a)
        use(a, 5, 0.0, 90.0)
        collect(a)
        assert not of_type(a, "kPig"), mode
        assert server_menu(a)[36:39] == [plain("kStone"), plain("kWaterBucket"), plain("kPigSpawnEgg")], mode
    # ...and a creative player is itself again.
    change_mode(a, "gamemode creative")
    hold(a, 0)
    click(a, (10, -61, 8), 1, seq=6)
    assert collect(a)[(10, -60, 8)] == mc.BLOCK["kStone"]
    dig(a, (10, -60, 8), seq=7)
    assert collect(a) == {(10, -60, 8): 0}


@test()
def a_spectator_is_not_there(srv: Server):
    """A spectator is shown to nobody who is none (ServerPlayer.broadcastToPlayer) and sees
    everyone; it is invisible to itself, picks nothing up, is in the way of no block, and looks
    into a chest - whose lid stays shut, and which its clicks leave as it is."""
    a, b = srv.client(), srv.client()
    ja = join(a, "Alice")
    jb = join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    ida, idb = ja["login"]["entity_id"], jb["login"]["entity_id"]
    b.send("move_player_pos", struct.pack(">dddB", 12.5, -60.0, 8.5, 1))
    settle(a, b)
    make_op(srv, a, "Alice")
    assert idb in a.entities and ida in b.entities

    a.send("chat_command", mc.mc_str("gamemode spectator Bob"))
    assert mode_packets(a) == [("tab", mc.offline_uuid("Bob"), 3)]
    assert mode_packets(b) == mode_change("Bob", 3, 1 | 2 | 4)
    settle(a, b)
    assert b.own_data[D_FLAGS] == (BYTE, 0x20), b.own_data          # Entity.FLAG_INVISIBLE
    # Until one of them moves Alice still has him, invisible (who sees whom is asked on a move).
    assert a.entities[idb].data[D_FLAGS] == (BYTE, 0x20) and ida in b.entities
    b.send("move_player_pos", struct.pack(">dddB", 12.5, -60.0, 8.5, 0))
    settle(a, b)
    assert idb not in a.entities and ida in b.entities

    # A diamond at his feet: it lies there.
    run_command(a, 'summon item 12.5 -60 8.5 {Item:{id:"diamond",count:1},PickupDelay:0}')
    settle(a, b, ticks=6)
    assert len(of_type(a, "kItem")) == 1 and all(s is None for s in server_menu(b)[9:45])
    # A block where he stands: he is not in its way.
    give(a, 36, I["kStone"])
    click(a, (12, -61, 8), 1, seq=1)
    assert collect(a)[(12, -60, 8)] == mc.BLOCK["kStone"]
    # He places and breaks nothing himself.
    dig(b, (12, -60, 8), seq=1)
    assert collect(b) == {(12, -60, 8): mc.BLOCK["kStone"]}

    # A chest: it opens to him with what it holds, its lid does not move, and a click takes nothing.
    run_command(a, 'setblock 12 -60 10 chest{Items:[{Slot:0b,id:"stone",count:5}]}')
    collect(b)
    lids = len(a.block_events)
    click(b, (12, -60, 10), 1, seq=2)
    collect(b)
    settle(a)
    assert b.window and b.window["type"] == "kGeneric9x3" and b.window["slots"][0] == plain("kStone", 5), b.window
    assert len(a.block_events) == lids and len(b.block_events) == lids
    menu_click(b, 0, 0, PICKUP)
    settle(b, ticks=2)
    assert b.cursor is None and b.window["slots"][0] == plain("kStone", 5), (b.cursor, b.window["slots"][0])
    close_window(b)
    settle(a, b)
    assert len(a.block_events) == lids

    # Creative again: Alice is shown him, visible. (The diamond goes first: he would take it
    # before he moves, and Alice be told of a collector she is not shown yet.)
    run_command(a, "kill @e[type=item]")
    a.send("chat_command", mc.mc_str("gamemode creative Bob"))
    mode_packets(a)
    mode_packets(b)
    b.send("move_player_pos", struct.pack(">dddB", 12.5, -60.0, 8.5, 0))
    settle(a, b)
    assert idb in a.entities and b.own_data[D_FLAGS] == (BYTE, 0), b.own_data
    assert a.entities[idb].data.get(D_FLAGS, (BYTE, 0)) == (BYTE, 0), a.entities[idb].data


def camera_packets(c: Client, ticks: int = 3) -> list:
    """Let `ticks` server ticks pass; what they brought of a camera: ("at", position, rotation) - a
    teleport, which is accepted - and ("camera", entity id). What is about a game mode is passed over."""
    out = []
    for i in range(ticks):
        c.send("ping_request", struct.pack(">q", 0xCA3E + i))
        while True:
            name, r = c.recv()
            if name == "pong_response":
                assert r.i64() == 0xCA3E + i
                break
            if name == "player_position":
                tp = {"id": r.varint(), "pos": (r.f64(), r.f64(), r.f64()), "delta": (r.f64(), r.f64(), r.f64()),
                      "rot": (r.f32(), r.f32()), "relative": r.i32()}
                r.done()
                assert tp["relative"] == 0
                accept_teleport(c, tp)
                out.append(("at", tp["pos"], tp["rot"]))
            elif name == "set_camera":
                out.append(("camera", r.varint()))
                r.done()
            else:
                assert name in ("player_abilities", "player_info_update", "game_event", "system_chat"), name
    return out


def entity_name(e, key: str, kind: str) -> dict:
    """Entity.getDisplayName of what has no name of its own: its type's, pointing shows the entity."""
    uuid = "-".join((e.uuid[:8], e.uuid[8:12], e.uuid[12:16], e.uuid[16:20], e.uuid[20:]))
    return {"translate": key, "insertion": uuid,
            "hover_event": {"action": "show_entity", "id": kind, "name": tr(key),
                            "uuid": mc.IntArray(struct.unpack(">4i", bytes.fromhex(e.uuid)))}}


def hurt_start(srv: Server) -> tuple:
    """Alice, an operator, and Bob two blocks east of her, both in a world they can be hurt in."""
    a, b = srv.client(), srv.client()
    ja, jb = join(a, "Alice"), join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    b.send("move_player_pos", struct.pack(">dddB", SPAWN[0] + 2, SPAWN[1], SPAWN[2], 1))
    settle(a, b, ticks=6)
    make_op(srv, a, "Alice")
    return a, b, ja["login"]["entity_id"], jb["login"]["entity_id"]


def said_one(c: Client, line: str, ticks: int = 3) -> dict:
    """What the one answer to a command was."""
    got = run_command(c, line, ticks)["said"]
    assert len(got) == 1, (line, got)
    return got[0]


def come_back(c: Client) -> dict:
    """The death screen's button (client_command: PERFORM_RESPAWN) and what answers it, up to the
    chunks of the new level: the packets that are not the model's, in order, and the teleport."""
    before = len(c.respawns)
    c.send("client_command", varint(0))
    order, tp = [], None
    while True:
        name, r = c.recv()
        order.append(name)
        if name == "player_abilities":
            assert len(c.respawns) == before, "the abilities come before the level is made anew (restoreFrom)"
        elif name == "player_position":
            tp = {"id": r.varint(), "pos": (r.f64(), r.f64(), r.f64()), "delta": (r.f64(), r.f64(), r.f64()),
                  "rot": (r.f32(), r.f32()), "relative": r.i32()}
            r.done()
            accept_teleport(c, tp)
        elif name == "game_event":
            assert (r.u8(), r.f32()) == (13, 0.0)       # LEVEL_CHUNKS_LOAD_START
            break
        else:
            assert name == "set_default_spawn_position", f"unexpected {name} as a player comes back"
    assert len(c.respawns) == before + 1
    c.sync_chunks(2)
    c.send("move_player_status_only", b"\x00")
    return {"order": order, "teleport": tp}


def f32(x: float) -> float:
    """A value as a float holds it: what a server that computes in float has of it."""
    return struct.unpack(">f", struct.pack(">f", x))[0]


def hit_damage(base: float, ticker: int, attack_speed: float, magic: float = 0.0) -> float:
    """Player.attack's arithmetic, in float as it is written: the arm is as strong as it has rested
    ((ticker + 0.5) / (20 / attack speed), at most 1), a hit takes 0.2 + 0.8 strength squared of
    its damage, and what enchantments add counts by the strength itself."""
    delay = f32(1.0 / attack_speed * 20.0)
    scale = min(f32((f32(ticker) + 0.5) / delay), 1.0)
    return f32(f32(base * f32(0.2 + f32(f32(scale * scale) * f32(0.8)))) + f32(scale * magic))


SWORD_SPEED = 4.0 + f32(-2.4)      # the attribute's 4 and what a sword takes off it (a float's -2.4)
PIG_AT = (SPAWN[0] + 2, SPAWN[1], SPAWN[2] + 1.5)
# A mob that a scenario only wants to stand there - to be hit, thrown, burnt, dropped on something: it has a mind
# now, so its tag says that it has no speed. It turns and looks about, and goes nowhere. (The tag used to say
# NoAI, which a vanilla server takes for more: such a mob is not moved at all - it neither falls nor is thrown
# (LivingEntity.aiStep travels only what "isEffectiveAi") - and so it is here: a_mob_that_does_not_think.)
NO_SPEED_ATTRIBUTE = '{id:"minecraft:movement_speed",base:0d}'
NO_SPEED = "attributes:[" + NO_SPEED_ATTRIBUTE + "]"


def fight_start(srv: Server, *weapons: str) -> tuple:
    """hurt_start, with Bob looking south at a pig of two hundred points that stands a block and a
    half from him, and `weapons` in his hotbar from the left. He holds the last slot: nothing."""
    a, b, ida, idb = hurt_start(srv)
    for stack in weapons:
        run_command(a, f"give Bob {stack}")
    b.send("move_player_rot", struct.pack(">ffB", 0.0, 0.0, 1))
    a.send("move_player_status_only", b"\x01")     # (Alice stands on the ground, and says so)
    hold(b, 8)
    srv.console("summon pig {} {} {} {{Health:200f,attributes:[{{id:\"minecraft:max_health\",base:200d}},{}]}}".format(*PIG_AT, NO_SPEED_ATTRIBUTE))
    settle(a, b, ticks=30)
    (pig,) = of_type(a, "kPig")
    return a, b, ida, idb, pig


def thrown(c: Client, eid: int, since: int) -> list:
    """The velocity an entity was first told to have after `since` (of c.entity_log): what a blow made of it."""
    return next([round(v, 4) for v in e[2]] for e in c.entity_log[since:] if e[0] == "set_entity_motion" and e[1] == eid)


def strike(srv: Server, a: Client, b: Client, target: int, tired: bool = False) -> None:
    """Bob's left button on an entity: `attack`, then the punch - or, `tired`, a punch first, in the
    same loop: an arm that has not rested a tick. Then the ticks that tell of it."""
    b.send_together(*((("punch",),) if tired else ()), ("attack", varint(target)), ("punch",))
    settle(a, b, ticks=4)


def again(srv: Server, a: Client, b: Client, slot: int | None = None) -> None:
    """The pig stands where it stood, its cooldown is over, and Bob's arm - with what is in hotbar
    `slot`, if one is named - has rested for longer than any arm needs."""
    srv.console("tp @e[type=pig,tag=!side] {} {} {}".format(*PIG_AT))
    if slot is not None:
        hold(b, slot)
    settle(a, b, ticks=30)


@test(gamemode="survival")
def a_player_hits(srv: Server):
    """Player.attack: the left button on an entity (`attack`, new in 26.x). A hit is as hard as the
    arm has rested and as what is in the hand says (the item's ATTRIBUTE_MODIFIERS: a sword's six
    more, its slower arm), is told as any hit is (damage_event names the attacker), sounds strong or
    weak, and throws its victim the way the attacker stands. A sword on the ground sweeps, a hit
    from the air is critical, a sprinter's throws further and ends the sprint; a weapon wears.
    What a vanilla server sends for each is compared by tools/vanilla/swing_probe.py (section hit)."""
    a, b, ida, idb, pig = fight_start(srv, "iron_sword", "iron_axe", "iron_sword[damage=249]")
    FLOAT, BYTE = mc.SERIALIZER["kFloat"], mc.SERIALIZER["kByte"]
    T, S, P = mc.DAMAGE_TYPE, mc.SOUND, mc.PARTICLE
    bob_at = (SPAWN[0] + 2, SPAWN[1], SPAWN[2])
    by_bob = (pig, T["minecraft:player_attack"], idb, idb, None)

    def pig_health() -> float:
        return a.entities[pig].data[D_HEALTH][1]

    def heard(c: Client, since: int) -> list:
        """The sounds of Bob's own making: where he stands, a player's, at their full volume and pitch."""
        assert all(s[1:] == (7, bob_at, 1.0, 1.0) for s in c.sounds[since:] if s[1] == 7), c.sounds[since:]
        return [s[0] for s in c.sounds[since:] if s[1] == 7]

    # ---- a fist, rested: one point; who sees it is told who dealt it, and both hear it
    mark = (len(a.sounds), len(b.sounds), len(a.damage_events), len(a.entity_log))
    strike(srv, a, b, pig)
    assert pig_health() == 199.0, pig_health()
    assert a.damage_events[mark[2]:] == [by_bob] and b.damage_events[-1] == by_bob, a.damage_events[mark[2]:]
    assert heard(a, mark[0]) == heard(b, mark[1]) == [S["kEntityPlayerAttackStrong"]], (a.sounds[mark[0]:], b.sounds[mark[1]:])
    assert S["kEntityPigHurt"] in [s[0] for s in a.sounds[mark[0]:]]
    # LivingEntity.knockback, away from where Bob stands: south, and up off the ground.
    assert thrown(a, pig, mark[3]) == [0.0, 0.3608, 0.4], a.entity_log[mark[3]:]
    assert not a.animations and not a.particles, "a point is no heart to show, and a fist has no stars"

    # ---- an arm that has not rested: a fifth of that, and it sounds weak
    again(srv, a, b)
    mark = (len(a.sounds),)
    strike(srv, a, b, pig, tired=True)
    assert pig_health() == f32(199.0 - hit_damage(1.0, 0, 4.0)), (pig_health(), hit_damage(1.0, 0, 4.0))
    assert heard(a, mark[0]) == [S["kEntityPlayerAttackWeak"]]
    # ...and within the cooldown of a hit another, no harder, is none (LivingEntity.hurtServer).
    left = pig_health()
    mark = (len(a.sounds), len(a.damage_events))
    strike(srv, a, b, pig, tired=True)
    assert pig_health() == left and len(a.damage_events) == mark[1]
    assert heard(a, mark[0]) == [S["kEntityPlayerAttackNodamage"]], a.sounds[mark[0]:]

    # ---- a sword: its ATTRIBUTE_MODIFIERS are Bob's while he holds it - and he is told so
    again(srv, a, b, 0)
    DAMAGE, SPEED = mc.ATTRIBUTE["kAttackDamage"], mc.ATTRIBUTE["kAttackSpeed"]
    # (His arm's speed: a client shows how rested it is. Its damage is no attribute a client is told of.)
    assert b.own_attributes[SPEED] == (4.0, [("minecraft:base_attack_speed", f32(-2.4), 0)]), b.own_attributes[SPEED]
    assert DAMAGE not in b.own_attributes and SPEED not in a.entities[idb].attributes, "whoever merely sees him is not told"
    left = pig_health()
    mark = (len(a.sounds), len(a.particles))
    strike(srv, a, b, pig)
    assert pig_health() == left - 6.0
    # A rested sword in the hand of one who stands sweeps (Player.isSweepAttack): its own sound and
    # a particle a block ahead of him at half his height - and six points are three hearts flying.
    assert heard(a, mark[0]) == [S["kEntityPlayerAttackSweep"]], a.sounds[mark[0]:]
    sweep, hearts = a.particles[mark[1]:]
    assert sweep[0] == P["kSweepAttack"] and sweep[4] == 0 and [round(v, 6) for v in sweep[1]] == [bob_at[0], bob_at[1] + 0.9, bob_at[2] + 1.0], sweep
    assert sweep[2] == (-0.0, 0.0, 1.0) and sweep[3] == (0.0, 0.0, 0.0), sweep
    assert hearts[0] == P["kDamageIndicator"] and hearts[4] == 3, hearts
    assert [round(v, 6) for v in hearts[1]] == [PIG_AT[0], PIG_AT[1] + 0.45, PIG_AT[2]], "Entity.getY(0.5): half its height up"
    assert [round(v, 4) for v in hearts[2] + hearts[3]] == [0.1, 0.0, 0.1, 0.2, 0.2, 0.2], hearts
    assert b.slots[36] == (I["kIronSword"], 1, {"kDamage": 1}), "a weapon wears by hitting (Weapon.itemDamagePerAttack)"
    # Not rested, it does not sweep - and takes what the arm's strength leaves of six.
    again(srv, a, b)
    left = pig_health()
    mark = (len(a.sounds),)
    strike(srv, a, b, pig, tired=True)
    assert pig_health() == f32(left - hit_damage(6.0, 0, SWORD_SPEED)), (left - pig_health(), hit_damage(6.0, 0, SWORD_SPEED))
    assert heard(a, mark[0]) == [S["kEntityPlayerAttackWeak"]]

    # ---- from the air and coming down: half as much again, the stars of it, and no sweep
    again(srv, a, b)
    left = pig_health()
    mark = (len(a.sounds), len(a.particles))
    b.send("move_player_pos", struct.pack(">dddB", bob_at[0], bob_at[1] + 1.0, bob_at[2], 0))
    settle(a, b, ticks=2)
    b.send_together(("move_player_pos", struct.pack(">dddB", bob_at[0], bob_at[1] + 0.5, bob_at[2], 0)),
                    ("attack", varint(pig)), ("punch",))
    settle(a, b, ticks=2)
    b.send("move_player_pos", struct.pack(">dddB", *bob_at, 1))
    settle(a, b, ticks=4)
    assert pig_health() == left - 9.0, left - pig_health()
    assert S["kEntityPlayerAttackCrit"] in [s[0] for s in a.sounds[mark[0]:]] and S["kEntityPlayerAttackSweep"] not in [
        s[0] for s in a.sounds[mark[0]:]], a.sounds[mark[0]:]
    assert a.animations == [(pig, 1)] and b.animations == [(pig, 1)], (a.animations, b.animations)

    # ---- a sprinter's hit throws half a block's worth further, and the sprint is over
    again(srv, a, b, 8)
    b.send("player_command", varint(idb) + varint(1) + varint(0))    # START_SPRINTING
    settle(a, b, ticks=4)
    assert a.entities[idb].data[D_FLAGS] == (BYTE, 0x08)
    mark = (len(a.sounds), len(a.entity_log))
    strike(srv, a, b, pig)
    assert heard(a, mark[0]) == [S["kEntityPlayerAttackKnockback"], S["kEntityPlayerAttackStrong"]], a.sounds[mark[0]:]
    assert thrown(a, pig, mark[1]) == [0.0, 0.4, 0.7], a.entity_log[mark[1]:]
    assert a.entities[idb].data[D_FLAGS] == (BYTE, 0), "Player.causeExtraKnockback: setSprinting(false)"

    # ---- an axe: nine, and two points of wear; a sword with one use left breaks
    again(srv, a, b, 1)
    left = pig_health()
    strike(srv, a, b, pig)
    assert pig_health() == left - 9.0 and b.slots[37] == (I["kIronAxe"], 1, {"kDamage": 2}), (left - pig_health(), b.slots[37])
    again(srv, a, b, 2)
    mark = len(a.entity_log)
    strike(srv, a, b, pig)
    assert b.slots[38] is None, b.slots[38]
    assert ("entity_event", idb, 47) in [e[:3] for e in a.entity_log[mark:]], "LivingEntity.onEquippedItemBroken: the main hand's"

    # ---- out of reach, a hit is none: three blocks, and three more that are forgiven
    srv.console("tp @e[type=pig] {} {} {}".format(PIG_AT[0], PIG_AT[1], PIG_AT[2] + 6.5))
    hold(b, 8)
    settle(a, b, ticks=30)
    left = pig_health()
    mark = (len(a.sounds), len(a.damage_events))
    strike(srv, a, b, pig)
    assert pig_health() == left and len(a.damage_events) == mark[1] and not heard(a, mark[0])

    # ---- a player: Alice takes a point, is told who hit her and is thrown west, away from Bob
    b.send("move_player_rot", struct.pack(">ffB", 90.0, 0.0, 1))
    settle(a, b, ticks=30)
    mark = (len(a.sounds),)
    strike(srv, a, b, ida)
    assert a.health == 19.0 and b.entities[ida].data[D_HEALTH] == (FLOAT, 19.0)
    assert a.damage_events[-1] == (ida, T["minecraft:player_attack"], idb, idb, None) == b.damage_events[-1]
    assert [round(v, 4) for v in a.own_velocity] == [-0.4, 0.3608, 0.0] and abs(a.hurt_from) < 1e-3, (a.own_velocity, a.hurt_from)
    assert heard(a, mark[0]) == [S["kEntityPlayerAttackStrong"]], "who is hit hears the blow, not her own cry"
    # One nothing hurts is not hit at all.
    change_mode(a, "gamemode creative")
    assert mode_packets(b), "the others' tab lists hear of it"
    settle(a, b, ticks=30)
    mark = (len(a.sounds), len(a.damage_events))
    strike(srv, a, b, ida)
    assert a.health == 19.0 and len(a.damage_events) == mark[1] and heard(a, mark[0]) == [S["kEntityPlayerAttackNodamage"]]

    # ---- what cannot be hit: an item - a client that says so is put out (handleAttack)
    srv.console('summon item {} {} {} {{PickupDelay:32767,Item:{{id:"minecraft:stone",count:1}}}}'.format(
        bob_at[0], bob_at[1], bob_at[2] + 1.5))
    settle(a, b, ticks=6)
    (stone,) = of_type(b, "kItem")
    b.send("attack", varint(stone))
    assert b.expect("disconnect").nbt() == tr("multiplayer.disconnect.invalid_entity_attacked")
    b.expect_closed()


@test(gamemode="survival")
def an_enchanted_weapon(srv: Server):
    """What a weapon's enchantments do to a hit (EnchantmentHelper.modifyDamage, modifyKnockback,
    doPostAttackEffects - the jar's enchantments as tables, item/combat.cpp): sharpness adds to
    the damage by the arm's strength and shows its own stars, knockback throws further, fire aspect
    sets alight, sweeping edge lets a sweep take more of what stands about."""
    a, b, ida, idb, pig = fight_start(srv, "iron_sword[enchantments={sharpness:3}]", "iron_sword[enchantments={knockback:2}]",
                                      "iron_sword[enchantments={fire_aspect:1}]", "iron_sword[enchantments={sweeping_edge:3}]",
                                      "iron_sword[enchantments={smite:5}]")
    S = mc.SOUND

    def pig_health(which: int = pig) -> float:
        return a.entities[which].data[D_HEALTH][1]

    # Sharpness III: two more than the sword's six, and the stars of an enchanted hit.
    again(srv, a, b, 0)
    strike(srv, a, b, pig)
    assert pig_health() == 192.0 and a.animations == [(pig, 2)] == b.animations, (pig_health(), a.animations)
    # ...which count by the arm's strength, where the sword's own count by 0.2 + 0.8 of its square.
    again(srv, a, b)
    strike(srv, a, b, pig, tired=True)
    assert pig_health() == f32(192.0 - hit_damage(6.0, 0, SWORD_SPEED, magic=2.0)), 192.0 - pig_health()
    # Smite is for what is undead: of a pig it takes nothing more, and shows no stars.
    again(srv, a, b, 4)
    left, stars = pig_health(), len(a.animations)
    strike(srv, a, b, pig)
    assert pig_health() == left - 6.0 and len(a.animations) == stars
    # Knockback II: after the blow's own 0.4, a block's worth more the way Bob looks.
    again(srv, a, b, 1)
    mark = len(a.entity_log)
    strike(srv, a, b, pig)
    assert thrown(a, pig, mark) == [0.0, 0.4, 1.2], a.entity_log[mark:]
    # Sweeping edge III: who stands beside the victim takes 1 + 3/4 of the six.
    again(srv, a, b, 3)
    assert b.own_attributes[mc.ATTRIBUTE["kSweepingDamageRatio"]] == (0.0, [("minecraft:enchantment.sweeping_edge/mainhand", 0.75, 0)])
    srv.console("summon pig {} {} {} {{Tags:[\"side\"],Health:200f,attributes:[{{id:\"minecraft:max_health\",base:200d}},{}]}}".format(
        PIG_AT[0] + 1.0, PIG_AT[1], PIG_AT[2], NO_SPEED_ATTRIBUTE))
    settle(a, b, ticks=30)
    (other,) = (i for i in of_type(a, "kPig") if i != pig)
    left = pig_health()
    strike(srv, a, b, pig)
    assert pig_health() == left - 6.0 and pig_health(other) == 200.0 - 5.5, (left - pig_health(), pig_health(other))
    assert a.damage_events[-2:] == [(pig, mc.DAMAGE_TYPE["minecraft:player_attack"], idb, idb, None),
                                    (other, mc.DAMAGE_TYPE["minecraft:player_attack"], idb, idb, None)], a.damage_events[-2:]
    srv.console("tp @e[tag=side] {} {} {}".format(PIG_AT[0], PIG_AT[1], PIG_AT[2] + 40))
    # Fire aspect: four seconds alight - seen to burn, and a point a second of it.
    again(srv, a, b, 2)
    left = pig_health()
    strike(srv, a, b, pig)
    assert pig_health() == left - 6.0
    settle(a, b, ticks=30)
    assert a.entities[pig].data[D_FLAGS][1] & 1, "Entity.igniteForSeconds: the flag of what burns"
    assert pig_health() == left - 7.0 and a.damage_events[-1] == (pig, mc.DAMAGE_TYPE["minecraft:on_fire"], None, None, None), (
        left - pig_health(), a.damage_events[-3:])
    assert S["kEntityPlayerAttackSweep"] in [s[0] for s in a.sounds]


@test(gamemode="survival")
def armor(srv: Server):
    """What is worn stands between a hit and health (LivingEntity.actuallyHurt): armor keeps a share
    off (CombatRules.getDamageAfterAbsorb, by the attributes the pieces give) and wears for it, the
    enchantments of the pieces keep more off (DAMAGE_PROTECTION) or all (DAMAGE_IMMUNITY), and thorns
    hurt whoever hit. A piece goes on by a right click (Equippable.swapWithEquipmentSlot)."""
    a, b, ida, idb, pig = fight_start(srv)
    T, S = mc.DAMAGE_TYPE, mc.SOUND
    HEAD, CHEST, FEET = 5, 6, 8             # the inventory menu's armor slots
    seq = iter(range(1, 100))

    def wear(c: Client, name: str, stack: str, slot: int = 36) -> None:
        """/give, into the hand, and a right click: on."""
        run_command(a, f"give {name} {stack}")
        settle(a, b)
        use(c, next(seq), 0.0, 0.0)
        collect(c)
        settle(a, b, ticks=4)
        assert c.slots[slot] is None, c.slots[slot]

    def hurt(line: str) -> float:
        """What a /damage of Alice's takes of her."""
        before = a.health
        run_command(a, line)
        settle(a, b, ticks=24)      # (and its cooldown is over)
        return before - a.health

    # ---- on by a right click: the others see it and hear it, and its armor is hers
    mark = len(b.sounds)
    wear(a, "Alice", "iron_chestplate")
    assert a.slots[CHEST] == (I["kIronChestplate"], 1, {}) and b.entities[ida].equipment[4] == (I["kIronChestplate"], 1, {})
    # (After the pop of what /give put into her hand.)
    assert [s[0] for s in b.sounds[mark:]][-1] == mc.SOUND["kItemArmorEquipIron"], b.sounds[mark:]
    wear(a, "Alice", "iron_helmet")
    ARMOR = mc.ATTRIBUTE["kArmor"]
    assert a.own_attributes[ARMOR] == (0.0, [("minecraft:armor.chestplate", 6.0, 0), ("minecraft:armor.helmet", 2.0, 0)]), a.own_attributes[ARMOR]
    # What is worn already does not go on again; another piece takes its place and comes into the hand.
    run_command(a, "give Alice iron_helmet")
    settle(a, b)
    use(a, next(seq), 0.0, 0.0)
    collect(a)
    settle(a, b, ticks=4)
    assert a.slots[36] == (I["kIronHelmet"], 1, {}), "the same thing again: nothing (FAIL)"
    # ---- eight points of armor against nine of damage: 8 - 9 / 2 = 3.5 twenty-fifths are kept off
    took = hurt("damage Alice 9 minecraft:mob_attack")
    assert abs(took - (f32(9.0 * f32(1.0 - f32(3.5 / 25.0))))) < 1e-5, took
    # ...and each piece is two nearer its end (a quarter of the hit).
    assert a.slots[CHEST] == (I["kIronChestplate"], 1, {"kDamage": 2}) and a.slots[HEAD] == (I["kIronHelmet"], 1, {"kDamage": 2})
    # What gets by armor takes all it says and wears nothing.
    took = hurt("damage Alice 2 minecraft:magic")
    assert abs(took - 2.0) < 1e-5 and a.slots[CHEST] == (I["kIronChestplate"], 1, {"kDamage": 2}), took
    # Of a light hit armor keeps more: 8 - 0.5 / 2 = 7.75 twenty-fifths (of a hard one, a fifth of itself at least).
    took = hurt("damage Alice 0.5 minecraft:mob_attack")
    assert abs(took - f32(0.5 * f32(1.0 - f32(7.75 / 25.0)))) < 1e-5, took
    assert a.slots[CHEST] == (I["kIronChestplate"], 1, {"kDamage": 3}), "a point of wear at least"


@test(gamemode="survival")
def enchanted_armor(srv: Server):
    """The enchantments of what is worn (the jar's, as tables): protection takes a twenty-fifth a
    level off what armor let through, feather falling off a fall, frost walker makes magma nothing -
    and thorns, at a level that never fails, hurt the hand that hit and wear the piece."""
    a, b, ida, idb, pig = fight_start(srv)
    T = mc.DAMAGE_TYPE
    CHEST, FEET = 6, 8
    seq = iter(range(1, 100))

    def put_on(stack: str) -> None:
        run_command(a, f"give Alice {stack}")
        settle(a, b)
        use(a, next(seq), 0.0, 0.0)
        collect(a)
        settle(a, b, ticks=4)

    def hurt(line: str) -> float:
        before = a.health
        run_command(a, line)
        settle(a, b, ticks=24)
        return before - a.health

    put_on("iron_chestplate[enchantments={protection:4,thorns:7}]")
    put_on("iron_boots[enchantments={feather_falling:4,frost_walker:1}]")
    # Armor of eight (6 + 2): 3.5 twenty-fifths off nine, then protection IV's four more of what is left.
    through = f32(9.0 * f32(1.0 - f32(3.5 / 25.0)))
    took = hurt("damage Alice 9 minecraft:mob_attack")
    assert abs(took - (f32(through * f32(1.0 - f32(4.0 / 25.0))))) < 1e-5, took
    # A fall gets by armor, not by the boots: protection's four and feather falling's twelve are sixteen.
    took = hurt("damage Alice 5 minecraft:fall")
    assert abs(took - (f32(5.0 * f32(1.0 - f32(16.0 / 25.0))))) < 1e-5, took
    # Magma is nothing to who walks on frost; the void gets by everything.
    assert run_command(a, "damage Alice 1 minecraft:hot_floor")["said"] == [failure(tr("commands.damage.invulnerable"))]
    took = hurt("damage Alice 1 minecraft:out_of_world")
    assert abs(took - (1.0)) < 1e-5, took
    # Thorns VII, a chance of more than one: Bob's fist costs him between one and five, by Alice's
    # doing, and the chestplate two points of wear beside the one of the hit.
    worn = a.slots[CHEST][2]["kDamage"]
    b.send("move_player_rot", struct.pack(">ffB", 90.0, 0.0, 1))
    settle(a, b, ticks=30)
    mark = len(a.sounds)
    strike(srv, a, b, ida)
    assert 15.0 <= b.health <= 19.0, b.health
    assert b.damage_events[-1] == (idb, T["minecraft:thorns"], ida, ida, None), b.damage_events[-1]
    assert mc.SOUND["kEnchantThornsHit"] in [s[0] for s in a.sounds[mark:]] and mc.SOUND["kEnchantThornsHit"] in [
        s[0] for s in b.sounds], "LivingEntity.playSecondaryHurtSound: heard by its victim too"
    assert a.slots[CHEST][2]["kDamage"] == worn + 3, (worn, a.slots[CHEST])


@test(gamemode="survival")
def a_mace_smashes(srv: Server):
    """MaceItem: a blow that comes down on its victim is a mace_smash, harder by the fall behind it
    (four points a block for the first three), critical like any hit from the air - and it stops
    its dealer's fall: the ground shakes (level event 2013), who stands about the victim is thrown
    away from it, and where the dealer lands after it, it is not hurt. Wind burst is a burst of wind
    there, which hurts nothing and throws the dealer up."""
    a, b, ida, idb, pig = fight_start(srv, "mace", "mace[enchantments={density:2}]", "mace[enchantments={wind_burst:1}]")
    T, S = mc.DAMAGE_TYPE, mc.SOUND
    bob_at = (SPAWN[0] + 2, SPAWN[1], SPAWN[2])

    def pig_health() -> float:
        return a.entities[pig].data[D_HEALTH][1]

    def smash(height: float, slot: int) -> None:
        """Bob, with what is in `slot` and a rested arm, comes down `height` blocks onto the pig -
        to half a block over the ground - and then stands again."""
        srv.console("tp @e[type=pig,tag=!side] {} {} {}".format(*PIG_AT))
        hold(b, slot)
        settle(a, b, ticks=45)      # (a mace's arm rests for a second and two thirds)
        b.send("move_player_pos", struct.pack(">dddB", bob_at[0], bob_at[1] + height + 0.5, bob_at[2], 0))
        settle(a, b, ticks=2)
        b.send_together(("move_player_pos", struct.pack(">dddB", bob_at[0], bob_at[1] + 0.5, bob_at[2], 0)),
                        ("attack", varint(pig)), ("punch",))
        settle(a, b, ticks=2)
        b.send("move_player_pos", struct.pack(">dddB", *bob_at, 1))
        settle(a, b, ticks=6)

    # From the ground a mace is a slow club of six.
    again(srv, a, b, 0)
    settle(a, b, ticks=20)
    strike(srv, a, b, pig)
    assert pig_health() == 194.0 and a.damage_events[-1][1] == T["minecraft:player_attack"], (pig_health(), a.damage_events[-1])
    # From two blocks up: six, and eight for the fall, and half as much again for coming down.
    mark = (len(a.sounds), len(a.level_events), len(b.entity_log))
    smash(2.0, 0)
    assert pig_health() == 194.0 - 21.0, 194.0 - pig_health()
    assert a.damage_events[-1] == (pig, T["minecraft:mace_smash"], idb, idb, None), a.damage_events[-1]
    heard = [s[0] for s in a.sounds[mark[0]:]]
    assert S["kItemMaceSmashGround"] in heard and S["kEntityPlayerAttackCrit"] in heard, a.sounds[mark[0]:]
    under = (math.floor(PIG_AT[0]), int(PIG_AT[1]) - 1, math.floor(PIG_AT[2]))
    assert [e for e in a.level_events[mark[1]:] if e[0] == 2013] == [(2013, under, 750, False)], a.level_events[mark[1]:]
    # MaceItem.hurtEnemy: its holder is told that it falls no more ("deltaMovement.y = 0.01f").
    assert [round(v, 4) for v in b.own_velocity] == [0.0, 0.01, 0.0], b.own_velocity
    assert b.slots[36] == (I["kMace"], 1, {"kDamage": 2}), b.slots[36]
    # ---- the fall is over where the blow fell: from twelve blocks up Bob would die of the landing
    # - (12.5 - 3) points and more - and after the smash he lands as from half a block.
    smash(12.0, 0)
    assert S["kItemMaceSmashGroundHeavy"] in [s[0] for s in a.sounds], "from more than five blocks it is heavier"
    assert b.health == 20.0 and not [e for e in b.damage_events if e[0] == idb], (b.health, b.damage_events)
    # ...where a fall of five blocks without one hurts as ever: two points past the three that are safe.
    # (Two seconds after the blow, when its grace is over: until then a fall still counts from there.)
    settle(a, b, ticks=45)
    b.send("move_player_pos", struct.pack(">dddB", bob_at[0], bob_at[1] + 5.0, bob_at[2], 0))
    settle(a, b, ticks=2)
    b.send("move_player_pos", struct.pack(">dddB", *bob_at, 1))
    settle(a, b, ticks=24)
    assert b.health == 18.0, b.health
    # ---- who stands within three and a half blocks of the victim is thrown away from it, and up
    srv.console("summon pig {} {} {} {{Tags:[\"side\"],{}}}".format(PIG_AT[0] + 2.0, PIG_AT[1], PIG_AT[2], NO_SPEED))
    settle(a, b, ticks=20)
    (other,) = (i for i in of_type(a, "kPig") if i != pig)
    mark = len(a.entity_log)
    smash(2.0, 0)
    # "(3.5 - 2) * 0.7f" east for the pig two blocks east of it, with 0.7 upwards (of which its first tick
    # in the air has taken some when Alice is told)...
    east, up, south = thrown(a, other, mark)
    assert east == round((3.5 - 2.0) * f32(0.7), 4) and 0.6 < up <= 0.7 and south == 0.0, a.entity_log[mark:]
    # ...and Alice, two and a half blocks from it, by a block's worth less: told at once, as she stood.
    assert [round(v, 4) for v in a.own_velocity] == [-0.56, 0.7, -0.42], a.own_velocity
    srv.console("tp @e[tag=side] {} {} {}".format(PIG_AT[0], PIG_AT[1], PIG_AT[2] + 40))
    # ---- density II: a point a block more
    left = pig_health()
    smash(2.0, 1)
    assert pig_health() == left - 24.0, left - pig_health()       # (6 + 8 + 2) * 1.5
    # ---- wind burst: an explosion that is none - no block goes, nobody is hurt - and Bob is thrown up by 1.2
    blasts = len(b.explosions)
    smash(2.0, 2)
    (wind,) = b.explosions[blasts:]
    assert wind["radius"] == 3.5 and wind["sound"] == mc.SOUND["kEntityWindChargeWindBurst"] and not wind["block_particles"], wind
    assert [round(v, 4) for v in wind["knockback"]] == [0.0, 1.2, 0.0], wind
    assert b.health == 18.0 and a.health == 20.0


@test(gamemode="survival")
def a_spear(srv: Server):
    """A spear (26.x: no class but the components of its stack). Its attack is a stab (player_action
    STAB): everything along the look between two blocks and four and a half is hit with the arm's
    damage - if the arm has rested all it needs (MINIMUM_ATTACK_CHARGE) - by spear damage; the
    others hear the weapon and see the arm go. Held out (use_item, KINETIC_WEAPON), it touches what
    its holder comes at, by how fast. Lunge throws its holder forward after a stab."""
    a, b, ida, idb, pig = fight_start(srv, "iron_spear", "iron_spear[enchantments={lunge:1}]")
    T, S = mc.DAMAGE_TYPE, mc.SOUND
    bob_at = (SPAWN[0] + 2, SPAWN[1], SPAWN[2])
    STAB, RELEASE = 8, 6        # ServerboundPlayerActionPacket.Action
    down = 21.3                 # from Bob's eyes to the middle of a pig three blocks off

    def pig_health() -> float:
        return a.entities[pig].data[D_HEALTH][1]

    def stand(off: float, slot: int | None = None) -> None:
        """The pig stands `off` blocks south of Bob, who looks at it, his arm rested."""
        srv.console("tp @e[type=pig] {} {} {}".format(bob_at[0], bob_at[1], bob_at[2] + off))
        if slot is not None:
            hold(b, slot)
        b.send("move_player_rot", struct.pack(">ffB", 0.0, down, 1))
        settle(a, b, ticks=30)

    def stab() -> None:
        b.send("player_action", varint(STAB) + mc.pack_block_pos(0, 0, 0) + b"\x00" + varint(0))
        settle(a, b, ticks=4)

    # ---- the stab: three points (the arm's one and the spear's two), of spear damage
    stand(3.0, 0)
    mark = (len(a.sounds), len(b.sounds), len(a.entity_log))
    stab()
    assert pig_health() == 197.0 and a.damage_events[-1] == (pig, T["minecraft:spear"], idb, idb, None), (pig_health(), a.damage_events[-1])
    # The hit is heard by everyone, the weapon by the others (its holder's client made that sound itself).
    assert [s[0] for s in a.sounds[mark[0]:] if s[1] == 7] == [S["kItemSpearHit"], S["kItemSpearAttack"]], a.sounds[mark[0]:]
    assert [s[0] for s in b.sounds[mark[1]:] if s[1] == 7] == [S["kItemSpearHit"]], b.sounds[mark[1]:]
    # ...and they see the arm stab: the spear's own attack animation, nineteen ticks long.
    assert ("swing_animation", idb, (0, 2, 19)) in a.entity_log[mark[2]:], a.entity_log[mark[2]:]
    assert b.slots[36] == (I["kIronSpear"], 1, {"kDamage": 1})
    # An arm that has not rested all a spear asks does not stab at all - nor does a spear hit as a hand does.
    stab()
    b.send_together(("attack", varint(pig)), ("punch",))
    settle(a, b, ticks=4)
    assert pig_health() == 197.0
    # Nearer than two blocks a spear reaches nothing; further than four and a half neither.
    for off in (1.2, 5.6):
        stand(off)
        mark = len(a.sounds)
        stab()
        assert pig_health() == 197.0 and S["kItemSpearHit"] not in [s[0] for s in a.sounds[mark:]], off

    # ---- held out: Bob raises it looking away, and after its twelve ticks it touches what is before
    # it - once in ten ticks of the game. Then he turns to the pig and comes on in one step: half a
    # block in a tick is ten blocks a second, of which nine and a third are along his look - one
    # point of his own and eight for the speed.
    stand(3.0)
    mark = len(a.entity_log)
    b.send("use_item", varint(0) + varint(1) + struct.pack(">ff", 0.0, -60.0))
    collect(b)
    settle(a, b, ticks=30)
    assert pig_health() == 197.0 and a.entities[idb].data[mc.DATA["kLivingEntityFlags"]] == (mc.SERIALIZER["kByte"], 1)
    b.send("move_player_pos_rot", struct.pack(">dddffB", bob_at[0], bob_at[1], bob_at[2] + 0.5, 0.0, down, 1))
    settle(a, b, ticks=2)
    # (The client's ticks end: one in which it moved, one in which it did not - it stands again.)
    b.send("client_tick_end")
    b.send("client_tick_end")
    settle(a, b, ticks=4)
    assert pig_health() == 197.0 - 9.0, 197.0 - pig_health()
    assert ("entity_event", idb, 2) in [e[:3] for e in a.entity_log[mark:]], "EntityEvent.KINETIC_HIT"
    b.send("player_action", varint(RELEASE) + mc.pack_block_pos(0, 0, 0) + b"\x00" + varint(0))
    b.send("move_player_pos", struct.pack(">dddB", *bob_at, 1))
    settle(a, b, ticks=4)
    b.send("client_tick_end")
    b.send("client_tick_end")
    assert a.entities[idb].data[mc.DATA["kLivingEntityFlags"]] == (mc.SERIALIZER["kByte"], 0)

    # ---- lunge: after the stab its holder is thrown the way it looks, along the ground
    stand(3.0, 1)
    mark = len(a.sounds)
    stab()
    east, up, south = b.own_velocity
    assert abs(east) < 1e-4 and round(up, 4) == -0.0784 and abs(south - 0.458 * math.cos(math.radians(down))) < 1e-3, b.own_velocity
    assert S["kItemSpearLunge1"] in [s[0] for s in a.sounds[mark:]]
    assert b.slots[37][2]["kDamage"] == 2, "a point for the hit, a point for the lunge"


@test(gamemode="survival")
def a_shield(srv: Server):
    """BLOCKS_ATTACKS (the shield's component; LivingEntity.applyItemBlocking): held up for a quarter
    of a second it takes what comes from before its holder - no hit is told, the block is heard,
    whoever dealt it hears that it did nothing - and wears by what it took of three points and more.
    From behind it takes nothing. An axe puts it down, and it cannot be raised for five seconds."""
    a, b, ida, idb, pig = fight_start(srv, "iron_axe")
    S = mc.SOUND
    USING = mc.DATA["kLivingEntityFlags"]
    BYTE = mc.SERIALIZER["kByte"]
    seq = iter(range(1, 100))
    run_command(a, "give Alice shield")
    settle(a, b)

    def raise_it(yaw: float) -> None:
        use(a, next(seq), yaw, 0.0)
        collect(a)
        settle(a, b, ticks=10)

    # Alice looks east, at Bob, and raises it; Bob, two blocks off, looks west at her.
    raise_it(-90.0)
    assert b.entities[ida].data[USING] == (BYTE, 1), "LivingEntity's flags: using an item"
    b.send("move_player_rot", struct.pack(">ffB", 90.0, 0.0, 1))
    settle(a, b, ticks=30)
    mark = (len(a.sounds), len(a.damage_events))
    strike(srv, a, b, ida)
    assert a.health == 20.0 and len(a.damage_events) == mark[1], (a.health, a.damage_events[mark[1]:])
    heard = [s[0] for s in a.sounds[mark[0]:]]
    assert S["kItemShieldBlock"] in heard and S["kEntityPlayerAttackNodamage"] in heard, a.sounds[mark[0]:]
    assert a.slots[36] == (I["kShield"], 1, {}), "less than three points wear nothing"
    # Five points by Bob's doing: kept off, and the shield six nearer its end ("base 1 + factor 1 x damage").
    run_command(a, "damage Alice 5 minecraft:mob_attack by Bob")
    settle(a, b, ticks=24)
    assert a.health == 20.0 and a.slots[36] == (I["kShield"], 1, {"kDamage": 6}), (a.health, a.slots[36])
    # What comes from nowhere comes from behind.
    run_command(a, "damage Alice 1 minecraft:mob_attack")
    settle(a, b, ticks=24)
    assert a.health == 19.0
    # ...and so does Bob, when she turns her back on him.
    a.send("move_player_rot", struct.pack(">ffB", 90.0, 0.0, 1))
    settle(a, b, ticks=4)
    strike(srv, a, b, ida)
    assert a.health == 18.0, a.health
    # ---- an axe: the hit is kept off, the shield is down - and stays down for a hundred ticks
    a.send("move_player_rot", struct.pack(">ffB", -90.0, 0.0, 1))
    hold(b, 0)
    settle(a, b, ticks=40)
    mark = (len(a.sounds), len(a.cooldowns))
    strike(srv, a, b, ida)
    assert a.health == 18.0
    assert a.cooldowns[mark[1]:] == [("minecraft:shield", 100)], a.cooldowns[mark[1]:]
    assert S["kItemShieldBreak"] in [s[0] for s in a.sounds[mark[0]:]]
    assert b.entities[ida].data[USING] == (BYTE, 0), "LivingEntity.stopUsingItem"
    raise_it(-90.0)
    assert b.entities[ida].data[USING] == (BYTE, 0), "not while it is on its cooldown"
    settle(a, b, ticks=30)
    strike(srv, a, b, ida)
    assert a.health < 18.0, "nine points of an axe, with nothing before them"


@test(gamemode="survival", pvp="false")
def no_pvp(srv: Server):
    """The game rule pvp (the setting of that name): where it is off, a player's hit on a player is
    none (ServerPlayer.canHarmPlayer) - on a pig it is one."""
    a, b, ida, idb, pig = fight_start(srv)
    b.send("move_player_rot", struct.pack(">ffB", 90.0, 0.0, 1))
    settle(a, b, ticks=30)
    mark = len(a.sounds)
    strike(srv, a, b, ida)
    assert a.health == 20.0 and not a.damage_events
    assert [s[0] for s in a.sounds[mark:]] == [mc.SOUND["kEntityPlayerAttackNodamage"]], a.sounds[mark:]
    assert run_command(a, "damage Bob 1 minecraft:player_attack by @s")["said"] == [failure(tr("commands.damage.invulnerable"))]
    settle(a, b, ticks=30)
    strike(srv, a, b, pig)
    assert a.entities[pig].data[D_HEALTH][1] == 199.0


@test(gamemode="survival")
def a_hit_hurts(srv: Server):
    """/damage (DamageCommand), and what a hit is (LivingEntity.hurtServer): health off, told to
    whoever sees it (damage_event, the sound of its pain, its health) and to the one it hit
    (set_health, and no sound: its client makes its own); within ten ticks of a hit only what a
    harder one adds; a blow from somebody throws it back. Who is creative is hurt by what gets by
    that alone. What a vanilla server sends for every way of writing it is compared by
    tools/vanilla/command_probe.py (section damage)."""
    a, b, ida, idb = hurt_start(srv)
    alice, bob = player_name("Alice"), player_name("Bob")
    FLOAT = mc.SERIALIZER["kFloat"]
    T = mc.DAMAGE_TYPE
    assert (a.health, a.food, a.saturation) == (20.0, 20, 5.0), "a player is told its health with its first tick"

    def said(line: str, ticks: int = 3) -> dict:
        got = run_command(a, line, ticks)["said"]
        assert len(got) == 1, (line, got)
        return got[0]

    # ---- a hit, and who is told what
    assert said("damage Bob 4") == tr("commands.damage.success", 4.0, bob)
    settle(a, b)
    assert b.health == 16.0 and b.own_data[D_HEALTH] == (FLOAT, 16.0)
    assert a.entities[idb].data[D_HEALTH] == (FLOAT, 16.0)
    hit = (idb, T["minecraft:generic"], None, None, None)
    assert a.damage_events == [hit] and b.damage_events == [hit], (a.damage_events, b.damage_events)
    assert a.sounds == [(mc.SOUND["kEntityPlayerHurt"], 7, (SPAWN[0] + 2, SPAWN[1], SPAWN[2]), 1.0, 1.0)], a.sounds
    assert not b.sounds, "who is hurt does not hear it from the server"
    # Entity.markHurt: its velocity, as a server has it of one that stands, to both.
    rest = (0.0, -0.0784, 0.0)
    assert [round(v, 4) for v in b.own_velocity] == list(rest) and [round(v, 4) for v in a.entities[idb].velocity] == list(rest)
    # ---- the cooldown: twenty ticks, of which the first ten take only what is harder
    settle(a, b, ticks=24)
    a.send_together(*(("chat_command", mc.mc_str(f"damage Bob {amount}")) for amount in ("1", "2.5", "2")))
    settle(a, b)
    assert a.said(len(a.chat) - 3) == [tr("commands.damage.success", 1.0, bob), tr("commands.damage.success", 2.5, bob),
                                       failure(tr("commands.damage.invulnerable"))], a.chat[-3:]
    a.mark_chat_read()
    assert b.health == 13.5 and len(b.damage_events) == 2, "what a harder hit adds is taken without a word"
    # ---- by the kind of damage: what a player sounds like, and what throws nothing about
    settle(a, b, ticks=24)
    assert said("damage Bob 1 minecraft:drown") == tr("commands.damage.success", 1.0, bob)
    settle(a, b)
    assert a.sounds[-1][0] == mc.SOUND["kEntityPlayerHurtDrown"] and b.damage_events[-1][1] == T["minecraft:drown"]
    motions = [e for e in b.entity_log if e[0] == "set_entity_motion" and e[1] == idb]
    assert len(motions) == 2, "drowning is #no_impact: nobody is told a velocity"
    # ---- a blow from somebody: thrown back from where that stands, its view tilted that way
    settle(a, b, ticks=24)
    assert said("damage Bob 1 minecraft:mob_attack by @s") == tr("commands.damage.success", 1.0, bob)
    settle(a, b)
    assert b.damage_events[-1] == (idb, T["minecraft:mob_attack"], ida, ida, None)
    assert abs(b.hurt_from - 180.0) < 1e-3, b.hurt_from      # (Mth.atan2 is a table: nearly straight behind)
    assert [round(v, 4) for v in b.own_velocity] == [0.4, 0.3608, 0.0], b.own_velocity
    # ...and from a place
    settle(a, b, ticks=24)
    assert said(f"damage Bob 1 minecraft:explosion at {SPAWN[0]} {SPAWN[1]} {SPAWN[2] + 3}") == tr("commands.damage.success", 1.0, bob)
    settle(a, b)
    assert b.damage_events[-1] == (idb, T["minecraft:explosion"], None, None, (SPAWN[0], SPAWN[1], SPAWN[2] + 3))
    assert b.health == 10.5
    # ---- what is not a hit
    assert run_command(a, "damage Bob -1")["said"][0] == failure(tr("argument.float.low", 0.0, -1.0))
    assert run_command(a, "damage Bob 1 minecraft:nonsense")["said"][0] == failure(
        tr("argument.resource.not_found", "minecraft:nonsense", "minecraft:damage_type"))
    assert said("damage Nobody 1") == failure(tr("argument.entity.notfound.entity"))
    assert said("damage Bob 0") == failure(tr("commands.damage.invulnerable")), "a hit of nothing is none to a player"
    # ---- creative: invulnerable, but to what gets by that
    a.send("chat_command", mc.mc_str("gamemode creative"))
    assert [m[0] for m in mode_packets(a)] == ["abilities", "tab", "event", "abilities"]
    mode_packets(b)
    a.mark_chat_read()
    assert said("damage @s 5") == failure(tr("commands.damage.invulnerable"))
    assert said("damage @s 5 minecraft:out_of_world") == tr("commands.damage.success", 5.0, alice)
    settle(a, b)
    assert a.health == 15.0 and b.entities[ida].data[D_HEALTH] == (FLOAT, 15.0)
    # ---- the most it may have: one of its attributes now, and its health is held to it
    assert said("attribute Bob minecraft:max_health base set 6") == tr(
        "commands.attribute.base_value.set.success", tr("attribute.name.max_health"), bob, 6.0)
    settle(a, b)
    assert b.health == 6.0 and a.entities[idb].data[D_HEALTH] == (FLOAT, 6.0)


@test(gamemode="survival")
def a_player_dies_and_comes_back(srv: Server):
    """A player dies (ServerPlayer.die): its client is shown the death screen with what it died
    of, everybody reads that, what it carried lies where it fell, it is seen to fall over and -
    twenty ticks on - is out of the level, seeing nobody. It comes back when its client asks
    (PlayerList.respawn): a new level for the client, all its health, empty hands, where a
    newcomer stands. The packets a vanilla server sends, in their order, are compared by
    tools/vanilla/command_probe.py (section death)."""
    a, b, ida, idb = hurt_start(srv)
    bob = player_name("Bob")
    FLOAT = mc.SERIALIZER["kFloat"]
    srv.console("give Bob stone 3")
    settle(a, b)
    assert b.slots[36] == plain("kStone", 3)
    where = (SPAWN[0] + 2, SPAWN[1], SPAWN[2])

    died = tr("death.attack.genericKill", bob)
    got = run_command(a, "kill Bob")["said"]
    assert got == [died, tr("commands.kill.success.single", bob)], got
    settle(a, b)
    assert b.recv_pending_chat() == [died]
    assert b.death_message == died and b.health == 0.0
    assert a.entities[idb].data[D_HEALTH] == (FLOAT, 0.0)
    assert ("entity_event", idb, 3) in a.entity_log and ("entity_event", idb, 3) in b.entity_log
    assert a.sounds[-1][0] == mc.SOUND["kEntityPlayerDeath"]
    stones = [e for e in of_type(a, "kItem").values() if e.data[D_ITEM] == (STACK, plain("kStone", 3))]
    assert len(stones) == 1, "what it carried lies there"
    # Dead: nothing it sends moves it, nothing hurts it, and it is killed no more - though the command says so.
    b.send("move_player_pos", struct.pack(">dddB", where[0] + 1, where[1], where[2], 1))
    settle(a, b, ticks=24)
    assert ("entity_event", idb, 60) in a.entity_log and idb not in a.entities, "twenty ticks, a puff, gone"
    assert not b.entities, ("who is out of the level is shown nothing of it", {i: e.type for i, e in b.entities.items()}, [e for e in b.entity_log if e[0] in ("add_entity", "remove_entities", "entity_event")])
    assert run_command(a, "damage Bob 1")["said"] == [failure(tr("commands.damage.invulnerable"))]
    assert run_command(a, "kill Bob")["said"] == [tr("commands.kill.success.single", bob)]
    got = run_command(a, "data get entity Bob Pos[0]")["said"]
    assert got[0]["with"][-1]["extra"][0]["text"] == f"{where[0]}", got
    assert not b.recv_pending_chat()

    # ---- back
    back = come_back(b)
    assert back["order"] == ["player_abilities", "player_position", "set_default_spawn_position", "set_default_spawn_position",
                             "game_event"], back["order"]
    info = b.respawns[-1]
    assert (info["dimension"], info["game_mode"], info["previous_game_mode"], info["flat"], info["kept"]) == (
        "minecraft:overworld", 0, -1, True, 0), info
    assert info["died_at"] == ("minecraft:overworld", (int(where[0] // 1), int(where[1]), int(where[2] // 1))), info["died_at"]
    assert back["teleport"]["pos"] == SPAWN and back["teleport"]["id"] == 2, back["teleport"]
    settle(a, b, ticks=6)
    assert b.health == 20.0 and b.own_data[D_HEALTH] == (FLOAT, 20.0)
    assert b.death_message is None
    assert server_menu(b) == [None] * 46, "it comes back with empty hands"
    assert b.permission_level == 0 and b.commands is not None
    # Alice is shown him again, where he stands now; and he her.
    assert a.entities[idb].pos == SPAWN and a.entities[idb].data[D_HEALTH] == (FLOAT, 20.0)
    assert ida in b.entities
    # Until its client says its level is there, nothing hurts it (ServerPlayer.isInvulnerableTo).
    assert run_command(a, "damage Bob 1")["said"] == [failure(tr("commands.damage.invulnerable"))]
    b.send("player_loaded")
    settle(a, b)
    assert run_command(a, "damage Bob 1")["said"] == [tr("commands.damage.success", 1.0, bob)]
    settle(a, b)
    assert b.health == 19.0

    # ---- what it died of is what everybody reads: a blow from Alice, and - a moment after one -
    # anything else, which is put down to her too.
    alice = player_name("Alice")
    got = run_command(a, "damage Bob 100 minecraft:player_attack by @s")["said"]
    assert got == [tr("death.attack.player", bob, alice), tr("commands.damage.success", 100.0, bob)], got
    settle(a, b, ticks=24)
    come_back(b)
    b.send("player_loaded")
    settle(a, b)
    a.send_together(("chat_command", mc.mc_str("damage Bob 1 minecraft:player_attack by @s")),
                    ("chat_command", mc.mc_str("damage Bob 100 minecraft:lava")))
    settle(a, b)
    assert tr("death.attack.lava.player", bob, alice) in a.said(len(a.chat) - 3), a.chat[-3:]
    a.mark_chat_read()
    b.mark_chat_read()
    # Dead is how it leaves, and how it is back: the death screen again, and the button works.
    b.close()
    a.expect("player_info_remove")
    b = srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    settle(a, b)
    assert b.health == 0.0
    come_back(b)
    settle(a, b)
    assert b.health == 20.0


@test()
def a_mob_dies(srv: Server):
    """What lives and is no player dies as LivingEntity.die has it: seen to fall over (entity
    event 3, the pose), dying for twenty ticks of the game - not to be found by a selector, hurt
    by nothing - then a puff (event 60) and gone. An invulnerable one is hurt by what gets by
    that; an item has five points of health; an armor stand is not hurt by nobody."""
    a = wet_start(srv)
    FLOAT, POSE_T = mc.SERIALIZER["kFloat"], mc.SERIALIZER["kPose"]

    def said(line: str, ticks: int = 3) -> dict:
        got = run_command(a, line, ticks)["said"]
        assert len(got) == 1, (line, got)
        return got[0]

    def pig(tag: str) -> tuple:
        before = set(of_type(a, "kPig"))
        said(f"summon pig ~ ~ ~3 {{Tags:[\"{tag}\"],{NO_SPEED}}}")
        settle(a)
        (eid,) = set(of_type(a, "kPig")) - before
        return eid, entity_name(a.entities[eid], "entity.minecraft.pig", "minecraft:pig")

    eid, name = pig("p")
    hog = "@e[tag=p,limit=1]"
    assert said(f"damage {hog} 3") == tr("commands.damage.success", 3.0, name)
    settle(a)
    assert a.entities[eid].data[D_HEALTH] == (FLOAT, 7.0)
    sound, source, at, volume, pitch = a.sounds[-1]
    assert (sound, source, at, volume) == (mc.SOUND["kEntityPigHurt"], 6, (SPAWN[0], SPAWN[1], SPAWN[2] + 3), 1.0) and 0.8 <= pitch <= 1.2
    assert a.damage_events[-1] == (eid, mc.DAMAGE_TYPE["minecraft:generic"], None, None, None)
    # The game stands: so does its cooldown. A harder hit adds, a weaker one is none.
    assert said(f"damage {hog} 5") == tr("commands.damage.success", 5.0, name)
    assert said(f"damage {hog} 4") == failure(tr("commands.damage.invulnerable"))
    settle(a)
    assert a.entities[eid].data[D_HEALTH] == (FLOAT, 5.0) and len(a.damage_events) == 1
    step_game(a, 2)
    assert said(f"data get entity {hog} HurtTime")["with"][-1]["extra"][0]["text"] == "8"
    # ---- it dies
    step_game(a, 20)
    assert said(f"kill {hog}") == tr("commands.kill.success.single", name)
    settle(a)
    assert a.sounds[-1][0] == mc.SOUND["kEntityPigDeath"]
    assert ("entity_event", eid, 3) in a.entity_log
    assert a.entities[eid].data[D_HEALTH] == (FLOAT, 0.0) and a.entities[eid].data[D_POSE] == (POSE_T, mc.POSE["kDying"])
    assert said(f"kill {hog}") == failure(tr("argument.entity.notfound.entity")), "the dying are nobody's to find"
    step_game(a, 19)
    assert eid in a.entities
    step_game(a, 1)
    assert eid not in a.entities and ("entity_event", eid, 60) in a.entity_log
    # ---- invulnerable, but to what gets by that
    eid, name = pig("i")
    said('data get entity @e[tag=i,limit=1] Health')
    run_command(a, "kill @e[tag=i]")
    step_game(a, 21)
    assert eid not in a.entities
    said('summon pig ~ ~ ~3 {Invulnerable:1b,Tags:["v"],' + NO_SPEED + '}')
    assert said("damage @e[tag=v,limit=1] 1") == failure(tr("commands.damage.invulnerable"))
    assert said("damage @e[tag=v,limit=1] 1 minecraft:out_of_world")["translate"] == "commands.damage.success"
    # ---- what does not live
    said('summon item ~ ~ ~4 {Tags:["s"],PickupDelay:32767,Item:{id:"minecraft:stone",count:1}}')
    assert said("damage @e[tag=s,limit=1] 2")["translate"] == "commands.damage.success"
    assert said("data get entity @e[tag=s,limit=1] Health")["with"][-1]["extra"][0]["text"] == "3"
    assert said("damage @e[tag=s,limit=1] 4")["translate"] == "commands.damage.success"
    assert said("data get entity @e[tag=s,limit=1] Health") == failure(tr("argument.entity.notfound.entity"))
    said('summon armor_stand ~ ~ ~4 {Tags:["s"]}')
    assert said("damage @e[tag=s,limit=1] 1") == failure(tr("commands.damage.invulnerable"))
    assert said("kill @e[tag=s]")["translate"] == "commands.kill.success.single"


@test()
def the_world_hurts(srv: Server):
    """What a tick takes of a mob (Game::tick_health, in the order of LivingEntity's tick): a fall
    by the blocks past three - with the thud of its kind - and all of it from high enough; lava
    and the fire it lights; the breath it holds under water; a wall around its head; a floor of
    magma; the void. Counted in ticks of the game, which the scenario steps.
    The same ticks on a vanilla server are tests/unit/data/physics_hurt.bin, which the unit test
    replays health and all (tools/vanilla/physics_probe.py)."""
    a = wet_start(srv)
    T = mc.DAMAGE_TYPE

    def said(line: str, ticks: int = 3) -> dict:
        got = run_command(a, line, ticks)["said"]
        assert len(got) == 1, (line, got)
        return got[0]

    def health(tag: str):
        got = said(f"data get entity @e[tag={tag},limit=1] Health")
        return None if got == failure(tr("argument.entity.notfound.entity")) else float(got["with"][-1]["extra"][0]["text"])

    def pig(tag: str, x: int, y: float, more: str = "") -> int:
        before = set(of_type(a, "kPig"))
        assert said(f'summon pig {x}.5 {y} 20.5 {{Tags:["{tag}"],{NO_SPEED}{more}}}')["translate"] == "commands.summon.success"
        settle(a)
        (eid,) = set(of_type(a, "kPig")) - before
        return eid

    # ---- a fall: ten blocks are seven points and a big thud; thirteen are all it has
    eid = pig("ten", 12, -50.0)
    step_game(a, 25)
    assert health("ten") == 3.0
    assert a.damage_events[-1] == (eid, T["minecraft:fall"], None, None, None)
    # ...the thud of what fell, the block it fell on as that sounds (playBlockFallSound: half as loud, lower), its pain
    assert a.sounds[-3][0] == mc.SOUND["kEntityGenericBigFall"] and a.sounds[-1][0] == mc.SOUND["kEntityPigHurt"], a.sounds[-3:]
    assert a.sounds[-2][3:] == (0.5, 0.75) and a.sounds[-2][0] not in (a.sounds[-3][0], a.sounds[-1][0]), a.sounds[-2]
    eid = pig("four", 14, -56.0)
    step_game(a, 15)
    assert health("four") == 9.0 and a.sounds[-3][0] == mc.SOUND["kEntityGenericSmallFall"]
    eid = pig("far", 16, -47.0)
    step_game(a, 25)
    assert health("far") is None and ("entity_event", eid, 3) in a.entity_log and a.sounds[-1][0] == mc.SOUND["kEntityPigDeath"]
    # ...and hay takes four fifths of it
    run_command(a, "setblock 18 -61 20 hay_block")
    pig("hay", 18, -47.0)
    step_game(a, 25)
    assert health("hay") == 8.0
    step_game(a, 20)        # (the dead one is gone)

    # ---- lava: four points, a fire, and the fire's own point every second when the lava is gone
    run_command(a, "fill 21 -60 19 23 -60 21 stone")
    run_command(a, "setblock 22 -60 20 lava")
    eid = pig("lava", 22, -59.5)
    step_game(a, 2)
    assert health("lava") == 6.0 and a.damage_events[-1][:2] == (eid, T["minecraft:lava"])
    assert a.entities[eid].data[D_FLAGS][1] & 0x01, "it burns, and is seen to"
    run_command(a, "setblock 22 -60 20 air")
    step_game(a, 30)
    assert health("lava") == 5.0 and a.damage_events[-1][:2] == (eid, T["minecraft:on_fire"])
    run_command(a, "kill @e[tag=lava]")

    # ---- its breath: with five ticks of air, hurt twenty ticks after the last is gone - and again twenty on
    # (A pig keeps itself up in water - FloatGoal - so the water has a lid: it rises, and its eyes stay under.)
    run_command(a, "fill 25 -60 19 27 -58 21 stone")
    run_command(a, "fill 26 -60 20 26 -59 20 water")
    eid = pig("wet", 26, -60.0, ",Air:5")
    step_game(a, 24)
    assert health("wet") == 10.0
    step_game(a, 1)
    assert health("wet") == 8.0 and a.damage_events[-1][:2] == (eid, T["minecraft:drown"]) and ("entity_event", eid, 67) in a.entity_log
    step_game(a, 20)
    assert health("wet") == 6.0
    run_command(a, "fill 26 -60 20 26 -59 20 air")      # out of it, four points of air a tick come back
    step_game(a, 3)
    assert said("data get entity @e[tag=wet,limit=1] Air")["with"][-1]["extra"][0]["text"] == "12"
    run_command(a, "kill @e[tag=wet]")

    # ---- a wall around its head, a floor that burns: a point whenever a hit counts
    # (NoAI: a pig that thinks, and begins a stroll with a block where it stands, jumps out of it - MoveControl.)
    eid = pig("wall", 29, -60.0, ",NoAI:1b")
    step_game(a, 2)
    run_command(a, "setblock 29 -60 20 stone")
    step_game(a, 11)
    assert health("wall") == 8.0 and a.damage_events[-1][:2] == (eid, T["minecraft:in_wall"])
    run_command(a, "kill @e[tag=wall]")
    run_command(a, "setblock 31 -61 20 magma_block")
    eid = pig("hot", 31, -60.0)
    step_game(a, 12)
    assert health("hot") == 8.0 and a.damage_events[-1][:2] == (eid, T["minecraft:hot_floor"])
    run_command(a, "kill @e[tag=hot]")
    # (A cactus and a berry bush are the generator's to put there - no command sets one: the recording has them.)

    # ---- below the world: four points whenever a hit counts, until nothing is left
    eid = pig("void", 36, -131.0)
    step_game(a, 1)
    assert health("void") == 6.0 and a.damage_events[-1][:2] == (eid, T["minecraft:out_of_world"])
    step_game(a, 20)
    assert health("void") is None


@test(gamemode="survival", natural_health_regeneration="true")
def a_player_hungers(srv: Server):
    """FoodData (Game::tick_food): what a player does costs it exhaustion - a sprint a tenth of a
    point a block, a jump, a hit - four of which take a point of saturation and then of food; one
    that is full heals of its saturation, one with nothing starves down to what the difficulty
    leaves, and a peaceful world feeds and heals by the clock. Its client is told its food when
    that changes, and when its saturation is gone - not how much there is. A player's ticks are its
    server's loops: nothing here is counted in ticks. Compared with a vanilla server by
    tools/vanilla/command_probe.py (sections food and difficulty)."""
    a, b, ida, idb = hurt_start(srv)
    bob = player_name("Bob")
    bx, by, bz = SPAWN[0] + 2, SPAWN[1], SPAWN[2]

    def at(dx: float, dy: float = 0.0, on_ground: bool = True) -> None:
        b.send("move_player_pos", struct.pack(">dddB", bx + dx, by + dy, bz, 1 if on_ground else 0))
        settle(a, b, ticks=1)

    def until(what, ticks: int = 600, moving: bool = False) -> None:
        for i in range(ticks):
            if what():
                return
            if moving:
                at(9.0 if i % 2 == 0 else 0.0)
            else:
                settle(a, b, ticks=1)
        raise AssertionError(f"it never came: health {b.health}, food {b.food}, saturation {b.saturation}")

    def kept(key: str):
        shown = said_one(a, f"data get entity Bob {key}")["with"][1]["extra"][0]["text"]    # a number, as a tag is shown
        return float(shown) if "." in shown else int(shown)

    def sprint(on: bool) -> None:
        b.send("player_command", varint(idb) + varint(1 if on else 2) + varint(0))
        settle(a, b)

    assert (b.health, b.food, b.saturation) == (20.0, 20, 5.0)
    first = (kept("foodLevel"), kept("foodSaturationLevel"), kept("foodExhaustionLevel"), kept("foodTickTimer"))
    assert first == (20, 5.0, 0.0, 0), first
    # ---- what a way costs: walking nothing, a sprint a tenth of a point a block, a jump a twentieth
    at(9.0), at(0.0)
    assert kept("foodExhaustionLevel") == 0.0
    sprint(True)
    at(9.0), at(0.0)
    assert abs(kept("foodExhaustionLevel") - 1.8) < 1e-5
    at(0.0, 1.0, False), at(0.0)
    assert abs(kept("foodExhaustionLevel") - 2.0) < 1e-5, "a jump while sprinting: a fifth"
    sprint(False)
    at(0.0, 1.0, False), at(0.0, 2.0, False), at(0.0)                # (three blocks down: no fall to speak of)
    assert abs(kept("foodExhaustionLevel") - 2.05) < 1e-5, "one jump: who goes up in the air does not jump again"
    # ---- a hit costs what its kind says
    rule = "natural_health_regeneration"
    assert said_one(a, f"gamerule minecraft:{rule} false") == tr("commands.gamerule.set", rule, "false")
    said_one(a, "damage Bob 3 minecraft:lava")
    cost = kept("foodExhaustionLevel")
    assert abs(cost - 2.15) < 1e-5, cost
    settle(a, b, ticks=100)
    assert b.health == 17.0, "nothing heals where the rule says no"
    # ---- full, and with saturation: healed every tenth tick, for what that costs - then, fed as it
    # is, every eightieth
    said_one(a, f"gamerule minecraft:{rule} true")
    told = len(b.health_log)
    until(lambda: b.health == 20.0)
    healed = [round(h, 3) for h, _food, _sat in b.health_log[told:]]
    assert healed[:3] == [17.833, 18.5, 19.0] and b.food == 20 and b.saturation == 0.0, b.health_log[told:]
    # ---- on and on: the saturation goes - the client is told when none is left - and then the food
    sprint(True)
    told = len(b.health_log)
    until(lambda: b.food == 17, moving=True)
    seen = b.health_log[told:]
    assert seen[-1] == (20.0, 17, 0.0), seen
    assert any(food == 20 and sat == 0.0 for _h, food, sat in b.health_log), "told when its saturation was gone"
    assert all(sat == 0.0 for _h, food, sat in b.health_log if food < 20), "the food goes when the saturation has gone"
    # Seventeen is too little to heal by.
    said_one(a, "damage Bob 15.5")
    settle(a, b, ticks=120)
    assert b.health == 4.5
    # ---- nothing left: it starves, a point every eighty ticks - on normal down to half a heart
    until(lambda: b.food == 0, ticks=2000, moving=True)
    sprint(False)
    until(lambda: b.health == 0.5, ticks=1000)
    assert b.damage_events[-1][:2] == (idb, mc.DAMAGE_TYPE["minecraft:starve"])
    settle(a, b, ticks=200)
    assert b.health == 0.5, "no further on normal"
    # ---- the difficulty: everyone is told, hard starves to death
    assert said_one(a, "difficulty") == tr("commands.difficulty.query", tr("options.difficulty.normal"))
    assert said_one(a, "difficulty normal") == failure(tr("commands.difficulty.failure", tr("options.difficulty.normal")))
    assert said_one(a, "difficulty hard") == tr("commands.difficulty.success", tr("options.difficulty.hard"))
    settle(a, b)
    assert a.difficulty == b.difficulty == (3, False), (a.difficulty, b.difficulty)
    until(lambda: b.health == 0.0, ticks=400)
    assert any("death.attack.starve" in mc.snbt(m) for m in a.said(0)), a.chat
    settle(a, b, ticks=30)
    come_back(b)
    b.send("player_loaded")
    settle(a, b)
    assert (b.health, b.food, b.saturation) == (20.0, 20, 5.0), "who comes back is full"
    assert b.difficulty == (3, False), "told again as it comes back"
    # ---- a peaceful world heals and feeds by the clock, if health comes back by itself at all
    assert said_one(a, f"gamerule minecraft:{rule}") == tr("commands.gamerule.query", rule, "true")
    assert said_one(a, f"gamerule minecraft:{rule} false") == tr("commands.gamerule.set", rule, "false")
    assert said_one(a, f"gamerule minecraft:{rule} false") == failure(tr("commands.gamerule.not_set", rule, "false"))
    said_one(a, "damage Bob 6")
    said_one(a, "difficulty peaceful")
    settle(a, b, ticks=120)
    assert b.health == 14.0, "nothing heals where the rule says no"
    said_one(a, f"gamerule minecraft:{rule} true")
    until(lambda: b.health == 20.0)
    assert b.food == 20


@test(gamemode="survival")
def what_is_eaten_and_drunk_gives_effects(srv: Server):
    """The effects an item gives who consumes it (server/eating.cpp, Consumable.onConsume): a golden
    apple's own, a potion's by what the stack holds - the potion of the registry, then its custom
    effects, an instant one at once - a stew's, an ominous bottle's; honey takes poison off and milk
    everything. A totem in a hand keeps its holder from dying, and gives what it gives; bane of
    arthropods slows a spider. Compared with a vanilla server by tools/vanilla/swing_probe.py
    (sections eat and hit)."""
    E = mc.EFFECT
    a, b, ida, idb = hurt_start(srv)
    a.ignore = b.ignore = {"block_changed_ack", "block_update", "section_blocks_update", "light_update"}
    HOTBAR = 36
    seq = [100]

    def consume(slot: int, ticks: int = 60) -> list:
        """Bob uses what is in that hotbar slot until it is used up: the effect packets it brought."""
        settle(a, b, ticks=2)
        mark, done = len(b.effect_log), sum(1 for e in b.entity_log if e == ("entity_event", idb, 9))
        b.send("set_carried_item", struct.pack(">h", slot))
        seq[0] += 1
        use(b, seq[0], 0.0, 0.0, 0)
        for _ in range(ticks):
            if sum(1 for e in b.entity_log if e == ("entity_event", idb, 9)) > done:
                break
            settle(a, b, ticks=1)
        else:
            raise AssertionError("it was never used up")
        settle(a, b, ticks=2)
        return [(what, *rest[1:]) for what, *rest in b.effect_log[mark:]]

    for line in ("give Bob golden_apple", "give Bob potion[potion_contents={potion:\"minecraft:swiftness\",custom_effects:["
                 "{id:\"minecraft:jump_boost\",amplifier:1b,duration:200}]}]",
                 "give Bob potion[potion_contents={potion:\"minecraft:strong_harming\"}]",
                 "give Bob suspicious_stew[suspicious_stew_effects=[{id:\"minecraft:night_vision\",duration:100}]]",
                 "give Bob ominous_bottle[ominous_bottle_amplifier=2]", "give Bob honey_bottle", "give Bob milk_bucket",
                 "give Bob totem_of_undying"):
        said_one(a, line)
    settle(a, b)
    # A golden apple: regeneration II for five seconds, absorption for two minutes - and four hits in store.
    assert consume(0) == [("update", E["kRegeneration"], 1, 100, 14), ("update", E["kAbsorption"], 0, 2400, 14)]
    assert b.own_data[mc.DATA["kPlayerAbsorption"]] == (mc.SERIALIZER["kFloat"], 4.0)
    # A potion: what its potion gives, then what was put into it - and the bottle is left.
    assert consume(1) == [("update", E["kSpeed"], 0, 3600, 14), ("update", E["kJumpBoost"], 1, 200, 14)]
    assert b.slots[HOTBAR + 1] == plain("kGlassBottle")
    # An instant effect is no effect its drinker has: it is done. Twelve points, of which the apple's four are taken first.
    # (The apple's regeneration runs out somewhere along the way: five seconds of Bob's own ticks.)
    harmed = consume(2)
    # (...and gives a point back now and then, while it lasts.)
    assert ("remove", E["kAbsorption"]) in harmed and 12.0 <= b.health <= 15.0, (harmed, b.health)   # (the hits in store are spent: the effect is over)
    assert all(what == "remove" for what, *_ in harmed), harmed
    assert b.own_data[mc.DATA["kPlayerAbsorption"]] == (mc.SERIALIZER["kFloat"], 0.0)
    # A stew gives what the stack says; an ominous bottle a bad omen of its strength, with no particles.
    assert ("update", E["kNightVision"], 0, 100, 14) in consume(3)
    assert ("update", E["kBadOmen"], 2, 120000, 4 | 8) in consume(4)
    # Honey takes poison off - and nothing else; milk takes the rest.
    said_one(a, "effect give Bob minecraft:poison 30 9")       # (so strong that it never bites: an interval of none, at one point of health... )
    said_one(a, "effect clear Bob minecraft:poison")
    said_one(a, "effect give Bob minecraft:mining_fatigue 30")
    honeyed = consume(5)
    assert not any(what == "update" for what, *_ in honeyed), honeyed  # nothing of poison to take, and nothing given
    said_one(a, "effect give Bob minecraft:instant_health 1 5")
    settle(a, b, ticks=3)
    had = set(b.effects[idb]) - {E["kInstantHealth"]}
    assert {E["kSpeed"], E["kBadOmen"], E["kMiningFatigue"]} <= had, had
    gone = consume(6)
    assert all(what == "remove" for what, *_ in gone) and {e for _, e in gone} >= {E["kSpeed"], E["kBadOmen"], E["kMiningFatigue"]}, gone
    assert b.effects[idb] == {}, b.effects[idb]
    assert b.slots[HOTBAR + 6] == plain("kBucket")
    # A totem in the hand: a hit that would be the end leaves a point of health, takes the totem, and
    # gives regeneration, absorption and fire resistance; everyone is shown it (entity event 35).
    b.send("set_carried_item", struct.pack(">h", 7))
    settle(a, b, ticks=2)
    mark, shown = len(b.effect_log), len(a.entity_log)
    said_one(a, "damage Bob 1000")
    settle(a, b, ticks=3)
    assert 1.0 <= b.health <= 3.0 and b.respawns == [] and b.death_message is None, b.health   # (one point - and the regeneration it gives)
    assert [(what, *rest[1:]) for what, *rest in b.effect_log[mark:]] == [
        ("update", E["kRegeneration"], 1, 900, 14), ("update", E["kAbsorption"], 1, 100, 14), ("update", E["kFireResistance"], 0, 800, 14)]
    assert ("entity_event", idb, 35) in a.entity_log[shown:] and ("entity_event", idb, 35) in b.entity_log
    assert server_menu(b)[HOTBAR + 7] is None
    assert b.own_data[mc.DATA["kPlayerAbsorption"]] == (mc.SERIALIZER["kFloat"], 8.0)
    # ...and none keeps off what gets by everything.
    said_one(a, "give Bob totem_of_undying")
    settle(a, b, ticks=2)
    assert run_command(a, "kill Bob")["said"][0].get("translate") == "death.attack.genericKill"
    until(a, lambda _: b.death_message is not None, others=(b,))

    # Bane of arthropods: a spider it hits is slowed - slowness IV, for a time that is drawn - which
    # whoever sees the spider sees by its colour. A pig is not.
    said_one(a, "give @s iron_sword[enchantments={bane_of_arthropods:3}]")
    srv.console("summon spider 9.5 -60 8.5 {NoAI:1b}")
    srv.console("summon pig 9.5 -60 10.5 {NoAI:1b}")
    srv.console("gamemode survival Alice")
    settle(a, b, ticks=8)
    (spider,), (pig,) = of_type(a, "kSpider"), of_type(a, "kPig")
    a.send("move_player_pos", struct.pack(">dddB", 8.5, -60.0, 9.5, 1))
    settle(a, b, ticks=30)
    slowness = (E["kColouredParticle"], 0xFF8BAFE0)
    a.send("attack", varint(spider))
    a.send("punch")
    settle(a, b, ticks=6)
    assert a.entities[spider].data[mc.DATA["kEffectParticles"]][1] == [slowness], a.entities[spider].data
    got = said_one(a, 'data get entity @e[type=spider,limit=1] active_effects[{id:"minecraft:slowness"}].amplifier', ticks=3)
    assert got.get("translate") == "commands.data.entity.query" and "3" in mc.snbt(got["with"][1]), got
    settle(a, b, ticks=25)
    a.send("attack", varint(pig))
    a.send("punch")
    settle(a, b, ticks=6)
    assert mc.DATA["kEffectParticles"] not in a.entities[pig].data
    # ...for between a second and a half and two and a half: over by now.
    settle(a, b, ticks=30)
    assert a.entities[spider].data[mc.DATA["kEffectParticles"]][1] == []


@test()
def effects_of_the_dead_and_the_hurt(srv: Server):
    """What an effect does when its holder is hurt, and when its death is over (MobEffect.onMobHurt,
    onMobRemoved): what is infested lets a silverfish or two out one hit in ten; what weaves leaves
    two or three cobwebs about; what is wind charged a burst of wind that throws and breaks
    nothing; and what oozes nothing here - a slime has no size. Each is a draw of the server's:
    counted and bounded here, not compared with a vanilla server's."""
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a, ticks=6)
    make_op(srv, a, "Alice")
    COBWEB = mc.BLOCK["kCobweb"]

    def dies(effect: str, at: str) -> dict:
        """A pig with that effect, killed: what its death brought, once it is over."""
        assert said_one(a, f'summon pig {at} {{NoAI:1b,Tags:["doomed"]}}').get("translate") == "commands.summon.success"
        assert said_one(a, f"effect give @e[tag=doomed] minecraft:{effect} 60").get("translate") == "commands.effect.give.success.single"
        mark = len(a.level_events), len(a.explosions)
        got = run_command(a, "kill @e[tag=doomed]", ticks=30)
        return {"blocks": got["blocks"], "events": a.level_events[mark[0]:], "explosions": a.explosions[mark[1]:]}

    # Weaving: cobwebs where there is room for one and something to stand it on - within a block of
    # where it died - each with its level event. (Fifteen places are drawn: now and then none will do.)
    for attempt in range(4):
        left = dies("weaving", "9.5 -60 9.5")
        webs = {pos: state for pos, state in left["blocks"].items() if state == COBWEB}
        if webs:
            break
    assert 1 <= len(webs) <= 3, left
    assert all(8 <= x <= 10 and y == -60 and 8 <= z <= 10 for x, y, z in webs), webs
    assert sorted(pos for kind, pos, *_ in left["events"] if kind == 3018) == sorted(webs), left["events"]
    # Wind charged: one burst, from its middle, between three and five blocks wide, that breaks nothing.
    left = dies("wind_charged", "13.5 -60 9.5")
    (burst,) = left["explosions"]
    assert burst["sound"] == mc.SOUND["kEntityBreezeWindBurst"] and 3.0 <= burst["radius"] <= 5.0, burst
    middle = -60.0 + struct.unpack(">f", struct.pack(">f", 0.45))[0]      # "(double) (mob.getBbHeight() / 2.0f)"
    assert burst["center"] == (13.5, middle, 9.5) and burst["block_particles"] == [], burst
    assert not left["blocks"]
    # Oozing: nothing comes of it.
    left = dies("oozing", "9.5 -60 13.5")
    settle(a, ticks=4)
    assert not of_type(a, "kSlime") and not left["blocks"] and not left["explosions"]
    # Infested: a hit in ten lets silverfish out - one or two, where it stands.
    said_one(a, 'summon pig 13.5 -60 13.5 {NoAI:1b,Tags:["host"],Health:400f,attributes:[{id:"minecraft:max_health",base:400d}]}')
    said_one(a, "effect give @e[tag=host] minecraft:infested infinite")
    hits = 0
    while not of_type(a, "kSilverfish"):
        hits += 1
        assert hits < 150, "a hundred and fifty hits, and no silverfish"
        run_command(a, "damage @e[tag=host,limit=1] 1", ticks=12)
    assert 1 <= len(of_type(a, "kSilverfish")) <= 2
    fish = next(iter(of_type(a, "kSilverfish").values()))
    assert abs(fish.pos[0] - 13.5) < 3 and abs(fish.pos[2] - 13.5) < 3, fish.pos
    assert any(snd[0] == mc.SOUND["kEntitySilverfishHurt"] for snd in a.sounds)


@test(gamemode="survival")
def a_player_eats(srv: Server):
    """An item with a `consumable` component is used over time (server/eating.cpp: LivingEntity's
    "using item", Consumable, FoodProperties): begun by use_item if its holder may eat it, shown
    to the others - the hand state, the munching - and after its thirty-two ticks eaten: entity
    event 9 to the eater, the last bite and the burp to everyone, the food to its FoodData, one off
    the stack - unless it is a creative player's - and what is left of it (a bowl) in its place.
    Another slot, the Q key, the F key and letting go end it; chorus fruit takes its eater elsewhere
    and may not be eaten again at once. Compared with a vanilla server by tools/vanilla/swing_probe.py
    (section eat)."""
    a, b, ida, idb = hurt_start(srv)
    a.ignore = b.ignore = {"block_changed_ack", "block_update", "section_blocks_update", "light_update"}
    bx, by, bz = SPAWN[0] + 2, SPAWN[1], SPAWN[2]
    D_USING = mc.DATA["kLivingEntityFlags"]
    EAT, BURP = mc.SOUND["kEntityGenericEat"], mc.SOUND["kEntityPlayerBurp"]
    HOTBAR = 36
    seq = [100]

    def eat(hand: int = 0) -> None:
        seq[0] += 1
        use(b, seq[0], 0.0, 0.0, hand)

    def finished() -> int:
        return sum(1 for e in b.entity_log if e == ("entity_event", idb, 9))

    def until(what, ticks: int = 400) -> int:
        for i in range(ticks):
            if what():
                return i
            settle(a, b, ticks=1)
        raise AssertionError(f"it never came: food {b.food}, saturation {b.saturation}")

    def using():
        return a.entities[idb].data.get(D_USING, (BYTE, 0))[1]

    for line in ("give Bob apple 3", "give Bob suspicious_stew", "give Bob golden_apple 2", "give Bob chorus_fruit 2"):
        said_one(a, line)
    settle(a, b)
    assert [b.slots[HOTBAR + i] for i in range(4)] == [plain("kApple", 3), plain("kSuspiciousStew"), plain("kGoldenApple", 2),
                                                       plain("kChorusFruit", 2)]
    # ---- who is full eats no apple
    eat()
    settle(a, b, ticks=50)
    assert finished() == 0 and using() == 0 and server_menu(b)[HOTBAR] == plain("kApple", 3)
    # ---- hungry: thirty-two ticks, seen and heard by the other
    b.send("player_command", varint(idb) + varint(1) + varint(0))
    for i in range(400):
        if b.food is not None and b.food < 20:
            break
        b.send("move_player_pos", struct.pack(">dddB", bx + (9.0 if i % 2 == 0 else 0.0), by, bz, 1))
        settle(a, b, ticks=1)
    b.send("player_command", varint(idb) + varint(2) + varint(0))
    b.send("move_player_pos", struct.pack(">dddB", bx, by, bz, 1))
    settle(a, b)
    assert (b.food, b.saturation) == (19, 0.0)
    heard_a, heard_b, shown = len(a.sounds), len(b.sounds), len(a.entity_log)
    eat()
    settle(a, b, ticks=3)
    assert using() == 1, "LivingEntity's flags: using an item, with the main hand"
    assert ("set_equipment", {0: plain("kApple", 3)}) in log_of(a, idb, shown), log_of(a, idb, shown)
    took = 3 + until(lambda: finished() == 1, ticks=60)
    assert 30 <= took <= 36, took
    settle(a, b)
    assert (b.food, b.saturation) == (20, 2.4000000953674316), (b.food, b.saturation)
    assert b.slots[HOTBAR] == plain("kApple", 2) and using() == 0
    # The others hear it munch - seven times: six on the way and the last bite - and everyone the bite
    # that FoodProperties plays, and the burp; the eater hears those two alone from the server.
    munching = [x for x in a.sounds[heard_a:] if x[0] == EAT]
    assert len(munching) == 8 and [x[1] for x in munching].count(7) == 7 and munching[-1][1] == 6, munching
    assert [x[0] for x in a.sounds[heard_a:]][-1] == BURP
    assert [(x[0], x[1]) for x in b.sounds[heard_b:]] == [(EAT, 6), (BURP, 7)], b.sounds[heard_b:]
    assert ("entity_event", 9) not in log_of(a, idb), "entity event 9 is the eater's own"
    # ---- what can always be eaten is; and what is left of a stew is a bowl, where the stew was
    b.send("set_carried_item", struct.pack(">h", 1))
    eat()
    until(lambda: finished() == 2, ticks=60)
    settle(a, b)
    assert b.slots[HOTBAR + 1] == plain("kBowl"), b.slots[HOTBAR + 1]
    # (Its client is told nothing: the food is what it was, and there was saturation before.)
    assert said_one(a, "data get entity Bob foodSaturationLevel")["with"][1]["extra"][0]["text"] == "9.6"
    # ---- another slot ends it, and so do the Q key, the F key and letting go
    b.send("set_carried_item", struct.pack(">h", 2))
    eat()
    settle(a, b, ticks=10)
    assert using() == 1
    b.send("set_carried_item", struct.pack(">h", 0))
    settle(a, b, ticks=40)
    assert using() == 0 and finished() == 2 and server_menu(b)[HOTBAR + 2] == plain("kGoldenApple", 2)
    b.send("set_carried_item", struct.pack(">h", 2))
    for stop in (varint(6), varint(5), varint(7)):               # RELEASE_USE_ITEM, DROP_ITEM, SWAP_ITEM_WITH_OFFHAND
        eat(1 if server_menu(b)[HOTBAR + 2] is None else 0)
        settle(a, b, ticks=10)
        assert using() & 1
        b.send("player_action", stop + mc.pack_block_pos(0, 0, 0) + b"\x00" + varint(0))
        settle(a, b, ticks=40)
        assert not using() & 1 and finished() == 2
    # (One was thrown away, the other is in the off hand now: eaten from there, the flags name that hand.)
    assert server_menu(b)[45] == plain("kGoldenApple", 1)
    eat(1)
    settle(a, b, ticks=3)
    assert using() == 3
    until(lambda: finished() == 3, ticks=60)
    settle(a, b)
    assert server_menu(b)[45] is None and using() == 2, "the hand it used stays the one the flags name"
    # ---- chorus fruit: somewhere else within eight blocks, and not again for a second
    b.send("set_carried_item", struct.pack(">h", 3))
    eat()
    seen = []
    for _ in range(60):
        b.send("ping_request", struct.pack(">q", 7))
        while True:
            name, r = b.recv()
            if name == "pong_response":
                break
            seen.append((name, r))
        settle(a, ticks=1)
        if finished() == 4:
            break
    moved = [r for name, r in seen if name == "player_position"]
    assert len(moved) == 1 and finished() == 4, [name for name, _r in seen]
    r = moved[0]
    tid, x, y, z = r.varint(), r.f64(), r.f64(), r.f64()
    assert (x, y, z) != (bx, by, bz) and abs(x - bx) <= 8 and abs(z - bz) <= 8 and abs(y - by) <= 8, (x, y, z)
    b.send("accept_teleportation", varint(tid) + struct.pack(">dddff", x, y, z, 0.0, 0.0))
    settle(a, b)
    assert b.cooldowns == [("minecraft:chorus_fruit", 20)], b.cooldowns
    assert a.sounds[-1][0] == mc.SOUND["kItemChorusFruitTeleport"]
    eat()
    settle(a, b, ticks=8)
    assert using() & 1 == 0, "on its cooldown: not begun"
    until(lambda: len(b.cooldowns) == 2, ticks=60)
    assert b.cooldowns[1] == ("minecraft:chorus_fruit", 0)
    # ---- a creative player eats whatever it likes, and has as much as before
    a.ignore |= {"player_abilities", "game_event", "player_info_update"}
    said_one(a, "gamemode creative Bob")
    b.send("set_carried_item", struct.pack(">h", 0))
    settle(a, b)
    eat()
    until(lambda: finished() == 5, ticks=60)
    settle(a, b)
    assert server_menu(b)[HOTBAR] == plain("kApple", 2)


@test(gamemode="survival")
def a_cake_is_eaten(srv: Server):
    """CakeBlock: stands on what is solid and goes with it; a click with the main hand is a slice
    for who may eat - not one who is full - which makes the cake a bite smaller, and the seventh
    is its last. A candle on a whole one makes the cake of that candle."""
    a, b, ida, idb = hurt_start(srv)
    a.ignore = {"block_changed_ack", "light_update", "player_abilities", "game_event", "player_info_update"}
    b.ignore = a.ignore | {"block_update", "section_blocks_update"}      # (Alice is the one who counts the blocks)
    CAKE = mc.BLOCK["kCake"]
    x, y, z = int(SPAWN[0]) + 2, int(SPAWN[1]), int(SPAWN[2]) + 1
    seq = [300]

    def bite() -> dict:
        seq[0] += 1
        click(b, (x, y, z), 1, seq[0])
        return until(a, lambda changes: (x, y, z) in changes, ticks=6, others=(b,))

    assert run_command(a, f"setblock {x} {y} {z} cake")["blocks"] == {(x, y, z): CAKE}
    # Full: no slice, and nothing changes (the click is the item's then - an empty hand's: nothing).
    seq[0] += 1
    click(b, (x, y, z), 1, seq[0])
    settle(b)
    assert collect(a, ticks=4) == {}
    # Whom nothing hurts may always eat: a slice a click, two of food and a little saturation each.
    said_one(a, "gamemode creative Bob")
    settle(a, b)
    for bites in range(1, 7):
        assert bite() == {(x, y, z): CAKE + bites}, bites
    assert abs(float(said_one(a, "data get entity Bob foodSaturationLevel")["with"][1]["extra"][0]["text"]) - 7.4) < 1e-5
    # ...with the main hand alone; and a candle on a whole cake is no slice.
    assert run_command(a, f"setblock {x} {y} {z + 1} cake")["blocks"] == {(x, y, z + 1): CAKE}
    seq[0] += 1
    click(b, (x, y, z + 1), 1, seq[0], hand=1)
    settle(b)
    assert collect(a, ticks=4) == {}
    give(b, 36, mc.ITEM["kCandle"], 1)
    settle(b)
    seq[0] += 1
    click(b, (x, y, z + 1), 1, seq[0])
    assert until(a, lambda changes: (x, y, z + 1) in changes, ticks=6, others=(b,)) == {(x, y, z + 1): mc.BLOCK["kCandleCake"]}
    give(b, 36, 0, 0)
    settle(b)
    assert bite() == {(x, y, z): 0}, "the seventh slice is the last"
    # A cake goes with the block under it, and is placed on nothing that is not solid.
    assert run_command(a, f"setblock {x} {y - 1} {z + 1} air")["blocks"] == {(x, y - 1, z + 1): 0, (x, y, z + 1): 0}
    give(b, 36, mc.ITEM["kCake"], 1)
    settle(b)
    seq[0] += 1
    click(b, (x, y - 1, z), 1, seq[0])
    assert until(a, lambda changes: (x, y, z) in changes, ticks=6, others=(b,)) == {(x, y, z): CAKE}


@test(gamemode="survival")
def hunger_is_kept(srv: Server):
    """What a player has eaten and spent is in its file (server/player_data.hpp, version 5): one
    that leaves and comes back has the exhaustion it left with."""
    a, b, ida, idb = hurt_start(srv)
    bx, by, bz = SPAWN[0] + 2, SPAWN[1], SPAWN[2]

    def kept() -> str:
        return said_one(a, "data get entity Bob foodExhaustionLevel")["with"][1]["extra"][0]["text"]

    for dy, on_ground in ((1.0, False), (0.0, True)):            # a jump: a twentieth of a point
        b.send("move_player_pos", struct.pack(">dddB", bx, by + dy, bz, 1 if on_ground else 0))
        settle(a, b, ticks=1)
    assert kept() == "0.05"
    b.close()
    a.expect("player_info_remove")
    b = srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    settle(a, b)
    assert kept() == "0.05" and (b.health, b.food, b.saturation) == (20.0, 20, 5.0)


@test(gamemode="survival")
def the_world_hurts_a_player(srv: Server):
    """A player's body is its client's to move and the server's to hurt (Game::tick_player_body,
    Game::on_move): a fall is counted by its packets - down is further, up is over, "on the
    ground" ends it, with nothing for the first three blocks - and by its own tick the lava it is
    in and the fire that leaves, a wall around its head, the breath it holds, the void; and an
    explosion, which says what blew up. A player's ticks are the server's loops, so nothing here
    is counted in ticks: what is asked is which hits came, and that its health is what they left."""
    a, b, ida, idb = hurt_start(srv)
    a.ignore = b.ignore = {"block_update", "section_blocks_update", "light_update"}
    T = mc.DAMAGE_TYPE
    bx, by, bz = SPAWN[0] + 2, SPAWN[1], SPAWN[2]

    def at(y: float, on_ground: bool, x: float = bx) -> None:
        b.send("move_player_pos", struct.pack(">dddB", x, y, bz, 1 if on_ground else 0))

    def hits(kind: str) -> int:
        return sum(1 for e in b.damage_events if e[:2] == (idb, T[kind]))

    def until(what, ticks: int = 400) -> None:
        for _ in range(ticks):
            if what():
                return
            settle(a, b, ticks=1)
        raise AssertionError("it never came")

    def calm() -> None:        # the cooldown of a hit is over: the next one counts in full
        settle(a, b, ticks=24)

    # ---- a fall: ten blocks down in one packet, and "on the ground" in it
    at(by + 10, False)
    at(by, True)
    settle(a, b)
    assert b.health == 13.0 and b.damage_events[-1] == (idb, T["minecraft:fall"], None, None, None), (b.health, b.damage_events)
    assert [a.sounds[-3][0], a.sounds[-1][0]] == [mc.SOUND["kEntityPlayerBigFall"], mc.SOUND["kEntityPlayerHurt"]], a.sounds
    assert a.sounds[-2][3:] == (0.5, 0.75), "the block it fell on, as that sounds"
    assert not b.sounds, "its own client makes the thud"
    calm()
    # ...in steps, and the ground said by a packet that names no place
    at(by + 5, False)
    at(by + 2, False)
    at(by, False)
    settle(a, b)
    assert b.health == 13.0, "it has not landed"
    b.send("move_player_status_only", b"\x01")
    settle(a, b)
    assert b.health == 11.0 and hits("minecraft:fall") == 2          # five blocks: two points
    calm()
    # ...and whoever goes up has fallen no way; three blocks are nothing
    at(by + 6, False)
    at(by + 2.5, False)
    at(by + 2.6, False)
    at(by, True)
    at(by + 3, False)
    at(by, True)
    settle(a, b)
    assert b.health == 11.0 and hits("minecraft:fall") == 2

    # ---- lava: four points a hit, and the fire it lights goes on for a point a second
    run_command(a, f"fill {int(bx) - 1} {int(by) - 1} {int(bz) - 1} {int(bx) + 1} {int(by) - 1} {int(bz) + 1} stone")
    run_command(a, f"setblock {int(bx)} {int(by)} {int(bz)} lava")
    until(lambda: hits("minecraft:lava") >= 1)
    assert b.own_data[D_FLAGS][1] & 0x01 and a.entities[idb].data[D_FLAGS][1] & 0x01, "it burns, and both see it"
    assert mc.SOUND["kEntityGenericBurn"] in [s[0] for s in b.sounds], "the hiss of lava is the server's, for it too"
    run_command(a, f"setblock {int(bx)} {int(by)} {int(bz)} air")
    until(lambda: hits("minecraft:on_fire") >= 1)
    assert b.health == 20.0 - 7 - 2 - 4 * hits("minecraft:lava") - hits("minecraft:on_fire"), (b.health, b.damage_events)
    # ...until water puts it out
    run_command(a, f"setblock {int(bx)} {int(by)} {int(bz)} water")
    until(lambda: not b.own_data[D_FLAGS][1] & 0x01)
    run_command(a, f"setblock {int(bx)} {int(by)} {int(bz)} air")
    run_command(a, "kill @e[type=item]")
    calm()
    assert said_one(a, "data get entity Bob Fire")["with"][-1]["extra"][0]["text"] == "-20"     # Player.getFireImmuneTicks

    # ---- a wall around its head (and its feet: with room to, a player lies down instead - Player.updatePlayerPose)
    before = b.health
    run_command(a, f"fill {int(bx)} {int(by)} {int(bz)} {int(bx)} {int(by) + 1} {int(bz)} stone")
    until(lambda: hits("minecraft:in_wall") >= 2)
    run_command(a, f"fill {int(bx)} {int(by)} {int(bz)} {int(bx)} {int(by) + 1} {int(bz)} air")
    settle(a, b)
    assert b.health == before - hits("minecraft:in_wall")
    # (What follows wants a whole player: this one dies, and comes back.)
    run_command(a, "kill Bob")
    until(lambda: b.death_message is not None)
    come_back(b)
    b.send("player_loaded")
    at(by, True)
    settle(a, b, ticks=70)          # ...and is hurt again once its client has had its time to load
    assert b.health == 20.0

    # ---- a floor of magma under its feet (MagmaBlock.stepOn, by its own tick)
    run_command(a, f"setblock {int(bx)} {int(by) - 1} {int(bz)} magma_block")
    until(lambda: hits("minecraft:hot_floor") >= 1)
    run_command(a, f"setblock {int(bx)} {int(by) - 1} {int(bz)} stone")
    calm()
    assert b.health == 20.0 - hits("minecraft:hot_floor")

    # ---- its breath: told to its own client alone, a point a tick - and four back out of the water
    D_AIR = mc.DATA["kAirSupply"]
    run_command(a, f"setblock {int(bx)} {int(by) + 1} {int(bz)} water")
    until(lambda: D_AIR in b.own_data and b.own_data[D_AIR][1] < 290)
    assert D_AIR not in a.entities[idb].data, "nobody else is told a player's breath"
    run_command(a, f"setblock {int(bx)} {int(by) + 1} {int(bz)} air")
    until(lambda: b.own_data[D_AIR][1] == 300, ticks=40)
    assert hits("minecraft:drown") == 0

    # ---- an explosion: what blew up is named, and a pig beside it is hurt too
    settle(a, b, ticks=60)              # (the water has run off: it carries pigs away)
    assert run_command(a, f'summon pig {bx} {by} {bz + 5} {{NoAI:1b,Tags:["near"]}}')["said"]
    settle(a, b)
    before = b.health
    tnt_before = set(of_type(a, "kTnt"))
    run_command(a, f"summon tnt {bx + 6} {by} {bz} {{fuse:40}}")
    (tnt,) = set(of_type(a, "kTnt")) - tnt_before
    until(lambda: hits("minecraft:explosion") >= 1)
    assert (idb, T["minecraft:explosion"], None, tnt, None) in b.damage_events[-2:], b.damage_events[-2:]
    assert before - 9.75 - 1e-3 <= b.health < before - 1.0, (before, b.health)       # at six blocks, by how much of it was seen
    settle(a, b)
    pig = float(said_one(a, "data get entity @e[tag=near,limit=1] Health")["with"][-1]["extra"][0]["text"])
    assert 0.0 < pig < 10.0, pig
    run_command(a, "kill @e[type=!player]")
    calm()

    # ---- a block of fire it stands in (BaseFireBlock.entityInside): burnt from its first tick there, a point
    # whenever a hit counts - and alight only when the fire has counted the twenty ticks of a player's immunity up
    run_command(a, "gamerule minecraft:fire_spread_radius_around_player 0")
    burns = hits("minecraft:in_fire")
    run_command(a, f"setblock {int(bx)} {int(by)} {int(bz)} fire")
    until(lambda: hits("minecraft:in_fire") > burns)
    alight = lambda: b.own_data.get(D_FLAGS, (0, 0))[1] & 0x01
    assert not alight(), "burnt, and not alight yet"
    until(alight)
    assert hits("minecraft:in_fire") >= burns + 2, "twenty ticks in the fire are two hits before it burns"
    run_command(a, f"setblock {int(bx)} {int(by)} {int(bz)} water")
    until(lambda: not b.own_data[D_FLAGS][1] & 0x01)
    run_command(a, f"setblock {int(bx)} {int(by)} {int(bz)} air")
    calm()

    # ---- the void: four points whenever a hit counts, to the end - and what everyone reads of it
    at(-140.0, False)
    until(lambda: b.death_message is not None)
    assert hits("minecraft:out_of_world") >= 1 and b.health == 0.0, (b.health, b.damage_events[-4:])
    assert b.death_message == {"translate": "death.attack.outOfWorld", "with": [player_name("Bob")]}, b.death_message
    come_back(b)
    settle(a, b)
    assert b.health == 20.0


@test()
def an_open_trapdoor_over_a_ladder_is_climbed():
    """LivingEntity.trapdoorUsableAsLadder: an open trapdoor is something to climb where a ladder
    hangs under it on the wall it is hinged to - a fall is over there - and nowhere else."""
    world = tempfile.mkdtemp(prefix="world-trapdoor-")
    srv = None
    try:
        hatch = {"id": "minecraft:oak_trapdoor", "properties": {"facing": "north", "half": "bottom", "open": "true",
                                                                 "powered": "false", "waterlogged": "false"}}
        anvil_world(world, extra={(6, 4, 6): "minecraft:ladder", (6, 5, 6): hatch, (9, 5, 9): hatch})
        srv = Server(EXE, world=world, start_timeout=30, gamemode="survival")
        a, b = srv.client(), srv.client()
        join(a, "Alice")
        join(b, "Bob")
        a.expect("player_info_update")
        a.ignore = {"player_info_update", "player_info_remove"}
        for cl in (a, b):
            cl.send("player_loaded")
        settle(a, b, ticks=6)
        by = -60.0

        def at(x: float, y: float, on_ground: bool) -> None:
            b.send("move_player_pos", struct.pack(">dddB", x, y, x, 1 if on_ground else 0))

        # Down thirty blocks into the trapdoor over the ladder, then off it onto the ground beside: nothing.
        at(6.5, by + 30, False)
        at(6.5, by + 1.5, False)
        settle(a, b, ticks=3)
        at(4.5, by + 1.5, False)
        at(4.5, by, True)
        settle(a, b)
        assert b.health == 20.0 and not b.damage_events, (b.health, b.damage_events)
        # The same into a trapdoor with no ladder under it: the fall goes on, and ends on the ground.
        at(9.5, by + 30, False)
        at(9.5, by + 1.5, False)
        settle(a, b, ticks=3)
        at(11.5, by + 1.5, False)
        at(11.5, by, True)
        settle(a, b)
        assert b.health == 0.0, b.health
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def a_player_falls_off_a_ladder():
    """What a player has fallen is over where there is something to climb (LivingEntity.
    handleOnClimbable, by its own tick) - and a death by a fall from there says so. A fall goes
    with a player that leaves, and is taken up where it left off. (No command sets a ladder yet:
    it stands in an imported world.)"""
    world = tempfile.mkdtemp(prefix="world-ladder-")
    srv = None
    try:
        anvil_world(world, extra={(6, 4, 6): "minecraft:ladder"})
        srv = Server(EXE, world=world, start_timeout=30, gamemode="survival")
        a, b = srv.client(), srv.client()
        join(a, "Alice")
        join(b, "Bob")
        a.expect("player_info_update")
        a.ignore = {"player_info_update", "player_info_remove"}
        for cl in (a, b):
            cl.send("player_loaded")
        settle(a, b, ticks=6)
        bx, by, bz = 6.5, -60.0, 6.5

        def at(y: float, on_ground: bool, z: float = bz) -> None:
            b.send("move_player_pos", struct.pack(">dddB", bx, y, z, 1 if on_ground else 0))

        # Down thirty blocks into a ladder: nothing.
        at(by + 30, False)
        at(by + 0.5, False)
        settle(a, b, ticks=3)
        at(by, True)
        settle(a, b)
        assert b.health == 20.0 and not b.damage_events
        # Off it, with a fall that is deadly: it fell off a ladder.
        at(by + 0.5, False)
        settle(a, b, ticks=3)
        at(by + 40, False, bz + 3)          # (up: no fall yet)
        at(by, True, bz + 3)
        settle(a, b)
        assert b.health == 0.0
        assert b.death_message == {"translate": "death.fell.accident.ladder", "with": [player_name("Bob")]}, b.death_message
        come_back(b)
        settle(a, b)

        # A fall that is not over goes with who leaves: five blocks of it, ended when it is back.
        b.send("move_player_pos", struct.pack(">dddB", 3.5, by + 6, 3.5, 0))
        b.send("move_player_pos", struct.pack(">dddB", 3.5, by + 1, 3.5, 0))
        settle(a, b)
        b.close()
        settle(a, ticks=6)
        c = srv.client()
        join(c, "Bob")
        c.send("player_loaded")
        settle(a, c, ticks=6)
        c.send("move_player_pos", struct.pack(">dddB", 3.5, by, 3.5, 1))
        settle(a, c)
        assert c.health == 17.0, c.health            # six blocks in all: three points
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def a_crowd_crushes(srv: Server):
    """Cramming (LivingEntity.pushEntities): what has twenty-four others or more in its box is
    hurt by six points, one tick in four - until there are few enough."""
    a = wet_start(srv)
    T = mc.DAMAGE_TYPE
    run_command(a, "fill 19 -60 19 21 -58 21 stone")
    run_command(a, "fill 20 -60 20 20 -58 20 air")
    for _ in range(27):
        run_command(a, 'summon pig 20.5 -60 20.5 {Tags:["crowd"],' + NO_SPEED + '}', ticks=1)
    settle(a)
    assert len(of_type(a, "kPig")) == 27 and not a.damage_events
    step_game(a, 200)
    left = of_type(a, "kPig")
    assert 20 <= len(left) <= 24, len(left)                  # (two that die in one tick leave fewer than it takes)
    assert a.damage_events and all(e[1] == T["minecraft:cramming"] for e in a.damage_events), a.damage_events
    events = len(a.damage_events)
    step_game(a, 60)
    assert len(a.damage_events) == events and len(of_type(a, "kPig")) == len(left), "few enough: it is over"


@test()
def frost():
    """Powder snow (PowderSnowBlock.entityInside, LivingEntity.aiStep): what is in it freezes a tick
    a tick - which everyone is shown - and is slowed by how frozen it is; frozen through, after a
    hundred and forty, it is hurt every fortieth tick of its life; out of it two ticks thaw a
    tick. Not a stray. What burns in it melts it, and is put out. (No command sets powder snow
    yet: it lies in an imported world. The ticks of it on a vanilla server are in
    tests/unit/data/physics_hurt.bin.)"""
    world = tempfile.mkdtemp(prefix="world-snow-")
    srv = None
    try:
        snow = "minecraft:powder_snow"
        anvil_world(world, extra={(6, 4, 6): snow, (9, 4, 6): snow, (12, 4, 6): snow, (6, 4, 12): snow, (6, 5, 12): snow})
        srv = Server(EXE, world=world, start_timeout=30, gamemode="survival")
        a = srv.client()
        join(a, "Alice")
        a.send("player_loaded")
        settle(a)
        make_op(srv, a, "Alice")
        assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
        T = mc.DAMAGE_TYPE
        D_FROZEN, INT = mc.DATA["kTicksFrozen"], mc.SERIALIZER["kInt"]

        def number(line: str) -> float:
            return float(said_one(a, line)["with"][-1]["extra"][0]["text"])

        def summoned(kind: str, what: str) -> int:
            before = set(of_type(a, kind))
            assert said_one(a, what)["translate"] == "commands.summon.success"
            settle(a)
            (eid,) = set(of_type(a, kind)) - before
            return eid

        # ---- a pig in the snow: a tick of frost a tick, shown to who sees it, and slower for it
        pig = summoned("kPig", 'summon pig 6.5 -60 6.5 {Tags:["cold"],' + NO_SPEED + '}')
        step_game(a, 70)
        assert a.entities[pig].data[D_FROZEN] == (INT, 70) and number("data get entity @e[tag=cold,limit=1] TicksFrozen") == 70
        slow = said_one(a, "attribute @e[tag=cold,limit=1] minecraft:movement_speed modifier value get minecraft:powder_snow")
        assert slow["translate"] == "commands.attribute.modifier.value.get.success" and abs(slow["with"][-1] - -0.05 * 70 / 140) < 1e-6, slow
        # ...frozen through at a hundred and forty, and from then on a point every fortieth tick
        step_game(a, 70)
        assert a.entities[pig].data[D_FROZEN] == (INT, 140)
        step_game(a, 79)
        assert number("data get entity @e[tag=cold,limit=1] Health") == 8.0
        assert [e[:2] for e in a.damage_events] == [(pig, T["minecraft:freeze"])] * 2, a.damage_events
        assert a.entities[pig].data[D_FROZEN] == (INT, 140), "and no more frozen than that"
        # ...and out of the snow it thaws, two ticks a tick
        run_command(a, "tp @e[tag=cold] 10.5 -60 10.5")
        step_game(a, 10)
        assert a.entities[pig].data[D_FROZEN] == (INT, 120)
        step_game(a, 65)
        assert a.entities[pig].data[D_FROZEN] == (INT, 0)
        gone = said_one(a, "attribute @e[tag=cold,limit=1] minecraft:movement_speed modifier value get minecraft:powder_snow")
        assert gone.get("extra", [{}])[0].get("translate") == "commands.attribute.failed.no_modifier", gone
        assert len(a.damage_events) == 2

        # ---- a stray is at home in it
        stray = summoned("kStray", 'summon stray 9.5 -60 6.5 {NoAI:1b}')
        step_game(a, 30)
        assert D_FROZEN not in a.entities[stray].data

        # ---- what burns in it melts it, and burns no more
        hot = summoned("kPig", 'summon pig 12.5 -60 6.5 {Fire:205s,Tags:["hot"],' + NO_SPEED + '}')
        got = step_game(a, 3)
        assert got.get((12, -60, 6)) == 0, got
        assert not a.entities[hot].data[D_FLAGS][1] & 0x01 and a.entities[hot].data.get(D_FROZEN, (INT, 0)) == (INT, 0)

        # ---- a player in it: its frost is its own tick's, told to itself too
        a.send("move_player_pos", struct.pack(">dddB", 6.5, -60.0, 12.5, 1))
        for _ in range(60):
            if a.own_data.get(D_FROZEN, (INT, 0))[1] >= 5:
                break
            settle(a, ticks=1)
        assert a.own_data[D_FROZEN][1] >= 5, a.own_data
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def a_mob_leaves_something(srv: Server):
    """What dies drops what its type's loot table gives (LivingEntity.dropFromLootTable: the
    jar's tables, run by server/loot.cpp), where it died, the moment it dies: a pig its
    porkchops - cooked if it burned - a sheep its wool too; what a table gives a player's kill
    alone only then; and what a mob holds stays with it unless a player did it. Which of a
    table's draws come up is tests/unit/loot_test.cpp's to say."""
    a = wet_start(srv)

    def lying() -> dict:
        """The stacks that lie about: {item id: [(count, components)]}."""
        out = {}
        for e in of_type(a, "kItem").values():
            item, count, comps = e.data[D_ITEM][1]
            out.setdefault(item, []).append((count, comps))
        return out

    def clear() -> None:
        run_command(a, "kill @e[type=!player]")
        step_game(a, 21)
        assert not of_type(a, "kItem")

    # ---- a pig: one to three porkchops, at once, where it stood
    run_command(a, 'summon pig ~ ~ ~4 {NoAI:1b,Tags:["p"]}')
    run_command(a, "kill @e[tag=p]")
    settle(a)
    got = lying()
    assert set(got) == {I["kPorkchop"]} and 1 <= sum(c for c, _ in got[I["kPorkchop"]]) <= 3, got
    (chop,) = items_of(a, "kPorkchop")
    assert [round(v, 6) for v in chop.spawned[0]] == [SPAWN[0], SPAWN[1], SPAWN[2] + 4], chop.spawned
    clear()
    # ...cooked, of one that burned
    run_command(a, 'summon pig ~ ~ ~4 {NoAI:1b,Fire:200s,Tags:["p"]}')
    run_command(a, "kill @e[tag=p]")
    settle(a)
    assert set(lying()) == {I["kCookedPorkchop"]}, lying()
    clear()
    # ---- a sheep: mutton, and the wool of a sheep as one is made - white, unshorn
    run_command(a, 'summon sheep ~ ~ ~4 {NoAI:1b,Tags:["p"]}')
    run_command(a, "kill @e[tag=p]")
    settle(a)
    got = lying()
    assert set(got) == {I["kMutton"], I["kWhiteWool"]} and got[I["kWhiteWool"]] == [(1, {})], got
    clear()
    # ---- what has a table of nothing, and what a baby would give: nothing
    run_command(a, 'summon bat ~ ~ ~4 {Tags:["p"]}')
    run_command(a, "kill @e[tag=p]")
    settle(a)
    assert not lying()
    clear()

    # ---- a stray: to a player's hit, and to that alone, an arrow of slowness - as chance has it, so of twelve
    for by in ("", " minecraft:player_attack by Alice"):
        for i in range(12):
            run_command(a, f'summon stray ~ ~ ~4 {{NoAI:1b,Tags:["s{i}"]}}', ticks=1)
            assert run_command(a, f"damage @e[tag=s{i},limit=1] 100{by}", ticks=1)["said"][0]["translate"] == "commands.damage.success"
        settle(a)
        got = lying()
        assert set(got) <= {I["kArrow"], I["kBone"], I["kTippedArrow"]}, got
        tipped = got.get(I["kTippedArrow"], [])
        if not by:
            assert not tipped, "nobody's kill: no arrow of slowness"
        else:
            assert tipped and all(count == 1 and "kPotionContents" in comps for count, comps in tipped), got
        clear()

    # ---- what it holds stays in its hand unless a player killed it
    for i in range(8):
        run_command(a, f'summon zombie ~ ~ ~4 {{NoAI:1b,Tags:["z"],equipment:{{mainhand:{{id:"minecraft:iron_sword"}}}}}}', ticks=1)
    run_command(a, "kill @e[tag=z]")
    settle(a)
    assert I["kIronSword"] not in lying(), lying()


@test()
def a_spectator_looks_through_a_pig(srv: Server):
    """A spectator that clicks an entity looks through it (handleSpectatorAction ->
    ServerPlayer.setCamera): it is taken there and told whose eyes are its own now. Sneaking, the
    entity's end and another game mode give it its own back; nobody else may ask. And it goes to
    whom it names (teleport_to_entity)."""
    a, b = srv.client(), srv.client()
    ja = join(a, "Alice")
    jb = join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    ida = ja["login"]["entity_id"]
    b.send("move_player_pos_rot", struct.pack(">dddffB", 5.5, -60.0, 12.5, 45.0, 10.0, 1))
    settle(a, b)
    make_op(srv, a, "Alice")
    run_command(a, "summon pig 10.5 -60 8.5 {NoAI:1b}")
    settle(a, b)
    (pig,) = of_type(a, "kPig")
    there, looks = (10.5, -60.0, 8.5), (0.0, 0.0)

    # Not a spectator: nothing.
    a.send("spectator_action", varint(pig + 1))
    assert camera_packets(a) == []
    a.send("chat_command", mc.mc_str("gamemode spectator"))
    assert camera_packets(a) == []
    # A spectator: there, with the pig's eyes. No entity, or one that is none: nothing.
    a.send("spectator_action", varint(0))
    a.send("spectator_action", varint(9999 + 1))
    assert camera_packets(a) == []
    a.send("spectator_action", varint(pig + 1))
    assert camera_packets(a) == [("at", there, looks), ("camera", pig)]
    a.send("spectator_action", varint(pig + 1))          # that already
    assert camera_packets(a) == []
    # Sneaking: its own eyes, where it is.
    a.send("player_input", bytes([0x20]))
    assert camera_packets(a) == [("at", there, looks), ("camera", ida)]
    a.send("player_input", bytes([0]))
    settle(a)
    # The pig goes while it is looked through.
    a.send("spectator_action", varint(pig + 1))
    assert camera_packets(a) == [("at", there, looks), ("camera", pig)]
    a.send("chat_command", mc.mc_str("kill @e[type=pig]"))
    assert camera_packets(a) == [("at", there, looks), ("camera", ida)]     # (at once: what dies is not alive)
    settle(a, ticks=24)                                                     # ...and twenty ticks on it is gone
    # Another game mode: its own eyes, between the game event and the abilities.
    run_command(a, "summon pig 10.5 -60 8.5 {NoAI:1b}")
    settle(a)
    (pig,) = of_type(a, "kPig")
    a.send("spectator_action", varint(pig + 1))
    assert camera_packets(a) == [("at", there, looks), ("camera", pig)]
    a.send("chat_command", mc.mc_str("gamemode creative"))
    assert camera_packets(a) == [("at", there, looks), ("camera", ida)]

    # teleport_to_entity: to Bob, turned as he is - for a spectator.
    a.send("teleport_to_entity", bytes.fromhex(mc.offline_uuid("Bob")))
    assert camera_packets(a) == []
    a.send("chat_command", mc.mc_str("gamemode spectator"))
    camera_packets(a)
    a.send("teleport_to_entity", bytes.fromhex(mc.offline_uuid("Bob")))
    assert camera_packets(a) == [("at", (5.5, -60.0, 12.5), (45.0, 10.0))]


@test(force_gamemode="true", gamemode="adventure")
def a_game_mode_is_forced(srv: Server):
    """force-gamemode: whoever joins is in the server's mode whatever it was in before, and
    /defaultgamemode puts everyone into the new one (enforceGameTypeForPlayers)."""
    a = srv.client()
    ja = join(a, "Alice")
    assert ja["login"]["game_mode"] == 2
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    a.send("chat_command", mc.mc_str("gamemode creative"))
    assert mode_packets(a) == mode_change("Alice", 1, 1 | 4 | 8)
    a.close()
    time.sleep(0.05)
    a = srv.client()
    ja = join(a, "Alice")
    assert (ja["login"]["game_mode"], ja["login"]["previous_game_mode"]) == (2, -1), ja["login"]
    a.send("player_loaded")
    settle(a)
    assert a.permission_level == 4
    mark = len(a.chat)
    a.send("chat_command", mc.mc_str("defaultgamemode survival"))
    assert mode_packets(a) == mode_change("Alice", 0, 0)
    assert a.said(mark) == [tr("commands.defaultgamemode.success", tr("gameMode.survival"))]


@test()
def block_entity_tags():
    """A block entity out of a tag: /setblock and /fill with {...}, a filter that asks for one; a
    chest's name on its menu, its lock; a chest placed from an item that carries its contents - and
    all of it there when the server starts again. (What a vanilla server makes of the same tags is
    compared by tools/vanilla/command_probe.py.)"""
    world = tempfile.mkdtemp(prefix="world-tags-")
    srv = None
    try:
        srv = Server(EXE, world=world)
        a = srv.client()
        join(a, "Alice", view=3)
        a.send("player_loaded")
        settle(a)
        make_op(srv, a, "Alice")
        chest, placed = (8, -60, 12), (8, -60, 10)

        def data(pos: tuple, path: str) -> str:
            said = run_command(a, "data get block %d %d %d %s" % (*pos, path))["said"]
            assert len(said) == 1 and "with" in said[0], said
            return shown(said[0]["with"][-1])

        def held(pos: tuple) -> dict:
            return {"Items": data(pos, "Items"), "CustomName": data(pos, "CustomName"), "components": data(pos, "components")}

        # ---- /setblock with a tag. What is wrong in it is left out as vanilla leaves it out: a slot
        # that is none (300 is the byte 44), an item that is none, an entry no chest has.
        line = ('setblock 8 -60 12 chest{CustomName:"Loot",lock:{items:"stick"},foo:1b,components:{rarity:"rare",nope:1},Items:['
                '{Slot:3b,id:"stone",count:5},{Slot:300,id:"dirt"},{Slot:1b,id:"diamond_sword",components:{damage:7}},{Slot:2b,id:"nope"}]}')
        assert run_command(a, line)["said"] == [tr("commands.setblock.success", *chest)]
        loot = {"Items": '[{components: {"minecraft:damage": 7}, count: 1, Slot: 1b, id: "minecraft:diamond_sword"}, '
                         '{count: 5, Slot: 3b, id: "minecraft:stone"}]',
                "CustomName": '"Loot"', "components": '{"minecraft:rarity": "rare"}'}
        assert held(chest) == loot, held(chest)
        assert data(chest, "lock") == '{items: "minecraft:stick"}'
        assert run_command(a, "data get block 8 -60 12 foo")["said"] == [failure(tr("arguments.nbtpath.nothing_found", "foo"))]
        # The same again changes nothing, and that is a failure; a tag that is not loaded is said to be, before a block is touched.
        assert run_command(a, line)["said"] == [failure(tr("commands.setblock.failed"))]
        # A chest that names a loot table is one that is still to be filled (a_chest_is_filled_from_its_loot_table):
        # the table by its whole name, no seed where there is none, and nothing of what it is said to hold.
        got = run_command(a, 'setblock 8 -60 14 chest{LootTable:"chests/simple_dungeon",LootTableSeed:0L,Items:[{id:"stone"}]}')
        assert got["said"] == [tr("commands.setblock.success", 8, -60, 14)], got
        assert data((8, -60, 14), "LootTable") == '"minecraft:chests/simple_dungeon"'
        for gone in ("LootTableSeed", "Items"):
            assert run_command(a, f"data get block 8 -60 14 {gone}")["said"] == [failure(tr("arguments.nbtpath.nothing_found", gone))]
        assert run_command(a, "setblock 8 -60 14 air")["said"] == [tr("commands.setblock.success", 8, -60, 14)]
        got = run_command(a, 'setblock 8 -60 14 chest{Items:[{id:"apple",components:{food:{nutrition:1,saturation:1}}}]}')
        assert got["said"] == [failure("Items with components this server does not read are not supported by this server yet")], got

        # ---- its lock, and its name. An empty hand does not open it: a line over the hotbar, a rattle.
        mark = len(a.chat)
        click(a, chest, 1, seq=1)
        collect(a)
        assert a.window is None and a.chat[mark:] == [("system", tr("container.isLocked", "Loot"), True)], a.chat[mark:]
        assert a.sounds[-1] == (mc.SOUND["kBlockChestLocked"], 4, (8.5, -59.5, 12.5), 1.0, 1.0), a.sounds[-1]
        a.mark_chat_read()
        give(a, 36, I["kStick"], 1)
        click(a, chest, 1, seq=2)
        collect(a)
        w = a.window
        assert w and (w["type"], w["title"]) == ("kGeneric9x3", "Loot"), w
        assert w["slots"][1] == (I["kDiamondSword"], 1, {"kDamage": 7}) and w["slots"][3] == plain("kStone", 5)
        assert [i for i, st in enumerate(w["slots"][:27]) if st] == [1, 3]
        close_window(a)
        collect(a)

        # ---- /fill with a tag, and a filter that asks for one (a block entity that saves as at least that).
        assert run_command(a, 'fill 10 -60 12 12 -60 12 barrel{Items:[{Slot:0b,id:"apple"}]}')["said"] == [tr("commands.fill.success", 3)]
        assert data((11, -60, 12), "Items") == '[{count: 1, Slot: 0b, id: "minecraft:apple"}]'
        # (A barrel set where one stands is the block it was, and holds what it held: nothing changed.)
        assert run_command(a, "setblock 11 -60 12 barrel")["said"] == [failure(tr("commands.setblock.failed"))]
        run_command(a, "setblock 11 -60 12 air")
        run_command(a, "setblock 11 -60 12 barrel")
        got = run_command(a, 'fill 10 -60 12 12 -60 12 stone replace barrel{Items:[{id:"minecraft:apple"}]}')
        assert got["said"] == [tr("commands.fill.success", 2)] and sorted(got["blocks"]) == [(10, -60, 12), (12, -60, 12)], got

        # ---- a chest out of an item that carries one: what it holds, its name, and what else its
        # stack says, which becomes the block entity's components.
        template = varint(I["kStone"]) + varint(5) + varint(0) + varint(0)
        a.send("set_creative_mode_slot", struct.pack(">h", 36) + mc.item_stack(I["kChest"], 1, {
            "kContainer": varint(3) + b"\x00\x00\x01" + template, "kCustomName": mc.nbt("Box"), "kRarity": varint(2)}))
        settle(a)
        click(a, (8, -61, 10), 1, seq=3)
        collect(a)
        box = {"Items": '[{count: 5, Slot: 2b, id: "minecraft:stone"}]', "CustomName": '"Box"',
               "components": '{"minecraft:rarity": "rare"}'}
        assert held(placed) == box, held(placed)
        # ...and one whose item names a loot table is a chest that names it (RandomizableContainerBlockEntity.applyImplicitComponents).
        a.send("set_creative_mode_slot", struct.pack(">h", 36) + mc.item_stack(I["kChest"], 1, {
            "kContainerLoot": mc.nbt({"loot_table": "minecraft:chests/simple_dungeon"})}))
        settle(a)
        click(a, (10, -61, 10), 1, seq=4)
        collect(a)
        assert data((10, -60, 10), "LootTable") == '"minecraft:chests/simple_dungeon"'
        assert run_command(a, "setblock 10 -60 10 air")["said"] == [tr("commands.setblock.success", 10, -60, 10)]

        # ---- and all of it is there when the server is.
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = Server(EXE, world=world)
        a = srv.client()
        join(a, "Alice", view=3)
        a.send("player_loaded")
        settle(a, ticks=6)
        make_op(srv, a, "Alice")
        assert held(chest) == loot and data(chest, "lock") == '{items: "minecraft:stick"}', held(chest)
        assert held(placed) == box, held(placed)
        assert srv.stop() == 0, srv.read_log()
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def signs():
    """Signs: standing and on a wall and hanging, turned to whoever places them; the editor that opens,
    and whose lines are taken; dye, glow ink and wax; what holds them; a sign out of a tag - and its
    text there for whoever comes later, in the chunk's own packet, also after the server was stopped.
    (Where a vanilla server puts a sign and what it sends is compared by tools/vanilla/command_probe.py.)"""
    world = tempfile.mkdtemp(prefix="world-signs-")
    srv = None
    try:
        srv = Server(EXE, world=world)
        a, b = srv.client(), srv.client()
        join(a, "Alice", view=3)
        join(b, "Bob", view=3)
        a.expect("player_info_update")
        for cl in (a, b):
            cl.send("player_loaded")
        settle(a, b)
        make_op(srv, a, "Alice")
        SIGN = mc.BLOCK_ENTITY["kSign"]
        pos = (8, -60, 10)

        def write(c: Client, lines: list, front: bool = True, at: tuple = pos) -> None:
            c.send("sign_update", mc.pack_block_pos(*at) + b"".join(mc.mc_str(line) for line in lines) + varint(1 if front else 0))

        def shown(c: Client, at: tuple = pos, of: int = SIGN) -> dict:
            """What the client was last told the sign says: its update tag."""
            told = [tag for where, kind, tag in c.block_entity_data if where == at and kind == of]
            assert told, f"nothing was told about the sign at {at}"
            return told[-1]

        # ---- placing: it stands turned to Alice, who looks south, and her editor opens on its front.
        give(a, 36, I["kOakSign"], 8)
        click(a, (8, -61, 10), 1, seq=1)
        assert collect(a)[pos] == mc.BLOCK["kOakSign"]         # rotation 8: facing north
        assert collect(b)[pos] == mc.BLOCK["kOakSign"]
        assert a.sign_editor == (pos, True) and b.sign_editor is None
        empty = ["", "", "", ""]
        for cl in (a, b):
            assert shown(cl)["front_text"]["messages"] == empty and shown(cl)["back_text"]["messages"] == empty, shown(cl)
            assert shown(cl)["is_waxed"] == 0
        # Only whoever was sent the editor may write - once.
        told = len(b.block_entity_data)
        write(b, ["Bob", "was", "here", ""])
        settle(a, b)
        assert len(b.block_entity_data) == told
        write(a, ["Hello", "\u00a7cred?", "", "x" * 384])
        collect(a), collect(b)
        for cl in (a, b):
            assert shown(cl)["front_text"]["messages"] == ["Hello", "red?", "", "x" * 384], shown(cl)["front_text"]
        told = len(b.block_entity_data)
        write(a, ["again", "", "", ""])
        settle(a, b)
        assert len(b.block_entity_data) == told

        # ---- a click with an empty hand opens the editor of the side one stands on; while Bob has it, Alice gets none.
        a.sign_editor = None
        click(b, pos, 2, seq=1)
        collect(b)
        assert b.sign_editor == (pos, True)
        give(a, 36, 0, 0)
        click(a, pos, 2, seq=2)
        collect(a)
        assert a.sign_editor is None
        write(b, ["Hello", "from", "Bob", ""])
        collect(a), collect(b)
        assert shown(a)["front_text"]["messages"] == ["Hello", "from", "Bob", ""]

        # ---- dye, glow ink, wax.
        give(a, 36, I["kRedDye"], 1)
        click(a, pos, 2, seq=3)
        collect(a), collect(b)
        assert shown(b)["front_text"]["color"] == "red" and a.sounds[-1][0] == mc.SOUND["kItemDyeUse"], shown(b)["front_text"]
        give(a, 36, I["kGlowInkSac"], 1)
        click(a, pos, 2, seq=4)
        collect(a), collect(b)
        assert shown(b)["front_text"]["has_glowing_text"] == 1 and a.sounds[-1][0] == mc.SOUND["kItemGlowInkSacUse"]
        give(a, 36, I["kHoneycomb"], 1)
        click(a, pos, 2, seq=5)
        collect(a), collect(b)
        assert shown(b)["is_waxed"] == 1 and a.sounds[-1][0] == mc.SOUND["kItemHoneycombWaxOn"]
        assert b.level_events[-1][:2] == (3003, pos), b.level_events[-1]
        # Waxed: nothing opens it any more, and it says so with a sound.
        give(a, 36, 0, 0)
        a.sign_editor = None
        click(a, pos, 2, seq=6)
        collect(a)
        assert a.sign_editor is None and a.sounds[-1][0] == mc.SOUND["kBlockSignWaxedInteractFail"]

        # ---- on a wall: against the side of a block, facing away from it.
        run_command(a, "setblock 8 -60 13 stone")
        give(a, 36, I["kOakSign"], 8)
        click(a, (8, -60, 13), 2, seq=7)
        assert collect(a)[(8, -60, 12)] == mc.BLOCK["kOakWallSign"]     # facing north
        assert a.sign_editor == ((8, -60, 12), True)
        # ...and hanging: under a block, by both chains, across the way Alice looks.
        run_command(a, "setblock 10 -58 10 stone")
        give(a, 36, I["kOakHangingSign"], 8)
        click(a, (10, -58, 10), 0, seq=8)
        assert collect(a)[(10, -59, 10)] == mc.BLOCK["kOakHangingSign"]
        assert shown(a, (10, -59, 10), mc.BLOCK_ENTITY["kHangingSign"])["front_text"]["messages"] == empty

        # ---- what holds a sign: without it the sign breaks.
        got = run_command(a, "setblock 8 -60 13 air")
        assert got["blocks"][(8, -60, 12)] == 0, got["blocks"]
        got = run_command(a, "setblock 10 -58 10 air")
        assert got["blocks"][(10, -59, 10)] == 0, got["blocks"]

        # ---- a sign out of a tag, and what it saves as.
        line = ('setblock 8 -60 14 oak_sign{front_text:{messages:["a",{text:"b",color:"red"},"",""],color:"blue"},'
                'is_waxed:1b,back_text:{messages:["only three","",""]}}')
        assert run_command(a, line)["said"] == [tr("commands.setblock.success", 8, -60, 14)]
        tagged = shown(a, (8, -60, 14))
        assert tagged["front_text"] == {"messages": ["a", {"color": "red", "text": "b"}, "", ""], "color": "blue",
                                        "has_glowing_text": 0}, tagged
        assert tagged["back_text"]["messages"] == empty and tagged["is_waxed"] == 1     # (a text of three lines is no text)

        def data(path: str) -> str:
            said = run_command(a, "data get block 8 -60 14 " + path)["said"]
            assert len(said) == 1 and "with" in said[0], said
            return said[0]["with"][-1]

        assert plain_text(data("front_text.messages[1].color")) == '"red"' and plain_text(data("is_waxed")) == "1b"

        # ---- whoever comes later reads it in the chunk's own packet.
        def in_chunk(c: Client) -> dict:
            return {where: (kind, tag) for where, kind, tag in c.chunks[(0, 0)]["block_entities"]}

        c = srv.client()
        join(c, "Carol", view=3)
        c.send("player_loaded")
        settle(c)
        seen = in_chunk(c)
        assert seen[pos][0] == SIGN and seen[pos][1]["front_text"]["messages"] == ["Hello", "from", "Bob", ""], seen[pos]
        assert seen[pos][1]["front_text"]["color"] == "red" and seen[pos][1]["is_waxed"] == 1
        assert seen[(8, -60, 14)][1] == tagged
        c.close()

        # ---- and after the server was stopped and started.
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = Server(EXE, world=world)
        c = srv.client()
        join(c, "Carol", view=3)
        c.send("player_loaded")
        settle(c, ticks=6)
        assert in_chunk(c) == seen, in_chunk(c)
        assert srv.stop() == 0, srv.read_log()
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def entity_tags():
    """An entity out of a tag: /summon with {...} - a name over a pig, whether it is heard and thinks,
    an armor stand's pose and what it wears, an item that is something, a fuse - what clients are
    shown of it, what it saves as, and all of it there when the server starts again. (What a vanilla
    server makes of the same tags is compared by tools/vanilla/command_probe.py.)"""
    world = tempfile.mkdtemp(prefix="world-entities-")
    srv = None
    MOB, STAND = mc._constants("entities.hpp", "mob"), mc._constants("entities.hpp", "armor_stand")
    NAME, VISIBLE, SILENT = mc.DATA["kCustomName"], mc.DATA["kCustomNameVisible"], mc.DATA["kSilent"]
    OPTIONAL_TEXT, BOOL, ROTATIONS = mc.SERIALIZER["kOptionalComponent"], mc.SERIALIZER["kBoolean"], mc.SERIALIZER["kRotations"]
    try:
        srv = Server(EXE, world=world)
        a = srv.client()
        join(a, "Alice", view=3)
        a.send("player_loaded")
        settle(a)
        make_op(srv, a, "Alice")

        def data(selector: str, path: str) -> str:
            said = run_command(a, f"data get entity {selector} {path}")["said"]
            assert len(said) == 1 and "with" in said[0], said
            return shown(said[0]["with"][-1])

        def looks(c: Client) -> None:
            pig = one(of_type(c, "kPig"))
            assert pig.data[NAME] == (OPTIONAL_TEXT, "Bob") and pig.data[VISIBLE] == (BOOL, True), pig.data
            assert pig.data[SILENT] == (BOOL, True) and pig.data[D_FLAGS] == (BYTE, 0x41), pig.data      # glowing, and on fire
            assert pig.data[MOB["kMobFlags"]] == (BYTE, 1), pig.data                                        # NoAI
            stand = one(of_type(c, "kArmorStand"))
            assert stand.data[STAND["kClientFlags"]] == (BYTE, 4 | 8) and stand.data[D_FLAGS] == (BYTE, 0x20), stand.data
            assert stand.data[STAND["kHeadPose"]] == (ROTATIONS, (10.0, 20.0, 30.0)), stand.data
            assert STAND["kBodyPose"] not in stand.data
            assert stand.equipment == {MAINHAND: plain("kStone", 3), HEAD: (I["kDiamondHelmet"], 1, {"kDamage": 5})}, stand.equipment

        def one(found: dict):
            assert len(found) == 1, found
            return next(iter(found.values()))

        # ---- a pig with a name; an armor stand that was posed and dressed.
        got = run_command(a, 'summon pig 8.5 -60 12.5 {CustomName:"Bob",CustomNameVisible:1b,NoAI:1b,Silent:1b,Glowing:1b,'
                             'Tags:["x","y","x"],Rotation:[90f,0f],data:{from:"a test"},foo:1b,Fire:20000s}')
        assert len(got["said"]) == 1 and got["said"][0]["translate"] == "commands.summon.success", got
        assert shown(got["said"][0]["with"][0]) == "Bob"                    # it is called by its name
        run_command(a, 'summon armor_stand 10.5 -60 12.5 {ShowArms:1b,NoBasePlate:1b,Invisible:1b,Pose:{Head:[10f,20f,30f],'
                       'Body:[0f,0f,0f]},equipment:{head:{id:"diamond_helmet",components:{damage:5}},mainhand:{id:"stone",count:3}}}')
        settle(a)
        looks(a)
        assert data("@e[type=pig,limit=1]", "CustomName") == '"Bob"' and data("@e[type=pig,limit=1]", "Tags") in ('["x", "y"]', '["y", "x"]')
        assert data("@e[type=pig,limit=1]", "NoAI") == "1b" and data("@e[type=pig,limit=1]", "data") == '{from: "a test"}'
        burning = int(data("@e[type=pig,limit=1]", "Fire")[:-1])            # (it burns down a tick at a time, and nothing hurts it)
        assert 19000 < burning < 20000, burning
        assert data("@e[tag=y,limit=1]", "Rotation") == "[90.0f, 0.0f]"              # ...and found by its tag, and by its name
        assert data("@e[name=Bob,limit=1]", "Silent") == "1b"
        assert data("@e[type=armor_stand,limit=1]", "Pose") == "{Head: [10.0f, 20.0f, 30.0f]}"
        assert data("@e[type=armor_stand,limit=1]", "equipment.head.components") == '{"minecraft:damage": 5}'
        assert run_command(a, "data get entity @e[tag=nope,limit=1]")["said"] == [failure(tr("argument.entity.notfound.entity"))]

        # ---- what this server cannot make is refused, and nothing appears.
        before = len(a.entities)
        got = run_command(a, "summon horse 8.5 -60 14.5 {Age:-100," + NO_SPEED + "}")
        assert got["said"] == [failure("Mobs that are not grown up are not supported by this server yet")], got
        got = run_command(a, "summon armor_stand 8.5 -60 14.5 {Small:1b}")
        assert got["said"] == [failure("Armor stands that are small or markers are not supported by this server yet")], got
        got = run_command(a, 'summon pig 8.5 -60 14.5 {CustomName:{selector:"@a"}}')
        assert got["said"] == [failure("Names with parts of a text this server does not read are not supported by this server yet")], got
        settle(a)
        assert len(a.entities) == before

        # ---- an item that is something, and that nobody picks up; a fuse; a block that falls.
        run_command(a, 'summon item 8.5 -60 15.5 {Item:{id:"diamond",count:3,components:{rarity:"epic"}},PickupDelay:32767}')
        run_command(a, "summon tnt 12.5 -58 15.5 {fuse:2000s,NoGravity:1b}")
        run_command(a, "summon cow 6.5 -58 12.5 {NoGravity:1b}")     # what moves, told not to fall: it stays in the air
        settle(a, ticks=6)
        assert one(of_type(a, "kTnt")).pos == (12.5, -58.0, 15.5) and one(of_type(a, "kCow")).pos == (6.5, -58.0, 12.5)
        item = one(of_type(a, "kItem"))
        assert item.data[D_ITEM][1] == (I["kDiamond"], 3, {"kRarity": 3}), item.data
        assert a.slots == [None] * 46                                       # never picked up
        tnt = one(of_type(a, "kTnt"))
        assert 1900 < tnt.data[mc._constants("entities.hpp", "primed_tnt")["kFuse"]][1] <= 2000, tnt.data
        run_command(a, "kill @e[type=tnt]")

        # ---- and all of it is there when the server is.
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = Server(EXE, world=world)
        c = srv.client()
        join(c, "Carol", view=3)
        c.send("player_loaded")
        settle(c, ticks=6)
        looks(c)
        make_op(srv, c, "Carol")
        said = run_command(c, "data get entity @e[type=pig,limit=1] Fire")["said"]
        assert 18000 < int(shown(said[0]["with"][-1])[:-1]) < burning, said    # the fire it was on, burnt further down
        assert one(of_type(c, "kItem")).data[D_ITEM][1] == (I["kDiamond"], 3, {"kRarity": 3})
        assert one(of_type(c, "kCow")).pos == (6.5, -58.0, 12.5)   # ...and still does
        assert srv.stop() == 0, srv.read_log()
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def spawn_eggs(srv: Server):
    """A spawn egg on a block makes what its entity_data names, where vanilla puts it: on top of the
    block that was clicked, beside it, into a plant - coming down on a slab, on a fence - looking a
    way of its own, with the stack's name and custom data and the egg's own tag on it; an egg of
    nothing, or of what this server cannot make, makes nothing; a falling block's tag is an
    operator's to give. use_item is acknowledged and turns whoever holds something; an egg used so
    at a source of water makes its mob in the water. (What a vanilla
    server makes of the same eggs is compared by tools/vanilla/command_probe.py, section eggs.)"""
    a, b = srv.client(), srv.client()
    join(a, "Alice", view=3)
    join(b, "Bob", view=3)
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    settle(a, b)
    make_op(srv, a, "Alice")
    NAME, OPTIONAL_TEXT = mc.DATA["kCustomName"], mc.SERIALIZER["kOptionalComponent"]
    MOB = mc._constants("entities.hpp", "mob")
    seq = [0]

    def egg(line: str | None = None) -> None:
        """In Alice's hand: a pig's egg, or what /give makes of `line`."""
        give(a, 36, 0, 0)
        if line is None:
            give(a, 36, I["kPigSpawnEgg"], 1)
        else:
            run_command(a, f"give @s {line}")

    def use(c: Client, pos: tuple, face: int, cursor: tuple = (0.5, 1.0, 0.5)) -> dict:
        """`c` clicks a face of a block: what Bob was shown appear meanwhile, {entity id: Entity}."""
        collect(b)  # what Bob was told before, taken first: a /kill frees ids, which the next entity gets
        before = set(b.entities)
        seq[0] += 1
        click(c, pos, face, seq=seq[0], cursor=cursor)
        collect(c)
        if c is not b:
            collect(b)
        return {i: e for i, e in b.entities.items() if i not in before}

    def one(found: dict):
        assert len(found) == 1, found
        return next(iter(found.values()))

    def data(selector: str, path: str) -> str:
        said = run_command(a, f"data get entity {selector} {path}")["said"]
        assert len(said) == 1 and "with" in said[0], said
        return shown(said[0]["with"][-1])

    def acks(c: Client, ticks: int = 2) -> list:
        """Let `ticks` server ticks pass: the block_changed_acks they brought."""
        out = []
        for i in range(ticks):
            token = 0xACC000 + i
            c.send("ping_request", struct.pack(">q", token))
            while True:
                name, r = c.recv()
                if name == "pong_response":
                    assert r.i64() == token
                    break
                if name == "block_changed_ack":
                    out.append(r.varint())
                else:
                    assert name in ("block_update", "section_blocks_update", "light_update", "player_info_update"), f"unexpected {name}"
        return out

    # ---- on top of the grass, south of Alice: in the middle of the block above, looking a way
    # of its own with its head the same way - and Bob sees her arm swing.
    egg()
    mark = len(b.entity_log)
    pig = one(use(a, (8, -61, 11), 1))
    assert pig.type == mc.ENTITY_TYPE["kPig"] and pig.spawned[0] == (8.5, -60.0, 11.5), (pig.type, pig.spawned)
    # (The head as an angle packed into a byte, Mth.packDegrees; the yaw may have come in full since.)
    assert pig.pitch == 0 and pig.head == math.floor(pig.yaw * 256 / 360), (pig.yaw, pig.head)
    assert any(n == "swing_animation" and eid == a.entity_id for n, eid, _ in b.entity_log[mark:]), b.entity_log[mark:]
    heads = [pig.head]
    # ...against the side of a stone: beside it, on the ground.
    run_command(a, "setblock 11 -60 11 stone")
    pig = one(use(a, (11, -60, 11), 4, cursor=(0.0, 0.5, 0.5)))
    assert pig.spawned[0] == (10.5, -60.0, 11.5), pig.spawned
    heads.append(pig.head)
    # ...on top of a bottom slab and of a fence: it comes down on them.
    run_command(a, "setblock 8 -60 13 stone_slab")
    pig = one(use(a, (8, -60, 13), 1))
    assert pig.spawned[0] == (8.5, -59.5, 13.5), pig.spawned
    heads.append(pig.head)
    run_command(a, "setblock 6 -60 13 oak_fence")
    pig = one(use(a, (6, -60, 13), 1))
    assert pig.spawned[0] == (6.5, -58.5, 13.5), pig.spawned
    heads.append(pig.head)
    # ...into a plant, which stops nothing: where the plant is.
    run_command(a, "setblock 10 -60 13 short_grass")
    pig = one(use(a, (10, -60, 13), 1, cursor=(0.5, 0.5, 0.5)))
    assert pig.spawned[0] == (10.5, -60.0, 13.5), pig.spawned
    heads.append(pig.head)
    assert len(set(heads)) > 1, heads     # a way drawn at random each time
    run_command(a, "kill @e[type=pig]")

    # ---- what the stack says: a name, and custom data, which become the pig's.
    egg('pig_spawn_egg[custom_name="Bob",custom_data={a:1}]')
    pig = one(use(a, (8, -61, 11), 1))
    assert pig.data[NAME] == (OPTIONAL_TEXT, "Bob"), pig.data
    assert data("@e[type=pig,limit=1]", "data") == "{a: 1}"
    run_command(a, "kill @e[type=pig]")
    # ...and the egg's own tag over that: the data merged, its rotation instead of a random one.
    egg('pig_spawn_egg[custom_name="Bob",custom_data={a:1},entity_data={id:"minecraft:pig",NoAI:1b,Rotation:[90f,0f],'
        'data:{b:2}}]')
    pig = one(use(a, (8, -61, 11), 1))
    assert pig.yaw == 90.0 and pig.head == 64, (pig.yaw, pig.head)
    assert pig.data[NAME] == (OPTIONAL_TEXT, "Bob") and pig.data[MOB["kMobFlags"]] == (BYTE, 1), pig.data   # NoAI
    assert data("@e[type=pig,limit=1]", "data") == "{a: 1, b: 2}"
    run_command(a, "kill @e[type=pig]")
    # ...where it puts it: Pos.
    egg('pig_spawn_egg[entity_data={id:"minecraft:pig",Pos:[12.5d,-60d,6.5d]}]')
    assert one(use(a, (8, -61, 11), 1)).spawned[0] == (12.5, -60.0, 6.5)
    run_command(a, "kill @e[type=pig]")
    # ...another type.
    egg('pig_spawn_egg[entity_data={id:"minecraft:cow"}]')
    assert one(use(a, (8, -61, 11), 1)).type == mc.ENTITY_TYPE["kCow"]
    run_command(a, "kill @e[type=cow]")
    # ...none at all, a baby of a kind whose young there are none of (another body to the physics), no place:
    # nothing, and no swing.
    for line in ("pig_spawn_egg[!entity_data]", 'pig_spawn_egg[entity_data={id:"minecraft:horse",Age:-100}]',
                 'pig_spawn_egg[entity_data={id:"minecraft:pig",Pos:[1d,2d]}]'):
        egg(line)
        mark = len(b.entity_log)
        assert use(a, (8, -61, 11), 1) == {}, line
        assert not any(n == "swing_animation" for n, _, _ in b.entity_log[mark:]), line

    # ---- a falling block's tag only an operator's egg puts on it: Bob's egg of floating stone
    # makes a block of sand that falls and lands; Alice's, the stone, and it floats.
    stone = varint(mc.ENTITY_TYPE["kFallingBlock"]) + mc.nbt({"BlockState": {"Name": "minecraft:stone"}, "NoGravity": mc.Byte(1)})
    b.send("set_creative_mode_slot", struct.pack(">h", 36) + mc.item_stack(I["kPigSpawnEgg"], 1, {"kEntityData": stone}))
    seq[0] += 1
    click(b, (6, -61, 8), 1, seq=seq[0])
    landed = collect(b, ticks=5)
    assert landed.get((6, -60, 8)) == mc.BLOCK["kSand"], landed
    egg('pig_spawn_egg[entity_data={id:"minecraft:falling_block",BlockState:{Name:"minecraft:stone"},NoGravity:1b}]')
    fell = one(use(a, (10, -61, 6), 1))
    assert fell.type == mc.ENTITY_TYPE["kFallingBlock"] and fell.object_data == mc.BLOCK["kStone"], (fell.type, fell.object_data)

    # ---- use_item (an egg into the air): acknowledged; Alice turns for Bob, and nothing appears.
    egg()
    collect(b)
    before = set(b.entities)
    a.send("use_item", varint(0) + varint(500) + struct.pack(">ff", 45.0, 0.0))
    assert acks(a) == [500]
    collect(b)
    assert b.entities[a.entity_id].yaw == 45.0 and set(b.entities) == before
    # ---- ...and at water (SpawnEggItem.use): the look is stopped by a source, and the pig is made
    # in that block, at its bottom - as add_entity says, before a tick moved it.
    cell = tuple(math.floor(v) for v in b.entities[a.entity_id].pos)
    run_command(a, "setblock ~ ~ ~ water")
    collect(b)
    before = set(b.entities)
    a.send("use_item", varint(0) + varint(502) + struct.pack(">ff", 45.0, 90.0))
    assert acks(a) == [502]
    collect(b)
    made = [e for i, e in b.entities.items() if i not in before]
    assert len(made) == 1 and made[0].type == mc.ENTITY_TYPE["kPig"], made
    assert made[0].spawned[0] == (cell[0] + 0.5, float(cell[1]), cell[2] + 0.5), (made[0].spawned, cell)
    run_command(a, "kill @e[type=pig]", ticks=25)       # (it dies for twenty ticks, and is gone)
    # A block that only holds water is no LiquidBlock: the look meets it, and nothing is made.
    run_command(a, "setblock ~ ~ ~ oak_slab[waterlogged=true]")
    collect(b)
    before = set(b.entities)
    a.send("use_item", varint(0) + varint(503) + struct.pack(">ff", 45.0, 90.0))
    assert acks(a) == [503]
    collect(b)
    assert set(b.entities) == before
    run_command(a, "setblock ~ ~ ~ air")
    # With nothing in hand: acknowledged all the same, but it turns nobody.
    give(a, 36, 0, 0)
    a.send("use_item", varint(0) + varint(501) + struct.pack(">ff", -90.0, 0.0))
    assert acks(a) == [501]
    collect(b)
    assert b.entities[a.entity_id].yaw == 45.0


@test()
def pick_entity(srv: Server):
    """The middle click on an entity: a mob gives its spawn egg and an armor stand its item, into the
    hand as a picked block is; an item on the ground, a mob out of reach, an id of nothing give nothing."""
    c = srv.client()
    join(c, "Alice", view=3)
    c.send("player_loaded")
    settle(c)
    make_op(srv, c, "Alice")
    run_command(c, "summon pig 8.5 -60 11.5 {" + NO_SPEED + "}")
    run_command(c, "summon armor_stand 10.5 -60 8.5")
    run_command(c, 'summon item 6.5 -60 8.5 {Item:{id:"diamond",count:1},PickupDelay:32767}')
    run_command(c, "summon pig 8.5 -60 20.5 {" + NO_SPEED + "}")        # twelve blocks away: out of reach
    settle(c)
    pigs = sorted(of_type(c, "kPig").values(), key=lambda e: e.spawned[0][2])
    near, far = pigs[0].id, pigs[1].id
    stand, item = next(iter(of_type(c, "kArmorStand"))), next(iter(of_type(c, "kItem")))

    def pick(eid: int) -> list:
        mark = len(c.menu_log)
        c.send("pick_item_from_entity", varint(eid) + b"\x00")
        settle(c, ticks=2)
        return c.menu_log[mark:]

    assert pick(near) == [("set_held_slot", 0), ("container_set_slot", 36, plain("kPigSpawnEgg"))]
    assert pick(near) == [("set_held_slot", 0)]                 # in hand already: only the answer
    got = pick(stand)
    assert got and got[0][0] == "set_held_slot" and c.slots[36 + c.held_slot] == plain("kArmorStand"), got
    assert pick(item) == [] and pick(far) == [] and pick(4000) == []


# What the jar's LootTable.fill puts into 27 empty slots (tools/mcgen/extract/WorldgenLoot.java with
# WORLDGEN_TEXTS: its own text of every slot, copied here by hand - never what this server made):
# minecraft:chests/simple_dungeon by the seed 6334925817008931499...
DUNGEON_SEED = 6334925817008931499
DUNGEON_BY_SEED = {0: ("kRottenFlesh", 1), 1: ("kRottenFlesh", 1), 4: ("kIronHorseArmor", 1), 7: ("kRottenFlesh", 1), 8: ("kString", 3),
                   9: ("kGunpowder", 1), 10: ("kEnchantedBook", 1), 11: ("kCoal", 3), 12: ("kGunpowder", 1), 15: ("kCoal", 1),
                   17: ("kString", 1), 19: ("kString", 1), 21: ("kString", 1), 24: ("kString", 1), 25: ("kRottenFlesh", 1),
                   26: ("kIronHorseArmor", 1)}
# ...and by the sequence of the world whose seed is 20261123, twice in a row: what two chests without
# a seed hold, the first that is looked into and the next.
DUNGEON_BY_SEQUENCE = (
    {0: ("kGunpowder", 1), 1: ("kNameTag", 1), 2: ("kRedstone", 1), 3: ("kLeather", 2), 4: ("kString", 1), 6: ("kString", 1),
     8: ("kString", 1), 11: ("kString", 1), 12: ("kString", 1), 13: ("kString", 1), 14: ("kString", 1), 15: ("kRedstone", 1),
     19: ("kString", 1), 20: ("kLeather", 2), 22: ("kLeather", 1), 24: ("kGunpowder", 1), 26: ("kLeather", 1)},
    {0: ("kGoldIngot", 1), 1: ("kRottenFlesh", 5), 2: ("kBread", 1), 3: ("kBone", 1), 4: ("kIronIngot", 3), 5: ("kIronHorseArmor", 1),
     6: ("kWheat", 1), 9: ("kWheat", 1), 10: ("kRottenFlesh", 1), 12: ("kIronIngot", 1), 13: ("kLeather", 1), 14: ("kRottenFlesh", 1),
     17: ("kWheat", 1), 18: ("kRottenFlesh", 1), 19: ("kLeather", 1), 21: ("kRottenFlesh", 1), 23: ("kBone", 1), 25: ("kLeather", 2),
     26: ("kMusicDisc13", 1)})


def holds(window: dict, want: dict) -> bool:
    """The 27 slots of a chest's screen are these stacks (item and count; what a stack carries is the caller's to look at)."""
    got = {slot: (stack[0], stack[1]) for slot, stack in enumerate(window["slots"][:27]) if stack is not None}
    return got == {slot: (I[item], count) for slot, (item, count) in want.items()}


@test()
def a_chest_is_filled_from_its_loot_table():
    """A chest that names a loot table (RandomizableContainer) says so until somebody looks: then it is
    filled as vanilla fills it - by its seed, or by the world's sequence of that table, which goes
    on from chest to chest and across a restart - and holds stacks like any other. A spectator is
    not shown it; breaking it spills what the table made; an item that names a table makes such a chest."""
    world = tempfile.mkdtemp(prefix="world-loot-")
    srv = None
    table = '"minecraft:chests/simple_dungeon"'
    seeded, kept, first, second, spilled, placed = (8, -60, 12), (10, -60, 12), (12, -60, 12), (6, -60, 12), (8, -60, 14), (10, -60, 14)

    def said_of(pos: tuple) -> str:
        at = len(srv.read_log())
        srv.console("data get block %d %d %d" % pos)
        return srv.wait_log("%d, %d, %d has the following block data" % pos, since=at)[at:]

    def look_into(c: Client, pos: tuple, seq: int) -> dict:
        click(c, pos, 1, seq=seq)
        collect(c)
        assert c.window and c.window["type"] == "kGeneric9x3", c.window
        return c.window

    try:
        srv = Server(EXE, world=world, level_seed=20261123)
        a, b = srv.client(), srv.client()
        join(a, "Alice")
        join(b, "Bob")
        a.expect("player_info_update")
        for cl in (a, b):
            cl.send("player_loaded")
        settle(a, b)
        for pos in (seeded, kept, spilled):
            srv.console("setblock %d %d %d chest{LootTable:%s,LootTableSeed:%dL}" % (*pos, table, DUNGEON_SEED))
        for pos in (first, second):
            srv.console("setblock %d %d %d chest{LootTable:%s,Items:[{Slot:0b,id:\"stone\"}]}" % (*pos, table))
        collect(a), collect(b)
        # Unopened it is its table and its seed, and nothing else: what a tag says it holds beside a table is not read.
        said = said_of(seeded)
        assert f"LootTable: {table}" in said and f"LootTableSeed: {DUNGEON_SEED}L" in said and "Items" not in said, said
        said = said_of(first)
        assert f"LootTable: {table}" in said and "LootTableSeed" not in said and "Items" not in said, said

        # A spectator is told that it cannot look, and the chest stays as it was.
        srv.console("gamemode spectator Bob")
        mode_packets(a), mode_packets(b)
        settle(a, b)
        mark = len(b.chat)
        click(b, seeded, 1, seq=1)
        collect(b)
        assert b.window is None and b.chat[mark:] == [("system", {"color": "red", "translate": "container.spectatorCantOpen"}, True)], b.chat[mark:]
        assert f"LootTable: {table}" in said_of(seeded)

        # Alice looks: what the table makes by that seed, where LootTable.fill puts it.
        w = look_into(a, seeded, 1)
        assert holds(w, DUNGEON_BY_SEED), w["slots"][:27]
        book = w["slots"][10]
        assert list(book[2]) == ["kStoredEnchantments"] and list(book[2]["kStoredEnchantments"].values()) == [1], book   # knockback I
        close_window(a)
        said = said_of(seeded)
        assert "LootTable" not in said and 'id: "minecraft:enchanted_book"' in said and 'Slot: 26b' in said, said
        # ...and now the spectator may look as well: it is a chest of stacks.
        click(b, seeded, 1, seq=2)
        collect(b)
        assert b.window and holds(b.window, DUNGEON_BY_SEED), b.window
        close_window(b)

        # Without a seed: the world's sequence of the table - this chest first.
        w = look_into(a, first, 2)
        assert holds(w, DUNGEON_BY_SEQUENCE[0]), w["slots"][:27]
        close_window(a)

        # Broken unopened, it spills what the table made (Containers.dropContents asks for each stack).
        a.send("player_action", varint(0) + mc.pack_block_pos(*spilled) + b"\x01" + varint(3))
        collect(a, ticks=4)
        lying: dict = {}
        for e in of_type(a, "kItem").values():
            item, count, _ = e.data[mc.ITEM_DATA["kItem"]][1]
            lying[item] = lying.get(item, 0) + count
        want: dict = {}
        for item, count in DUNGEON_BY_SEED.values():
            want[I[item]] = want.get(I[item], 0) + count
        assert lying == want, (lying, want)
        srv.console("kill @e[type=item]")
        collect(a)

        # An item that names a table (CONTAINER_LOOT) makes a chest that names it.
        srv.console('give Alice chest[container_loot={loot_table:%s,seed:%dL}]' % (table, DUNGEON_SEED))
        collect(a)
        click(a, (placed[0], placed[1] - 1, placed[2]), 1, seq=4)
        collect(a)
        said = said_of(placed)
        assert f"LootTable: {table}" in said and f"LootTableSeed: {DUNGEON_SEED}L" in said, said
        assert holds(look_into(a, placed, 5), DUNGEON_BY_SEED)
        close_window(a)

        # The server stops and starts: a chest nobody looked into still names its table, and the
        # sequence goes on where it was.
        assert srv.stop() == 0, srv.read_log()
        with open(os.path.join(world, "world.json")) as f:
            assert list(json.load(f)["random_sequences"]) == ["minecraft:chests/simple_dungeon"]
        os.unlink(srv.log.name)
        srv = Server(EXE, world=world)
        a = srv.client()
        join(a, "Alice")
        a.send("player_loaded")
        settle(a)
        said = said_of(kept)
        assert f"LootTable: {table}" in said and f"LootTableSeed: {DUNGEON_SEED}L" in said and "Items" not in said, said
        assert holds(look_into(a, kept, 1), DUNGEON_BY_SEED)
        close_window(a)
        assert holds(look_into(a, seeded, 2), DUNGEON_BY_SEED)       # ...and one that was looked into holds what it held
        close_window(a)
        w = look_into(a, second, 3)
        assert holds(w, DUNGEON_BY_SEQUENCE[1]), w["slots"][:27]
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
    finally:
        if srv:
            srv.stop()   # (whatever went wrong: no server is left behind)
        shutil.rmtree(world, ignore_errors=True)


@test(heavy=True)
def a_treasure_map_leads_to_the_treasure():
    """A chest whose loot table makes a map (ExplorationMapFunction) opens when the place is found, and holds
    the map: a stack that names it and carries its mark. Whoever carries the map is told what it shows - the
    waters of a place nobody was at (MapItem.renderBiomePreviewMap), the mark, itself - and who holds it
    draws the world on it. The map is kept with the world. (Where it leads and what it shows first are a
    vanilla server's for this seed: tools/vanilla/map_probe.py.)"""
    world = tempfile.mkdtemp(prefix="world-map-")
    srv = None
    try:
        srv = Server(EXE, world=world, level_type="minecraft:normal", level_seed=20261123)
        srv.console("tick freeze")          # (water that an aquifer left standing would run, and say so)
        srv.wait_log("The game is frozen")
        c = srv.client()
        j = join(c, "Alice", view=4)
        c.send("player_loaded")
        collect(c, ticks=4)
        x, y, z = (int(math.floor(v)) for v in j["teleport"]["pos"])
        chest = (x, y + 2, z + 1)
        srv.console('setblock %d %d %d chest{LootTable:"minecraft:chests/shipwreck_map",LootTableSeed:5L}' % chest)
        collect(c)
        click(c, chest, 2, seq=1)
        for _ in range(400):                # (the search is a worker's: the screen comes when it is back)
            collect(c, ticks=1)
            if c.window:
                break
        assert c.window and c.window["type"] == "kGeneric9x3", c.window
        maps = [(slot, s) for slot, s in enumerate(c.window["slots"][:27]) if s and s[0] == I["kBuriedTreasureMap"]]
        assert len(maps) == 1, c.window["slots"][:27]
        slot, (_, count, components) = maps[0]
        # The buried treasure nearest to the chest - the one a_structure_is_in_the_world digs out - under a red cross.
        assert count == 1 and components == {"kMapId": 0, "kMapDecorations": {"+": {"type": "minecraft:red_x", "x": -295.0, "z": 57.0,
                                                                                 "rotation": 180.0}}}, components
        assert sum(1 for s in c.window["slots"][:27] if s) == 10, c.window["slots"][:27]
        menu_click(c, slot, 0, QUICK_MOVE)      # into the last place of the hotbar: carried, not held
        collect(c, ticks=2)
        close_window(c)
        collect(c, ticks=12)
        m = c.maps[0]
        # A map of two blocks a point, whose middle is (-192, 64): the cross (red_x is the 27th kind) a little north-west
        # of... the treasure, and Alice at its edge of nothing - she stands on it.
        assert (m["scale"], m["locked"]) == (1, False), m
        assert (26, -102, -6, 8, None) in m["marks"] and len(m["marks"]) == 2 and m["marks"][0][0] == 0, m["marks"]
        # What a vanilla server's map of the place shows before anybody held it: 6578 points, orange water and brown shores.
        shown: dict = {}
        for color in m["colors"]:
            shown[color] = shown.get(color, 0) + 1
        assert shown == {0: 9806, 60: 2722, 61: 2491, 62: 1088, 63: 1, 107: 206, 105: 70}, shown
        before = bytes(m["colors"])
        # Held, it is drawn on: the ground around her, which is neither orange nor brown.
        c.send("set_carried_item", struct.pack(">h", 8))
        collect(c, ticks=40)
        drawn = sum(1 for a, b in zip(before, m["colors"]) if a != b)
        assert drawn > 500 and any(color >> 2 not in (0, 15, 26) for color in m["colors"]), drawn
        c.send("set_carried_item", struct.pack(">h", 0))
        collect(c, ticks=3)
        held = bytes(m["colors"])
        # A second chest of the kind: the same treasure (these maps pass over none), on a map of its own.
        other = (x, y + 2, z - 1)
        srv.console('setblock %d %d %d chest{LootTable:"minecraft:chests/shipwreck_map",LootTableSeed:6L}' % other)
        collect(c)
        click(c, other, 3, seq=2)
        for _ in range(400):
            collect(c, ticks=1)
            if c.window:
                break
        again = [s for s in c.window["slots"][:27] if s and s[0] == I["kBuriedTreasureMap"]]
        assert len(again) == 1 and again[0][2]["kMapId"] == 1 and again[0][2]["kMapDecorations"] == components["kMapDecorations"], again
        close_window(c)

        # The server stops and starts: the world knows how many maps it has, and the map shows what it showed.
        assert srv.stop() == 0, srv.read_log()
        with open(os.path.join(world, "world.json")) as f:
            assert json.load(f)["last_map"] == 1
        assert sorted(os.listdir(os.path.join(world, "maps"))) == ["0.bin", "1.bin"]
        os.unlink(srv.log.name)
        srv = Server(EXE, world=world, level_type="minecraft:normal")
        srv.console("tick freeze")
        srv.wait_log("The game is frozen")
        c = srv.client()
        join(c, "Alice", view=4)
        c.send("player_loaded")
        collect(c, ticks=12)
        assert c.slots[44] and c.slots[44][0] == I["kBuriedTreasureMap"], c.slots[36:45]
        assert bytes(c.maps[0]["colors"]) == held and (26, -102, -6, 8, None) in c.maps[0]["marks"], c.maps[0]["marks"]
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
    finally:
        if srv:
            srv.stop()   # (whatever went wrong: no server is left behind)
        shutil.rmtree(world, ignore_errors=True)


@test()
def the_world_is_kept():
    """What was built is there when the server starts again: every chunk a client is sent is the
    same bytes as before - blocks, heightmaps, light, block entities - a chest holds what it
    held, and what lay on the ground lies there."""
    world = tempfile.mkdtemp(prefix="world-kept-")
    srv = None
    try:
        srv = Server(EXE, world=world, level_seed="Glacier")
        a = srv.client()
        ja = join(a, "Alice", view=3)
        # The world's seed is the one it was made with (WorldOptions.parseSeed: a word is its hashCode).
        assert text_seed("Glacier") == 1772835215 and ja["login"]["seed"] == hashed_seed(1772835215), ja["login"]
        a.send("player_loaded")
        settle(a)
        made = build_something(a)
        made |= build_more(a)
        # What redstone keeps beside its blocks: the slots of a crafter that are shut, what a comparator gives.
        srv.console('setblock 40 -60 40 crafter{disabled_slots:[I;1,7],Items:[{Slot:0b,id:"minecraft:stone",count:3}]}')
        srv.console('setblock 44 -60 40 barrel{Items:[{Slot:0b,id:"minecraft:stone",count:64}]}')
        srv.console("setblock 44 -60 41 comparator[facing=north]")
        srv.console("setblock 44 -60 42 redstone_wire")
        # A shelf: what it holds is in its chunk's packet.
        srv.console('setblock 46 -60 40 oak_shelf{Items:[{Slot:2b,id:"minecraft:stone",count:3}]}')
        # What is a few stacks and a few numbers: a chiseled bookshelf and the slot touched last, a campfire that is
        # out and how far what lies on it had cooked, a jukebox in the middle of its song.
        srv.console('setblock 48 -60 40 chiseled_bookshelf[slot_4_occupied=true]{Items:[{Slot:4b,id:"minecraft:book",count:1}],'
                    'last_interacted_slot:4}')
        srv.console('setblock 50 -60 40 campfire[lit=false]{Items:[{Slot:2b,id:"minecraft:beef",count:1}],'
                    'CookingTimes:[I;0,0,0,0],CookingTotalTimes:[I;0,0,600,0]}')
        srv.console('setblock 52 -60 40 jukebox[has_record=true]{RecordItem:{id:"minecraft:music_disc_13",count:1},'
                    'ticks_since_song_started:100L}')
        # ...a brewing stand in the middle of a brew that has nothing to finish it with (its reagent is none: the
        # numbers stand), and a lectern open at its second page.
        srv.console('setblock 54 -60 40 brewing_stand{BrewTime:0,Fuel:7,total_fuel:20,Items:[{Slot:4b,id:"minecraft:blaze_powder",'
                    'count:2}]}')
        srv.console('setblock 56 -60 40 lectern[has_book=true]{Book:{id:"minecraft:writable_book",components:{'
                    '"minecraft:writable_book_content":{pages:["a","b","c"]}}},Page:1}')
        # A sculk catalyst with two charges on their way - ones that wait so long that they change nothing here.
        srv.console('setblock 34 -60 40 sculk_catalyst{cursors:[{pos:[I;34,-59,44],charge:30,update_delay:1000000,'
                    'facings:["down","north"]},{pos:[I;36,-60,44],charge:1000,update_delay:1000000,decay_delay:0}]}')
        collect(a, ticks=6)
        # Bob comes to look: his chunks are the world as it is now.
        b = srv.client()
        join(b, "Bob", view=3)
        a.expect("player_info_update")
        settle(b, a, ticks=30)              # the stone has come to rest
        before = frames(b)
        # (The frames hold the light as well; two values by hand: beside the glowstone, and across the border.)
        assert mc.light_get(b.chunks[(0, 0)]["light"]["block"][1], 14, 4, 8) == 14
        assert mc.light_get(b.chunks[(1, 0)]["light"]["block"][1], 0, 4, 8) == 14
        stone = the_stone(b)
        where = stone.pos
        # Alice herself: what she has left of it, and where she stands when the server stops.
        stood, looked = (5.25, -60.0, 6.75), (90.0, 10.0)
        a.send("move_player_pos_rot", struct.pack(">dddffB", *stood, *looked, 1))
        hers = list(server_menu(a))
        assert any(hers), hers
        # A mob with attributes of its own - a gravity, and more health than its kind with a modifier
        # on top - and one that was made as mobs are, with what it drew for itself.
        srv.console('summon pig 20.5 -60 20.5 {Tags:["kept"],PersistenceRequired:1b,Health:33f,attributes:['
                    '{id:"minecraft:gravity",base:0.02d},{id:"minecraft:max_health",base:40d,modifiers:['
                    '{id:"test:more",amount:0.5d,operation:"add_multiplied_base"}]}]}')
        srv.console("summon cow 22.5 -60 20.5")
        # ...and one with effects: slow for ever, and hard to hurt without showing it.
        srv.console('summon sheep 24.5 -60 20.5 {Tags:["dazed"],NoAI:1b,Glowing:1b}')
        srv.console("effect give @e[tag=dazed] minecraft:slowness infinite 2")
        srv.console("effect give @e[tag=dazed] minecraft:resistance infinite 1 true")
        srv.console("effect give @e[tag=dazed] minecraft:glowing 1")
        # ...and experience on the ground, far from anybody: four orbs of seventeen in one, a while old.
        srv.console("summon experience_orb 30.5 -60 30.5 {Value:17,Count:4,Age:100}")
        # ...and what flies: an arrow in the ground - somebody's, critical, to be picked up, a while there - and a
        # snowball that hangs where it is.
        srv.console("summon arrow 32.5 -59.95 32.5 {inGround:1b,pickup:1b,damage:3.5d,crit:1b,life:50s,Owner:[I;1,2,3,4],"
                    "LeftOwner:1b,Fire:300s}")
        srv.console("summon snowball 34.5 -58 34.5 {NoGravity:1b,Owner:[I;5,6,7,8]}")
        settle(a, ticks=3)
        srv.console("data get entity @e[type=cow,limit=1] attributes")
        cows = re.search(r"Cow has the following entity data: (.*)", srv.wait_log("Cow has the following entity data")).group(1)
        assert "minecraft:random_spawn_bonus" in cows and "minecraft:movement_speed" in cows, cows
        # ...and what time it is: a clock that was set and stopped, the ticks of the world.
        srv.console("time pause")
        srv.console("time set 5000")
        srv.wait_log("to 5000 tick")
        settle(a, ticks=2)
        ticks_before = a.game_time
        assert a.clocks[OVERWORLD] == (5000, 0.0, 0.0) and ticks_before > 30, (a.clocks, ticks_before)
        the_ends = a.time_log[0][1][THE_END][0] - a.time_log[0][0]
        # ...and the way a newcomer faces where the world begins (its place stays where players appear).
        srv.console("setworldspawn 8 -60 8 90 -20")
        srv.wait_log("Set the world spawn point to 8, -60, 8")
        assert srv.stop() == 0, srv.read_log()
        assert "world saved" in srv.read_log()
        os.unlink(srv.log.name)
        assert os.path.exists(os.path.join(world, "world.json")) and os.path.exists(os.path.join(world, "session.lock"))
        regions = os.listdir(os.path.join(world, "chunks", "minecraft", "overworld"))
        assert regions and all(re.fullmatch(r"r\.-?\d+\.-?\d+\.rgn", name) for name in regions), regions

        srv = Server(EXE, world=world, level_seed=7)     # (a seed for a new world: this one has its own)
        assert "a new flat world" not in srv.read_log()
        c = srv.client()
        jc = join(c, "Carol", view=3)
        assert jc["login"]["seed"] == hashed_seed(1772835215), jc["login"]
        assert jc["spawn"] == ("minecraft:overworld", (8, -60, 8), 90.0, -20.0) and jc["teleport"]["rot"] == (90.0, -20.0), jc
        c.send("player_loaded")
        settle(c, ticks=6)
        after = frames(c)
        assert set(after) == set(before)
        differ = [pos for pos in before if before[pos] != after[pos]]
        assert not differ, f"chunks that came back different: {differ}"
        assert sorted(c.chunks[(0, 0)]["block_entities"]) == sorted([
            ((8, -60, 10), mc.BLOCK_ENTITY["kChest"], None), (made["smoker"], mc.BLOCK_ENTITY["kSmoker"], None),
            (made["barrel"], mc.BLOCK_ENTITY["kBarrel"], None)])
        srv.console("data get block 40 -60 40 disabled_slots")
        srv.wait_log("40, -60, 40 has the following block data: [I; 1, 7]")
        srv.console("data get block 44 -60 41 OutputSignal")
        srv.wait_log("44, -60, 41 has the following block data: 1")
        assert block_data(srv, (48, -60, 40), "last_interacted_slot") == "4"
        books = block_data(srv, (48, -60, 40), "Items")
        assert "Slot: 4b" in books and 'id: "minecraft:book"' in books and books.count("Slot") == 1, books
        assert block_data(srv, (50, -60, 40), "CookingTotalTimes") == "[I; 0, 0, 600, 0]"
        beef = block_data(srv, (50, -60, 40), "Items")
        assert "Slot: 2b" in beef and 'id: "minecraft:beef"' in beef and beef.count("Slot") == 1, beef
        assert block_data(srv, (54, -60, 40), "Fuel") == "7" and "minecraft:blaze_powder" in block_data(srv, (54, -60, 40), "Items")
        assert block_data(srv, (56, -60, 40), "Page") == "1" and "minecraft:writable_book" in block_data(srv, (56, -60, 40), "Book")
        song = block_data(srv, (52, -60, 40), "ticks_since_song_started")
        assert song.endswith("L") and 100 < int(song[:-1]) < 1000, song
        # The catalyst's charges are where they were, as much as they were, a few ticks nearer to their turn.
        srv.console("data get block 34 -60 40 cursors")
        charges = re.search(r"34, -60, 40 has the following block data: (.*)", srv.wait_log("34, -60, 40 has the following block data")).group(1)
        assert re.fullmatch(r'\[\{charge: 30, pos: \[I; 34, -59, 44\], update_delay: 999\d\d\d, facings: \["down", "north"\]\}, '
                            r'\{charge: 1000, pos: \[I; 36, -60, 44\], decay_delay: 0, update_delay: 999\d\d\d\}\]', charges), charges
        back = the_stone(c)
        assert near(back.pos, where), (back.pos, where)
        open_and_check_chest(c, made["chest"], 1)
        click(c, made["barrel"], 1, seq=2)
        assert collect(c)[made["barrel"]] == mc.BLOCK["kBarrel"] + 7    # mouth up, open
        assert c.window["title"] == {"translate": "container.barrel"} and c.window["slots"][0] == plain("kStone", 20)
        close_window(c)
        assert collect(c)[made["barrel"]] == mc.BLOCK["kBarrel"] + 8
        # The smoker burns on, at the speed of its coal: pork put into it now takes 100 ticks, as the beef did.
        give(c, 36, I["kPorkchop"])
        click(c, made["smoker"], 1, seq=3)
        collect(c)
        w = c.window
        assert w and w["type"] == "kSmoker" and w["data"][1] == 800 and w["data"][3] == 100 and 0 < w["data"][0] < 800, w
        menu_click(c, 0, 0, QUICK_MOVE)
        menu_click(c, 30, 0, QUICK_MOVE)
        settle(c)
        assert w["slots"][0] == plain("kPorkchop", 1) and w["data"][3] == 100, (w["slots"][:3], w["data"])
        close_window(c)
        settle(c)
        # The mobs are what they were: the attributes that were their own, the health under them,
        # the very bonus the cow had drawn.
        srv.console("data get entity @e[tag=kept,limit=1] attributes")
        pigs = re.search(r"Pig has the following entity data: (.*)", srv.wait_log("Pig has the following entity data")).group(1)
        assert pigs == ('[{id: "minecraft:gravity", base: 0.02d}, {id: "minecraft:max_health", modifiers: [{amount: 0.5d, '
                        'id: "test:more", operation: "add_multiplied_base"}], base: 40.0d}, '
                        '{id: "minecraft:movement_speed", base: 0.25d}]'), pigs
        srv.console("data get entity @e[tag=kept,limit=1] Health")
        srv.wait_log("Pig has the following entity data: 33.0f")
        srv.console("data get entity @e[type=cow,limit=1] attributes")
        assert re.search(r"Cow has the following entity data: (.*)", srv.wait_log("Cow has the following entity data")).group(1) == cows
        # The sheep has its effects, what they made of its speed - and glows by its tag, not by the
        # effect, which was over long ago.
        srv.console("data get entity @e[tag=dazed,limit=1] active_effects")
        effects = re.search(r"Sheep has the following entity data: (.*)", srv.wait_log("Sheep has the following entity data")).group(1)
        assert effects == ('[{duration: -1, show_icon: 1b, amplifier: 2b, id: "minecraft:slowness"}, '
                           '{duration: -1, show_icon: 0b, amplifier: 1b, id: "minecraft:resistance", show_particles: 0b}]'), effects
        srv.console("attribute @e[tag=dazed,limit=1] minecraft:movement_speed modifier value get minecraft:effect.slowness")
        srv.wait_log("value of modifier minecraft:effect.slowness on attribute Speed for entity Sheep is -0.4500")
        srv.console("data get entity @e[tag=dazed,limit=1] Glowing")
        srv.wait_log("Sheep has the following entity data: 1b")
        # The orb is what it was, and no younger.
        srv.console("data get entity @e[type=experience_orb,limit=1]")
        orb = re.search(r"Experience Orb has the following entity data: (.*)", srv.wait_log("Experience Orb has the following entity data")).group(1)
        assert "Value: 17s" in orb and "Count: 4" in orb and "Health: 5s" in orb and 100 < int(re.search(r"Age: (\d+)s", orb).group(1)) < 400, orb
        # ...and so are the arrow - in the ground still, burning as it did (one in the ground does not burn down) - and
        # the snowball.
        srv.console("data get entity @e[type=arrow,limit=1]")
        arrow = re.search(r"Arrow has the following entity data: (.*)", srv.wait_log("Arrow has the following entity data")).group(1)
        assert all(part in arrow for part in ("inGround: 1b", "pickup: 1b", "damage: 3.5d", "crit: 1b", "Owner: [I; 1, 2, 3, 4]",
                                              "LeftOwner: 1b", "HasBeenShot: 1b", "Fire: 300s", 'item: {count: 1, id: "minecraft:arrow"}',
                                              "Pos: [32.5d, -59.95d, 32.5d]")), arrow
        assert 50 < int(re.search(r"life: (\d+)s", arrow).group(1)) < 400, arrow
        srv.console("data get entity @e[type=snowball,limit=1]")
        ball = re.search(r"Snowball has the following entity data: (.*)", srv.wait_log("Snowball has the following entity data")).group(1)
        assert all(part in ball for part in ("NoGravity: 1b", "Owner: [I; 5, 6, 7, 8]", 'Item: {count: 1, id: "minecraft:snowball"}',
                                             "Pos: [34.5d, -58.0d, 34.5d]")), ball
        # Alice is back where she stood, with what she had; Bob too, and he had nothing.
        a = srv.client()
        ja = join(a, "Alice", view=3)
        assert ja["teleport"]["pos"] == stood and ja["teleport"]["rot"] == looked, ja["teleport"]
        assert a.slots == hers, (a.slots, hers)
        # The time went on from where it was: the overworld's clock stands where it was stopped,
        # the end's and the world's own ticks run on from what they had come to.
        now, clocks = a.time_log[0]
        assert clocks[OVERWORLD] == (5000, 0.0, 0.0) and clocks[THE_END] == (now + the_ends, 0.0, 1.0), (now, clocks)
        assert ticks_before <= now <= ticks_before + 400, (ticks_before, now)
        assert sorted(os.listdir(os.path.join(world, "playerstate"))) == sorted(player_file(n) for n in ("Alice", "Bob"))
        # ...and a world is one server's: a second one on it does not start.
        try:
            Server(EXE, world=world)
            raise AssertionError("two servers on one world")
        except RuntimeError as e:
            assert "in use by another server" in str(e), e
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
    finally:
        if srv:
            srv.stop()   # (whatever went wrong: no server is left behind)
        shutil.rmtree(world, ignore_errors=True)


@test(chunk_unload_seconds=1, view_distance=3)
def chunks_leave_and_return(srv: Server):
    """Nobody near: the chunks are saved and leave the world, with the block entities in them
    and the entities on them. Somebody comes back: they are as they were - from what is still
    waiting to be written, or from the file."""
    a = srv.client()
    ja = join(a, "Alice", view=3)
    a.send("player_loaded")
    settle(a)
    made = build_something(a)
    b = srv.client()
    join(b, "Bob", view=3)
    a.expect("player_info_update")
    settle(b, a, ticks=30)
    before = frames(b)
    where = the_stone(b).pos
    b.close()
    a.expect("player_info_remove")

    overworld = os.path.join(srv.world, "chunks", "minecraft", "overworld")
    for far, from_file, seq in ((16 * 40 + 8.5, False, 13), (16 * 80 + 8.5, True, 18)):
        # Away, far beyond every chunk that was loaded - and until those have left.
        mark = len(srv.read_log())
        walk_to_chunk(a, ja, far, 8.5, 3)
        settle(a)
        assert not of_type(a, "kItem")
        deadline = time.time() + 20
        while "left the world" not in srv.read_log()[mark:]:
            assert time.time() < deadline, srv.read_log()[-2000:]
            a.pump(0.05)                   # (keeps the connection alive)
        # The first time round they come back from what waits to be written; the second time from
        # the file - a region is written 100 ticks after the first of its chunks was saved.
        if from_file:
            settle(a, ticks=110)
            assert os.path.isdir(overworld) and os.listdir(overworld), "no region was written"
        # Back: the same chunks, byte for byte, the stone where it lay, the chest with its stone.
        walk_to_chunk(a, ja, 8.5, 8.5, 3)
        settle(a, ticks=6)
        after = frames(a)
        differ = [pos for pos in before if before[pos] != after[pos]]
        assert set(after) == set(before) and not differ, f"chunks that came back different: {differ}"
        assert near(the_stone(a).pos, where), (the_stone(a).pos, where)
        open_and_check_chest(a, made["chest"], seq)
        written = os.path.isdir(overworld) and os.listdir(overworld)
        assert bool(written) == from_file, (from_file, written)


@test(level_name="", chunk_unload_seconds=1, view_distance=2)
def a_world_that_is_not_kept(srv: Server):
    """level-name= (empty): nothing is written anywhere, and so nothing leaves memory - what was
    built is still there when its builder comes back from far away."""
    assert "the world is not kept" in srv.read_log()
    a = srv.client()
    ja = join(a, "Alice", view=2)
    a.send("player_loaded")
    settle(a)
    give(a, 36, I["kStone"])
    click(a, (8, -61, 10), 1, seq=1)
    assert collect(a)[(8, -60, 10)] == mc.BLOCK["kStone"]
    walk_to_chunk(a, ja, 16 * 30 + 8.5, 8.5, 2)
    a.pump(3.0)
    assert "left the world" not in srv.read_log()
    walk_to_chunk(a, ja, 8.5, 8.5, 2)
    assert mc.chunk_block(a.chunks[(0, 0)], 8, -60, 10) == mc.BLOCK["kStone"]
    assert os.listdir(srv.own_world) == []


# A vanilla world written by hand, from the layouts of the 26.3 jar (LevelStorageSource, RegionFile,
# SerializableChunkData, PalettedContainer, BlockState.CODEC): what the import is given to read.

def anvil_named(tag: dict) -> bytes:
    """A tag as a file holds it: the root compound with a name (the empty one)."""
    return b"\x0a\x00\x00" + mc.nbt(tag)[1:]


def anvil_container(palette: list, indices: list, least_bits: int) -> dict:
    """PalettedContainer over NBT: the palette, and - for more than one entry - the indices in
    longs, max(least_bits, ceillog2(n)) bits each, none across two longs (SimpleBitStorage)."""
    if len(palette) == 1:
        return {"palette": palette}
    bits = max(least_bits, (len(palette) - 1).bit_length())
    per = 64 // bits
    longs = []
    for at in range(0, len(indices), per):
        v = 0
        for k, index in enumerate(indices[at:at + per]):
            v |= index << (k * bits)
        longs.append(v - (1 << 64) if v >> 63 else v)
    return {"palette": palette, "data": mc.LongArray(longs)}


def anvil_chunk(cx: int, cz: int, blocks: dict | None = None, block_entities: list | None = None, biomes=None,
                status: str = "minecraft:full", ground: str = "minecraft:sandstone", light: dict | None = None,
                fluid_ticks: list | None = None) -> dict:
    """A chunk of flat ground (bedrock, three of `ground`) with `blocks` {(x, y, z): state} in its
    lowest section - coordinates in the chunk, y from the bottom of the world; a state is a block's
    name, or {id, properties}. `light`: {"sky"/"block": {section Y: bytes}} makes it a lit chunk."""
    palette = ["minecraft:bedrock", ground, "minecraft:air"]
    indices = [0 if i < 256 else 1 if i < 1024 else 2 for i in range(4096)]
    for (x, y, z), state in (blocks or {}).items():
        if state not in palette:
            palette.append(state)
        indices[y << 8 | z << 4 | x] = palette.index(state)
    sections = []
    for y in range(-4, 20):
        section = {"Y": mc.Byte(y), "block_states": anvil_container(palette, indices, 4) if y == -4 else {"palette": ["minecraft:air"]},
                   "biomes": (biomes or {}).get(y) or {"palette": ["minecraft:desert"]}}
        for kind, name in (("sky", "SkyLight"), ("block", "BlockLight")):
            if light and y in light.get(kind, {}):
                section[name] = mc.ByteArray(light[kind][y])
        sections.append(section)
    chunk = {"DataVersion": mc.META["world_version"], "xPos": cx, "yPos": -4, "zPos": cz, "Status": status,
             "LastUpdate": mc.Long(1234), "InhabitedTime": mc.Long(77), "sections": sections,
             "block_entities": block_entities or [], "structures": {"References": {}, "starts": {}}, "Heightmaps": {}}
    if light:
        chunk["isLightOn"] = mc.Byte(1)
    if fluid_ticks is not None:     # SavedTick.codec: the fluid by name, where, the ticks until it is due, its priority
        chunk["fluid_ticks"] = fluid_ticks
    return chunk


def anvil_region(path: str, chunks: dict) -> None:
    """RegionFile: 4 KiB of locations (sector << 8 | sectors), 4 KiB of timestamps, then per chunk
    an i32 length, the compression's id (2: zlib) and the bytes, in whole 4 KiB sectors."""
    import zlib
    header, body, sector = bytearray(8192), bytearray(), 2
    for (lx, lz), tag in chunks.items():
        data = zlib.compress(anvil_named(tag))
        entry = struct.pack(">IB", len(data) + 1, 2) + data
        entry += b"\x00" * (-len(entry) % 4096)
        struct.pack_into(">I", header, 4 * (lx + lz * 32), sector << 8 | len(entry) // 4096)
        body += entry
        sector += len(entry) // 4096
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as f:
        f.write(header + body)


def anvil_world(path: str, extra: dict | None = None, fluid_ticks: list | None = None, facing: tuple = (0.0, 0.0)) -> dict:
    """The world: nine chunks of a flat desert around the origin's north-east, with things in the
    first (and `extra`: more of them, {(x, y, z): state}; `fluid_ticks`: the ticks of its fluids
    that were scheduled when it was saved); one chunk in the region across the origin; one that
    vanilla had not finished. Its spawn is (4, -60, 4), `facing` the yaw and pitch one faces there."""
    import gzip
    version = mc.META["world_version"]
    os.makedirs(os.path.join(path, "data", "minecraft"))
    with open(os.path.join(path, "level.dat"), "wb") as f:
        f.write(gzip.compress(anvil_named({"Data": {
            "DataVersion": version, "LevelName": "by hand", "version": 19133, "Time": mc.Long(123456),
            "spawn": {"dimension": "minecraft:overworld", "pos": mc.IntArray([4, -60, 4]), "yaw": mc.Float(facing[0]),
                      "pitch": mc.Float(facing[1])}}})))
    # ServerClockManager's saved data: a ClockState by clock; what a state leaves out is its default.
    with open(os.path.join(path, "data", "minecraft", "world_clocks.dat"), "wb") as f:
        f.write(gzip.compress(anvil_named({"DataVersion": version, "data": {
            "minecraft:overworld": {"total_ticks": mc.Long(30000), "rate": mc.Float(2.0), "paused": mc.Byte(1)},
            "minecraft:the_end": {"total_ticks": mc.Long(77)}}})))
    with open(os.path.join(path, "data", "minecraft", "world_gen_settings.dat"), "wb") as f:
        f.write(gzip.compress(anvil_named({"DataVersion": version, "data": {"seed": mc.Long(42), "dimensions": {
            "minecraft:overworld": {"type": "minecraft:overworld", "generator": {"type": "minecraft:flat", "settings": {
                "biome": "minecraft:desert", "features": mc.Byte(0), "lakes": mc.Byte(0),
                "layers": [{"block": "minecraft:bedrock", "height": 1}, {"block": "minecraft:sandstone", "height": 3}]}}}}}})))

    lit_furnace = {"id": "minecraft:furnace", "properties": {"facing": "north", "lit": "true"}}
    things = {
        (1, 4, 1): {"id": "minecraft:chest", "properties": {"facing": "north", "type": "single", "waterlogged": "false"}},
        (3, 4, 1): "minecraft:chest",                      # the default state by its name alone
        (5, 4, 1): lit_furnace,
        (7, 4, 1): "minecraft:oak_sign",
        (9, 4, 1): {"id": "minecraft:oak_stairs", "properties": {"shape": "no such shape"}},   # an unknown value: the default's
        (11, 4, 1): "minecraft:glowstone",
        (1, 4, 3): "minecraft:barrel",
        (3, 4, 3): {"id": "minecraft:blast_furnace", "properties": {"facing": "north", "lit": "true"}},
    }
    things.update(extra or {})
    block_entities = [
        {"id": "minecraft:chest", "x": 1, "y": -60, "z": 1, "keepPacked": mc.Byte(0), "components": {},
         "Items": [{"Slot": mc.Byte(0), "id": "minecraft:stone", "count": 20}, {"Slot": mc.Byte(26), "id": "minecraft:diamond"}]},
        {"id": "minecraft:chest", "x": 3, "y": -60, "z": 1, "CustomName": "Treasure",
         "Items": [{"Slot": mc.Byte(0), "id": "minecraft:gold_ingot", "count": 9},
                   {"Slot": mc.Byte(1), "id": "minecraft:diamond_sword", "components": {"minecraft:damage": 7}}]},
        {"id": "minecraft:furnace", "x": 5, "y": -60, "z": 1, "Items": [{"Slot": mc.Byte(0), "id": "minecraft:iron_ore", "count": 3}],
         "cooking_time_spent": mc.Short(0), "cooking_total_time": mc.Short(200), "lit_time_remaining": mc.Short(0),
         "lit_total_time": mc.Short(0), "RecipesUsed": {"minecraft:iron_ingot_from_smelting_iron_ore": 2}},
        {"id": "minecraft:sign", "x": 7, "y": -60, "z": 1, "is_waxed": mc.Byte(0),
         "front_text": {"messages": ["hello", "", "", ""]}},
        {"id": "minecraft:barrel", "x": 1, "y": -60, "z": 3, "Items": [{"Slot": mc.Byte(4), "id": "minecraft:stone", "count": 7}]},
        # A blast furnace half-way through an ore, on coal: 800 ticks of it, at twice the speed.
        {"id": "minecraft:blast_furnace", "x": 3, "y": -60, "z": 3, "Items": [{"Slot": mc.Byte(0), "id": "minecraft:iron_ore", "count": 5}],
         "cooking_time_spent": mc.Short(10), "cooking_total_time": mc.Short(100), "lit_time_remaining": mc.Short(700),
         "lit_total_time": mc.Short(800), "speed_multiplier": mc.Float(2.0)},
    ]
    two_biomes = {-4: anvil_container(["minecraft:desert", "minecraft:jungle"], [(i >> 2) & 1 for i in range(64)], 1)}
    # A chunk that says its light is right: it is believed. (No server would compute this light.)
    odd_light = {"sky": {-4: bytes([0x00] * 512 + [0xFF] * 1536), -3: bytes([0xFF] * 2048)}, "block": {-4: bytes([0x55] * 2048)}}
    region = {(x, z): anvil_chunk(x, z) for x in range(3) for z in range(3)}
    region[(0, 0)] = anvil_chunk(0, 0, things, block_entities, two_biomes, fluid_ticks=fluid_ticks)
    region[(2, 2)] = anvil_chunk(2, 2, light=odd_light)
    region[(3, 3)] = anvil_chunk(3, 3, status="minecraft:features", ground="minecraft:stone")
    overworld = os.path.join(path, "dimensions", "minecraft", "overworld")
    anvil_region(os.path.join(overworld, "region", "r.0.0.mca"), region)
    anvil_region(os.path.join(overworld, "region", "r.-1.-1.mca"), {(31, 31): anvil_chunk(-1, -1, {(15, 4, 15): "minecraft:glass"})})
    anvil_region(os.path.join(overworld, "entities", "r.0.0.mca"), {(0, 0): {
        "DataVersion": version, "Position": mc.IntArray([0, 0]),
        "Entities": [{"id": "minecraft:pig", "Pos": [mc.Double(8.5), mc.Double(-60.0), mc.Double(8.5)]}]}})
    return {"lit_furnace": mc.BLOCK["kFurnace"] - 1}   # facing north, lit: the state before the default (props::furnace)


@test()
def a_vanilla_world_is_imported():
    """A vanilla world in the server's directory becomes the server's own, once: its blocks,
    biomes and light, its chests and furnaces; what the server does not read is kept and inert.
    The vanilla files are left as they were."""
    world = tempfile.mkdtemp(prefix="world-anvil-")
    srv = None
    try:
        made = anvil_world(world, facing=(135.0, 5.0))
        vanilla = {}
        for root, _, names in os.walk(world):
            for name in names:
                with open(os.path.join(root, name), "rb") as f:
                    vanilla[os.path.join(root, name)] = f.read()
        # (Vanilla's rate: the blast furnace it brings burns from the server's first tick, and the
        # ticks until it is looked at are counted below - at a hundred a second, beside thirty other
        # servers, a build with sanitizers was too late for that in two full runs of two.)
        srv = Server(EXE, world=world, start_timeout=30, tick_rate=20)
        log = srv.read_log()
        assert "imported 10 chunks" in log and "(1 more were not finished" in log, log
        assert "4 chests and furnaces, 2 other block entities and 1 entities kept" in log, log
        c = srv.client()
        j = join(c, "Alice", view=3)
        c.send("player_loaded")
        settle(c)
        # The world's own spawn - and the way one faces there - and its own generator: flat, sandstone, desert - and its own seed.
        assert j["teleport"]["pos"] == (4.5, -60.0, 4.5) and j["teleport"]["rot"] == (135.0, 5.0), j["teleport"]
        assert j["spawn"] == ("minecraft:overworld", (4, -60, 4), 135.0, 5.0), j["spawn"]
        assert j["login"]["is_flat"] is True
        assert j["login"]["seed"] == hashed_seed(42), j["login"]["seed"]
        # ...and its own time: the level's ticks go on from where they were, the end's clock with
        # them, and the overworld's - which was stopped - stands.
        now, clocks = c.time_log[0]
        assert 123456 <= now <= 123456 + 400, now
        assert clocks == {OVERWORLD: (30000, 0.0, 0.0), THE_END: (77 + now - 123456, 0.0, 1.0)}, (now, clocks)
        desert, jungle = (mc.load_registry("worldgen_biome").index(f"minecraft:{b}") for b in ("desert", "jungle"))
        sand = mc.BLOCK["kSandstone"]
        beyond = c.chunks[(-3, 1)]                       # never in the vanilla world: the generator's
        assert [mc.chunk_block(beyond, 5, y, 5) for y in range(-64, -59)] == [mc.BLOCK["kBedrock"], sand, sand, sand, 0]
        assert beyond["sections"][0]["biomes"]["palette"] == [desert]
        unfinished = c.chunks[(3, 3)]                    # vanilla had not finished it: not its stone, the generator's sandstone
        assert mc.chunk_block(unfinished, 5, -62, 5) == sand

        ch = c.chunks[(0, 0)]
        at = lambda x, z: mc.chunk_block(ch, x, -60, z)  # noqa: E731
        assert (at(1, 1), at(3, 1), at(5, 1), at(11, 1)) == (mc.BLOCK["kChest"], mc.BLOCK["kChest"], made["lit_furnace"],
                                                              mc.BLOCK["kGlowstone"]), (at(1, 1), at(3, 1), at(5, 1))
        assert at(7, 1) == mc.BLOCK["kOakSign"] and at(9, 1) == mc.BLOCK["kOakStairs"]
        assert mc.chunk_block(c.chunks[(-1, -1)], 15, -60, 15) == mc.BLOCK["kGlass"]
        # Two biomes in the lowest section, cell by cell; the palette in the file's order.
        biomes = ch["sections"][0]["biomes"]
        assert biomes["bits"] == 1 and biomes["palette"] == [desert, jungle], biomes
        assert [mc.paletted_get(biomes, i) for i in range(64)] == [(desert, jungle)[(i >> 2) & 1] for i in range(64)]
        # Every block entity is listed - a client draws a chest only if it is told of one.
        kinds = {pos: kind for pos, kind, tag in ch["block_entities"]}
        assert kinds == {(1, -60, 1): mc.BLOCK_ENTITY["kChest"], (3, -60, 1): mc.BLOCK_ENTITY["kChest"],
                         (5, -60, 1): mc.BLOCK_ENTITY["kFurnace"], (7, -60, 1): mc.BLOCK_ENTITY["kSign"],
                         (1, -60, 3): mc.BLOCK_ENTITY["kBarrel"], (3, -60, 3): mc.BLOCK_ENTITY["kBlastFurnace"]}, kinds
        # Light: a chunk that was not lit is lit here (the glowstone shines); one that was is believed.
        assert mc.light_get(ch["light"]["block"][1], 10, 4, 1) == 14
        odd = c.chunks[(2, 2)]["light"]
        assert odd["block"][1] == bytes([0x55] * 2048) and odd["sky"][1] == bytes([0x00] * 512 + [0xFF] * 1536)
        assert not c.entities, "an entity of the vanilla world is kept, not shown"

        # The plain chest is a chest: it opens, with what it held.
        click(c, (1, -60, 1), 1, seq=1)
        collect(c)
        assert c.window and c.window["type"] == "kGeneric9x3"
        assert c.window["slots"][0] == plain("kStone", 20) and c.window["slots"][26] == plain("kDiamond", 1)
        assert c.window["slots"][1:26] == [None] * 25
        close_window(c)
        # The furnace as well: three iron ore, nothing burning.
        click(c, (5, -60, 1), 1, seq=2)
        collect(c)
        assert c.window and c.window["type"] == "kFurnace" and c.window["slots"][0] == plain("kIronOre", 3), c.window
        close_window(c)
        # The blast furnace too - which burns on as it did, at the speed of its fuel: another ore
        # put into it takes the 100 ticks the first one took.
        give(c, 36, I["kGoldOre"])
        click(c, (3, -60, 3), 1, seq=4)
        collect(c)
        w = c.window
        assert w and w["type"] == "kBlastFurnace" and w["slots"][0] == plain("kIronOre", 5), w
        assert w["data"][1] == 800 and w["data"][3] == 100 and 600 < w["data"][0] < 700 and w["data"][2] >= 10, w["data"]
        menu_click(c, 0, 0, QUICK_MOVE)
        menu_click(c, 30, 0, QUICK_MOVE)
        settle(c)
        assert w["slots"][0] == plain("kGoldOre", 1) and w["data"][3] == 100, (w["slots"][:3], w["data"])
        close_window(c)
        # The chest with a name, and a sword in it that is worn: a worker could not make that
        # ours (the item codecs are the tick thread's), so it came as its tag - and became a
        # chest when its chunk was read.
        give(c, 36, I["kStone"], 5)
        click(c, (3, -60, 1), 1, seq=5)
        collect(c)
        w = c.window
        assert w and (w["type"], w["title"]) == ("kGeneric9x3", "Treasure"), w
        assert w["slots"][0] == plain("kGoldIngot", 9) and w["slots"][1] == (I["kDiamondSword"], 1, {"kDamage": 7}), w["slots"][:3]
        close_window(c)
        collect(c)
        first = frames(c)
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)

        # Once: the next start reads the server's own files, and every chunk is the same bytes.
        for path, content in vanilla.items():
            with open(path, "rb") as f:
                assert f.read() == content, f"{path} was changed"
        srv = Server(EXE, world=world)
        log = srv.read_log()
        assert "importing" not in log and "imported from vanilla" in log, log
        c = srv.client()
        join(c, "Bob", view=3)
        again = frames(c)
        differ = [pos for pos in first if first[pos] != again.get(pos)]
        assert not differ, f"chunks that came back different: {differ}"
        # The barrel is a barrel still, with what vanilla left in it. (Opened only now: an open
        # barrel is another state, and the section's palette remembers that it was there.)
        c.send("player_loaded")
        settle(c)
        click(c, (1, -60, 3), 1, seq=1)
        assert collect(c)[(1, -60, 3)] == mc.BLOCK["kBarrel"] - 1
        assert c.window and c.window["title"] == {"translate": "container.barrel"} and c.window["slots"][4] == plain("kStone", 7)
        close_window(c)
        assert collect(c)[(1, -60, 3)] == mc.BLOCK["kBarrel"]
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


# ----------------------------------------------------------------------------- experience

@test()
def experience_command(srv: Server):
    """/experience (ExperienceCommand) and what a player has of it: points fill the bar and the bar fills levels, its
    client is told (set_experience) whenever a command changed anything, every fifth level is heard, a selector asks
    for a level - and one that dies leaves seven points a level, a hundred at most, and comes back with none."""
    a, b, ida, idb = hurt_start(srv)
    alice, bob = player_name("Alice"), player_name("Bob")
    INT, SCORE = mc.SERIALIZER["kInt"], mc.DATA["kScore"]

    def said(line: str) -> dict:
        got = said_one(a, line)
        settle(a, b, ticks=2)
        return got

    # Its first tick tells a player what it has (ServerPlayer.lastSentExp): nothing.
    assert a.xp_log == [(0.0, 0, 0)] and b.xp_log == [(0.0, 0, 0)]
    assert said("experience add @s 3") == tr("commands.experience.add.points.success.single", 3, alice)
    assert a.xp == (f32(3 / 7), 3, 0), a.xp
    # ...and whoever sees it its score: all it was ever given (Player.increaseScore).
    assert b.entities[ida].data[SCORE] == (INT, 3) and a.own_data[SCORE] == (INT, 3)
    assert said("xp add @s 4 levels") == tr("commands.experience.add.levels.success.single", 4, alice)
    assert a.xp == (f32(3 / 7), 3, 4), "levels are not points: the bar and the total stay"
    assert said("experience add @a 1 levels") == tr("commands.experience.add.levels.success.multiple", 1, 2)
    assert a.xp[2] == 5 and b.xp == (0.0, 0, 1)
    assert not [x for x in a.sounds if x[0] == mc.SOUND["kEntityPlayerLevelup"]], "not in a player's first hundred ticks"
    assert said("experience query @s points") == tr("commands.experience.query.points", alice, 7)      # 3/7 of the 17 a sixth level takes
    assert said("xp query Bob levels") == tr("commands.experience.query.levels", bob, 1)
    # Set: so many points into the level it has - never the whole of it - or the level itself.
    assert said("experience set @s 6 points") == tr("commands.experience.set.points.success.single", 6, alice)
    assert a.xp == (f32(6 / 17), 3, 5), a.xp
    assert said("experience set @s 17 points") == failure(tr("commands.experience.set.points.invalid"))
    assert said("experience set @a 9") == tr("commands.experience.set.points.success.single", 9, alice), "Bob's level takes nine"
    assert a.xp[0] == f32(9 / 17) and b.xp == (0.0, 0, 1)
    assert said("experience set @a 8") == tr("commands.experience.set.points.success.multiple", 8, 2)
    assert a.xp[0] == f32(8 / 17) and b.xp == (f32(8 / 9), 0, 1)
    assert said("experience set Bob 24 levels") == tr("commands.experience.set.levels.success.single", 24, bob)
    assert b.xp == (f32(8 / 9), 0, 24)
    # A level that is a fifth is heard by everyone near - a hundred ticks after the last one that was.
    settle(a, b, ticks=110)
    assert said("xp add Bob 1 levels") == tr("commands.experience.add.levels.success.single", 1, bob)
    sound, source, at, volume, pitch = a.sounds[-1]
    assert (sound, source, at, pitch) == (mc.SOUND["kEntityPlayerLevelup"], 7, (SPAWN[0] + 2, SPAWN[1], SPAWN[2]), 1.0), a.sounds[-1]
    assert volume == f32(f32(25 / 30) * 0.75) and b.sounds[-1] == a.sounds[-1]
    assert said("xp add Bob 5 levels") == tr("commands.experience.add.levels.success.single", 5, bob)
    assert len([x for x in a.sounds if x[0] == sound]) == 1 and b.xp[2] == 30
    # Who has a level: @a[level=...] (EntitySelectorOptions: "level").
    assert said("experience query @a[level=30,limit=1] levels") == tr("commands.experience.query.levels", bob, 30)
    assert said("experience query @a[level=..5,limit=1] levels") == tr("commands.experience.query.levels", alice, 5)
    assert said("experience query @a[level=6..29,limit=1] levels") == failure(tr("argument.entity.notfound.player"))
    # Points taken away take levels with them, and below nothing there is nothing; the score goes down with them.
    assert said("experience add @s -1000") == tr("commands.experience.add.points.success.single", -1000, alice)
    assert a.xp == (0.0, 0, 0) and b.entities[ida].data[SCORE] == (INT, 3 - 1000)

    # ---- Bob dies with thirty levels: a hundred points lie where he fell (Player.getBaseExperienceReward), as orbs
    # of 73, 17, 7 and 3 - which come to Alice, two blocks off, one every other tick. He comes back with nothing.
    mark = len(a.entity_log)
    assert run_command(a, "kill Bob")["said"][0] == tr("death.attack.genericKill", bob)
    settle(a, b)
    assert orbs_at(a, (10, -60, 8), mark) == [3, 7, 17, 73], orbs_at(a, (10, -60, 8), mark)
    assert gather(a) == 100
    takes = [what for name, _, what in a.entity_log[mark:] if name == "take_item_entity"]
    assert takes == [(a.entity_id, 1)] * 4, takes
    settle(a, b, ticks=24)
    assert b.xp[2] == 30, "what it had is its own until it is back"
    told = len(b.xp_log)
    come_back(b)
    settle(a, b, ticks=4)
    assert b.xp == (0.0, 0, 0) and b.xp_log[told:] == [(0.0, 0, 0)] * 2, b.xp_log[told:]     # PlayerList.respawn, then its first tick
    assert SCORE not in a.entities[idb].data


@test()
def experience_orbs(srv: Server):
    """An ExperienceOrb: what a tag makes of it and `/data get` shows; it is drawn to a player within eight blocks and
    taken an orb every other tick, which whoever sees it is shown (take_item_entity); orbs of one value and one group
    merge; fire takes of its five points, an explosion all of them; at five minutes it is gone; a spectator is nothing
    to it - and what mends by
    experience is mended before its holder gets any (ExperienceOrb.repairPlayerItems)."""
    a = wet_start(srv)      # an operator, creative, in a game that stands still
    INT, VALUE = mc.SERIALIZER["kInt"], mc.ORB_DATA["kValue"]
    one = "@e[type=experience_orb,limit=1]"

    def said(line: str, ticks: int = 3) -> dict:
        return said_one(a, line, ticks)

    def number(line: str) -> str:
        return said(line)["with"][-1]["extra"][0]["text"]

    def orbs() -> dict:
        settle(a, ticks=2)
        return of_type(a, "kExperienceOrb")

    assert said("summon experience_orb ~3 ~ ~ {Value:7,Count:3}")["translate"] == "commands.summon.success"
    (orb,) = orbs()
    e = a.entities[orb]
    assert e.data[VALUE] == (INT, 7) and e.pos == (SPAWN[0] + 3, SPAWN[1], SPAWN[2]) and e.object_data == 0, (e.data, e.pos)
    assert [number(f"data get entity {one} {key}") for key in ("Value", "Count", "Health", "Age")] == ["7", "3", "5", "0"]
    # The game stands: so does the orb. Its first tick draws it to Alice, three blocks west of it.
    assert number(f"data get entity {one} Motion[0]") == "0.0" and a.xp == (0.0, 0, 0)
    step_game(a, 1)
    assert float(number(f"data get entity {one} Motion[0]")) < -0.01
    # ...and when it touches her (Player.aiStep: her box, a block wider each way) she takes one orb of the three
    # every other tick: seven points each.
    mark = len(a.entity_log)
    assert said("tick unfreeze") == tr("commands.tick.status.running")
    assert xp_total(a, 21) == 21
    assert [x[1] for x in a.xp_log] == [0, 7, 14, 21] and a.xp[2] == 2 and abs(a.xp[0] - 5 / 11) < 1e-5, a.xp_log
    assert [what for name, eid, what in a.entity_log[mark:] if name == "take_item_entity" and eid == orb] == [(a.entity_id, 1)] * 3
    assert not orbs()
    assert said("tick freeze") == tr("commands.tick.status.frozen")

    # ---- orbs merge with their like: of one value, and of one group - their ids the same modulo forty. Of forty-one
    # in one place two are, and the first of them to tick (every twentieth tick: its first) takes the other in.
    for _ in range(41):
        srv.console("summon experience_orb 20.5 -60 8.5 {Value:3}")
    for _ in range(200):
        if len(orbs()) == 41:
            break
    assert len(orbs()) == 41
    step_game(a, 1)
    assert len(orbs()) == 40
    assert number("data get entity @e[type=experience_orb,nbt={Count:2},limit=1] Count") == "2"
    assert said("kill @e[type=experience_orb]") == tr("commands.kill.success.multiple", 40)
    assert not orbs()

    # ---- it is on fire: a point of its five a second. And five minutes old, it is gone.
    said("summon experience_orb ~12 ~ ~ {Value:1,Fire:30s}")
    step_game(a, 10)
    assert number(f"data get entity {one} Health") == "5"
    step_game(a, 1)
    assert number(f"data get entity {one} Health") == "4"
    said("kill @e[type=experience_orb]")
    said("summon experience_orb ~12 ~ ~ {Value:1,Age:5998s}")
    step_game(a, 1)
    assert len(orbs()) == 1 and number(f"data get entity {one} Age") == "5999"
    step_game(a, 1)
    assert not orbs()

    # ...and an explosion beside it takes all five at once (ExperienceOrb.hurtServer).
    said("summon experience_orb ~ ~ ~14 {Value:1}")
    said("summon tnt ~ ~ ~15 {fuse:2s}")
    assert len(orbs()) == 1
    step_game(a, 4)
    assert not orbs() and a.explosions, "the TNT went off, and the orb with it"

    # ---- one that is more than eight blocks from anybody is drawn nowhere; and a spectator is nobody to it.
    said("summon experience_orb ~8.5 ~ ~ {Value:1}")
    step_game(a, 3)
    assert number(f"data get entity {one} Motion[0]") == "0.0"
    said("kill @e[type=experience_orb]")
    change_mode(a, "gamemode spectator")
    said("summon experience_orb ~0.5 ~ ~ {Value:5}")
    step_game(a, 5)
    assert len(orbs()) == 1 and number(f"data get entity {one} Motion[0]") == "0.0" and a.xp[1] == 21
    change_mode(a, "gamemode creative")
    settle(a, ticks=4)
    assert not orbs() and a.xp[1] == 26, "a player ticks while the game stands: it takes what touches it"

    # ---- mending: what she holds that mends by experience is mended first - two points of durability a point - and
    # only what that leaves over is hers. Ten points of wear: an orb of 3 mends six; one of 7 the last four, and
    # leaves her 7 - 4 * 7 / 14 = 5.
    said("give @s diamond_pickaxe[damage=10,enchantments={mending:1}]")
    settle(a)
    assert server_menu(a)[36][2]["kDamage"] == 10
    said("summon experience_orb ~ ~ ~ {Value:3}")
    settle(a, ticks=4)
    assert not orbs() and a.xp[1] == 26 and server_menu(a)[36][2]["kDamage"] == 4, (a.xp, server_menu(a)[36])
    said("summon experience_orb ~ ~ ~ {Value:7}")
    settle(a, ticks=4)
    assert not orbs() and a.xp[1] == 31 and server_menu(a)[36][2].get("kDamage", 0) == 0, (a.xp, server_menu(a)[36])


@test(gamemode="survival")
def experience_from_mobs_and_furnaces(srv: Server):
    """Where experience comes from besides ore (what_a_mined_block_gives): a mob a player killed leaves what its kind
    does - an animal one to three points, a monster five and more for what it wears - and one that died otherwise
    nothing; a furnace owes what the recipes it has used are worth, and pays when something is taken out of it, or
    when it is broken."""
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    a.send("move_player_status_only", b"\x01")

    def said(line: str) -> dict:
        return said_one(a, line)

    def killed(what: str, tag: str = "", by_hand: bool = True) -> list:
        """A mob of half a point of health beside Alice, punched - or killed by a command: the orbs it left, by value."""
        before, mark = set(a.entities), len(a.entity_log)
        said(f"summon {what} ~1.5 ~ ~ {{NoAI:1b,Health:0.5f{tag}}}")
        settle(a, ticks=2)
        (eid,) = set(a.entities) - before
        if by_hand:
            a.send("attack", varint(eid))
            a.send("punch")
        else:
            said(f"kill @e[type={what}]")
        settle(a, ticks=24)             # it has died, and its twenty ticks of dying are over
        assert eid not in a.entities, f"the {what} lives"
        return orbs_at(a, (10, -60, 8), mark)

    # A pig, punched: dead, and a player's doing ("lastHurtByPlayerMemoryTime > 0") - one to three points, which are hers.
    settle(a, ticks=30)         # (her arm has rested)
    assert 1 <= sum(killed("pig")) <= 3
    had = gather(a)
    assert 1 <= had <= 3, a.xp
    # ...and one that a command killed: nobody's doing, and nothing of experience.
    assert killed("pig", by_hand=False) == [] and gather(a) == had
    # A zombie is five points (Monster's xpReward) - and one to three more for the sword it holds, unless it dropped it.
    # (Five are orbs of 3, 1 and 1, and one time in forty the second 1 is not an orb: the first counts for two -
    # ExperienceOrb.tryMergeToExisting. So six are 3 and 3, or one 3; seven a 7; eight 7 and 1. What she gathers is
    # all of it either way.)
    # (By night: a zombie of half a point of health that the sun sets alight is dead of that, and nobody's doing.)
    said("time set 13000")
    five = ([1, 1, 3], [1, 3])
    got = killed("zombie")
    assert got in five, got
    assert gather(a) == had + 5
    had += 5
    assert killed("zombie", ',equipment:{mainhand:{id:"minecraft:iron_sword"}}') in (*five, [3, 3], [3], [7], [1, 7])
    assert had + 5 <= gather(a) <= had + 8, (a.xp, had)
    had = a.xp[1]
    said("kill @e[type=item]")

    # ---- a furnace that has smelted ten stones owes ten times a tenth of a point (RecipesUsed, the tag it keeps):
    # whatever is taken out of it, the experience lies at the taker's feet.
    pos = (8, -60, 11)
    said('setblock 8 -60 11 furnace{RecipesUsed:{"minecraft:stone":10},Items:[{Slot:2b,id:"minecraft:stone",count:10}]}')
    click(a, pos, 1, seq=1)
    collect(a)
    assert a.window and a.window["slots"][2] == plain("kStone", 10)
    menu_click(a, 2, 1, PICKUP)             # half of them: all it owes
    assert xp_total(a, had + 1) == had + 1
    had = a.xp[1]
    menu_click(a, 2, 0, QUICK_MOVE)         # ...and the rest: it owes nothing more
    settle(a, ticks=10)
    assert a.xp[1] == had
    close_window(a)
    srv.console("data get block 8 -60 11 RecipesUsed")
    srv.wait_log("8, -60, 11 has the following block data: {}")
    # ...and one that is broken pays out of the middle of its block: ten ingots of iron, seven tenths of a point each.
    mark = len(a.entity_log)
    # (Beside the first furnace, not behind it: an orb that flies to its player is stopped by a block in its way.)
    said('setblock 10 -60 10 furnace{RecipesUsed:{"minecraft:iron_ingot_from_smelting_iron_ore":10}}')
    said("setblock 10 -60 10 air destroy")
    settle(a, ticks=2)
    assert orbs_at(a, (10, -60, 10), mark) == [7], orbs_at(a, (10, -60, 10), mark)
    assert xp_total(a, had + 7) == had + 7


def run_one(fn, sargs: dict, keep_log: bool, label: str = "") -> bool:
    srv = None
    t0 = time.time()
    try:
        if fn.__code__.co_argcount:
            srv = Server(EXE, **sargs)
            fn(srv)
            code = srv.stop()
            assert code == 0, f"server exit code {code}"
        else:
            fn()
        print(f"PASS {label}{fn.__name__} ({time.time() - t0:.2f}s)")
        return True
    except Exception:  # noqa: BLE001
        print(f"FAIL {label}{fn.__name__}")
        traceback.print_exc()
        if srv:
            srv.stop()
            print("---- server log (tail) ----")
            print("\n".join(srv.read_log().splitlines()[-25:]))
        return False
    finally:
        if srv and not keep_log:
            os.unlink(srv.log.name)
        elif srv:
            print(f"    log: {srv.log.name}")


# A heavy scenario is a server with three or four threads at work (main.cpp: half the machine's, five
# at most, less the tick thread's) and a client: one to four of the machine's threads.
HEAVY_AT_ONCE = max(1, (os.cpu_count() or 1) // 4)


def run_apart(pool: list[tuple[str, str]], heavy: list[tuple[str, str]], alone: list[tuple[str, str]], jobs: int, quiet: bool,
              keep_log: bool, label: dict[str, str]) -> tuple[list[tuple[str, str]], dict[tuple[str, str], float]]:
    """Every scenario - (binary, name) - in a process of its own, `jobs` at a time and in the order
    given, then the heavy ones a few at a time, then the ones that want the machine to themselves.
    What a scenario printed comes out in one piece when it is over. Returns who failed, and how long
    each of the others took."""
    failed, took = [], {}
    claims = tempfile.mkdtemp(prefix="ports-")
    env = dict(os.environ, MC_TEST_PORT_CLAIMS=claims)

    def one(job: tuple[str, str]) -> tuple[tuple[str, str], bool, str, float]:
        exe, name = job
        cmd = [sys.executable, os.path.abspath(__file__), exe, "--one", name, "--label", label[exe]] + (["--keep-log"] if keep_log else [])
        t0 = time.time()
        try:
            p = subprocess.run(cmd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=900)
            return job, p.returncode == 0, p.stdout, time.time() - t0
        except subprocess.TimeoutExpired as e:
            out = e.stdout.decode(errors="replace") if isinstance(e.stdout, bytes) else (e.stdout or "")
            return job, False, out + f"FAIL {label[exe]}{name}: still running after 900 s\n", time.time() - t0

    def report(result: tuple[tuple[str, str], bool, str, float]) -> None:
        job, ok, out, seconds = result
        if ok:
            took[job] = seconds
        else:
            failed.append(job)
        if not ok or not quiet:
            sys.stdout.write(out)
            sys.stdout.flush()

    try:
        for some, at_once in ((pool, jobs), (heavy, HEAVY_AT_ONCE)):
            with concurrent.futures.ThreadPoolExecutor(max(1, at_once)) as threads:
                for done in concurrent.futures.as_completed([threads.submit(one, job) for job in some]):
                    report(done.result())
        for job in alone:
            report(one(job))
    finally:
        shutil.rmtree(claims, ignore_errors=True)
    return failed, took


def block_start(srv: Server) -> tuple:
    """Alice, an operator in creative mode at the spawn of the flat world, and the two things she does: set a
    block by command, and click one."""
    a = srv.client()
    join(a, "Alice", view=2)
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")

    def put(pos: tuple, line: str) -> dict:
        return run_command(a, f"setblock {pos[0]} {pos[1]} {pos[2]} {line}")["blocks"]

    def hit(pos: tuple, face: int = 1, hand: int = 0, cursor: tuple = (0.5, 1.0, 0.5)) -> dict:
        hit.seq += 1
        click(a, pos, face, hit.seq, hand, cursor)
        return collect(a)
    hit.seq = 0

    def hold(slot: int, item: str = "", count: int = 64) -> None:
        if item:
            give(a, 36 + slot, I[item], count)
        a.send("set_carried_item", struct.pack(">h", slot))
    return a, put, hit, hold


@test()
def what_lies_on_a_block_and_hangs_from_one(srv: Server):
    """Carpets, the ladder, layers of snow, glow lichen, hanging moss, the spore blossom, the dirt path, the pale
    moss carpet, the lily pad: each is placed where its class says it may be, as the state its class says, and
    goes - or changes - with what held it (server/attached.cpp)."""
    a, put, hit, hold = block_start(srv)
    B = mc.BLOCK
    # A carpet lies on anything but air, and goes with it.
    hold(0, "kWhiteCarpet")
    assert hit((10, -61, 8)).get((10, -60, 8)) == B["kWhiteCarpet"]
    put((12, -59, 8), "stone")
    assert hit((12, -59, 8), face=4).get((11, -59, 8), AIR) == AIR, "a carpet over air"
    assert put((10, -61, 8), "air").get((10, -60, 8)) == AIR
    put((10, -61, 8), "grass_block")
    # A ladder hangs on the whole face behind it (`facing` north, south, west, east; `waterlogged`).
    hold(1, "kLadder")
    put((12, -60, 8), "stone")
    ladder = B["kLadder"] - 1
    assert hit((12, -60, 8), face=4).get((11, -60, 8)) == ladder + 2 * 2 + 1
    assert hit((11, -61, 8)).get((11, -60, 8), ladder + 5) == ladder + 5, "a ladder on the ground stays what hangs there"
    assert put((12, -60, 8), "air").get((11, -60, 8)) == AIR
    put((12, -59, 8), "air")
    # Snow: a layer onto the layers that are there; gone with the ground.
    hold(2, "kSnow")
    for layers in range(3):
        assert hit((8, -61, 11)).get((8, -60, 11)) == B["kSnow"] + layers, layers
    assert put((8, -61, 11), "air").get((8, -60, 11)) == AIR
    put((8, -61, 11), "grass_block")
    # Glow lichen (down 64, east 32, north 16, south 8, up 4, waterlogged 2, west 1 - `true` the lower state): a
    # face where it is put, one more onto it, and each gone with what held it.
    hold(3, "kGlowLichen")
    lichen = B["kGlowLichen"]            # no face, dry
    assert hit((6, -61, 11)).get((6, -60, 11)) == lichen - 64
    put((5, -60, 11), "stone")
    assert hit((5, -60, 11), face=5).get((6, -60, 11)) == lichen - 64 - 1
    assert put((6, -61, 11), "air").get((6, -60, 11)) == lichen - 1
    assert put((5, -60, 11), "air").get((6, -60, 11)) == AIR
    put((6, -61, 11), "grass_block")
    # Hanging moss: under a block, and under itself - the lowest is the tip (`tip`: true, false).
    hold(4, "kPaleHangingMoss")
    moss = B["kPaleHangingMoss"]
    put((4, -57, 11), "stone")
    assert hit((4, -57, 11), face=0).get((4, -58, 11)) == moss
    got = hit((4, -58, 11), face=0)
    assert got.get((4, -59, 11)) == moss and got.get((4, -58, 11)) == moss + 1, got
    got = put((4, -57, 11), "air")
    until(a, lambda c: (got | c).get((4, -59, 11)) == AIR and (got | c).get((4, -58, 11)) == AIR, ticks=20)
    # The spore blossom hangs under a block.
    hold(5, "kSporeBlossom")
    put((4, -58, 8), "stone")
    assert hit((4, -58, 8), face=0).get((4, -59, 8)) == B["kSporeBlossom"]
    assert put((4, -58, 8), "air").get((4, -59, 8)) == AIR
    # A shovel makes a path of grass; under what is solid it is dirt again, a tick later.
    hold(6, "kIronShovel", 1)
    assert hit((6, -61, 6)).get((6, -61, 6)) == B["kDirtPath"]
    got = put((6, -60, 6), "stone")
    until(a, lambda c: (got | c).get((6, -61, 6)) == B["kDirt"], ticks=10)
    # The pale moss carpet climbs the whole face beside it (`bottom` 81, east 27: none, low, tall).
    hold(7, "kPaleMossCarpet")
    put((11, -60, 11), "stone")
    assert hit((10, -61, 11)).get((10, -60, 11)) == B["kPaleMossCarpet"] + 27
    # A lily pad goes on the water its holder looks at.
    hold(8, "kLilyPad")
    put((8, -61, 5), "water")
    use(a, 900, 180.0, 30.0)
    assert collect(a).get((8, -60, 5)) == B["kLilyPad"]
    assert put((8, -61, 5), "stone").get((8, -60, 5)) == AIR


@test()
def scaffolding_stands_while_something_holds_it(srv: Server):
    """ScaffoldingBlock: a piece knows how far it is from what holds it up (`distance`) and whether it hangs
    with nothing under it (`bottom`); used on scaffolding, its item puts the next piece at the end of the row;
    what nothing holds any more breaks, and a piece set into the air falls."""
    a, put, hit, hold = block_start(srv)
    first = mc.BLOCK["kScaffolding"] - 31      # bottom true / false (x 16), distance 0..7 (x 2), waterlogged
    hold(0, "kScaffolding")
    assert hit((8, -61, 11)).get((8, -60, 11)) == first + 16 + 1
    # Against its side: one more on top of the tower. Onto its top: out to the side, the way its player looks (south).
    assert hit((8, -60, 11), face=4).get((8, -59, 11)) == first + 16 + 1
    assert hit((8, -59, 11), face=1).get((8, -59, 12)) == first + 2 + 1, "one away, hanging"
    assert hit((8, -59, 11), face=1).get((8, -59, 13)) == first + 4 + 1
    # The foot gone: nothing holds the rest, and it breaks.
    put((8, -60, 11), "air")
    until(a, lambda c: all(c.get((8, -59, z)) == AIR for z in (11, 12, 13)), ticks=40)
    # Set into the air it falls, and stands where it lands.
    put((6, -56, 11), "scaffolding")
    until(a, lambda c: c.get((6, -60, 11)) == first + 16 + 1, ticks=60)
    # What comes down on it lies on it (to who is above it, it has its whole shape); what is beside it is not held.
    run_command(a, "kill @e[type=item]")
    run_command(a, 'summon item 6.5 -58.5 11.5 {Item:{id:"minecraft:stone"}}')
    collect(a, ticks=20)
    got = said_one(a, "data get entity @e[type=item,limit=1] Pos[1]")
    assert abs(float(got["with"][-1]["extra"][0]["text"][:-1]) - -59.0) < 1e-9, got


@test()
def candles_are_lit_and_put_out(srv: Server):
    """CandleBlock: up to four in a block; flint and steel lights them, an empty hand puts them out. On a whole
    cake a candle is a candle cake, which is lit and put out the same and eaten as a cake is - the candle
    falls off."""
    a, put, hit, hold = block_start(srv)
    B, S = mc.BLOCK, mc.SOUND
    candle = B["kCandle"] - 3          # candles 1..4 (x 4), lit true / false (x 2), waterlogged
    hold(0, "kCandle")
    at = (8, -60, 11)
    for more in range(4):
        assert hit((8, -61, 11)).get(at) == candle + 4 * more + 3, more
    assert hit((8, -61, 11)).get(at, candle + 15) == candle + 15, "a fifth candle"
    hold(1, "kFlintAndSteel", 1)
    assert hit(at).get(at) == candle + 12 + 1
    hold(2)
    a.sounds.clear()
    assert hit(at).get(at) == candle + 15
    assert [s[0] for s in a.sounds] == [S["kBlockCandleExtinguish"]], a.sounds
    # On a cake.
    cake = (10, -60, 11)
    put(cake, "cake")
    hold(0)
    a.sounds.clear()
    assert hit(cake).get(cake) == B["kCandleCake"]
    assert [s[0] for s in a.sounds] == [S["kBlockCakeAddCandle"]], a.sounds
    hold(1)
    assert hit(cake).get(cake) == B["kCandleCake"] - 1
    hold(2)
    assert hit(cake, cursor=(0.5, 0.9, 0.5)).get(cake) == B["kCandleCake"], "an empty hand on the candle puts it out"
    assert hit(cake, cursor=(0.5, 0.3, 0.5)).get(cake) == B["kCake"] + 1, "and on the cake eats it"
    until(a, lambda c: bool(items_of(a, "kCandle")), ticks=10)
    # A candle cake goes with what it stands on.
    put((12, -60, 11), "candle_cake")
    assert put((12, -61, 11), "air").get((12, -60, 11)) == AIR


@test()
def fire_is_lit_and_put_out(srv: Server):
    """BaseFireBlock: flint and steel and a fire charge light a fire in the block the clicked face looks into, if
    one can be there - soul fire on soul sand, fire with a side towards what burns where nothing holds it from
    below - and nowhere else; it goes with what held it; a punch puts it out, which is heard and not seen. Where
    nobody is near enough (the game rule) a fire stands as it is (server/fire.cpp)."""
    a, put, hit, hold = block_start(srv)
    B, S = mc.BLOCK, mc.SOUND
    fire = B["kFire"]       # age (x 32), then east, north, south, up, west - true, false: the default has no side
    assert said_one(a, "gamerule minecraft:fire_spread_radius_around_player") == tr(
        "commands.gamerule.query", "fire_spread_radius_around_player", "128")
    assert said_one(a, "gamerule minecraft:fire_spread_radius_around_player 0") == tr(
        "commands.gamerule.set", "fire_spread_radius_around_player", "0")
    hold(0, "kFlintAndSteel", 1)
    assert hit((8, -61, 11)).get((8, -60, 11)) == fire
    put((10, -61, 11), "soul_sand")
    assert hit((10, -61, 11)).get((10, -60, 11)) == B["kSoulFire"]
    # Beside what burns, with nothing under it: a side towards that (east here).
    put((13, -59, 11), "white_wool")
    assert hit((13, -59, 11), face=4).get((12, -59, 11)) == fire - 16
    # ...and beside what does not: no fire. Nor where something stands already.
    put((16, -59, 11), "stone")
    assert hit((16, -59, 11), face=4).get((15, -59, 11), AIR) == AIR
    assert hit((8, -61, 11)).get((8, -60, 11)) == fire, "a fire is not lit again"
    # A fire charge does the same, is heard by everybody, and is used up - a creative player's too.
    hold(1, "kFireCharge", 2)
    a.sounds.clear()
    assert hit((6, -61, 11)).get((6, -60, 11)) == fire
    assert [s[0] for s in a.sounds] == [S["kItemFirechargeUse"]], a.sounds
    assert server_menu(a)[37][:2] == (I["kFireCharge"], 1)
    # What stood for forty ticks with nobody near enough is what it was: no age, nothing gone.
    assert not collect(a, ticks=45)
    # It goes with what held it - the wool, the ground, the soul sand (which no fire stands in for).
    assert put((13, -59, 11), "air").get((12, -59, 11)) == AIR
    assert put((6, -61, 11), "air").get((6, -60, 11)) == AIR
    assert put((10, -61, 11), "stone").get((10, -60, 11)) == AIR
    # A punch puts it out: heard (level event 1009), by the one who did it too - and not seen to break (no 2001).
    a.level_events.clear()
    dig(a, (8, -60, 11), 900)
    assert collect(a).get((8, -60, 11)) == AIR
    assert [(e[0], e[1]) for e in a.level_events] == [(1009, (8, -60, 11))], a.level_events
    # A command sets one, and soul fire: neither has an item.
    assert put((8, -60, 11), "fire").get((8, -60, 11)) == fire
    assert put((10, -60, 13), "soul_fire").get((10, -60, 13), AIR) == AIR, "soul fire on stone goes at once"


def is_fire(state) -> bool:
    return state is not None and mc.BLOCK["kFire"] - 31 <= state <= mc.BLOCK["kFire"] + 480      # its 512 states


@test()
def fire_burns_what_burns_and_dies(srv: Server):
    """FireBlock.tick: a fire beside wool burns it away - into more fire, or into nothing - and with nothing left
    to burn every fire that came of it goes out; TNT beside a fire goes off. All of it is chance: the scenario
    waits for what has to come of it sooner or later."""
    a, put, hit, hold = block_start(srv)
    wool, first = (8, -60, 12), (8, -60, 11)
    put(wool, "white_wool")
    assert put(first, "fire")[first] == mc.BLOCK["kFire"]
    # The wool burns (one tick of the fire in five, a tick every 30 to 39 of the game's)...
    seen = until(a, lambda c: wool in c, ticks=6000)
    assert seen[wool] == AIR or is_fire(seen[wool]), seen
    # ...and then nothing does: every fire there is, or comes to be, goes out.
    seen.setdefault(first, mc.BLOCK["kFire"])
    seen |= until(a, lambda c: not any(is_fire(s) for s in (seen | c).values()), ticks=12000)
    assert seen[first] == AIR and seen[wool] == AIR, seen
    assert all(s == AIR for s in seen.values()), f"a fire leaves nothing but air where it burned: {seen}"
    # TNT: what burns it primes it (TntBlock.prime: the fuse of a TNT that is lit).
    put((14, -60, 16), "tnt")
    put((14, -60, 17), "fire")
    a.sounds.clear()
    until(a, lambda c: bool(of_type(a, "kTnt")), ticks=6000)
    assert mc.SOUND["kEntityTntPrimed"] in [s[0] for s in a.sounds], a.sounds


@test()
def fire_goes_out_in_the_rain(srv: Server):
    """Level.isRainingAt, as a fire asks it and as what burns does: under an open sky, in the rain, a fire's tick
    puts it out one time in five and more, and a burning pig is out at once; under a roof both burn on - and so
    does a fire on netherrack, rain or not. Thirty fires of each sort: in their first hundred ticks a fire on
    grass dies of nothing but rain (FireBlock.tick: on what does not burn, not before its fifth tick)."""
    a, put, hit, hold = block_start(srv)
    fire = mc.BLOCK["kFire"]
    assert said_one(a, "weather rain") == tr("commands.weather.set.rain")
    collect(a, ticks=30)                                    # "it rains" from the twentieth step of the level up
    assert a.rain_level > 0.2, a.rain_level
    run_command(a, "fill -7 -58 15 24 -58 17 stone")        # a roof, wide enough that no rain falls beside a fire either
    run_command(a, "fill -6 -61 23 23 -61 23 netherrack")
    run_command(a, "fill -6 -60 16 23 -60 16 fire")
    run_command(a, "fill -6 -60 20 23 -60 20 fire")
    run_command(a, "fill -6 -60 23 23 -60 23 fire")
    # What burns and stands in the rain is put out; under the roof it burns on.
    before = set(of_type(a, "kPig"))
    run_command(a, "summon pig 8.5 -60 20.5 {Fire:2000s,NoAI:1b,Invulnerable:1b}")
    (wet,) = set(of_type(a, "kPig")) - before
    run_command(a, "summon pig 8.5 -60 16.5 {Fire:2000s,NoAI:1b,Invulnerable:1b}")
    (dry,) = set(of_type(a, "kPig")) - before - {wet}
    changes = collect(a, ticks=80)
    assert not a.entities[wet].data[D_FLAGS][1] & 0x01 and a.entities[dry].data[D_FLAGS][1] & 0x01
    row = range(-6, 24)
    assert all(changes.get((x, -60, 16), fire) != AIR for x in row), "a fire under a roof went out"
    assert all(changes.get((x, -60, 23), fire) != AIR for x in row), "a fire on netherrack went out"
    out = sum(changes.get((x, -60, 20)) == AIR for x in row)
    assert out >= 1, "thirty fires in the rain, and all of them burn on"


@test()
def lava_sets_fire_to_what_burns(srv: Server):
    """LavaFluid.randomTick: the air over lava, beside something that lava lights, catches fire - where somebody
    is near enough (the game rule), and nowhere else."""
    a, put, hit, hold = block_start(srv)
    run_command(a, "fill 7 -61 15 9 -61 17 stone")
    put((8, -61, 16), "lava")
    put((9, -60, 16), "oak_planks")
    run_command(a, "gamerule minecraft:fire_spread_radius_around_player 0")
    run_command(a, "gamerule minecraft:random_tick_speed 400")
    assert not any(is_fire(s) for s in collect(a, ticks=300).values()), "lava lit a fire with nobody near enough"
    run_command(a, "gamerule minecraft:fire_spread_radius_around_player 128")
    lit = until(a, lambda c: any(is_fire(s) for s in c.values()), ticks=3000)
    run_command(a, "gamerule minecraft:random_tick_speed 0")
    assert all(pos[1] >= -60 for pos, s in lit.items() if is_fire(s)), lit


@test()
def what_is_in_a_fire_burns(srv: Server):
    """BaseFireBlock.entityInside, in ticks of the game: what lives is lit for eight seconds and burnt by a point -
    by two in soul fire - as often as the cooldown of a hit lets it be; an item has five points to lose, and one
    that no fire hurts lies there. (The same ticks on a vanilla server: tests/unit/data/physics_hurt.bin.)"""
    a = wet_start(srv)
    T = mc.DAMAGE_TYPE
    run_command(a, "gamerule minecraft:fire_spread_radius_around_player 0")

    def health(tag: str) -> float:
        return float(said_one(a, f"data get entity @e[tag={tag},limit=1] Health")["with"][-1]["extra"][0]["text"])

    def pig(tag: str, x: int) -> int:
        before = set(of_type(a, "kPig"))
        assert said_one(a, f'summon pig {x}.5 -60 20.5 {{Tags:["{tag}"],{NO_SPEED}}}')["translate"] == "commands.summon.success"
        settle(a)
        (eid,) = set(of_type(a, "kPig")) - before
        return eid

    run_command(a, "setblock 12 -60 20 fire")
    eid = pig("fire", 12)
    step_game(a, 2)
    assert health("fire") == 9.0 and a.damage_events[-1][:2] == (eid, T["minecraft:in_fire"]), a.damage_events[-1]
    assert a.entities[eid].data[D_FLAGS][1] & 0x01, "it burns, and is seen to"
    step_game(a, 9)         # the cooldown of a hit lets the next through ten ticks on: the block again, before the fire it burns with
    assert health("fire") == 8.0 and a.damage_events[-1][:2] == (eid, T["minecraft:in_fire"]), a.damage_events[-1]
    run_command(a, "setblock 12 -60 20 air")
    run_command(a, "kill @e[tag=fire]")
    # Soul fire: two points.
    run_command(a, "setblock 16 -61 20 soul_sand")
    run_command(a, "setblock 16 -60 20 soul_fire")
    eid = pig("soul", 16)
    step_game(a, 2)
    assert health("soul") == 8.0 and a.damage_events[-1][:2] == (eid, T["minecraft:in_fire"]), a.damage_events[-1]
    run_command(a, "kill @e[tag=soul]")
    # An item: a point a tick of its five - and none of one that fire does not hurt.
    run_command(a, "setblock 20 -60 20 fire")
    run_command(a, 'summon item 20.5 -60 20.5 {Item:{id:"minecraft:stick",count:1}}')
    run_command(a, 'summon item 20.5 -60 20.5 {Item:{id:"minecraft:netherite_ingot",count:1}}')
    settle(a)
    assert items_of(a, "kStick") and items_of(a, "kNetheriteIngot")
    step_game(a, 8)
    assert not items_of(a, "kStick") and items_of(a, "kNetheriteIngot")
    # An armor stand: a fire lights it, and one that burns loses all it has in six ticks (ArmorStand.hurtServer:
    # #ignites_armor_stands, #burns_armor_stands - no cooldown between its hits).
    run_command(a, "setblock 24 -60 20 fire")
    run_command(a, "summon armor_stand 24.5 -60 20.5")
    settle(a)
    assert of_type(a, "kArmorStand")
    step_game(a, 5)
    assert of_type(a, "kArmorStand")
    step_game(a, 2)
    assert not of_type(a, "kArmorStand")


@test()
def a_dispenser_lights_a_fire(srv: Server):
    """FlintAndSteelDispenseItemBehavior: a fire in the block before the dispenser, and the flint and steel worn
    by one - and by one more where there was nothing to light: that is no failure either (a vanilla server says
    so: block_probe.py, section fire)."""
    a = wet_start(srv)
    at, front = (8, -60, 14), (9, -60, 14)
    setblock(a, at, 'dispenser[facing=east]{Items:[{Slot:0b,id:"minecraft:flint_and_steel",count:1}]}')
    setblock(a, (8, -59, 14), "redstone_block")
    a.level_events.clear()
    assert step_game(a, 5).get(front) == mc.BLOCK["kFire"]
    assert [e[0] for e in a.level_events] == [1000, 2000], a.level_events
    assert "minecraft:damage" in tag_of(a, at, "Items[0].components") and "1" in tag_of(a, at, "Items[0].components")
    # Again, with the fire there: nothing to light - and it is worn once more.
    setblock(a, (8, -59, 14), "air")
    step_game(a, 2)
    setblock(a, (8, -59, 14), "redstone_block")
    a.level_events.clear()
    assert step_game(a, 5) == {}
    assert [e[0] for e in a.level_events] == [1000, 2000], a.level_events
    assert "2" in tag_of(a, at, "Items[0].components")


def cursors_of(c: Client, pos: tuple) -> str:
    """What /data get says of a sculk catalyst's cursors, as the text it is."""
    return shown(run_command(c, f"data get block {pos[0]} {pos[1]} {pos[2]} cursors")["said"][0]["with"][-1])


@test()
def a_sculk_catalyst_spreads_a_charge(srv: Server):
    """SculkSpreader, a charge at a time (a tag puts them there): one of a single point over grass grows a vein
    under itself, turns the grass into sculk, has that spread veins onto the ground around it, and is spent -
    the vein it stood in gone with it. A larger one, in time, grows something on the sculk it made."""
    a = wet_start(srv)
    B = mc.BLOCK
    catalyst, at = (8, -60, 14), (8, -60, 20)
    assert setblock(a, catalyst, "sculk_catalyst")[catalyst] == B["kSculkCatalyst"]
    assert cursors_of(a, catalyst) == "[]"
    setblock(a, catalyst, "air")
    setblock(a, catalyst, f"sculk_catalyst{{cursors:[{{pos:[I;{at[0]},{at[1]},{at[2]}],charge:1}}]}}")
    assert cursors_of(a, catalyst) == "[{charge: 1, pos: [I; 8, -60, 20]}]", cursors_of(a, catalyst)
    a.sounds.clear()
    a.level_events.clear()
    changes = step_game(a, 1)
    vein = B["kSculkVein"] - 64         # a vein that lies on the block under it (down: true), and on nothing else
    assert changes == {(8, -61, 20): B["kSculk"], at: AIR, (7, -60, 20): vein, (9, -60, 20): vein, (8, -60, 19): vein,
                       (8, -60, 21): vein}, changes
    assert [s[0] for s in a.sounds] == [mc.SOUND["kBlockSculkSpread"]] * 2, a.sounds
    assert [(e[0], e[1]) for e in a.level_events] == [(3006, at)], a.level_events
    assert cursors_of(a, catalyst) == "[]"
    # A charge of a thousand, far enough from the catalyst for something to grow (four blocks): sooner or later a
    # sensor stands on the sculk - or a shrieker, one time in eleven.
    far = (8, -60, 26)
    setblock(a, catalyst, "air")
    setblock(a, catalyst, f"sculk_catalyst{{cursors:[{{pos:[I;{far[0]},{far[1]},{far[2]}],charge:1000}}]}}")
    assert run_command(a, "tick unfreeze")["said"]
    grown = (B["kSculkSensor"], B["kSculkShrieker"])
    seen = until(a, lambda c: any(s in grown for s in c.values()), ticks=6000)
    (where,) = [pos for pos, s in seen.items() if s in grown][:1]
    assert seen.get((where[0], where[1] - 1, where[2])) == B["kSculk"], "what grows stands on sculk"


@test()
def a_sculk_catalyst_blooms_for_the_dead(srv: Server):
    """CatalystListener: something that dies within eight blocks of a catalyst makes it bloom - lit for eight
    ticks, heard, a pair of souls over it - and what it would have left of experience spreads from where it
    lay; it leaves no orbs. Further off, nothing. A player's death feeds it seven points a level."""
    a, b, _, _ = hurt_start(srv)
    B = mc.BLOCK
    catalyst = (8, -60, 14)
    assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
    assert setblock(a, catalyst, "sculk_catalyst")[catalyst] == B["kSculkCatalyst"]
    # Out of earshot: nine blocks.
    run_command(a, 'summon pig 8.5 -60 23.5 {Tags:["far"],' + NO_SPEED + '}')
    run_command(a, "kill @e[tag=far]")
    assert catalyst not in step_game(a, 3)
    # Within it: the catalyst blooms, and the ground the pig died on turns.
    run_command(a, 'summon pig 8.5 -60 18.5 {Tags:["near"],' + NO_SPEED + '}')
    a.sounds.clear()
    a.particles.clear()
    got = run_command(a, "kill @e[tag=near]", ticks=1)["blocks"]
    got |= step_game(a, 2)
    assert got.get(catalyst) == B["kSculkCatalyst"] - 1, got
    assert got.get((8, -61, 18)) == B["kSculk"], got
    assert mc.SOUND["kBlockSculkCatalystBloom"] in [s[0] for s in a.sounds], a.sounds
    assert [p[0] for p in a.particles if p[0] == mc.PARTICLE["kSculkSoul"]], a.particles
    assert step_game(a, 8).get(catalyst) == B["kSculkCatalyst"], "the bloom is over eight ticks on"
    assert not of_type(a, "kExperienceOrb")
    # Bob, with three levels to his name, dies beside it: twenty-one points go into the ground, none onto it.
    # (The game stands still: a player dies by its own tick all the same, and the charge waits for the game's.)
    run_command(a, "gamemode survival Bob")
    run_command(a, "experience set Bob 3 levels")
    b.send("move_player_pos", struct.pack(">dddB", 10.5, -60.0, 16.5, 1))
    collect(a, ticks=4)
    got = run_command(a, "kill Bob", ticks=4)["blocks"]
    assert got == {catalyst: B["kSculkCatalyst"] - 1}, got
    got = step_game(a, 3)
    assert [pos for pos, s in got.items() if s == B["kSculk"] and pos[1] == -61 and pos[2] == 16], got
    step_game(a, 10)
    assert not of_type(a, "kExperienceOrb"), "what a catalyst took is not left as orbs"


def block_data(srv: Server, pos: tuple, path: str = "") -> str:
    """`data get block` on the console: what it answers, behind the colon."""
    since = len(srv.read_log())
    srv.console(f"data get block {pos[0]} {pos[1]} {pos[2]} {path}".rstrip())
    head = f"{pos[0]}, {pos[1]}, {pos[2]} has the following block data: "
    return srv.wait_log(head, since=since)[since:].split(head, 1)[1].splitlines()[0]


@test()
def chiseled_bookshelf(srv: Server):
    """Six books in a chiseled bookshelf: a click with a book puts it into the sixth of the front that was hit, an
    empty hand takes it; the block says which sixths hold one, a comparator reads the one touched last, a hopper
    fills it with books and nothing else (server/bookshelves.cpp)."""
    a, put, hit, hold = block_start(srv)
    B, S = mc.BLOCK, mc.SOUND
    look(a, 0.0, 0.0)       # south: what is placed faces north, its front is face 2
    settle(a)
    empty = B["kChiseledBookshelf"]     # facing north, no slot occupied; slot n occupied: - (32 >> n)
    at = (8, -60, 11)
    hold(0, "kChiseledBookshelf")
    assert hit((8, -61, 11)).get(at) == empty
    put((8, -60, 13), "redstone_wire")
    put((8, -60, 12), "comparator[facing=north]")

    def sixth(column: int, row: int) -> dict:
        a.sounds.clear()
        return hit(at, face=2, cursor=(0.9 - 0.4 * column, 0.75 - 0.5 * row, 0.0))

    def reads(got: dict, power: int) -> None:
        if got.get((8, -60, 13)) != line(power, "z"):
            until(a, lambda c: c.get((8, -60, 13)) == line(power, "z"), ticks=10)

    # A book goes into the sixth that was hit; the comparator reads that slot, counted from one.
    hold(1, "kBook")
    settle(a)
    got = sixth(1, 0)
    assert got.get(at) == empty - 16 and [x[0] for x in a.sounds] == [S["kBlockChiseledBookshelfInsert"]], (got, a.sounds)
    reads(got, 2)
    hold(2, "kEnchantedBook", 1)
    settle(a)
    got = sixth(2, 1)
    assert got.get(at) == empty - 16 - 1 and [x[0] for x in a.sounds] == [S["kBlockChiseledBookshelfInsertEnchanted"]], got
    reads(got, 6)
    # What is no book goes into no slot, another face is not its click, and an empty slot gives nothing.
    hold(3, "kStone")
    settle(a)
    now = empty - 16 - 1
    assert sixth(0, 0).get(at, now) == now and hit(at, face=4, cursor=(0.0, 0.5, 0.5)).get(at, now) == now
    # Any hand takes the book of a slot that has one - into the inventory.
    got = sixth(1, 0)
    assert got.get(at) == empty - 1 and [x[0] for x in a.sounds] == [S["kBlockChiseledBookshelfPickup"]], (got, a.sounds)
    reads(got, 2)
    assert plain("kBook") in server_menu(a)
    # A hopper gives it books, one a slot, and keeps the rest.
    got = put((8, -59, 11), 'hopper{Items:[{Slot:0b,id:"minecraft:apple",count:1},{Slot:1b,id:"minecraft:book",count:1}]}')
    if got.get(at) != empty - 32 - 1:
        got |= until(a, lambda c: c.get(at) == empty - 32 - 1, ticks=30)
    reads(got, 1)
    put((8, -59, 11), "air")
    # What it holds is in its tag, and falls out of it.
    assert block_data(srv, at, "last_interacted_slot") == "0"
    run_command(a, "kill @e[type=item]")
    put(at, "air destroy")
    until(a, lambda c: bool(items_of(a, "kBook")) and bool(items_of(a, "kEnchantedBook")), ticks=10)


@test()
def ender_chest(srv: Server):
    """An ender chest shows its opener's own 27 stacks, whichever chest it is: what Alice puts into one she finds in
    another, Bob finds nothing of it, and it is hers still when she comes back (server/ender_chests.cpp)."""
    a, put, hit, hold = block_start(srv)
    S = mc.SOUND
    first, second = (8, -60, 11), (10, -60, 11)
    put(first, "ender_chest")
    put(second, "ender_chest")
    hold(0, "kStone", 20)
    settle(a)
    a.sounds.clear()
    hit(first)
    assert a.window and a.window["type"] == "kGeneric9x3" and a.window["title"] == {"translate": "container.enderchest"}, a.window
    assert a.window["slots"][:27] == [None] * 27 and [x[0] for x in a.sounds] == [S["kBlockEnderChestOpen"]], a.sounds
    menu_click(a, 54, 0, QUICK_MOVE)        # the first slot of the hotbar: 27 of the chest, 27 of the inventory
    settle(a, ticks=2)
    assert a.window["slots"][0] == plain("kStone", 20), a.window["slots"][:2]
    close_window(a)
    settle(a)
    assert [x[0] for x in a.sounds] == [S["kBlockEnderChestOpen"], S["kBlockEnderChestClose"]], a.sounds
    # The other chest shows the same stacks.
    hit(second)
    assert a.window and a.window["slots"][0] == plain("kStone", 20) and a.window["slots"][1:27] == [None] * 26
    close_window(a)
    settle(a)
    # Under a block that is solid the lid has no room: the click is taken, and nothing opens.
    put((10, -59, 11), "stone")
    hit(second, face=2, cursor=(0.5, 0.5, 0.0))
    assert a.window is None
    # Bob's is his own, and empty.
    b = srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    settle(a, b)
    click(b, first, 1, seq=1)
    collect(b)
    assert b.window and b.window["slots"][:27] == [None] * 27, b.window
    close_window(b)
    settle(a, b)
    b.close()
    a.expect("player_info_remove")
    # The block holds nothing: a hopper finds no container in it, and it spills nothing - it breaks into obsidian.
    put((8, -61, 11), "hopper")
    settle(a, ticks=10)
    assert block_data(srv, (8, -61, 11), "Items") == "[]"
    put((8, -61, 11), "grass_block")
    run_command(a, "kill @e[type=item]")
    put(first, "air destroy")
    until(a, lambda c: bool(items_of(a, "kObsidian")), ticks=10)
    assert not items_of(a, "kStone") and [e.data[D_ITEM][1][1] for e in items_of(a, "kObsidian")] == [8]
    # Alice leaves and comes back: her ender chest holds what it held.
    a.close()
    srv.wait_log("Alice left the game")
    c = srv.client()
    join(c, "Alice")
    c.send("player_loaded")
    settle(c)
    click(c, second, 2, seq=1, cursor=(0.5, 0.5, 0.0))
    collect(c)
    assert c.window is None                 # (the stone is still on it)
    srv.console("setblock 10 -59 11 air")
    collect(c)
    click(c, second, 1, seq=2)
    collect(c)
    assert c.window and c.window["slots"][0] == plain("kStone", 20), c.window


@test()
def jukebox(srv: Server):
    """A jukebox plays the disc that is put into it: every client near is told the song, the block gives a signal
    while it plays and a comparator reads which song; a click throws the disc out and the song is over
    (server/jukeboxes.cpp)."""
    a, put, hit, hold = block_start(srv)
    B = mc.BLOCK
    box, lamp = (8, -60, 11), (9, -60, 11)
    silent = B["kJukebox"]              # has_record false; with a disc: - 1
    assert put(box, "jukebox").get(box) == silent
    put(lamp, "redstone_lamp")
    put((8, -60, 13), "redstone_wire")
    put((8, -60, 12), "comparator[facing=north]")
    hold(0, "kMusicDisc13", 1)
    settle(a)
    mark = len(a.level_events)
    got = hit(box)
    assert got.get(box) == silent - 1 and got.get(lamp) == B["kRedstoneLamp"] - 1, got
    # (The song's id in minecraft:jukebox_song, whose entries a client is sent sorted: "11", "13", ...)
    assert [e[:3] for e in a.level_events[mark:]] == [(1010, box, 1)], a.level_events[mark:]
    if got.get((8, -60, 13)) != line(1, "z"):       # the comparator output of "13"
        until(a, lambda c: c.get((8, -60, 13)) == line(1, "z"), ticks=10)
    assert server_menu(a)[36] == plain("kMusicDisc13")      # (a creative player keeps what it put)
    settle(a, ticks=30)
    played = block_data(srv, box, "ticks_since_song_started")
    assert played.endswith("L") and int(played[:-1]) >= 30, played
    # Whatever the hand holds, a click throws the disc out: silence, and the signal is gone.
    run_command(a, "kill @e[type=item]")
    mark = len(a.level_events)
    got = hit(box)
    assert got.get(box) == silent and [e[:2] for e in a.level_events[mark:]] == [(1011, box)], (got, a.level_events[mark:])
    until(a, lambda c: bool(items_of(a, "kMusicDisc13")) and (got | c).get(lamp) == B["kRedstoneLamp"], ticks=10)
    # A song that is over stops by itself: twenty ticks after its end.
    put(box, "air")
    mark = len(a.level_events)
    put(box, 'jukebox[has_record=true]{RecordItem:{id:"minecraft:music_disc_11",count:1},ticks_since_song_started:1430L}')
    until(a, lambda c: any(e[0] == 1011 for e in a.level_events[mark:]), ticks=30)
    kept = block_data(srv, box)
    assert "music_disc_11" in kept and "ticks_since_song_started" not in kept, kept


@test()
def campfire(srv: Server):
    """A campfire cooks what lies on it, each thing for itself, and drops it when its time is up; what lives is
    burnt in one that is lit - twice as much by a soul campfire; a shovel puts it out and what burns lights it
    (server/campfires.cpp)."""
    a, put, hit, hold = block_start(srv)
    B, BE = mc.BLOCK, mc.BLOCK_ENTITY
    lit = B["kCampfire"]            # facing north, lit, no signal fire, dry; out: + 4; signal fire: - 2; wet: - 1
    fire = (8, -60, 11)

    def shown(at: tuple) -> list:
        told = [tag for where, kind, tag in a.block_entity_data if where == at and kind == BE["kCampfire"]]
        assert told, f"nothing was told about {at}"
        return [(i["Slot"], i["id"]) for i in told[-1]["Items"]]

    # Placed turned as its placer looks, lit; on a bale of hay its smoke is a signal.
    look(a, 0.0, 0.0)
    put((12, -60, 11), "hay_block")
    hold(0, "kCampfire")
    settle(a)
    assert hit((8, -61, 11)).get(fire) == lit + 8 and hit((12, -60, 11)).get((12, -59, 11)) == lit + 8 - 2
    assert put((12, -60, 11), "stone").get((12, -59, 11)) == lit + 8
    assert shown(fire) == []
    # What it cooks goes onto it, one a click, four in all - and what it does not cook does not.
    hold(1, "kBeef")
    settle(a)
    for n in range(5):
        hit(fire, face=2, cursor=(0.5, 0.2, 0.0))
    assert shown(fire) == [(n, "minecraft:beef") for n in range(4)], shown(fire)
    assert block_data(srv, fire, "CookingTotalTimes") == "[I; 600, 600, 600, 600]"
    # A shovel puts it out - what lay on it cools - and flint and steel light it again.
    hold(2, "kIronShovel", 1)
    settle(a)
    mark = len(a.level_events)
    assert hit(fire, face=2, cursor=(0.5, 0.2, 0.0)).get(fire) == lit + 8 + 4
    assert [e[:2] for e in a.level_events[mark:]] == [(1009, fire)], a.level_events[mark:]
    settle(a, ticks=10)
    assert block_data(srv, fire, "CookingTimes") == "[I; 0, 0, 0, 0]"
    hold(3, "kFlintAndSteel", 1)
    settle(a)
    assert hit(fire, face=2, cursor=(0.5, 0.2, 0.0)).get(fire) == lit + 8
    # One whose beef is nearly done: it drops as steak, and is seen to be gone.
    done = (8, -60, 14)
    put(done, 'campfire{Items:[{Slot:1b,id:"minecraft:beef",count:1}],CookingTimes:[I;0,592,0,0],CookingTotalTimes:[I;0,600,0,0]}')
    assert shown(done) == [(1, "minecraft:beef")]
    until(a, lambda c: bool(items_of(a, "kCookedBeef")), ticks=20)
    assert shown(done) == []
    # What lives is burnt: one point every half second by a campfire, two by a soul campfire.
    put((12, -60, 14), "soul_campfire")
    srv.console('summon pig 8.5 -59.5 14.5 {CustomName:"Warm",' + NO_SPEED + '}')
    srv.console('summon pig 12.5 -59.5 14.5 {CustomName:"Hot",' + NO_SPEED + '}')
    settle(a, ticks=25)
    health = {}
    for name in ("Warm", "Hot"):
        srv.console(f"data get entity @e[name={name},limit=1] Health")
        told = srv.wait_log(f"{name} has the following entity data: ")
        health[name] = float(re.search(name + r" has the following entity data: ([\d.]+)f", told).group(1))
    assert health["Hot"] < health["Warm"] < 10.0, health
    # What burns as it flies lights one that is out; water puts one out for good.
    out = (14, -60, 11)
    put(out, "campfire[lit=false]")
    srv.console("summon arrow 14.5 -57 11.5 {Fire:300s}")
    until(a, lambda c: c.get(out) == lit, ticks=30)
    # It spills what lay on it.
    run_command(a, "kill @e[type=item]")
    put(fire, "air destroy")
    # (Four stacks of one - or fewer of more, where two that lie together have become one.)
    until(a, lambda c: sum(e.data[D_ITEM][1][1] for e in items_of(a, "kBeef")) == 4, ticks=10)
    # One that is wet is not lit by anything.
    wet = lit + 4 - 1
    assert put(out, "campfire[lit=false,waterlogged=true]").get(out) == wet
    hold(3)
    assert hit(out, face=2, cursor=(0.5, 0.2, 0.0)).get(out, wet) == wet


@test()
def brewing_stand(srv: Server):
    """A brewing stand brews what its reagent makes of its bottles - four hundred ticks, a brew of its fuel - and is
    heard when it is done; its menu shows the brew and the fuel, takes a bottle a place, reagents and fuel each
    into its own slot, and its block says which bottles stand (server/brewing.cpp)."""
    a, put, hit, hold = block_start(srv)
    B = mc.BLOCK
    stand = (8, -60, 11)
    empty = B["kBrewingStand"]      # no bottle; has_bottle_0: - 4, has_bottle_1: - 2, has_bottle_2: - 1
    water = 'id:"minecraft:potion",components:{"minecraft:potion_contents":{potion:"minecraft:water"}}'
    # One that is ten ticks from done: its two bottles of water are awkward potions then, one wart is gone.
    mark = len(a.level_events)
    got = put(stand, 'brewing_stand{BrewTime:10,Fuel:3,Items:[{Slot:0b,%s},{Slot:2b,%s},{Slot:3b,id:"minecraft:nether_wart",'
                     'count:2},{Slot:4b,id:"minecraft:blaze_powder",count:1}]}' % (water, water))
    got |= until(a, lambda c: any(e[:2] == (1035, stand) for e in a.level_events[mark:]), ticks=30)
    assert got.get(stand) == empty - 4 - 1, got
    held = block_data(srv, stand, "Items")
    assert held.count('"minecraft:awkward"') == 2 and "minecraft:water" not in held and "minecraft:nether_wart" in held, held
    # Nether wart makes nothing of an awkward potion: it brews no more, and the fuel it had lit is as it was.
    settle(a, ticks=5)
    assert block_data(srv, stand, "BrewTime") == "0" and block_data(srv, stand, "Fuel") == "3"
    # Its menu: five slots and four numbers - the brew, the fuel, how long a brew takes, how many a fuel is good for.
    hit(stand)
    assert a.window and a.window["type"] == "kBrewingStand" and a.window["title"] == {"translate": "container.brewing"}, a.window
    assert a.window["data"] == {0: 0, 1: 3, 2: 400, 3: 20}, a.window["data"]
    assert [s and s[0] for s in a.window["slots"][:5]] == [I["kPotion"], None, I["kPotion"], I["kNetherWart"], I["kBlazePowder"]]
    # The wart out, blaze powder in its place: it makes strength of what is awkward, and the stand brews.
    menu_click(a, 3, 0, QUICK_MOVE)
    hold(0, "kBlazePowder", 4)
    settle(a, ticks=2)
    menu_click(a, 32, 0, PICKUP)
    menu_click(a, 3, 0, PICKUP)
    settle(a, ticks=6)
    assert a.window["slots"][3] == plain("kBlazePowder", 4) and a.window["data"][1] == 2, (a.window["slots"][:5], a.window["data"])
    assert 380 < a.window["data"][0] < 400, a.window["data"]
    # What is none of the three goes into none of its slots; a bottle goes into a place that is free, one only.
    hold(1, "kDirt", 3)
    hold(2, "kGlassBottle", 5)
    settle(a, ticks=2)
    menu_click(a, 33, 0, QUICK_MOVE)
    menu_click(a, 34, 0, QUICK_MOVE)
    settle(a, ticks=2)
    assert a.window["slots"][1] == plain("kGlassBottle", 1) and a.window["slots"][34] == plain("kGlassBottle", 4), a.window["slots"]
    assert plain("kDirt", 3) in a.window["slots"][5:32]
    close_window(a)
    assert collect(a).get(stand, empty - 7) == empty - 7
    # A name is its menu's title, and what it holds it spills.
    put((10, -60, 11), 'brewing_stand{CustomName:"Still"}')
    hit((10, -60, 11))
    assert a.window and a.window["title"] == "Still", a.window
    close_window(a)
    run_command(a, "kill @e[type=item]")
    put(stand, "air destroy")
    until(a, lambda c: len(items_of(a, "kPotion")) == 2 and bool(items_of(a, "kBlazePowder")) and bool(items_of(a, "kGlassBottle")),
          ticks=10)


@test()
def lectern(srv: Server):
    """A lectern holds a book and shows it: a click lays one on it, its screen is the book and a page, whose buttons
    turn the page - a signal for two ticks - and take the book; a comparator reads the page (server/lecterns.cpp)."""
    a, put, hit, hold = block_start(srv)
    B, S = mc.BLOCK, mc.SOUND
    look(a, 0.0, 0.0)       # south: what is placed faces north
    settle(a)
    desk = (8, -60, 11)
    bare = B["kLectern"]    # facing north, no book, no signal; a book: - 2; powered: - 1
    hold(0, "kLectern")
    assert hit((8, -61, 11)).get(desk) == bare
    put((8, -60, 13), "redstone_wire")
    put((8, -60, 12), "comparator[facing=north]")

    def reads(got: dict, power: int) -> None:
        if got.get((8, -60, 13)) != line(power, "z"):
            until(a, lambda c: c.get((8, -60, 13)) == line(power, "z"), ticks=10)

    # A book and quill of three pages goes onto it - what is no book does not - and is heard.
    hold(1, "kStone")
    settle(a)
    assert hit(desk, face=2, cursor=(0.5, 0.5, 0.0)).get(desk, bare) == bare
    pages = varint(3) + b"".join(mc.mc_str(text) + b"\x00" for text in ("one", "two", "three"))
    a.send("set_creative_mode_slot", struct.pack(">h", 38) + mc.item_stack(I["kWritableBook"], 1, {"kWritableBookContent": pages}))
    a.send("set_carried_item", struct.pack(">h", 2))
    settle(a)
    a.sounds.clear()
    got = hit(desk, face=2, cursor=(0.5, 0.5, 0.0))
    assert got.get(desk) == bare - 2 and [s[0] for s in a.sounds] == [S["kItemBookPut"]], (got, a.sounds)
    reads(got, 1)
    # Its screen: one slot, the book, and one number, the page.
    hit(desk, face=2, cursor=(0.5, 0.5, 0.0))
    assert a.window and a.window["type"] == "kLectern" and a.window["title"] == {"translate": "container.lectern"}, a.window
    assert len(a.window["slots"]) == 1 and a.window["slots"][0][0] == I["kWritableBook"] and a.window["data"] == {0: 0}, a.window

    def button(n: int) -> dict:
        a.send("container_button_click", varint(a.window["id"]) + varint(n))
        return collect(a)

    # A page on: the lectern gives a signal for two ticks, the turn is heard, the comparator reads the page.
    mark = len(a.level_events)
    got = button(2)
    assert a.window["data"] == {0: 1} and [e[:2] for e in a.level_events[mark:]] == [(1043, desk)], (a.window, a.level_events[mark:])
    if got.get(desk) != bare - 2:
        got |= until(a, lambda c: c.get(desk) == bare - 2, ticks=6)
    reads(got, 8)
    # ...to the last page, where a page on is none; a jump to the first.
    button(2)
    mark = len(a.level_events)
    button(2)
    assert a.window["data"] == {0: 2} and not a.level_events[mark:]
    assert block_data(srv, desk, "Page") == "2"
    got = button(100)
    assert a.window["data"] == {0: 0}
    reads(got, 1)
    settle(a, ticks=4)
    # The book is taken: into the inventory, and the screen closes.
    got = button(3)
    settle(a, ticks=3)
    assert got.get(desk) == bare and a.window is None, (got, a.window)
    assert any(s and s[0] == I["kWritableBook"] for s in server_menu(a)), server_menu(a)
    reads(got, 0)
    # One with a book is broken: the book lies on it.
    put(desk, "lectern[has_book=true]{Book:{id:\"minecraft:writable_book\",components:{\"minecraft:writable_book_content\":"
              "{pages:[\"a\",\"b\"]}}},Page:1}")
    assert block_data(srv, desk, "Page") == "1"
    run_command(a, "kill @e[type=item]")
    put(desk, "air destroy")
    until(a, lambda c: bool(items_of(a, "kWritableBook")) and bool(items_of(a, "kLectern")), ticks=10)


@test()
def shelves(srv: Server):
    """A shelf holds three stacks that are seen: a click on its front swaps the third it hits with the main hand;
    under a signal it is `powered`, joins the powered shelves beside it - three at most - and a click swaps the
    row with the hotbar. A comparator behind it reads which thirds are full, a hopper fills it, and it spills
    what it held (server/shelves.cpp)."""
    a, put, hit, hold = block_start(srv)
    B, BE, S = mc.BLOCK, mc.BLOCK_ENTITY, mc.SOUND
    look(a, 0.0, 0.0)       # south: what is placed faces north, its front is face 2
    settle(a)
    shelf = B["kOakShelf"]  # facing north, not powered, unconnected, dry; powered: - 8; right, center, left: + 2, 4, 6

    def shown(at: tuple) -> dict:
        told = [tag for where, kind, tag in a.block_entity_data if where == at and kind == BE["kShelf"]]
        assert told, f"nothing was told about {at}"
        return told[-1]

    def front(at: tuple, third: int) -> dict:
        """A click on the front of the shelf, on a third of it: 0 is the left one of who looks at it (east here)."""
        a.sounds.clear()
        return hit(at, face=2, cursor=(0.9 - 0.4 * third, 0.5, 0.7))

    def hotbar() -> list:
        return [s and s[:2] for s in server_menu(a)[36:45]]

    # ---- placed with its back to its placer; a client is shown an empty one.
    hold(0, "kOakShelf")
    at = (8, -60, 11)
    assert hit((8, -61, 11)).get(at) == shelf
    assert shown(at) == {"Items": [], "align_items_to_bottom": 0}, shown(at)
    # (What reads it stands first: a block a command sets is not told of what is beside it.)
    put((8, -60, 13), "redstone_wire")
    put((8, -60, 12), "comparator[facing=north]")

    def reads(got: dict, power: int) -> None:
        if got.get((8, -60, 13)) != line(power, "z"):
            until(a, lambda c: c.get((8, -60, 13)) == line(power, "z"), ticks=10)

    # A stack in the hand goes onto the third that was clicked (a creative player keeps what it put), and a
    # comparator behind the shelf reads the thirds that are full, a bit each...
    hold(1, "kDiamond", 5)
    settle(a)
    got = front(at, 0)
    assert [s[0] for s in a.sounds] == [S["kBlockShelfPlaceItem"]], a.sounds
    assert shown(at) == {"Items": [{"Slot": 0, "id": "minecraft:diamond", "count": 5}], "align_items_to_bottom": 0}, shown(at)
    assert hotbar()[1] == (I["kDiamond"], 5)
    reads(got, 1)
    hold(3, "kStick", 7)
    settle(a)
    got = front(at, 2)
    assert [i["Slot"] for i in shown(at)["Items"]] == [0, 2]
    reads(got, 5)
    # ...another face is not the shelf's click, nor is the off hand...
    hit(at, face=1, cursor=(0.5, 1.0, 0.7))
    hit(at, face=2, hand=1, cursor=(0.5, 0.5, 0.7))
    assert len(shown(at)["Items"]) == 2
    # ...and an empty hand takes what lies there.
    hold(2)
    settle(a)
    front(at, 0)
    assert [s[0] for s in a.sounds] == [S["kBlockShelfTakeItem"]], a.sounds
    assert [i["Slot"] for i in shown(at)["Items"]] == [2] and hotbar()[2] == (I["kDiamond"], 5)
    # A hand that holds something else swaps.
    hold(1)
    settle(a)
    front(at, 2)
    assert [s[0] for s in a.sounds] == [S["kBlockShelfSingleSwap"]], a.sounds
    assert shown(at)["Items"] == [{"Slot": 2, "id": "minecraft:diamond", "count": 5}] and hotbar()[1] == (I["kStick"], 7)
    # A hopper fills it, and it is seen to.
    put((8, -59, 11), 'hopper{Items:[{Slot:0b,id:"minecraft:apple",count:1}]}')
    until(a, lambda c: len(shown(at)["Items"]) == 2, ticks=30)
    assert shown(at)["Items"][0] == {"Slot": 0, "id": "minecraft:apple", "count": 1}, shown(at)
    put((8, -59, 11), "air")
    # It spills what it held.
    run_command(a, "kill @e[type=item]")
    put(at, "air destroy")
    until(a, lambda c: bool(items_of(a, "kApple")) and bool(items_of(a, "kDiamond")) and bool(items_of(a, "kOakShelf")), ticks=10)
    run_command(a, "kill @e[type=item]")

    # ---- a row. Under a signal a shelf is powered, and joins the powered shelves beside it that face its way.
    row = [(10, -60, 11), (11, -60, 11), (12, -60, 11)]        # its left end is the eastern one (facing north)
    for pos in row + [(9, -60, 11)]:
        assert put(pos, "oak_shelf").get(pos) == shelf
    a.sounds.clear()
    assert put((11, -61, 11), "redstone_block").get(row[1]) == shelf - 8
    assert [s[0] for s in a.sounds] == [S["kBlockShelfActivate"]], a.sounds
    got = put((12, -61, 11), "redstone_block")
    assert (got.get(row[2]), got.get(row[1])) == (shelf - 8 + 6, shelf - 8 + 2), got
    got = put((10, -61, 11), "redstone_block")
    assert (got.get(row[0]), got.get(row[1])) == (shelf - 8 + 2, shelf - 8 + 4), got
    # A fourth stays by itself: a row is three shelves.
    got = put((9, -61, 11), "redstone_block")
    assert got.get((9, -60, 11)) == shelf - 8 and row[0] not in got, got
    # A click on any of the three swaps them with the hotbar, the right end of the row with the hotbar's.
    give(a, 36 + 8, I["kApple"], 2)
    hold(4)
    settle(a)
    before = hotbar()
    assert before[0] == (I["kOakShelf"], 64) and before[8] == (I["kApple"], 2) and before[4] is None, before
    front(row[1], 1)
    assert [s[0] for s in a.sounds] == [S["kBlockShelfMultiSwap"]], a.sounds
    assert hotbar() == [None] * 9
    held = [[(i["Slot"], i["id"], i["count"]) for i in shown(pos)["Items"]] for pos in (row[2], row[1], row[0])]
    assert held == [[(0, "minecraft:oak_shelf", 64), (1, "minecraft:stick", 7), (2, "minecraft:diamond", 5)],
                    [(0, "minecraft:stick", 7)], [(2, "minecraft:apple", 2)]], held
    front(row[0], 0)
    assert hotbar() == before
    # One that loses its signal leaves the row, and the row is no more.
    a.sounds.clear()
    got = put((11, -61, 11), "stone")
    assert (got.get(row[0]), got.get(row[1]), got.get(row[2])) == (shelf - 8, shelf, shelf - 8), got
    assert [s[0] for s in a.sounds] == [S["kBlockShelfDeactivate"]], a.sounds
    # ...and when the middle one, joined again, goes.
    got = put((11, -61, 11), "redstone_block")
    assert (got.get(row[0]), got.get(row[1]), got.get(row[2])) == (shelf - 8 + 2, shelf - 8 + 4, shelf - 8 + 6), got
    got = put(row[1], "air")
    assert (got.get(row[0]), got.get(row[2])) == (shelf - 8, shelf - 8), got

    # ---- its tag: what it holds, and how it lies.
    tagged = (6, -60, 11)
    put(tagged, 'oak_shelf{Items:[{Slot:1b,id:"minecraft:apple",count:2},{Slot:5b,id:"minecraft:stone",count:1}],'
                'align_items_to_bottom:1b,CustomName:"no"}')
    assert shown(tagged) == {"Items": [{"Slot": 1, "id": "minecraft:apple", "count": 2}], "align_items_to_bottom": 1}, shown(tagged)
    said = run_command(a, "data get block 6 -60 11")["said"]
    assert "CustomName" not in str(said) and "align_items_to_bottom" in str(said), said


@test()
def heads_and_banners(srv: Server):
    """A head stands turned as its placer looks, or against the block it is put on, and is `powered` under a
    signal; a banner stands on, or hangs against, what is solid. Each is what its tag - or its item - says: a
    client is shown it, a note block under a head plays the sound the head names, and the block drops as an
    item that has it all again (server/heads.cpp)."""
    a, put, hit, hold = block_start(srv)
    B, BE = mc.BLOCK, mc.BLOCK_ENTITY
    look(a, 0.0, 0.0)       # south
    settle(a)

    def shown(at: tuple, of: int):
        """What the client was last told of the block entity there: its update tag."""
        told = [tag for where, kind, tag in a.block_entity_data if where == at and kind == of]
        assert told, f"nothing was told about {at}"
        return told[-1]

    def dropped(item: str) -> tuple:
        (stack,) = [e.data[D_ITEM][1] for e in items_of(a, item)]
        run_command(a, "kill @e[type=item]")
        return stack

    # ---- a head. Standing (`powered` true / false x 16, `rotation`): rotation 0 for who looks south.
    hold(0, "kSkeletonSkull")
    at = (8, -60, 11)
    assert hit((8, -61, 11)).get(at) == B["kSkeletonSkull"]
    assert shown(at, BE["kSkull"]) == {}
    assert put((9, -60, 11), "redstone_block").get(at) == B["kSkeletonSkull"] - 16
    assert put((9, -60, 11), "air").get(at) == B["kSkeletonSkull"]
    # Against a block (`facing` north, south, west, east x 2, `powered`): it looks away from it.
    put((8, -60, 13), "stone")
    assert hit((8, -60, 13), face=2).get((8, -60, 12)) == B["kSkeletonWallSkull"]
    # Whose it is, what it sounds like and its name are its tag's: shown, played, and dropped with it.
    head = (11, -60, 11)
    put(head, 'player_head{profile:{name:"Notch"},note_block_sound:"minecraft:entity.pig.ambient",custom_name:"Bob"}')
    assert shown(head, BE["kSkull"]) == {"profile": {"name": "Notch"}, "note_block_sound": "minecraft:entity.pig.ambient",
                                         "custom_name": "Bob"}, shown(head, BE["kSkull"])
    put((11, -61, 11), "note_block")
    a.sounds.clear()
    put((11, -61, 12), "redstone_block")
    until(a, lambda c: bool(a.sounds), ticks=10)
    assert a.sounds == [("minecraft:entity.pig.ambient", 2, (11.5, -60.5, 11.5), 3.0, 1.0)], a.sounds
    put((11, -61, 12), "air")
    put(head, "air destroy")
    until(a, lambda c: bool(items_of(a, "kPlayerHead")), ticks=10)
    stack = dropped("kPlayerHead")
    assert stack[2]["kNoteBlockSound"] == "minecraft:entity.pig.ambient" and plain_text(stack[2]["kCustomName"]) == "Bob", stack
    assert stack[2]["kProfile"][0][0] == "Notch", stack
    # ...and its item's: placed, it is the head it was.
    give_stack(a, 36 + 1, "kPlayerHead", {"kNoteBlockSound": mc.mc_str("minecraft:entity.cow.ambient")})
    hold(1)
    settle(a)
    assert hit((13, -61, 11)).get((13, -60, 11)) == B["kPlayerHead"]
    assert shown((13, -60, 11), BE["kSkull"]) == {"note_block_sound": "minecraft:entity.cow.ambient"}

    # ---- a banner. Standing it is turned to its placer (`rotation` 8), and goes with what it stands on.
    hold(2, "kWhiteBanner", 16)
    got = hit((8, -61, 5))
    assert got.get((8, -60, 5)) == B["kWhiteBanner"], (got, B["kWhiteBanner"])
    assert shown((8, -60, 5), BE["kBanner"]) == {"components": {}}
    assert put((8, -61, 5), "air").get((8, -60, 5)) == AIR
    put((8, -61, 5), "grass_block")
    # On a wall (`facing`), and gone with it.
    put((10, -60, 13), "stone")
    assert hit((10, -60, 13), face=2).get((10, -60, 12)) == B["kWhiteWallBanner"]
    assert put((10, -60, 13), "air").get((10, -60, 12)) == AIR
    # Its patterns and its name: shown, picked with the block, dropped with it.
    flag = (6, -60, 11)
    put(flag, 'red_banner{patterns:[{pattern:"minecraft:creeper",color:"white"}],CustomName:"Flag"}')
    tag = shown(flag, BE["kBanner"])
    assert tag == {"patterns": [{"pattern": "minecraft:creeper", "color": "white"}], "CustomName": "Flag", "components": {}}, tag
    hold(3)
    a.send("pick_item_from_block", mc.pack_block_pos(*flag) + b"\x00")
    settle(a, ticks=2)
    picked = server_menu(a)[36 + 3]
    assert picked[:2] == (I["kRedBanner"], 1) and plain_text(picked[2]["kCustomName"]) == "Flag", picked
    assert len(picked[2]["kBannerPatterns"]) == 1 and picked[2]["kBannerPatterns"][0][1] == 0, picked   # (white: dye 0)
    put(flag, "air destroy")
    until(a, lambda c: bool(items_of(a, "kRedBanner")), ticks=10)
    stack = dropped("kRedBanner")
    assert stack[2]["kBannerPatterns"] == picked[2]["kBannerPatterns"] and plain_text(stack[2]["kCustomName"]) == "Flag", stack

    # ---- the wither: the third skull, by a hand, on a T of soul sand. (A command places no skull "by" anybody.)
    for x, y in ((4, -60), (3, -59), (4, -59), (5, -59)):
        put((x, y, 4), "soul_sand")
    put((3, -58, 4), "wither_skeleton_skull")
    put((4, -58, 4), "wither_skeleton_skull")
    assert put((5, -58, 4), "wither_skeleton_skull").get((4, -60, 4)) is None and not of_type(a, "kWither")
    put((5, -58, 4), "air")
    hold(4, "kWitherSkeletonSkull")
    changes = hit((5, -59, 4))
    assert all(changes.get(p) == AIR for p in ((4, -60, 4), (3, -59, 4), (4, -59, 4), (5, -59, 4), (3, -58, 4), (4, -58, 4),
                                               (5, -58, 4))), changes
    (wither,) = of_type(a, "kWither").values()
    assert wither.pos == (4.5, -59.45, 4.5), wither.pos


@test()
def a_shelf_mushroom_and_infested_deepslate(srv: Server):
    """The shelf mushroom hangs on the whole face behind it, is the larger one after bone meal, goes with its
    wall - and what comes down on it is heard to bounce. Infested deepslate lies along the face it is put on."""
    a, put, hit, hold = block_start(srv)
    B, S = mc.BLOCK, mc.SOUND
    look(a, 0.0, 0.0)
    settle(a)
    put((8, -60, 13), "stone")
    hold(0, "kShelfMushroom")
    at = (8, -60, 12)
    assert hit((8, -60, 13), face=2).get(at) == B["kShelfMushroom"]            # `age` 0, 1 (x 4), `facing` north
    assert hit((8, -61, 5)).get((8, -60, 5), AIR) == AIR, "on no wall"
    hold(1, "kBoneMeal")
    assert hit(at).get(at) == B["kShelfMushroom"] + 4
    assert hit(at).get(at, B["kShelfMushroom"] + 4) == B["kShelfMushroom"] + 4
    a.sounds.clear()
    run_command(a, "summon pig 8.5 -57.0 12.5 {" + NO_SPEED + "}")
    until(a, lambda c: S["kBlockShelfMushroomBounce"] in [s[0] for s in a.sounds], ticks=40)
    assert put((8, -60, 13), "air").get(at) == AIR
    # Infested deepslate (`axis` x, y, z): the axis of the face that was clicked.
    put((11, -60, 13), "stone")
    hold(2, "kInfestedDeepslate")
    assert hit((11, -60, 13), face=2).get((11, -60, 12)) == B["kInfestedDeepslate"] + 1
    assert hit((11, -61, 5)).get((11, -60, 5)) == B["kInfestedDeepslate"]


@test(random_tick_speed=4096, simulation_distance=2)
def turtle_eggs(srv: Server):
    """Up to four of a turtle's eggs in a block; who mines them takes one. On sand, in the hour before dawn,
    they crack twice and then each is a small turtle (server/eggs.cpp)."""
    a, put, hit, hold = block_start(srv)
    B, S = mc.BLOCK, mc.SOUND
    egg = B["kTurtleEgg"]           # `eggs` 1..4 (x 3), `hatch` 0..2
    hold(0, "kTurtleEgg")
    at = (8, -60, 11)
    for more in range(4):
        assert hit((8, -61, 11)).get(at) == egg + 3 * more, more
    assert hit((8, -61, 11)).get(at, egg + 9) == egg + 9, "a fifth egg"
    assert not [e for e in a.level_events if e[0] == 2012], "on grass they do not settle"
    # Mined: three are left where four were, and it is heard.
    change_mode(a, "gamemode survival")
    a.send("move_player_status_only", b"\x01")      # (on the ground: in the air a block takes five times as long)
    hold(8)
    collect(a)
    a.sounds.clear()
    dig(a, at, 100)
    got = mine_for(a, at, 20)
    dig(a, at, 101, STOP_DESTROY)
    got.update(collect(a))
    assert got.get(at) == egg + 6, (got, egg)
    assert S["kEntityTurtleEggBreak"] in [s[0] for s in a.sounds], a.sounds
    change_mode(a, "gamemode creative")
    # On sand, before dawn: seen to settle as they are put there, and then they hatch.
    run_command(a, "time set 21100")
    put((12, -61, 11), "sand")
    events = len(a.level_events)
    a.sounds.clear()
    # (At four thousand random ticks a section every tick is one: they are cracked, and out, in three.)
    if put((12, -60, 11), "turtle_egg[eggs=3]").get((12, -60, 11)) != AIR:
        until(a, lambda c: c.get((12, -60, 11)) == AIR, ticks=200)
    # Seen to settle as they are put there and at each crack (onPlace), and each egg seen to break as it hatches.
    seen = [e[:3] for e in a.level_events[events:]]
    assert seen == [(2012, (12, -60, 11), 15)] * 3 + [(2001, (12, -60, 11), egg + 6 + 2)] * 3, seen
    settle(a)
    BABY = mc.AGEABLE_DATA["kBaby"]
    turtles = of_type(a, "kTurtle")
    assert len(turtles) == 3 and all(t.data[BABY] == (BOOL, True) for t in turtles.values()), turtles
    at = sorted(t.pos for t in turtles.values())      # a fifth of a block apart, from three tenths in
    assert [(round(x, 9), y, round(z, 9)) for x, y, z in at] == [(12.3, -60.0, 11.3), (12.5, -60.0, 11.3), (12.7, -60.0, 11.3)], at
    heard = [s[0] for s in a.sounds]
    assert heard.count(S["kEntityTurtleEggCrack"]) == 2 and heard.count(S["kEntityTurtleEggHatch"]) == 1, heard
    got = said_one(a, "data get entity @e[type=turtle,limit=1] Age")
    assert -24000 <= int(got["with"][-1]["extra"][0]["text"]) < -23000, got


@test()
def a_sniffer_egg_and_frogspawn(srv: Server):
    """A sniffer's egg cracks twice and is a small sniffer at its third tick - in half the time on moss;
    frogspawn lies on still water, goes with it, and is two to five tadpoles when its time has come."""
    a, put, hit, hold = block_start(srv)
    B, S = mc.BLOCK, mc.SOUND
    # Frogspawn goes on the water its holder looks at, and with it.
    hold(8, "kFrogspawn")
    put((8, -61, 5), "water")
    use(a, 900, 180.0, 30.0)
    assert collect(a).get((8, -60, 5)) == B["kFrogspawn"]
    assert put((8, -61, 5), "stone").get((8, -60, 5)) == AIR
    # The egg on moss: seen to be glad of it.
    put((4, -61, 4), "moss_block")
    events = len(a.level_events)
    put((4, -60, 4), "sniffer_egg")
    assert [e[:3] for e in a.level_events[events:] if e[0] == 3009] == [(3009, (4, -60, 4), 0)], a.level_events[events:]
    put((12, -61, 4), "water")
    put((12, -60, 4), "frogspawn")
    # A third of 12000 ticks and up to 300 more a crack; frogspawn 3600 to 12000.
    a.ignore |= {"sound"}
    mark = len(srv.read_log())
    srv.console("tick sprint 13000")
    srv.wait_log("Sprint completed", timeout=120, since=mark)
    a.mark_chat_read()
    changes = collect(a, ticks=4)
    a.mark_chat_read()
    assert changes.get((4, -60, 4)) == AIR and changes.get((12, -60, 4)) == AIR, changes
    (sniffer,) = of_type(a, "kSniffer").values()
    assert sniffer.data[mc.AGEABLE_DATA["kBaby"]] == (BOOL, True) and abs(sniffer.pos[0] - 4.5) < 0.01 and abs(sniffer.pos[2] - 4.5) < 0.01, sniffer.pos
    tadpoles = of_type(a, "kTadpole")
    assert 2 <= len(tadpoles) <= 5, tadpoles
    assert all(12.2 <= t.pos[0] <= 12.8 and t.pos[1] == -60.5 and 4.2 <= t.pos[2] <= 4.8 for t in tadpoles.values()), tadpoles


@test()
def blocks_that_answer_a_click(srv: Server):
    """The composter fills, is ready a second later and gives bone meal; redstone ore lights up; a respawn
    anchor takes glowstone and, in the overworld, blows up; the dragon's egg is somewhere else; the light block
    is a level more at an operator's click; the portal frame turns to who places it (server/clicked.cpp)."""
    a, put, hit, hold = block_start(srv)
    B, S = mc.BLOCK, mc.SOUND
    # Seven pies fill it (a pie always adds a layer: LevelEvent 1500 says so), and then it is ready.
    at = (8, -60, 11)
    put(at, "composter")
    hold(0, "kPumpkinPie")
    for level in range(1, 8):
        assert hit(at).get(at) == B["kComposter"] + level, level
    assert [e for e in a.level_events if e[0] == 1500] == [(1500, at, 1, False)] * 7, a.level_events
    assert hit(at).get(at, B["kComposter"] + 7) in (B["kComposter"] + 7, B["kComposter"] + 8), "a full one takes no more"
    until(a, lambda c: c.get(at) == B["kComposter"] + 8, ticks=40)
    a.sounds.clear()
    assert hit(at).get(at) == B["kComposter"]
    assert S["kBlockComposterEmpty"] in [s[0] for s in a.sounds], a.sounds
    until(a, lambda c: bool(items_of(a, "kBoneMeal")), ticks=10)
    # Redstone ore (`lit`: true, false).
    hold(1)
    ore = (10, -60, 11)
    put(ore, "redstone_ore")
    assert hit(ore).get(ore) == B["kRedstoneOre"] - 1
    # The light block: placed at its item's level, and one more at each click of who may.
    hold(2, "kLight")
    light = B["kLight"] - 31           # level 0..15 (x 2), waterlogged
    assert hit((6, -61, 11)).get((6, -60, 11)) == light + 31
    hold(1)
    assert hit((6, -60, 11)).get((6, -60, 11)) == light + 1
    # The frame of the end's portal: turned to its placer (who looks south: it faces north), no eye.
    hold(3, "kEndPortalFrame")
    assert hit((6, -61, 6)).get((6, -60, 6)) == B["kEndPortalFrame"]
    # The dragon's egg: gone from where it was clicked, and somewhere near.
    egg = (10, -60, 6)
    put(egg, "dragon_egg")
    hold(1)
    events = len(a.level_events)
    got = hit(egg)
    assert got.get(egg) == AIR and list(got.values()).count(B["kDragonEgg"]) == 1, got
    assert [e[:2] for e in a.level_events[events:]] == [(2015, egg)], a.level_events[events:]
    # The respawn anchor: charged with glowstone - and in the overworld a click on a charged one is the end of it.
    anchor = (4, -60, 8)
    put(anchor, "respawn_anchor")
    hold(4, "kGlowstone")
    a.sounds.clear()
    assert hit(anchor).get(anchor) == B["kRespawnAnchor"] + 1
    assert [s[0] for s in a.sounds] == [S["kBlockRespawnAnchorCharge"]], a.sounds
    hold(1)
    boom = len(a.explosions)
    got = hit(anchor)
    assert got.get(anchor) == AIR or is_fire(got.get(anchor)), got.get(anchor)
    assert len(a.explosions) == boom + 1
    # ...and leaves fire behind (Explosion.fire): on a third of the air it reached that has something whole under it.
    assert any(is_fire(s) for s in got.values())


@test()
def a_wither_rose_withers(srv: Server):
    """WitherRoseBlock: a flower that stands on what #supports_wither_rose has - netherrack too - and gives
    what lives in it the wither effect."""
    a, put, hit, hold = block_start(srv)
    hold(0, "kWitherRose")
    put((8, -61, 11), "netherrack")
    assert hit((8, -61, 11)).get((8, -60, 11)) == mc.BLOCK["kWitherRose"]
    put((10, -61, 11), "stone")
    assert hit((10, -61, 11)).get((10, -60, 11), AIR) == AIR
    run_command(a, "difficulty normal")
    run_command(a, "summon pig 8.5 -60 11.5 {NoAI:1b}")
    collect(a, ticks=4)
    got = said_one(a, 'data get entity @e[type=pig,limit=1] active_effects')
    assert got.get("translate") == "commands.data.entity.query" and "minecraft:wither" in json.dumps(got), got


@test()
def bone_meal_on_moss(srv: Server):
    """Bone meal on hanging moss (one more under its tip), on the pale moss carpet (the carpet above it), on glow
    lichen (one more face) and on the blocks of moss (their patch)."""
    a, put, hit, hold = block_start(srv)
    B = mc.BLOCK
    hold(0, "kBoneMeal")
    moss = B["kPaleHangingMoss"]
    put((8, -57, 11), "stone")
    put((8, -58, 11), "pale_hanging_moss")
    got = hit((8, -58, 11), face=2, cursor=(0.5, 0.5, 0.0))
    assert got.get((8, -59, 11)) == moss and got.get((8, -58, 11)) == moss + 1, got
    put((11, -60, 11), "stone")
    put((11, -59, 11), "stone")
    put((10, -60, 11), "pale_moss_carpet")
    got = hit((10, -60, 11))
    assert got.get((10, -59, 11)) == B["kPaleMossCarpet"] + 81 + 27, got
    put((6, -60, 11), "glow_lichen[down=true]")
    got = hit((6, -60, 11))
    assert any(pos not in ((6, -60, 11), (6, -59, 11)) and B["kGlowLichen"] - 127 <= state <= B["kGlowLichen"]
               for pos, state in got.items()), got
    for block in ("moss_block", "pale_moss_block"):
        put((8, -61, 6), block)
        events = len(a.level_events)
        hit((8, -61, 6))
        assert a.level_events[events:] == [(1505, (8, -61, 6), 15, False)], (block, a.level_events[events:])   # (what grows is drawn)
        run_command(a, "fill 5 -60 3 11 -59 9 air")


# ----------------------------------------------------------------------------- redstone

# The states of redstone, by their properties - written out from the layouts of the 26.3 blocks
# (blocks.json), not asked of the server: the first state of a block is its default state less
# what the default's own values add.
WIRE_FIRST = mc.BLOCK["kRedstoneWire"] - (2 * 432 + 2 * 144 + 2 * 3 + 2)      # (default: no side, no power)
_SIDE = {"up": 0, "side": 1, "none": 2}


def dust(power: int = 0, north: str = "none", east: str = "none", south: str = "none", west: str = "none") -> int:
    """redstone_wire: east (432), north (144), power (9), south (3), west (1); a side is up, side, none."""
    return WIRE_FIRST + _SIDE[east] * 432 + _SIDE[north] * 144 + power * 9 + _SIDE[south] * 3 + _SIDE[west]


def line(power: int, axis: str = "x") -> int:
    """Dust that runs west to east ("x") or north to south ("z")."""
    return dust(power, east="side", west="side") if axis == "x" else dust(power, north="side", south="side")


REPEATER_FIRST = mc.BLOCK["kRepeater"] - (2 + 1)                            # (default: delay 1, north, not locked, not powered)
_FACING = {"north": 0, "south": 1, "west": 2, "east": 3}


def repeater(facing: str, delay: int = 1, locked: bool = False, powered: bool = False) -> int:
    """repeater: delay (16), facing (4), locked (2), powered (1); true before false."""
    return REPEATER_FIRST + (delay - 1) * 16 + _FACING[facing] * 4 + (0 if locked else 2) + (0 if powered else 1)


LEVER_FIRST = mc.BLOCK["kLever"] - (8 + 1)                                  # (default: on a wall, north, not powered)
_FACE = {"floor": 0, "wall": 1, "ceiling": 2}


def lever(face: str, facing: str, powered: bool) -> int:
    """lever, and every button from its own first state: face (8), facing (2), powered (1)."""
    return LEVER_FIRST + _FACE[face] * 8 + _FACING[facing] * 2 + (0 if powered else 1)


def button(block: str, face: str, facing: str, powered: bool) -> int:
    return mc.BLOCK[block] - (8 + 1) + _FACE[face] * 8 + _FACING[facing] * 2 + (0 if powered else 1)


TORCH_LIT, TORCH_OFF = mc.BLOCK["kRedstoneTorch"], mc.BLOCK["kRedstoneTorch"] + 1      # redstone_torch: lit (true, false)
LAMP_LIT, LAMP_OFF = mc.BLOCK["kRedstoneLamp"] - 1, mc.BLOCK["kRedstoneLamp"]
_SIX = {"north": 0, "east": 1, "south": 2, "west": 3, "up": 4, "down": 5}


def observer(facing: str, powered: bool = False) -> int:
    """observer: facing (2; north, east, south, west, up, down), powered (1). The default looks south."""
    return mc.BLOCK["kObserver"] - (2 * 2 + 1) + _SIX[facing] * 2 + (0 if powered else 1)


def after(c: Client, lines, done, ticks: int = 60) -> dict:
    """Run the commands, then let ticks pass until done(changes) - the block changes of all of it. (A command's own
    three ticks may already have brought what is waited for.)"""
    changes = {}
    for line in [lines] if isinstance(lines, str) else lines:
        changes.update(run_command(c, line)["blocks"])
    for _ in range(ticks):
        if done(changes):
            return changes
        changes.update(collect(c, ticks=1))
    assert done(changes), f"never happened; block changes so far: {changes}"
    return changes


def setblock(c: Client, pos: tuple, what: str, ticks: int = 3) -> dict:
    """/setblock, and the block changes it brought."""
    return run_command(c, f"setblock {pos[0]} {pos[1]} {pos[2]} minecraft:{what}", ticks=ticks)["blocks"]


@test()
def redstone_dust_carries_a_signal(srv: Server):
    """Dust takes the power of a block of redstone beside it, loses one a block, points along its
    line, and lights a lamp at its end; when the source goes it is dark at once, and the lamp four
    ticks later."""
    a = wet_start(srv)
    y = -60
    end, beside, under_beside = (12, y, 12), (10, y, 13), (9, y - 1, 13)
    # (A lamp that a command sets is not told to look around: the lamps stand first.)
    for at in (end, beside, under_beside):
        setblock(a, at, "redstone_lamp")
    assert shows(setblock(a, (8, y, 12), "redstone_block"), {(8, y, 12): mc.BLOCK["kRedstoneBlock"]})
    # The first piece joins the block and runs on to the other side - and powers the block it lies on, which
    # lights the lamp beside that block.
    assert shows(setblock(a, (9, y, 12), "redstone_wire"), {(9, y, 12): line(15), under_beside: LAMP_LIT})
    # Each further piece is one weaker. A lamp beside the line stays dark: dust powers what it points at.
    got = setblock(a, (10, y, 12), "redstone_wire")
    assert shows(got, {(10, y, 12): line(14)}) and beside not in got
    got = setblock(a, (11, y, 12), "redstone_wire")
    assert shows(got, {(11, y, 12): line(13), end: LAMP_LIT}) and (9, y, 12) not in got
    # A branch: the piece it leaves is a T, the new one a line of its own, a step weaker.
    got = setblock(a, (10, y, 11), "redstone_wire")
    assert shows(got, {(10, y, 11): line(13, "z"), (10, y, 12): dust(14, north="side", east="side", west="side")})
    assert beside not in got
    # The source goes: all of it dark in that tick, the lamps four ticks on.
    got = setblock(a, (8, y, 12), "air")
    assert shows(got, {(8, y, 12): AIR, (9, y, 12): line(0), (10, y, 12): dust(0, north="side", east="side", west="side"),
                       (11, y, 12): line(0), (10, y, 11): line(0, "z")})
    assert end not in got
    assert step_game(a, 3) == {}
    assert step_game(a, 1) == {end: LAMP_OFF, under_beside: LAMP_OFF}


@test()
def redstone_dust_climbs_and_breaks(srv: Server):
    """Dust goes up the side of a block to the dust on it, unless a block over it cuts it off; and it
    breaks with what it lies on."""
    a = wet_start(srv)
    y = -60
    setblock(a, (8, y, 12), "redstone_block")
    setblock(a, (9, y, 12), "redstone_wire")
    setblock(a, (10, y, 12), "stone")
    got = setblock(a, (10, y + 1, 12), "redstone_wire")
    # The lower piece goes up the stone's side; the upper one points down to it (and on, as a line does).
    assert shows(got, {(10, y + 1, 12): line(14), (9, y, 12): dust(15, east="up", west="side")})
    # A block over the lower piece: the way up is cut. The upper piece is dark, and - joined to nothing - a cross.
    got = setblock(a, (9, y + 1, 12), "stone")
    assert shows(got, {(9, y, 12): line(15), (10, y + 1, 12): dust(0, "side", "side", "side", "side")})
    got = setblock(a, (9, y + 1, 12), "air")
    assert shows(got, {(10, y + 1, 12): line(14), (9, y, 12): dust(15, east="up", west="side")})
    # What the upper piece lies on goes: it breaks, and drops its dust.
    got = setblock(a, (10, y, 12), "air")
    assert shows(got, {(10, y, 12): AIR, (10, y + 1, 12): AIR, (9, y, 12): line(15)})
    assert len(items_of(a, "kRedstone")) == 1


@test()
def redstone_torch_inverts(srv: Server):
    """A redstone torch is off two ticks after the block it stands on is powered, and on again two
    ticks after that ended; one that is toggled eight times in sixty ticks burns out."""
    a = wet_start(srv)
    y = -60
    torch, top, side, low, switch = (8, y + 1, 12), (8, y + 2, 12), (9, y + 1, 12), (7, y, 12), (8, y, 11)
    setblock(a, (8, y, 12), "stone")
    for at in (top, side, low):
        setblock(a, at, "redstone_lamp")
    # A torch powers the block over it and what is beside it - not what is beside the block it stands on.
    got = setblock(a, torch, "redstone_torch")
    assert shows(got, {torch: TORCH_LIT, top: LAMP_LIT, side: LAMP_LIT}) and low not in got
    # A lever on the stone's north face, pulled: the stone is powered - the lamp beside it is lit at once, the
    # torch on it is off two ticks later, and what the torch lit four ticks after that.
    setblock(a, switch, "lever[face=wall,facing=north]")
    click(a, switch, 2, seq=1)
    assert shows(collect(a), {switch: lever("wall", "north", True), low: LAMP_LIT})
    assert step_game(a, 1) == {}
    assert step_game(a, 1) == {torch: TORCH_OFF}
    assert step_game(a, 3) == {}
    assert step_game(a, 1) == {top: LAMP_OFF, side: LAMP_OFF}
    click(a, switch, 2, seq=2)
    assert shows(collect(a), {switch: lever("wall", "north", False)})
    assert step_game(a, 1) == {}
    assert step_game(a, 1) == {torch: TORCH_LIT, top: LAMP_LIT, side: LAMP_LIT}
    assert step_game(a, 1) == {}
    assert step_game(a, 1) == {low: LAMP_OFF}


@test()
def repeater_delays_and_locks(srv: Server):
    """A repeater passes a signal on after twice its delay in ticks, at full strength; a powered
    repeater at its side locks it as it is."""
    a = wet_start(srv)
    y = -60
    first, second, lamp, source, lock = (9, y, 12), (9, y, 13), (10, y, 12), (8, y, 12), (9, y, 14)
    # West to east: a source, a repeater of delay 3 that takes it in at its west, a lamp.
    setblock(a, lamp, "redstone_lamp")
    setblock(a, first, "repeater[facing=west,delay=3]")
    setblock(a, source, "redstone_block")
    assert step_game(a, 5) == {}
    assert step_game(a, 1) == {first: repeater("west", 3, powered=True), lamp: LAMP_LIT}
    # A second repeater points into its side; powered, it locks the first.
    setblock(a, second, "repeater[facing=south]")
    setblock(a, lock, "redstone_block")
    assert step_game(a, 1) == {}
    assert step_game(a, 1) == {second: repeater("south", powered=True), first: repeater("west", 3, locked=True, powered=True)}
    # Its input goes: locked, it stays on.
    setblock(a, source, "air")
    assert step_game(a, 10) == {}
    # The lock goes: now it follows its input, after its delay - and the lamp four ticks after that.
    setblock(a, lock, "air")
    assert step_game(a, 1) == {}
    assert step_game(a, 1) == {second: repeater("south"), first: repeater("west", 3, powered=True)}
    assert step_game(a, 5) == {}
    assert step_game(a, 1) == {first: repeater("west", 3)}
    assert step_game(a, 3) == {}
    assert step_game(a, 1) == {lamp: LAMP_OFF}


@test()
def lever_and_button(srv: Server):
    """A lever stays as it is pulled and powers the block it is on; a stone button comes back after
    twenty ticks, a wooden one after thirty. Both are placed on the face that is clicked, and go
    with it."""
    a, b = two_builders(srv)
    y = -60
    for slot, item in enumerate(("kLever", "kStoneButton", "kRedstoneLamp")):
        give(a, 36 + slot, I[item], 4)
    lamp, top, west = (8, y, 12), (8, y + 1, 12), (7, y, 12)
    hold(a, 2)
    click(a, (8, y - 1, 12), 1, seq=1)
    collect(a)
    # A lever on top of the lamp: on the floor, turned as its placer looks.
    hold(a, 0)
    click(a, lamp, 1, seq=2)
    got = collect(a)
    placed = got[top]
    assert placed in [lever("floor", f, False) for f in _FACING], got
    collect(b)
    a.sounds.clear(), b.sounds.clear()
    hold(a, 3)                                   # an empty hand
    click(a, top, 1, seq=3)                      # pulled: on, the lamp under it lit
    assert shows(collect(a), {top: placed - 1, lamp: LAMP_LIT})
    collect(b)
    assert [s[0] for s in b.sounds] == [mc.SOUND["kBlockLeverClick"]] == [s[0] for s in a.sounds]
    assert abs(b.sounds[0][3] - 0.3) < 1e-6 and abs(b.sounds[0][4] - 0.6) < 1e-6, b.sounds
    click(a, top, 1, seq=4)
    assert shows(collect(a), {top: placed})
    assert until(a, lambda ch: lamp in ch, ticks=8, others=(b,))[lamp] == LAMP_OFF
    # A button on the lamp's west face: it sticks out west.
    hold(a, 1)
    click(a, lamp, 4, seq=5)
    assert shows(collect(a), {west: button("kStoneButton", "wall", "west", False)})
    collect(b)
    a.sounds.clear(), b.sounds.clear()
    hold(a, 3)
    click(a, west, 4, seq=6)
    assert shows(collect(a, ticks=2), {west: button("kStoneButton", "wall", "west", True), lamp: LAMP_LIT})
    collect(b, ticks=2)
    assert [s[0] for s in b.sounds] == [mc.SOUND["kBlockStoneButtonClickOn"]] and a.sounds == []       # (its own client clicked)
    got = until(a, lambda ch: west in ch, ticks=25, others=(b,))
    assert got[west] == button("kStoneButton", "wall", "west", False)
    # The lamp goes: so do the lever and the button on it, and each drops.
    dig(a, lamp, seq=7)
    assert shows(collect(a), {lamp: AIR, top: AIR, west: AIR})
    assert len(items_of(a, "kLever")) == 1 and len(items_of(a, "kStoneButton")) == 1


@test()
def observer_pulses(srv: Server):
    """An observer sees the block before its face change and gives a pulse of two ticks out of its
    back, two ticks later."""
    a = wet_start(srv)
    y = -60
    eye, lamp, watched = (9, y, 12), (8, y, 12), (10, y, 12)

    def pulse():
        assert step_game(a, 1) == {}
        assert step_game(a, 1) == {eye: observer("east", True), lamp: LAMP_LIT}
        assert step_game(a, 1) == {}
        assert step_game(a, 1) == {eye: observer("east", False)}
        assert step_game(a, 3) == {}
        assert step_game(a, 1) == {lamp: LAMP_OFF}

    # It looks east; its back is west, where a lamp stands. One that a command sets takes its shape from what
    # is around it (BlockInput.place) - which an observer answers with a pulse.
    setblock(a, lamp, "redstone_lamp")
    assert shows(setblock(a, eye, "observer[facing=east]"), {eye: observer("east", False)})
    pulse()
    setblock(a, watched, "stone")
    pulse()
    # A change beside it, not before its face: nothing.
    setblock(a, (9, y, 13), "stone")
    assert step_game(a, 6) == {}


def comparator(facing: str, subtract: bool = False, powered: bool = False) -> int:
    """comparator: facing (4), mode (2; compare, subtract), powered (1). The default: north, comparing, off."""
    return mc.BLOCK["kComparator"] - 1 + _FACING[facing] * 4 + (2 if subtract else 0) + (0 if powered else 1)


def plate(block: str, powered: bool) -> int:
    return mc.BLOCK[block] - (0 if not powered else 1)


def hook(facing: str, attached: bool = False, powered: bool = False) -> int:
    """tripwire_hook: attached (8), facing (2), powered (1)."""
    return mc.BLOCK["kTripwireHook"] - 9 + (0 if attached else 8) + _FACING[facing] * 2 + (0 if powered else 1)


def string(attached: bool = False, powered: bool = False, east: bool = False, north: bool = False, south: bool = False,
           west: bool = False, disarmed: bool = False) -> int:
    """tripwire: attached (64), disarmed (32), east (16), north (8), powered (4), south (2), west (1)."""
    bits = ((attached, 64), (disarmed, 32), (east, 16), (north, 8), (powered, 4), (south, 2), (west, 1))
    return mc.BLOCK["kTripwire"] - 127 + sum(0 if on else stride for on, stride in bits)


def bulb(lit: bool, powered: bool) -> int:
    return mc.BLOCK["kCopperBulb"] - 3 + (0 if lit else 2) + (0 if powered else 1)


@test()
def comparator_reads_what_a_container_holds(srv: Server):
    """A comparator gives what the container at its back holds - one for anything at all, fifteen for
    full - two ticks after it hears of it; a stronger signal at its side shuts it."""
    a = wet_start(srv)
    y = -60
    stone = '{id:"minecraft:dirt",count:64}'
    # A furnace with one stack of three, a comparator that reads it at its west, dust beyond.
    setblock(a, (8, y, 12), 'furnace{Items:[{Slot:0b,id:"minecraft:dirt",count:64}]}')
    setblock(a, (9, y, 12), "comparator[facing=west]")
    assert shows(setblock(a, (10, y, 12), "redstone_wire"), {(10, y, 12): line(0)})
    assert step_game(a, 1) == {}
    # (1 / 3 full: floor(14 / 3) + 1.)
    assert step_game(a, 1) == {(9, y, 12): comparator("west", powered=True), (10, y, 12): line(5)}
    got = run_command(a, "data get block 9 -60 12 OutputSignal")["said"]
    assert got == [tr("commands.data.block.query", 9, -60, 12, "5")] or "5" in str(got), got
    # A full one, read through a block that conducts.
    setblock(a, (8, y, 14), "furnace{Items:[{Slot:0b,%s,{Slot:1b,%s,{Slot:2b,%s]}" % ((stone[1:],) * 3))
    setblock(a, (9, y, 14), "stone")
    setblock(a, (10, y, 14), "comparator[facing=west]")
    setblock(a, (11, y, 14), "redstone_wire")
    assert step_game(a, 1) == {}
    assert step_game(a, 1) == {(10, y, 14): comparator("west", powered=True), (11, y, 14): line(15)}
    # A block of redstone at its side: as strong as its input, and it compares - it stays on; it subtracts - nothing is left.
    setblock(a, (10, y, 15), "redstone_block")
    assert step_game(a, 3) == {}
    click(a, (10, y, 14), 1, seq=1)
    assert shows(collect(a), {(10, y, 14): comparator("west", subtract=True), (11, y, 14): line(0)})


@test()
def pressure_plates_feel_what_is_on_them(srv: Server):
    """A wooden plate is pressed by anything - an item - a stone one by what lives alone; a weighted one
    counts. Each looks again every twenty ticks (ten), and comes up when nothing is left on it."""
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    y = -60
    wood, stone, gold = (12, y, 12), (12, y, 14), (12, y, 16)
    weighted = mc.BLOCK["kLightWeightedPressurePlate"]          # its states are its power, from none
    for at in (wood, stone, gold):
        setblock(a, (at[0] + 1, at[1], at[2]), "redstone_lamp")
    setblock(a, wood, "oak_pressure_plate")
    setblock(a, stone, "stone_pressure_plate")
    setblock(a, gold, "light_weighted_pressure_plate")
    item = '{Item:{id:"minecraft:stone",count:1}}'
    a.sounds.clear()
    got = after(a, [f"summon item {at[0] + 0.5} {y + 0.5} {at[2] + 0.5} {item}" for at in (wood, stone, gold)],
                lambda ch: wood in ch and gold in ch, ticks=20)
    assert got[wood] == plate("kOakPressurePlate", True) and got[(13, y, 12)] == LAMP_LIT
    assert got[gold] == weighted + 1 and stone not in got       # one entity of fifteen: power 1; an item is nothing to stone
    assert mc.SOUND["kBlockStonePressurePlateClickOn"] not in [s[0] for s in a.sounds]
    # Two more on the weighted one: power 3.
    # (Armor stands: what lives, stays where it is put, and leaves nothing behind.)
    after(a, [f"summon armor_stand {gold[0] + 0.5} {y} {gold[2] + 0.5}"] * 2, lambda ch: ch.get(gold) == weighted + 3, ticks=20)
    # What lives presses stone.
    got = after(a, f"summon armor_stand {stone[0] + 0.5} {y} {stone[2] + 0.5}", lambda ch: stone in ch, ticks=20)
    assert got[stone] == plate("kStonePressurePlate", True)
    # All gone: each plate comes up at its next look, and its lamp four ticks later.
    a.sounds.clear()
    got = after(a, "kill @e[type=!player]",
                lambda ch: ch.get(gold) == weighted and all(at in ch for at in (wood, stone)), ticks=80)
    assert got[wood] == plate("kOakPressurePlate", False) and got[stone] == plate("kStonePressurePlate", False)
    assert mc.SOUND["kBlockWoodenPressurePlateClickOff"] in [s[0] for s in a.sounds]
    # A plate goes with what it lies on.
    assert after(a, f"setblock {wood[0]} {y - 1} {wood[2]} air", lambda ch: ch.get(wood) == AIR, ticks=5)


@test()
def tripwire_powers_its_hooks(srv: Server):
    """String between two hooks that face each other attaches them; what touches the string powers
    both, until ten ticks after it has gone."""
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    y = -60
    west, east, lamp = (8, y, 12), (11, y, 12), (12, y, 13)
    setblock(a, (7, y, 12), "stone")
    setblock(a, (12, y, 12), "stone")
    setblock(a, lamp, "redstone_lamp")
    setblock(a, west, "tripwire_hook[facing=east]")
    setblock(a, east, "tripwire_hook[facing=west]")
    got = setblock(a, (9, y, 12), "tripwire")
    assert shows(got, {(9, y, 12): string(west=True)}) and west not in got
    # The line is whole: both hooks and both pieces of string are attached.
    got = setblock(a, (10, y, 12), "tripwire")
    assert shows(got, {west: hook("east", attached=True), east: hook("west", attached=True),
                       (9, y, 12): string(attached=True, east=True, west=True),
                       (10, y, 12): string(attached=True, east=True, west=True)})
    # Something in the string: it is powered, and so are both hooks - and the block a hook hangs on, which lights a lamp.
    got = after(a, 'summon item 9.5 -59.9 12.5 {Item:{id:"minecraft:stone",count:1}}', lambda ch: lamp in ch, ticks=20)
    assert got[(9, y, 12)] == string(attached=True, powered=True, east=True, west=True)
    assert got[west] == hook("east", True, True) and got[east] == hook("west", True, True) and got[lamp] == LAMP_LIT
    got = after(a, "kill @e[type=item]", lambda ch: east in ch and west in ch, ticks=30)
    assert got[west] == hook("east", True, False) and got[east] == hook("west", True, False)
    # A piece of the string goes, and no shears cut it: the hooks are set off - and ten ticks on they find the
    # line broken, and nothing is attached any more.
    got = after(a, "setblock 9 -60 12 minecraft:air", lambda ch: ch.get(west) == hook("east") and ch.get(east) == hook("west"),
                ticks=20)
    assert got[(10, y, 12)] == string(east=True), got


@test()
def note_block_bulb_and_trapped_chest(srv: Server):
    """A note block plays when a signal arrives, its instrument by the block under it; a copper bulb
    turns over at each signal; a trapped chest gives a signal while it is open."""
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    y = -60
    note, lamp, light = (8, y, 12), (10, y, 12), (8, y, 14)
    assert shows(setblock(a, note, "note_block"), {note: mc.BLOCK["kNoteBlock"]})          # over grass: a harp
    a.sounds.clear()
    assert shows(setblock(a, (7, y, 12), "redstone_block"), {note: mc.BLOCK["kNoteBlock"] - 1})
    settle(a, ticks=2)
    harp = [s for s in a.sounds if s[0] == mc.SOUND["kBlockNoteBlockHarp"]]
    assert len(harp) == 1 and abs(harp[0][3] - 3.0) < 1e-6 and abs(harp[0][4] - 0.5) < 1e-6, a.sounds   # note 0: half pitch
    # Under stone it is a bass drum: its state says so.
    got = setblock(a, (8, y - 1, 12), "stone")
    assert got[note] == mc.BLOCK["kNoteBlock"] - 1 + 50, got
    # The bulb: on at a signal, still on when the signal leaves, off at the next.
    setblock(a, light, "waxed_copper_bulb")
    waxed = mc.BLOCK["kWaxedCopperBulb"] - mc.BLOCK["kCopperBulb"]
    assert shows(setblock(a, (7, y, 14), "redstone_block"), {light: bulb(True, True) + waxed})
    assert shows(setblock(a, (7, y, 14), "air"), {light: bulb(True, False) + waxed})
    assert shows(setblock(a, (7, y, 14), "redstone_block"), {light: bulb(False, True) + waxed})
    # The trapped chest, a lamp beside it.
    setblock(a, lamp, "redstone_lamp")
    setblock(a, (9, y, 12), "trapped_chest")
    hold(a, 5)
    click(a, (9, y, 12), 1, seq=1)
    assert until(a, lambda ch: lamp in ch, ticks=5)[lamp] == LAMP_LIT
    close_window(a)
    assert until(a, lambda ch: lamp in ch, ticks=12)[lamp] == LAMP_OFF


@test()
def daylight_detector_follows_the_sky(srv: Server):
    """A daylight detector under the open sky gives fifteen at noon and nothing at midnight - looked
    at every twentieth tick - and, turned over by a click, the other way round."""
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    at = (8, -60, 12)
    first = mc.BLOCK["kDaylightDetector"] - 16            # inverted (16; true, false), power (1)
    got = after(a, ["time set noon", "setblock 8 -60 12 minecraft:daylight_detector"],
                lambda ch: ch.get(at, 0) != mc.BLOCK["kDaylightDetector"] and at in ch, ticks=25)
    assert got[at] == first + 16 + 15
    assert after(a, "time set midnight", lambda ch: at in ch, ticks=25)[at] == first + 16
    hold(a, 5)
    click(a, at, 1, seq=1)
    got = until(a, lambda ch: at in ch, ticks=5)            # turned over: fifteen less the four the night leaves
    assert got[at] == first + 11, (got, first)


def piston(block: str, facing: str, extended: bool = False) -> int:
    """piston, sticky_piston: extended (6; true, false), facing (1; north, east, south, west, up, down). The default: north, in."""
    return mc.BLOCK[block] - 6 + (0 if extended else 6) + _SIX[facing]


def piston_head(facing: str, sticky: bool = False, short: bool = False) -> int:
    """piston_head: facing (4), short (2; true, false), type (1; normal, sticky). The default: north, long, normal."""
    return mc.BLOCK["kPistonHead"] - 2 + _SIX[facing] * 4 + (0 if short else 2) + (1 if sticky else 0)


@test()
def pistons_push_and_pull(srv: Server):
    """A piston that gets a signal pushes the block before it - the block arrives two ticks after the
    piston went out, and its arm with it; one that loses it draws its arm in, and a sticky one the
    block too. Thirteen blocks are too many; what gives way is broken instead."""
    a = wet_start(srv)
    y = -60
    base, arm, far, power = (8, y, 12), (9, y, 12), (10, y, 12), (8, y, 13)
    STONE = mc.BLOCK["kStone"]
    setblock(a, base, "piston[facing=east]")
    setblock(a, arm, "stone")
    setblock(a, power, "redstone_block")
    # The event of this tick: the piston is out (what it pushes is on its way, which no client is told - it moves it itself).
    assert step_game(a, 1) == {base: piston("kPiston", "east", True)}
    assert step_game(a, 1) == {}
    assert step_game(a, 1) == {arm: piston_head("east"), far: STONE}
    # The signal goes: the arm is gone at once, the base is itself again two ticks on. The stone stays.
    setblock(a, power, "air")
    assert step_game(a, 1) == {arm: AIR}
    assert step_game(a, 1) == {}
    assert step_game(a, 1) == {base: piston("kPiston", "east")}
    # A sticky one brings its block back.
    base, arm, far, power = (8, y, 15), (9, y, 15), (10, y, 15), (8, y, 16)
    setblock(a, base, "sticky_piston[facing=east]")
    setblock(a, arm, "stone")
    setblock(a, power, "redstone_block")
    assert step_game(a, 1) == {base: piston("kStickyPiston", "east", True)}
    assert step_game(a, 2) == {arm: piston_head("east", sticky=True), far: STONE}
    setblock(a, power, "air")
    assert step_game(a, 1) == {far: AIR}
    assert step_game(a, 2) == {arm: STONE, base: piston("kStickyPiston", "east")}
    # Twelve blocks it pushes, thirteen it does not.
    base, power = (8, y, 18), (8, y, 19)
    run_command(a, f"fill 9 {y} 18 21 {y} 18 minecraft:stone")
    setblock(a, base, "piston[facing=east]")
    setblock(a, power, "redstone_block")
    assert step_game(a, 3) == {}
    setblock(a, (21, y, 18), "air")
    setblock(a, power, "air")
    setblock(a, power, "redstone_block")
    assert step_game(a, 1) == {base: piston("kPiston", "east", True)}
    # (Every block of the row is set down where it went - told to the clients, though what stands there looks as before.)
    assert step_game(a, 2) == {(9, y, 18): piston_head("east"), **{(x, y, 18): STONE for x in range(10, 22)}}
    # What is popped: a flower before the piston is broken, and drops.
    base, arm, power = (8, y, 21), (9, y, 21), (8, y, 22)
    setblock(a, base, "piston[facing=east]")
    setblock(a, arm, "dandelion")
    setblock(a, power, "redstone_block")
    # (The flower's place is told - it broke - and by then holds the arm on its way: moving_piston, facing east.)
    assert step_game(a, 1) == {base: piston("kPiston", "east", True), arm: mc.BLOCK["kMovingPiston"] + 2}
    assert step_game(a, 2) == {arm: piston_head("east")}
    assert len(items_of(a, "kDandelion")) == 1
    # A head goes with its base, and a base with its head.
    assert shows(setblock(a, base, "air"), {base: AIR, arm: AIR})


def tag_of(c: Client, pos: tuple, path: str) -> str:
    """What /data get says of a tag in the block entity at `pos`, as text."""
    return str(run_command(c, f"data get block {pos[0]} {pos[1]} {pos[2]} {path}")["said"])


@test()
def hoppers_droppers_and_dispensers(srv: Server):
    """A hopper takes one item every eighth tick out of the container over it and gives it to the one
    it points at; it takes in what lies on it; a signal holds it. A dropper gives an item to the
    container before it, or drops it; a dispenser primes its TNT."""
    a = wet_start(srv)
    y = -60
    top, mid, low = (8, y + 2, 12), (8, y + 1, 12), (8, y, 12)
    setblock(a, low, "barrel")
    setblock(a, mid, "hopper[facing=down]")
    setblock(a, top, 'chest{Items:[{Slot:0b,id:"minecraft:stone",count:3}]}')
    # One item a turn: taken in, and passed on at its next turn - eight ticks later.
    step_game(a, 1)
    assert "'1'" in tag_of(a, mid, "Items[0].count") or "1" in tag_of(a, mid, "Items[0].count")
    step_game(a, 8)
    assert "minecraft:stone" in tag_of(a, low, "Items[0].id")
    step_game(a, 24)
    assert "'text': '3'" in tag_of(a, low, "Items[0].count"), tag_of(a, low, "Items[0]")
    assert "[]" in tag_of(a, top, "Items") or "'text': '[]'" in tag_of(a, top, "Items") or "Items" not in tag_of(a, top, "Items")
    # A signal holds a hopper: its `enabled` goes, and nothing moves.
    setblock(a, (9, y + 2, 12), "stone")
    assert shows(setblock(a, (9, y + 1, 12), "redstone_block"), {mid: mc.BLOCK["kHopper"] + 5})
    # A dropper that points up into the hopper... gives it an item when its signal comes, four ticks on.
    drop, power = (12, y, 12), (13, y, 12)
    setblock(a, drop, 'dropper[facing=up]{Items:[{Slot:4b,id:"minecraft:dirt",count:2}]}')
    setblock(a, power, "redstone_block")
    assert step_game(a, 3) == {}
    step_game(a, 1)
    settle(a)
    assert len(items_of(a, "kDirt")) == 1                      # nothing over it: it drops
    assert "'text': '1'" in tag_of(a, drop, "Items[0].count")
    # ...and a hopper over nothing takes in what lies in its bowl.
    bowl = (12, y, 15)
    setblock(a, bowl, "hopper")
    run_command(a, 'summon item 12.5 -59.0 15.5 {Item:{id:"minecraft:gravel",count:5}}')
    step_game(a, 12)
    assert "minecraft:gravel" in tag_of(a, bowl, "Items[0].id") and len(items_of(a, "kGravel")) == 0
    # A dispenser primes the TNT it holds.
    gun, trigger = (16, y, 12), (16, y, 13)
    setblock(a, gun, 'dispenser[facing=east]{Items:[{Slot:0b,id:"minecraft:tnt",count:1}]}')
    setblock(a, trigger, "redstone_block")
    step_game(a, 4)
    settle(a)
    assert len(of_type(a, "kTnt")) == 1


@test()
def a_dispenser_shoots_and_blocks_answer(srv: Server):
    """ProjectileDispenseBehavior: a dispenser shoots the arrows, snowballs and eggs it holds - out of its face, a
    block and a tenth a tick, nobody's, heard as a launch - and drops a pearl. BlockState.onProjectileHit: a target
    gives a signal by how near its middle it is hit, what burns sets off TNT and lights a candle, what breaks blocks
    breaks a chorus flower, amethyst chimes; an arrow holds a wooden button in, and a wooden plate down."""
    a = wet_start(srv)
    y = -60

    def number(line: str) -> str:
        return said_one(a, line)["with"][-1]["extra"][0]["text"]

    def clear() -> None:
        run_command(a, "kill @e[type=!player]")
        step_game(a, 1)
        settle(a)

    # ---- the dispenser
    gun, trigger = (16, y, 12), (16, y, 13)

    def fire(item: str) -> list:
        """A dispenser with one of it, set off: the level events at it."""
        setblock(a, trigger, "air")
        setblock(a, gun, "air")
        setblock(a, gun, f'dispenser[facing=east]{{Items:[{{Slot:0b,id:"minecraft:{item}",count:1}}]}}')
        events = len(a.level_events)
        setblock(a, trigger, "redstone_block")
        step_game(a, 4)
        settle(a)
        assert "Items[0]" not in tag_of(a, gun, "Items") and "minecraft:" not in tag_of(a, gun, "Items"), tag_of(a, gun, "Items")
        return [(e[0], e[2]) for e in a.level_events[events:] if e[1] == gun]

    assert fire("arrow") == [(1002, 0), (2000, 5)]            # SOUND_DISPENSER_PROJECTILE_LAUNCH, smoke to the east
    (arrow,) = of_type(a, "kArrow")
    e = a.entities[arrow]
    # Made at the middle of the block, seven tenths along the face and a tenth up, shot at 1.1 a tick - give or
    # take what is drawn, six times a thrower's.
    assert e.object_data == 0 and 0.95 < e.spawned[1][0] < 1.25 and abs(e.spawned[1][2]) < 0.12, (e.object_data, e.spawned)
    assert all(abs(got - want) < 1e-9 for got, want in zip(e.spawned[0], (17.2, y + 0.6, 12.5))), e.spawned
    assert number("data get entity @e[type=arrow,limit=1] pickup") == "1"          # anybody may pick it up
    clear()
    assert fire("spectral_arrow") == [(1002, 0), (2000, 5)] and len(of_type(a, "kSpectralArrow")) == 1
    clear()
    assert fire("snowball") == [(1002, 0), (2000, 5)] and len(of_type(a, "kSnowball")) == 1
    clear()
    assert fire("blue_egg") == [(1002, 0), (2000, 5)] and len(of_type(a, "kEgg")) == 1
    clear()
    # A pearl is no ProjectileItem: dropped, like anything.
    assert fire("ender_pearl") == [(1000, 0), (2000, 5)] and len(items_of(a, "kEnderPearl")) == 1 and not of_type(a, "kEnderPearl")
    clear()

    def shot(what: str, at: tuple, extra: str = "", down: bool = False) -> None:
        """One of it, a block before `at` - or over it - and a block a tick towards it."""
        x, yy, z = (at[0] + 0.5, at[1] + 1.5, at[2] + 0.5) if down else (at[0] - 0.5, at[1] + 0.5, at[2] + 0.5)
        motion = "[0.0d,-1.0d,0.0d]" if down else "[1.0d,0.0d,0.0d]"
        said_one(a, f"summon {what} {x} {yy} {z} {{Motion:{motion}{extra}}}")

    # ---- a target: hit in the middle, fifteen - for twenty ticks of an arrow, eight of a snowball.
    target = (12, y, 16)
    setblock(a, target, "target")
    shot("arrow", target)
    assert shows(step_game(a, 1), {target: mc.BLOCK["kTarget"] + 15})
    assert target not in step_game(a, 19)
    assert shows(step_game(a, 1), {target: mc.BLOCK["kTarget"]})
    clear()
    shot("snowball", target)
    assert step_game(a, 1)[target] >= mc.BLOCK["kTarget"] + 14
    assert target not in step_game(a, 7)
    assert shows(step_game(a, 1), {target: mc.BLOCK["kTarget"]})
    # A third of a block and a bit over the middle: "ceil(15 * (0.5 - 0.35) / 0.5)" is five.
    said_one(a, f"summon arrow {target[0] - 0.5} {y + 0.85} {target[2] + 0.5} {{Motion:[1.0d,0.0d,0.0d]}}")
    assert shows(step_game(a, 1), {target: mc.BLOCK["kTarget"] + 5})
    clear()

    # ---- TNT: nothing of an arrow, primed by one that burns.
    tnt = (12, y, 18)
    setblock(a, tnt, "tnt")
    shot("arrow", tnt)
    assert tnt not in step_game(a, 2) and not of_type(a, "kTnt")
    clear()
    shot("arrow", tnt, ",Fire:200s")
    assert shows(step_game(a, 1), {tnt: 0})
    settle(a)
    assert len(of_type(a, "kTnt")) == 1
    clear()

    # ---- a candle: lit by what burns.
    candle = (12, y, 20)
    dark = setblock(a, candle, "candle")[candle]
    said_one(a, f"summon arrow {candle[0] - 0.5} {y + 0.15} {candle[2] + 0.5} {{Motion:[1.0d,0.0d,0.0d]}}")
    assert candle not in step_game(a, 2)
    clear()
    said_one(a, f"summon arrow {candle[0] - 0.5} {y + 0.15} {candle[2] + 0.5} {{Motion:[1.0d,0.0d,0.0d],Fire:200s}}")
    assert shows(step_game(a, 1), {candle: dark - 2})        # `lit`, true before false, two states each
    clear()

    # ---- a chorus flower: a pearl breaks nothing, a snowball breaks it.
    flower = (12, y + 1, 22)
    setblock(a, (12, y, 22), "end_stone")
    setblock(a, flower, "chorus_flower")
    shot("ender_pearl", flower)
    assert flower not in step_game(a, 2)
    shot("snowball", flower)
    assert shows(step_game(a, 1), {flower: 0})
    clear()

    # ---- amethyst chimes.
    crystal = (12, y, 14)                                    # (near enough to be heard)
    setblock(a, crystal, "amethyst_block")
    heard = len(a.sounds)
    shot("arrow", crystal)
    step_game(a, 1)
    settle(a)
    (chime,) = [x for x in a.sounds[heard:] if x[0] == mc.SOUND["kBlockAmethystBlockChime"]]
    assert chime[3] == 1.0 and 0.5 <= chime[4] <= 1.7, chime
    clear()

    # ---- a wooden button: in for as long as an arrow is in it, and out when its ticks are over without one. A
    # stone one hears nothing of it.
    button, stone = (12, y, 26), (12, y, 28)
    out = setblock(a, button, "oak_button[face=floor]")[button]
    setblock(a, stone, "stone_button[face=floor]")
    shot("arrow", button, down=True)
    shot("arrow", stone, down=True)
    got = step_game(a, 2)
    assert shows(got, {button: out - 1}) and stone not in got, got
    assert button not in step_game(a, 45)                    # (thirty ticks a look, and the arrow is there at each)
    clear()
    assert shows(step_game(a, 31), {button: out})

    # ---- and a wooden plate is down under one.
    plate = (12, y, 30)
    up = setblock(a, plate, "oak_pressure_plate")[plate]
    shot("arrow", plate, down=True)
    assert shows(step_game(a, 2), {plate: up - 1})
    # ...and string is tripped by one.
    wire = (12, y, 32)
    slack = setblock(a, wire, "tripwire")[wire]
    shot("arrow", wire, down=True)
    got = step_game(a, 2)
    assert wire in got and got[wire] != slack, got


@test()
def shulker_boxes(srv: Server):
    """A shulker box: its lid goes the way of the face it is put on; opened, it tells of its lid by a block
    event and takes ten ticks to raise it - what hangs on its side goes, what stands on it is lifted - and it
    does not open with a block before its lid. It takes no shulker box, by hand or from a hopper. Broken, it
    spills nothing: it drops as an item that holds what it held - for a creative player too - and a dispenser
    that places such an item gives the block what the item held. (Compared with vanilla: block_probe's shulkers.)"""
    a = wet_start(srv)
    y = -60
    box, torch = (8, y, 12), (9, y, 12)
    UP = mc.BLOCK["kShulkerBox"]            # its states: facing north, east, south, west, up, down - the default is up
    give(a, 36, I["kShulkerBox"])
    give(a, 37, I["kStone"], 20)
    give(a, 38, I["kRedShulkerBox"])
    click(a, (8, y - 1, 12), 1, seq=1)
    assert collect(a)[box] == UP
    setblock(a, (12, y, 12), "stone")       # against the east side of a stone: its lid goes east
    a.send("set_carried_item", struct.pack(">h", 2))
    click(a, (12, y, 12), 5, seq=2, cursor=(1.0, 0.5, 0.5))
    assert collect(a)[(13, y, 12)] == mc.BLOCK["kRedShulkerBox"] - 3
    give(a, 38, I["kRedShulkerBox"])
    assert shows(setblock(a, torch, "wall_torch[facing=east]"), {torch: mc.BLOCK["kWallTorch"] + 3})
    run_command(a, f"summon armor_stand 8.5 {y + 1} 12.5")
    (standing,) = of_type(a, "kArmorStand").values()
    assert standing.pos == (8.5, y + 1.0, 12.5)

    # A block before its lid: it stays shut.
    setblock(a, (8, y + 1, 12), "glass")
    click(a, box, 2, seq=3, cursor=(0.5, 0.5, 0.0))
    collect(a)
    assert a.window is None and not a.block_events
    setblock(a, (8, y + 1, 12), "air")

    click(a, box, 2, seq=4, cursor=(0.5, 0.5, 0.0))
    collect(a)
    w = a.window
    assert w and (w["type"], w["title"]) == ("kShulkerBox", {"translate": "container.shulkerBox"}) and len(w["slots"]) == 63, w
    assert a.sounds[-1][:4] == (mc.SOUND["kBlockShulkerBoxOpen"], 4, (8.5, y + 0.5, 12.5), 0.5), a.sounds[-1]
    # The tick that runs the event raises the lid a tenth: the torch on its side has nothing to hang on.
    assert step_game(a, 1) == {torch: AIR}
    assert a.block_events[-1][:3] == (box, 1, 1), a.block_events
    assert len(items_of(a, "kTorch")) == 1
    step_game(a, 16)
    settle(a)
    assert standing.pos == (8.5, y + 1.5, 12.5), standing.pos     # on the lid, half a block up
    # Stone goes in, a shulker box does not.
    a.send("set_carried_item", struct.pack(">h", 1))
    menu_click(a, 55, 0, QUICK_MOVE)
    menu_click(a, 56, 0, QUICK_MOVE)
    settle(a)
    assert w["slots"][0] == plain("kStone", 20) and w["slots"][1] is None and w["slots"][56] == plain("kRedShulkerBox")
    close_window(a)
    assert step_game(a, 1) == {}
    assert a.block_events[-1][:3] == (box, 1, 0)
    assert a.sounds[-1][:4] == (mc.SOUND["kBlockShulkerBoxClose"], 4, (8.5, y + 0.5, 12.5), 0.5), a.sounds[-1]
    step_game(a, 16)
    settle(a)
    assert standing.pos == (8.5, y + 1.0, 12.5), standing.pos
    assert "minecraft:stone" in tag_of(a, box, "Items[0].id")
    run_command(a, "kill @e[type=armor_stand]")
    # A hopper over it gives it an apple, and keeps the shulker box it holds; a comparator reads what is in it.
    setblock(a, (7, y, 12), "comparator[facing=east]")
    assert shows(setblock(a, (8, y + 1, 12), 'hopper{Items:[{Slot:0b,id:"minecraft:pink_shulker_box",count:1},'
                                             '{Slot:1b,id:"minecraft:apple",count:1}]}'), {(8, y + 1, 12): mc.BLOCK["kHopper"]})
    step_game(a, 20)
    assert "minecraft:apple" in tag_of(a, box, "Items[1].id")
    left = tag_of(a, (8, y + 1, 12), "Items")
    assert "pink_shulker_box" in left and "apple" not in left, left
    setblock(a, (8, y + 1, 12), "air")
    setblock(a, (7, y, 12), "air")
    run_command(a, "kill @e[type=item]")

    # A creative player breaks it: nothing spills, and the box lies there with the stone in it.
    dig(a, box, seq=5)
    assert collect(a)[box] == AIR
    settle(a)
    assert not items_of(a, "kStone")
    (dropped,) = items_of(a, "kShulkerBox")
    held = dropped.data[D_ITEM][1]
    assert held[:2] == (I["kShulkerBox"], 1) and list(held[2]) == ["kContainer"], held
    assert held[2]["kContainer"][:2] == [(I["kStone"], 20, {}), (I["kApple"], 1, {})], held
    run_command(a, "kill @e[type=item]")
    # One that breaks by itself drops the same - with its name; an empty one drops plain.
    setblock(a, box, 'shulker_box{Items:[{Slot:3b,id:"minecraft:apple",count:2}],CustomName:"Box"}')
    setblock(a, (8, y, 14), "blue_shulker_box")
    run_command(a, f"setblock 8 {y} 12 minecraft:air destroy")
    run_command(a, f"setblock 8 {y} 14 minecraft:air destroy")
    settle(a)
    assert not items_of(a, "kApple")
    (dropped,) = items_of(a, "kShulkerBox")
    assert sorted(dropped.data[D_ITEM][1][2]) == ["kContainer", "kCustomName"], dropped.data
    (empty,) = items_of(a, "kBlueShulkerBox")
    assert empty.data[D_ITEM][1] == plain("kBlueShulkerBox")
    run_command(a, "kill @e[type=item]")

    # A dispenser places the box it holds, with what is in it; and a piston breaks a shulker box.
    gun, front = (8, y, 16), (9, y, 16)
    setblock(a, gun, 'dispenser[facing=east]{Items:[{Slot:0b,id:"minecraft:lime_shulker_box",count:1,components:{'
                     '"minecraft:container":[{slot:5,item:{id:"minecraft:apple",count:3}}]}}]}')
    setblock(a, (8, y, 17), "redstone_block")
    assert shows(step_game(a, 5), {front: mc.BLOCK["kLimeShulkerBox"]})     # (something under it: its lid goes up)
    assert "minecraft:apple" in tag_of(a, front, "Items[0].id") and "5" in tag_of(a, front, "Items[0].Slot")
    assert "[]" in tag_of(a, gun, "Items") or "Items" not in tag_of(a, gun, "Items")
    setblock(a, (9, y, 15), "piston[facing=south]")
    setblock(a, (9, y + 1, 15), "redstone_block")
    step_game(a, 4)
    settle(a)
    (dropped,) = items_of(a, "kLimeShulkerBox")
    assert list(dropped.data[D_ITEM][1][2]) == ["kContainer"] and not items_of(a, "kApple")


@test()
def pistons_and_lids_move_what_is_in_the_way(srv: Server):
    """What a piston pushes a block into is pushed ahead of it - an item, and a player, whose place is the
    server's until its client says another - and what lies on a block that goes up stands on it all the way.
    A shulker box's lid moves who stands in its way. (Compared with vanilla: block_probe's pushed and shulkers.)"""
    a = wet_start(srv)
    b = srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    settle(a, b)
    make_op(srv, b, "Bob")      # (to go where it is to stand by itself: a client answers the teleport it asked for)
    y = -60
    # An item on a stone that a piston lifts: on the stone when it has arrived.
    setblock(a, (8, y, 12), "piston[facing=up]")
    setblock(a, (8, y + 1, 12), "stone")
    run_command(a, f'summon item 8.5 {y + 2} 12.5 {{Item:{{id:"minecraft:diamond",count:1}},PickupDelay:32767s}}')
    (lifted,) = items_of(a, "kDiamond")
    setblock(a, (9, y, 12), "redstone_block")
    # (Half a block and a hundredth a tick, ahead of the stone, and onto it when it has arrived. An item's moves are
    # told when its tracker's turn comes: where it is in the end is what is asked.)
    step_game(a, 30)
    settle(a)
    assert lifted.pos == (8.5, y + 3.0, 12.5), lifted.pos
    # A player before a piston's face: out of the head's way, by what the head came into it and a hundredth each tick.
    collect(b)
    run_command(b, f"tp 9.5 {y} 16.5")
    collect(a)
    bob = next(e for e in of_type(a, "kPlayer").values() if e.pos == (9.5, float(y), 16.5))
    setblock(a, (8, y, 16), "piston[facing=east]")
    setblock(a, (8, y + 1, 16), "redstone_block")
    step_game(a, 4)
    settle(a)
    assert abs(bob.pos[0] - 10.31) < 1e-3 and bob.pos[1:] == (float(y), 16.5), bob.pos
    # ...and on a shulker box that opens: lifted by its lid, a tenth and a hundredth a tick while it is in its way.
    setblock(a, (12, y, 16), "shulker_box")
    collect(b)
    run_command(b, f"tp 12.5 {y + 1} 16.5")
    collect(a)
    click(b, (12, y, 16), 1, seq=1)     # (the box it stands on)
    collect(b)
    assert b.window
    # (A tenth and a hundredth a tick for ten ticks: a player's body does not come down by itself, its client's does.)
    step_game(a, 14)
    settle(a)
    assert abs(bob.pos[1] - (y + 2.1)) < 1e-3 and bob.pos[0] == 12.5 and bob.pos[2] == 16.5, bob.pos


def rail(shape: str, block: str = "kRail", powered: bool | None = None) -> int:
    """The state of a dry rail, from its default (north_south, not powered): RailShape's order, two states a shape; of
    one that carries a signal twelve a `powered`."""
    shapes = ["north_south", "east_west", "ascending_east", "ascending_west", "ascending_north", "ascending_south",
              "south_east", "south_west", "north_west", "north_east"]
    return mc.BLOCK[block] - (12 if powered else 0) + shapes.index(shape) * 2


@test()
def rails_join_and_carry_power(srv: Server):
    """A rail turns to the rails beside it and climbs to one a step higher; powered rails are on as far as
    eight from the one a signal reaches; a rail goes with what it lies on. (Compared with vanilla: block_probe's
    rails.)"""
    a = wet_start(srv)
    y = -60
    setblock(a, (8, y, 12), "rail")
    setblock(a, (8, y, 13), "rail")
    # One east of the second: the second is a curve from north to east.
    assert shows(setblock(a, (9, y, 13), "rail"), {(8, y, 13): rail("north_east"), (9, y, 13): rail("east_west")})
    # A rail on a stone east of that: the one before it climbs.
    setblock(a, (10, y, 13), "stone")
    assert shows(setblock(a, (10, y + 1, 13), "rail"), {(9, y, 13): rail("ascending_east")})
    # Ten powered rails and a signal at one end: nine are on.
    for i in range(10):
        setblock(a, (8 + i, y, 16), "powered_rail[shape=east_west]")
    got = setblock(a, (7, y, 16), "redstone_block")
    on = rail("east_west", "kPoweredRail", True)
    assert shows(got, {(8 + i, y, 16): on for i in range(9)}) and (17, y, 16) not in got
    off = rail("east_west", "kPoweredRail", False)
    assert shows(setblock(a, (7, y, 16), "air"), {(8 + i, y, 16): off for i in range(9)})
    # What a rail lies on goes: so does the rail - and the slope that leaned on it - and they drop.
    got = setblock(a, (10, y, 13), "air")
    assert shows(got, {(10, y + 1, 13): 0, (9, y, 13): 0})
    settle(a)
    assert len(items_of(a, "kRail")) == 2


@test()
def crafter_crafts_what_its_grid_makes(srv: Server):
    """A crafter's menu shows its nine stacks and what they make; an empty slot of it can be shut; a signal
    makes it craft four ticks later - one of each stack is used, what is made lies before it - and it shows that
    for six ticks. (Compared with vanilla: block_probe's crafter. The menu and the packet that shuts a slot: read
    from the jar, not compared.)"""
    a = wet_start(srv)
    y = -60
    pos = (8, y, 12)
    east = mc.BLOCK["kCrafter"] - 2         # (its default faces north: `orientation` is two states a value, east_up before north_up)
    setblock(a, pos, 'crafter[orientation=east_up]{Items:[{Slot:0b,id:"minecraft:oak_log",count:2}]}')
    click(a, pos, 1, seq=1)
    collect(a)
    w = a.window
    assert w and w["type"] == "kCrafter3x3" and len(w["slots"]) == 46, w
    assert w["slots"][0] == plain("kOakLog", 2) and w["slots"][45] == plain("kOakPlanks", 4), (w["slots"][0], w["slots"][45])
    assert w["data"] == {i: 0 for i in range(10)}, w["data"]
    # ServerboundContainerSlotStateChangedPacket: slot, container, newState. An empty slot is shut; one that holds
    # something is not.
    a.send("container_slot_state_changed", varint(3) + varint(w["id"]) + b"\x00")
    a.send("container_slot_state_changed", varint(0) + varint(w["id"]) + b"\x00")
    settle(a)
    assert a.window["data"][3] == 1 and a.window["data"][0] == 0, a.window["data"]
    assert "3" in tag_of(a, pos, "disabled_slots")
    # A signal holds it at once, and its menu says so...
    assert shows(setblock(a, (8, y + 1, 12), "redstone_block"), {pos: east - 1})
    assert a.window["data"][9] == 1
    # ...and four ticks on a log is four planks before it.
    assert pos not in step_game(a, 3)
    assert shows(step_game(a, 1), {pos: east - 1 - 24})
    settle(a)
    planks = items_of(a, "kOakPlanks")
    assert len(planks) == 1 and planks[0].data[D_ITEM][1][1] == 4, planks
    assert a.window["slots"][0] == plain("kOakLog", 1) and a.window["slots"][45] == plain("kOakPlanks", 4)
    # (Six ticks of its block entity, the first of them in the tick that crafted.)
    assert pos not in step_game(a, 4)
    assert shows(step_game(a, 1), {pos: east - 1})
    # With the signal gone and back it crafts the last log; then there is nothing to show.
    setblock(a, (8, y + 1, 12), "air")
    setblock(a, (8, y + 1, 12), "redstone_block")
    step_game(a, 4)
    settle(a)
    assert a.window["slots"][0] is None and a.window["slots"][45] is None, (a.window["slots"][0], a.window["slots"][45])


@test(random_tick_speed=4096, simulation_distance=2)
def a_pitcher_crop_grows(srv: Server):
    """The pitcher crop: a pod on farmland is one block until its third age and two from there, grows no
    further than its second where there is no room over it, and goes - both halves - with its farmland."""
    a, put, hit, hold = block_start(srv)
    crop = mc.BLOCK["kPitcherCrop"]      # age 0, the lower half (`age` 0..4 x 2, `half`: upper, lower)
    lower = lambda age: crop + 2 * age
    upper = lambda age: crop + 2 * age - 1
    put((5, -61, 6), "water")
    for x in (6, 8):
        put((x, -61, 6), "farmland")
    put((6, -59, 6), "stone")
    hold(0, "kPitcherPod", 8)
    # (At this speed a crop is ages older within a tick: what the clicks' own ticks brought counts.)
    seen = hit((8, -61, 6))
    seen.update(hit((6, -61, 6)))

    def grown(ch: dict) -> bool:
        seen.update(ch)
        return seen.get((8, -60, 6)) == lower(4) and seen.get((8, -59, 6)) == upper(4) and seen.get((6, -60, 6)) == lower(2)

    # In the open: grown, the upper half over it. Under stone: two ages, and then it waits.
    if not grown({}):
        until(a, grown, ticks=600)
    waited = collect(a, ticks=40)
    assert (6, -60, 6) not in waited and (6, -59, 6) not in waited, waited
    seen = put((6, -59, 6), "air")

    def freed(ch: dict) -> bool:
        seen.update(ch)
        return seen.get((6, -60, 6)) == lower(4) and seen.get((6, -59, 6)) == upper(4)

    if not freed({}):
        until(a, freed, ticks=600)
    # The farmland goes: so do both halves.
    seen = put((8, -61, 6), "stone")
    seen.update(collect(a, ticks=2))
    assert seen.get((8, -60, 6)) == AIR and seen.get((8, -59, 6)) == AIR, seen


@test()
def a_pitcher_crop_takes_bone_meal(srv: Server):
    """Bone meal on a pitcher crop - on either half: an age older at a time (level event 1505), the upper half
    there from the third, and no more at the fourth; a creative player's breaking of the upper half takes both
    and drops nothing; one that breaks by itself, grown, drops the plant."""
    a, put, hit, hold = block_start(srv)
    crop = mc.BLOCK["kPitcherCrop"]
    lower = lambda age: crop + 2 * age
    upper = lambda age: crop + 2 * age - 1
    low, top = (8, -60, 6), (8, -59, 6)
    put((8, -61, 6), "farmland")
    assert put(low, "pitcher_crop").get(low) == crop
    hold(0, "kBoneMeal")
    for age in (1, 2, 3, 4):
        events = len(a.level_events)
        at = top if age == 4 else low               # (the last one on the upper half: it is the lower one that grows)
        seen = hit(at)
        assert seen.get(low) == lower(age), (age, seen)
        assert (seen.get(top) == upper(age)) == (age >= 3), (age, seen)
        assert (1505, at, 15, False) in a.level_events[events:], a.level_events[events:]
    events = len(a.level_events)
    seen = hit(low)
    assert seen.get(low, lower(4)) == lower(4) and not [e for e in a.level_events[events:] if e[0] == 1505], seen
    # A creative player breaks the upper half: both go, nothing drops.
    dig(a, top, seq=900)
    assert shows(collect(a), {low: AIR, top: AIR})
    assert not items_of(a, "kPitcherPlant") and not items_of(a, "kPitcherPod")
    # Grown, and broken as a block breaks by itself: the plant.
    put(low, "pitcher_crop[age=4]")
    put(top, "pitcher_crop[age=4,half=upper]")
    put(low, "air destroy")
    until(a, lambda ch: bool(items_of(a, "kPitcherPlant")), ticks=10)
    assert [e.data[D_ITEM][1][1] for e in items_of(a, "kPitcherPlant")] == [1]


@test()
def a_copper_golem_statue(srv: Server):
    """The copper golem's statue stands turned to who places it and takes its next pose at a click; wax and an
    axe change its block and leave its block entity - its name - alone; it is picked and dropped as an item with
    that name and its pose; an axe on one that is new copper makes the golem of it again, named as it was."""
    a, put, hit, hold = block_start(srv)
    B, S = mc.BLOCK, mc.SOUND
    look(a, 0.0, 0.0)       # south
    settle(a)
    statue, waxed = B["kCopperGolemStatue"], B["kWaxedCopperGolemStatue"]    # standing, north, dry (`pose` x 8, `facing` x 2)
    at = (8, -60, 11)
    hold(0, "kCopperGolemStatue")
    assert hit((8, -61, 11)).get(at) == statue
    # A click of an empty hand: the next of its four poses, heard.
    hold(1)
    a.sounds.clear()
    for pose in (1, 2, 3, 0, 1):
        assert hit(at).get(at) == statue + 8 * pose, pose
    assert [s[0] for s in a.sounds] == [S["kEntityCopperGolemBecomeStatue"]] * 5, a.sounds
    # A honeycomb waxes it as it stands - and on the waxed one is a click like any other.
    hold(2, "kHoneycomb")
    assert hit(at).get(at) == waxed + 8
    assert hit(at).get(at) == waxed + 16
    # An axe takes the wax off, and makes the golem of what is new copper.
    hold(3, "kIronAxe", 1)
    assert hit(at).get(at) == statue + 16
    assert not of_type(a, "kCopperGolem")
    a.sounds.clear()
    assert hit(at).get(at) == AIR
    (golem,) = of_type(a, "kCopperGolem").values()
    assert golem.pos == (8.5, -60.0, 11.5), golem.pos
    assert S["kEntityCopperGolemSpawn"] in [s[0] for s in a.sounds], a.sounds
    run_command(a, "kill @e[type=copper_golem]")
    # Its name is its block entity's: picked with the block and its pose, kept through wax and the axe, the golem's again.
    named = (10, -60, 11)
    put(named, 'copper_golem_statue[copper_golem_pose=running]{components:{"minecraft:custom_name":"Bob"}}')
    hold(4)
    a.send("pick_item_from_block", mc.pack_block_pos(*named) + b"\x00")
    settle(a, ticks=2)
    picked = server_menu(a)[36 + 4]
    assert picked[:2] == (I["kCopperGolemStatue"], 1) and plain_text(picked[2]["kCustomName"]) == "Bob", picked
    assert picked[2]["kBlockState"] == {"copper_golem_pose": "running"}, picked
    # ...and placed again, it is the statue it was: in that pose, with that name - which it drops with.
    assert hit((12, -61, 11)).get((12, -60, 11)) == statue + 16
    put((12, -60, 11), "air destroy")
    until(a, lambda ch: bool(items_of(a, "kCopperGolemStatue")), ticks=10)
    (stack,) = [e.data[D_ITEM][1] for e in items_of(a, "kCopperGolemStatue")]
    assert plain_text(stack[2]["kCustomName"]) == "Bob" and stack[2]["kBlockState"] == {"copper_golem_pose": "running"}, stack
    hold(2)
    assert hit(named).get(named) == waxed + 16
    hold(3)
    assert hit(named).get(named) == statue + 16
    assert hit(named).get(named) == AIR
    (golem,) = of_type(a, "kCopperGolem").values()
    kind, name = golem.data[mc.DATA["kCustomName"]]
    assert kind == mc.SERIALIZER["kOptionalComponent"] and plain_text(name) == "Bob", golem.data


@test(random_tick_speed=4096, simulation_distance=2)
def a_copper_golem_statue_weathers(srv: Server):
    """A statue weathers as copper does, stage by stage, as it stands - and is the statue it was: its name is
    picked with the oxidized one."""
    a, put, hit, hold = block_start(srv)
    B = mc.BLOCK
    at = (8, -60, 11)
    stages = [B[k] + 16 + 4 for k in ("kCopperGolemStatue", "kExposedCopperGolemStatue", "kWeatheredCopperGolemStatue",
                                      "kOxidizedCopperGolemStatue")]      # running, west, dry
    seen = [put(at, 'copper_golem_statue[copper_golem_pose=running,facing=west]{components:{"minecraft:custom_name":"Bob"}}')[at]]

    def weathered(ch: dict) -> bool:
        if ch.get(at) is not None and ch[at] != seen[-1]:
            seen.append(ch[at])
        return seen[-1] == stages[-1]

    if seen[-1] != stages[-1]:
        until(a, weathered, ticks=2400)
    # (Stage by stage - of which a tick may bring more than one, at this speed.)
    assert seen == [s for s in stages if s in seen] and len(seen) >= 2, (seen, stages)
    hold(4)
    a.send("pick_item_from_block", mc.pack_block_pos(*at) + b"\x00")
    settle(a, ticks=2)
    picked = server_menu(a)[36 + 4]
    assert picked[:2] == (I["kOxidizedCopperGolemStatue"], 1) and plain_text(picked[2]["kCustomName"]) == "Bob", picked


@test(random_tick_speed=64, simulation_distance=2)
def a_dried_ghast_soaks(srv: Server):
    """The dried ghast is heard to be placed - in water otherwise than out of it - and turned to its placer; in
    water it is a level wetter every five thousand ticks or so, and at the fourth a small happy ghast, which is
    heard; out of water it dries again."""
    a, put, hit, hold = block_start(srv)
    B, S = mc.BLOCK, mc.SOUND
    look(a, 0.0, 0.0)       # south
    settle(a)
    ghast = B["kDriedGhast"]             # north, dry (`facing` x 8, `hydration` 0..3 x 2, `waterlogged`)
    hold(0, "kDriedGhast")
    a.sounds.clear()
    assert hit((8, -61, 11)).get((8, -60, 11)) == ghast
    assert S["kBlockDriedGhastPlace"] in [s[0] for s in a.sounds], a.sounds
    put((10, -60, 11), "water")
    a.sounds.clear()
    assert hit((10, -61, 11)).get((10, -60, 11)) == ghast - 1
    assert S["kBlockDriedGhastPlaceInWater"] in [s[0] for s in a.sounds], a.sounds
    assert put((12, -60, 11), "dried_ghast[hydration=2]").get((12, -60, 11)) == ghast + 4
    a.sounds.clear()
    mark = len(srv.read_log())
    srv.console("tick sprint 21000")
    srv.wait_log("Sprint completed", timeout=120, since=mark)
    a.mark_chat_read()
    changes = collect(a, ticks=4)
    a.mark_chat_read()
    assert changes.get((10, -60, 11)) == B["kWater"] and changes.get((12, -60, 11)) == ghast, changes
    assert [s[0] for s in a.sounds].count(S["kBlockDriedGhastTransition"]) == 3, a.sounds
    (ghastling,) = of_type(a, "kHappyGhast").items()
    assert ghastling[1].data[mc.AGEABLE_DATA["kBaby"]] == (BOOL, True) and ghastling[1].pos == (10.5, -60.0, 11.5), ghastling[1].pos
    assert [(s[0], s[2]) for s in a.entity_sounds] == [(S["kEntityGhastlingSpawn"], ghastling[0])], a.entity_sounds


@test()
def a_sulfur_spike(srv: Server):
    """The sulfur spike points away from where its placer looks, each block of a column as thick as its place in
    it says, two tips that meet merged; one that stands breaks from the bottom up with what held it; one that
    hangs falls - every block of it - breaks where it lands, and hurts what it lands on."""
    a, put, hit, hold = block_start(srv)
    B = mc.BLOCK
    spike = B["kSulfurSpike"]            # a tip that points up, dry (`thickness` x 4, `vertical_direction` x 2, `waterlogged`)
    MERGE, TIP, FRUSTUM, MIDDLE, BASE = range(5)

    def is_(thickness: int, down: bool = False) -> int:
        return spike + 4 * (thickness - 1) + (2 if down else 0)

    hold(0, "kSulfurSpike")
    look(a, 0.0, 30.0)      # down: it stands
    settle(a)
    seen = {}
    for y in (-61, -60, -59, -58):
        seen.update(hit((8, y, 11)))
    assert [seen.get((8, y, 11)) for y in (-60, -59, -58, -57)] == [is_(BASE), is_(MIDDLE), is_(FRUSTUM), is_(TIP)], seen
    # What it stands on goes: it breaks, a block a tick, and lies there.
    put((8, -61, 11), "air")
    until(a, lambda ch: ch.get((8, -57, 11)) == AIR, ticks=10)
    until(a, lambda ch: sum(e.data[D_ITEM][1][1] for e in items_of(a, "kSulfurSpike")) == 4, ticks=10)
    run_command(a, "kill @e[type=item]")
    # Looking up, under a block: it hangs. A tip that stands under it meets it, and the two are merged.
    put((12, -56, 11), "stone")
    look(a, 0.0, -30.0)
    settle(a)
    seen = hit((12, -56, 11), face=0, cursor=(0.5, 0.0, 0.5))
    seen.update(hit((12, -57, 11), face=0, cursor=(0.5, 0.0, 0.5)))
    assert seen.get((12, -57, 11)) == is_(FRUSTUM, True) and seen.get((12, -58, 11)) == is_(TIP, True), seen
    look(a, 0.0, 30.0)
    settle(a)
    seen = hit((12, -61, 11))
    assert seen.get((12, -60, 11)) == is_(TIP), seen
    seen = hit((12, -60, 11))
    assert shows(seen, {(12, -60, 11): is_(FRUSTUM), (12, -59, 11): is_(MERGE), (12, -58, 11): is_(MERGE, True)})
    # What it hangs from goes: two ticks on it falls, both blocks of it, and breaks on the one that stands.
    events = len(a.level_events)
    seen = put((12, -56, 11), "air")
    seen.update(collect(a, ticks=3))
    assert seen.get((12, -58, 11)) == AIR and seen.get((12, -57, 11)) == AIR, seen
    until(a, lambda ch: sum(e.data[D_ITEM][1][1] for e in items_of(a, "kSulfurSpike")) == 2, ticks=40)
    assert len([e for e in a.level_events[events:] if e[0] == 1052]) == 2, a.level_events[events:]
    run_command(a, "kill @e[type=item]")
    # A tip that comes down five blocks on a pig: six points a block of its fall, less one.
    put((4, -54, 11), "stone")
    put((4, -55, 11), "sulfur_spike[vertical_direction=down]")
    run_command(a, "summon pig 4.5 -60 11.5 {NoAI:1b}")
    hits = len(a.damage_events)
    put((4, -54, 11), "air")
    if len(a.damage_events) == hits:
        until(a, lambda ch: len(a.damage_events) > hits, ticks=60)
    (pig,) = of_type(a, "kPig")
    assert a.damage_events[hits][:2] == (pig, mc.DAMAGE_TYPE["minecraft:falling_stalactite"]), a.damage_events[hits:]


@test(random_tick_speed=4096, simulation_distance=2)
def a_sulfur_spike_grows(srv: Server):
    """A sulfur spike that hangs under a block of sulfur grows - itself, or the one that stands under it; under
    stone it does not."""
    a, put, hit, hold = block_start(srv)
    spike = mc.BLOCK["kSulfurSpike"]
    states = range(spike - 5, spike + 15)
    put((12, -55, 11), "stone")
    put((12, -56, 11), "sulfur_spike[vertical_direction=down]")
    put((8, -55, 11), "sulfur")
    seen = put((8, -56, 11), "sulfur_spike[vertical_direction=down]")

    def grew(ch: dict) -> bool:
        seen.update(ch)
        return any(p != (8, -56, 11) and p[0] == 8 and p[2] == 11 for p in seen)

    if not grew({}):
        until(a, grew, ticks=1200)
    seen.update(collect(a, ticks=100))
    grown = {p: v for p, v in seen.items() if p[0] == 8 and p[2] == 11}
    assert all(v in states for v in grown.values()), grown
    assert not [p for p in seen if p[0] == 12 and p[2] == 11], seen


def cauldron_start(srv: Server) -> tuple:
    """Alice, an operator, and what she does with a cauldron: sets blocks by command, takes things into her
    hotbar - emptied first, each into the next slot - and clicks with what is in a slot of it."""
    a = srv.client()
    join(a, "Alice", view=2)
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    seq = [0]

    def put(pos: tuple, line: str) -> dict:
        return run_command(a, f"setblock {pos[0]} {pos[1]} {pos[2]} {line}")["blocks"]

    def take(*things: str) -> None:
        run_command(a, "clear Alice")
        for thing in things:
            run_command(a, f"give Alice {thing}")
        hold(a, 0)
        collect(a, ticks=2)

    def hit(pos: tuple, slot: int = 0) -> dict:
        seq[0] += 1
        hold(a, slot)
        a.sounds.clear()
        click(a, pos, 1, seq[0])
        return collect(a)
    return a, put, take, hit


@test(gamemode="survival")
def cauldrons(srv: Server):
    """What is used on a cauldron (CauldronInteractions): a bucket of water, of lava, of powder snow fills it and an
    empty one takes it back - a whole cauldron only; a bottle of water is a level, a glass bottle takes one; water
    washes the dye off leather, the last pattern off a banner and the colour off a shulker box, a level each;
    lava and snow go into no cauldron that is under water. A comparator reads the level."""
    a, put, take, hit = cauldron_start(srv)
    B, S = mc.BLOCK, mc.SOUND
    at = (8, -60, 11)
    empty, water, lava, snow = B["kCauldron"], B["kWaterCauldron"], B["kLavaCauldron"], B["kPowderSnowCauldron"]   # (level 1)
    heard = lambda: [x[0] for x in a.sounds]
    put(at, "cauldron")
    # The three buckets: in, and - with the bucket that is left - out again.
    for name, bucket, full, poured, filled in (
            ("water_bucket", "kWaterBucket", water + 2, "kItemBucketEmpty", "kItemBucketFill"),
            ("lava_bucket", "kLavaBucket", lava, "kItemBucketEmptyLava", "kItemBucketFillLava"),
            ("powder_snow_bucket", "kPowderSnowBucket", snow + 2, "kItemBucketEmptyPowderSnow", "kItemBucketFillPowderSnow")):
        take(name)
        assert hit(at).get(at) == full and a.slots[36] == plain("kBucket") and heard() == [S[poured]], (bucket, a.slots[36], heard())
        assert hit(at).get(at) == empty and a.slots[36] == plain(bucket) and heard() == [S[filled]], (bucket, a.slots[36], heard())
    # An empty bucket takes a whole cauldron of water or snow, never a part of one; a cauldron of lava is always whole.
    take("bucket")
    for part in ("water_cauldron[level=2]", "powder_snow_cauldron[level=1]"):
        was = put(at, part)[at]
        assert hit(at).get(at, was) == was and a.slots[36] == plain("kBucket"), part
    # A glass bottle takes a level - a bottle of water - and such a bottle is a level: three of each.
    put(at, "water_cauldron[level=3]")
    take("glass_bottle 3")
    assert hit(at).get(at) == water + 1 and heard() == [S["kItemBottleFill"]], heard()
    assert a.slots[36] == plain("kGlassBottle", 2) and a.slots[37][0] == I["kPotion"] and "kPotionContents" in a.slots[37][2], a.slots[36:39]
    assert hit(at).get(at) == water and hit(at).get(at) == empty
    assert [x[0] if x else None for x in a.slots[36:39]] == [I["kPotion"]] * 3, a.slots[36:40]
    assert hit(at).get(at) == water and a.slots[36] == plain("kGlassBottle") and heard() == [S["kItemBottleEmpty"]], heard()
    assert hit(at, 1).get(at) == water + 1 and hit(at, 2).get(at) == water + 2
    assert a.slots[36:39] == [plain("kGlassBottle")] * 3, a.slots[36:39]      # (each where its bottle of water was)
    # Leather is washed of its dye, a banner of its last pattern, a shulker box of its colour: a level each.
    take("leather_boots[dyed_color=255]", 'white_banner[banner_patterns=[{pattern:"minecraft:creeper",color:"red"},{pattern:"minecraft:skull",color:"blue"}]] 2',
         'red_shulker_box[container=[{slot:0,item:{id:"minecraft:stone"}}]]')
    assert a.slots[36][2].get("kDyedColor") == 255 and len(a.slots[37][2]["kBannerPatterns"]) == 2, a.slots[36:39]
    assert hit(at, 0).get(at) == water + 1 and a.slots[36] == plain("kLeatherBoots"), a.slots[36]
    assert hit(at, 1).get(at) == water, a.slots[36:40]
    assert a.slots[37][1] == 1 and len(a.slots[37][2]["kBannerPatterns"]) == 2, a.slots[37]
    assert a.slots[39][:2] == (I["kWhiteBanner"], 1) and len(a.slots[39][2]["kBannerPatterns"]) == 1, a.slots[39]
    assert hit(at, 2).get(at) == empty, a.slots[36:40]
    assert a.slots[38][:2] == (I["kShulkerBox"], 1) and "kContainer" in a.slots[38][2], a.slots[38]
    # Under water: lava and snow stay in their buckets ("CONSUME"), water goes in.
    over = (at[0], at[1] + 1, at[2])
    for dx, dz in ((-1, 0), (1, 0), (0, -1), (0, 1)):       # (a basin: the water stays where it is put)
        put((over[0] + dx, over[1], over[2] + dz), "glass")
    put(over, "water")
    take("lava_bucket", "powder_snow_bucket", "water_bucket")
    assert hit(at, 0).get(at, empty) == empty and hit(at, 1).get(at, empty) == empty, "lava or snow went into a cauldron under water"
    assert a.slots[36:38] == [plain("kLavaBucket"), plain("kPowderSnowBucket")], a.slots[36:39]
    assert hit(at, 2).get(at) == water + 2
    run_command(a, f"fill {over[0] - 1} {over[1]} {over[2] - 1} {over[0] + 1} {over[1]} {over[2] + 1} air")
    # A comparator: the level of water or snow, three for lava, nothing for an empty one.
    run_command(a, "kill @e[type=item]")
    put((at[0] + 1, at[1], at[2]), "comparator[facing=west]")
    seen = put((at[0] + 2, at[1], at[2]), "redstone_wire")
    wire = (at[0] + 2, at[1], at[2])
    for block, power in (("water_cauldron[level=3]", 3), ("lava_cauldron", 3), ("powder_snow_cauldron[level=2]", 2), ("water_cauldron[level=1]", 1),
                         ("cauldron", 0)):
        seen.update(put(at, block))
        seen.update(collect(a, ticks=4))
        assert seen.get(wire) == line(power), (block, seen.get(wire), line(power))


@test()
def what_burns_in_a_cauldron(srv: Server):
    """What is on fire in a cauldron of water is put out and takes a level of it; in one of powder snow it leaves
    water, a level lower; a cauldron of lava burns what is in it - and none of it does anything to what stands on
    its rim (LayeredCauldronBlock / LavaCauldronBlock.entityInside, by the shape of what the cauldron holds)."""
    a, put, hit, hold = block_start(srv)
    B = mc.BLOCK
    water, snow, empty = B["kWaterCauldron"], B["kPowderSnowCauldron"], B["kCauldron"]
    burning = "{Fire:400s,NoGravity:0b}"
    # (An armor stand is half a block wide: it stands on the cauldron's floor, a quarter of a block up.)
    for x, block, left in ((6, "water_cauldron[level=3]", water + 1), (8, "water_cauldron[level=1]", empty),
                           (10, "powder_snow_cauldron[level=3]", water + 1), (12, "powder_snow_cauldron[level=1]", empty)):
        put((x, -60, 11), block)
        seen = run_command(a, f"summon armor_stand {x}.5 -59.7 11.5 {burning}")["blocks"]
        if seen.get((x, -60, 11)) != left:
            until(a, lambda ch: ch.get((x, -60, 11)) == left, ticks=20)
    # ...and that was all: each is out, and takes no more of it.
    assert collect(a, ticks=10) == {}
    FLAGS = 0
    assert all(not (e.data.get(FLAGS, (0, 0))[1] & 1) for e in of_type(a, "kArmorStand").values()), "one still burns"
    run_command(a, "kill @e[type=armor_stand]")
    # Lava: a stone thrown in burns up; one that lies on the rim does not.
    put((6, -60, 6), "lava_cauldron")
    put((10, -60, 6), "lava_cauldron")
    # ...and an item that burns takes a level of water as anything does.
    put((8, -60, 6), "water_cauldron[level=2]")
    seen = run_command(a, 'summon item 8.5 -59.5 6.5 {Fire:200s,Item:{id:"minecraft:gravel",count:1}}')["blocks"]
    if seen.get((8, -60, 6)) != water:
        until(a, lambda ch: ch.get((8, -60, 6)) == water, ticks=20)
    run_command(a, 'summon item 6.5 -59.5 6.5 {Item:{id:"minecraft:stone",count:1}}')
    run_command(a, 'summon item 10.5 -58.9 6.1 {Item:{id:"minecraft:dirt",count:1}}')
    if items_of(a, "kStone"):
        until(a, lambda ch: not items_of(a, "kStone"), ticks=60)
    collect(a, ticks=40)
    assert len(items_of(a, "kDirt")) == 1, "what lies on the rim of a cauldron of lava burnt"


@test(random_tick_speed=4096, simulation_distance=2)
def rain_fills_a_cauldron(srv: Server):
    """In the rain a cauldron under the open sky fills, level by level, to the brim (ServerLevel.tickPrecipitation,
    CauldronBlock / LayeredCauldronBlock.handlePrecipitation); one with a roof over it stays empty, and so does
    one of lava."""
    a, put, hit, hold = block_start(srv)
    B = mc.BLOCK
    water = B["kWaterCauldron"]
    open_, roofed, hot = (8, -60, 11), (10, -60, 11), (12, -60, 11)
    seen = put(open_, "cauldron")
    put(roofed, "cauldron")
    put((roofed[0], roofed[1] + 3, roofed[2]), "stone")
    put(hot, "lava_cauldron")
    # No rain: nothing.
    assert collect(a, ticks=60) == {}
    run_command(a, "weather rain")

    def filled(ch: dict) -> bool:
        assert not {roofed, hot} & set(ch), ch
        seen.update(ch)
        return seen.get(open_) == water + 2

    until(a, filled, ticks=6000)
    assert collect(a, ticks=100) == {}, "a full cauldron in the rain"


@test()
def pointed_dripstone(srv: Server):
    """Pointed dripstone is a speleothem as the sulfur spike is - as thick as its place in its column says, and it
    falls when what it hangs from goes - and its tip, standing, hurts what falls onto it the more
    (PointedDripstoneBlock.fallOn: two and a half blocks further, twice over)."""
    a, put, hit, hold = block_start(srv)
    B = mc.BLOCK
    stone = B["kPointedDripstone"]            # a tip that points up, dry (`thickness` x 4, `vertical_direction` x 2, `waterlogged`)
    MERGE, TIP, FRUSTUM, MIDDLE, BASE = range(5)

    def is_(thickness: int, down: bool = False) -> int:
        return stone + 4 * (thickness - 1) + (2 if down else 0)

    hold(0, "kPointedDripstone")
    look(a, 0.0, 30.0)
    settle(a)
    seen = {}
    for y in (-61, -60, -59, -58):
        seen.update(hit((8, y, 11)))
    assert [seen.get((8, y, 11)) for y in (-60, -59, -58, -57)] == [is_(BASE), is_(MIDDLE), is_(FRUSTUM), is_(TIP)], seen
    # One that hangs falls with what held it, and is heard to break where it lands (LevelEvent 1045).
    put((12, -55, 11), "stone")
    put((12, -56, 11), "pointed_dripstone[vertical_direction=down]")
    events = len(a.level_events)
    put((12, -55, 11), "air")
    until(a, lambda ch: bool(items_of(a, "kPointedDripstone")), ticks=40)
    assert [e[0] for e in a.level_events[events:] if e[0] in (1045, 1052)] == [1045], a.level_events[events:]
    # A pig that comes down three blocks onto a tip: (3 + 2.5) x 2 - 3 points, and a sting it is.
    put((4, -60, 11), "pointed_dripstone")
    hits = len(a.damage_events)
    run_command(a, "summon pig 4.5 -56 11.5 {" + NO_SPEED + "}")
    if len(a.damage_events) == hits:
        until(a, lambda ch: len(a.damage_events) > hits, ticks=40)
    (pig,) = of_type(a, "kPig")
    assert a.damage_events[hits][:2] == (pig, mc.DAMAGE_TYPE["minecraft:stalagmite"]), a.damage_events[hits:]


@test(random_tick_speed=4096, simulation_distance=2)
def dripstone_drips(srv: Server):
    """A stalactite of pointed dripstone drips what is over the block it hangs from: water fills a cauldron under
    its tip, level by level, and lava an empty one; mud up there dries to clay; nothing drips through a block in
    the way, and nothing from under a dry block. Under dripstone with water over it, it grows."""
    a, put, hit, hold = block_start(srv)
    B = mc.BLOCK
    water, lava, empty = B["kWaterCauldron"], B["kLavaCauldron"], B["kCauldron"]
    drip = "pointed_dripstone[vertical_direction=down]"
    seen = {}

    def set_(pos: tuple, block: str) -> None:       # (at this speed things happen while a command is answered)
        seen.update(put(pos, block))

    def hang(x: int, over: str, root: str = "stone", length: int = 2) -> None:
        """A stalactite at (x, 11), under a block of `root` with `over` on it - kept in by a ring of stone."""
        seen.update(run_command(a, f"fill {x - 1} -52 10 {x + 1} -52 12 stone")["blocks"])
        set_((x, -53, 11), root)
        set_((x, -52, 11), over)
        for k in range(length):
            set_((x, -54 - k, 11), drip)

    # (Blocks apart by four: a chunk is sixteen wide, and the spawn's is the one that ticks for sure.)
    hang(2, "water")
    hang(6, "lava")
    hang(10, "water")
    hang(14, "air")
    events = len(a.level_events)
    for x in (2, 6, 10, 14):
        set_((x, -60, 11), "cauldron")
    set_((10, -58, 11), "stone")             # in the way
    set_((6, -52, 7), "mud")
    set_((6, -53, 7), "stone")
    set_((6, -54, 7), drip)

    def done(ch: dict) -> bool:
        seen.update(ch)
        assert seen.get((10, -60, 11), empty) == empty and seen.get((14, -60, 11), empty) == empty, seen
        return seen.get((2, -60, 11)) == water + 2 and seen.get((6, -60, 11)) == lava and seen.get((6, -52, 7)) == B["kClay"]

    if not done({}):
        until(a, done, ticks=3000)
    kinds = {e[0] for e in a.level_events[events:]}
    assert {1504, 1046, 1047} <= kinds, kinds
    assert (1504, (2, -55, 11), 0, False) in a.level_events[events:], "the drop is seen at the tip"
    # Growth: under a block of dripstone with water over it - itself, or the one that stands under it.
    run_command(a, "fill 0 -60 4 15 -50 12 air")
    seen.clear()
    hang(8, "water", root="dripstone_block", length=1)
    grown = {}

    def grew(ch: dict) -> bool:
        grown.update({p: v for p, v in (seen | ch).items() if p[0] == 8 and p[2] == 11 and p[1] < -54})
        return bool(grown)

    if not grew({}):
        until(a, grew, ticks=3000)
    states = range(B["kPointedDripstone"] - 5, B["kPointedDripstone"] + 15)
    assert all(v in states for v in grown.values()), grown


@test()
def a_big_dripleaf_tilts(srv: Server):
    """The big dripleaf is turned to its placer - or as what it is put on - and a leaf under a leaf is a stem; bone
    meal makes it a block higher. What stands on a leaf, a player as anything else, tilts it: unstable, ten ticks on
    partly down, ten more wholly, and a hundred more up again. A signal brings it up, what flies takes it down at
    once, and a column breaks from the bottom up when what it stands on goes."""
    a, put, hit, hold = block_start(srv)
    B, S = mc.BLOCK, mc.SOUND
    leaf, stem = B["kBigDripleaf"], B["kBigDripleafStem"]       # north, up, dry (`facing` x 8, `tilt` x 2); north, dry (x 2)
    full = leaf + 6
    for x in (8, 10, 12, 14, 16):
        put((x, -61, 11), "clay")
    hold(0, "kBigDripleaf")
    look(a, 0.0, 0.0)       # south: the leaf is turned north
    settle(a)
    assert hit((8, -61, 11)).get((8, -60, 11)) == leaf
    got = hit((8, -60, 11))
    assert got.get((8, -59, 11)) == leaf and got.get((8, -60, 11)) == stem, got
    look(a, -90.0, 0.0)     # east: turned west - and what is put on it too, however its placer looks
    settle(a)
    assert hit((10, -61, 11)).get((10, -60, 11)) == leaf + 16
    look(a, 0.0, 0.0)
    settle(a)
    got = hit((10, -60, 11))
    assert got.get((10, -59, 11)) == leaf + 16 and got.get((10, -60, 11)) == stem + 4, got
    put((6, -61, 11), "stone")
    assert hit((6, -61, 11)).get((6, -60, 11), AIR) == AIR      # (no leaf on stone)
    # Bone meal on the leaf, then on the stem under it: a block higher each time.
    hold(1, "kBoneMeal")
    got = hit((8, -59, 11))
    assert got.get((8, -59, 11)) == stem and got.get((8, -58, 11)) == leaf, got
    got = hit((8, -60, 11))
    assert got.get((8, -58, 11)) == stem and got.get((8, -57, 11)) == leaf, got
    # An armor stand comes down on a leaf.
    at = (12, -60, 11)
    put(at, "big_dripleaf")
    a.sounds.clear()
    seen = []
    changes = {}
    run_command(a, "summon armor_stand 12.5 -59.0 11.5", ticks=0)
    for _ in range(60):
        now = collect(a, ticks=1)
        if at in now:
            seen.append(now[at])
        if seen[-1:] == [full]:
            break
    assert seen == [leaf + 2, leaf + 4, full], seen
    assert [s[0] for s in a.sounds].count(S["kBlockBigDripleafTiltDown"]) == 2, a.sounds
    assert after(a, [], lambda ch: ch.get(at) == leaf, ticks=110)
    assert S["kBlockBigDripleafTiltUp"] in [s[0] for s in a.sounds], a.sounds
    assert collect(a, ticks=30) == {}       # (the stand is on the clay now, under the leaf's top)
    # Alice stands on one.
    at = (14, -60, 11)
    put(at, "big_dripleaf")
    run_command(a, "tp @s 14.5 -59.0625 11.5")
    a.send("move_player_pos", struct.pack(">dddB", 14.5, -59.0625, 11.5, 1))
    assert after(a, [], lambda ch: ch.get(at) == full, ticks=40)
    run_command(a, "tp @s 8.5 -60 8.5")
    a.send("move_player_pos", struct.pack(">dddB", 8.5, -60.0, 8.5, 1))
    # A signal brings one that leans up, and holds it; a snowball takes it down all the same, until its tick.
    at = (16, -60, 11)
    put(at, "big_dripleaf[tilt=partial]")
    a.sounds.clear()
    assert put((17, -60, 11), "redstone_block").get(at) == leaf
    assert S["kBlockBigDripleafTiltUp"] in [s[0] for s in a.sounds], a.sounds
    run_command(a, "summon armor_stand 16.5 -59.0 11.5")
    assert collect(a, ticks=30) == {}
    run_command(a, "kill @e[type=armor_stand]")
    assert after(a, "summon snowball 16.5 -58.0 11.5 {Motion:[0.0d,-0.5d,0.0d]}", lambda ch: ch.get(at) == full, ticks=20)
    assert after(a, [], lambda ch: ch.get(at) == leaf, ticks=110)
    # The clay goes from under the column of four.
    got = after(a, "setblock 8 -61 11 air", lambda ch: ch.get((8, -57, 11)) == AIR, ticks=12)
    assert all(got.get((8, y, 11)) == AIR for y in (-60, -59, -58)), got


@test()
def bone_meal_makes_a_small_dripleaf_big(srv: Server):
    """Bone meal on either half of a small dripleaf: a big one in its place, turned as it was, two to five blocks
    high - or as high as there is room."""
    a, put, hit, hold = block_start(srv)
    B = mc.BLOCK
    leaf, stem = B["kBigDripleaf"], B["kBigDripleafStem"]
    hold(0, "kBoneMeal")
    put((8, -61, 11), "clay")
    put((8, -60, 11), "small_dripleaf[half=lower,facing=east]")
    put((8, -59, 11), "small_dripleaf[half=upper,facing=east]")
    put((8, -58, 11), "stone")
    got = hit((8, -59, 11))     # (the upper half hands it down)
    assert got.get((8, -60, 11)) == stem + 6 and got.get((8, -59, 11)) == leaf + 24, got
    # In the open: a column of stems under one leaf, in water a wet stem.
    put((10, -61, 11), "clay")
    put((10, -60, 11), "small_dripleaf[half=lower,waterlogged=true]")
    put((10, -59, 11), "small_dripleaf[half=upper]")
    got = hit((10, -60, 11))
    column = [got.get((10, y, 11)) for y in range(-60, -55)]
    height = len([s for s in column if s is not None])
    assert 2 <= height <= 5 and column[0] == stem - 1, column
    assert column[:height] == [stem - 1] + [stem] * (height - 2) + [leaf], column


@test()
def eyeblossoms_follow_each_other(srv: Server):
    """An eyeblossom opens at night and shuts by day, at a random tick, heard at length - and the ones around it
    follow at ticks it asks for, heard shortly (unless a random tick of their own is sooner)."""
    a, put, hit, hold = block_start(srv)
    B, S = mc.BLOCK, mc.SOUND
    run_command(a, "gamerule minecraft:random_tick_speed 0")
    run_command(a, "time set 1000")
    flowers = [(8, -60, 11), (9, -60, 11), (11, -60, 12), (6, -60, 13)]
    hold(0, "kClosedEyeblossom")
    assert hit((8, -61, 11)).get(flowers[0]) == B["kClosedEyeblossom"]
    for at in flowers[1:]:
        put(at, "closed_eyeblossom")
    assert collect(a, ticks=10) == {}
    for hour, to, long, short in ((14000, "kOpenEyeblossom", "kBlockEyeblossomOpenLong", "kBlockEyeblossomOpen"),
                                  (1000, "kClosedEyeblossom", "kBlockEyeblossomCloseLong", "kBlockEyeblossomClose")):
        run_command(a, f"time set {hour}")
        assert collect(a, ticks=10) == {}       # (nothing turns by itself)
        a.sounds.clear()
        got = after(a, "gamerule minecraft:random_tick_speed 32", lambda ch: all(ch.get(at) == B[to] for at in flowers), ticks=1500)
        run_command(a, "gamerule minecraft:random_tick_speed 0")
        heard = [s[0] for s in a.sounds if s[0] in (S[long], S[short])]
        assert len(heard) == 4 and S[long] in heard, a.sounds
        assert got
    # It goes with what it stands on.
    assert after(a, "setblock 8 -61 11 air", lambda ch: ch.get(flowers[0]) == AIR, ticks=5)


@test()
def an_anvil(srv: Server):
    """An anvil stands a quarter turn from the way its placer looks. With nothing under it it falls, is heard to
    land, and hurts what it comes down on; from high enough it is chipped where it lands, and a damaged one is no
    more. Its menu mends a tool with what it is made of and names it, for levels (server/anvil.cpp)."""
    a, put, hit, hold = block_start(srv)
    B = mc.BLOCK
    anvil, chipped = B["kAnvil"], B["kChippedAnvil"]        # (`facing`: north, south, west, east)
    hold(0, "kAnvil")
    look(a, 0.0, 0.0)       # south: the anvil faces west
    settle(a)
    assert hit((10, -61, 8)).get((10, -60, 8)) == anvil + 2
    look(a, -90.0, 0.0)     # east: south
    settle(a)
    assert hit((10, -61, 6)).get((10, -60, 6)) == anvil + 1
    look(a, 0.0, 0.0)
    # Set in the air it falls two ticks on, and is heard where it lands (1031). (A block up: from further it may chip.)
    events = len(a.level_events)
    put((12, -59, 8), "anvil")
    until(a, lambda ch: ch.get((12, -60, 8)) == anvil, ticks=40)
    assert [e[:2] for e in a.level_events[events:] if e[0] in (1029, 1031)] == [(1031, (12, -60, 8))], a.level_events[events:]
    assert not of_type(a, "kFallingBlock") and not items_of(a, "kAnvil")
    # From twenty-two blocks up the chance that it is the worse for it is one: chipped, turned as it was.
    put((14, -38, 8), "anvil[facing=east]")
    until(a, lambda ch: ch.get((14, -60, 8)) == chipped + 3, ticks=80)
    # A damaged one from as high is heard to break (1029), and nothing is left of it.
    events = len(a.level_events)
    put((14, -37, 6), "damaged_anvil")
    for _ in range(80):
        if any(e[0] == 1029 for e in a.level_events[events:]):
            break
        collect(a, ticks=1)
    assert [e[:2] for e in a.level_events[events:] if e[0] in (1029, 1031)] == [(1029, (14, -60, 6))], a.level_events[events:]
    collect(a)
    assert not of_type(a, "kFallingBlock") and not items_of(a, "kDamagedAnvil")
    # On a pig, five blocks down: two points a block of its fall, less one.
    run_command(a, "summon pig 4.5 -60 11.5 {NoAI:1b}")
    hits = len(a.damage_events)
    put((4, -54, 11), "anvil")
    if len(a.damage_events) == hits:
        until(a, lambda ch: len(a.damage_events) > hits, ticks=60)
    (pig,) = of_type(a, "kPig")
    assert a.damage_events[hits][:2] == (pig, mc.DAMAGE_TYPE["minecraft:falling_anvil"]), a.damage_events[hits:]
    collect(a, ticks=6)     # (it lands in the pig - chipped, one time in four)

    # ---- its menu: a pickaxe that has taken 126 of its 250 and iron - three ingots mend it, for three levels.
    a.send("set_creative_mode_slot", struct.pack(">h", 37) + mc.item_stack(I["kIronPickaxe"], 1, {"kDamage": varint(126)}))
    give(a, 38, I["kIronIngot"], 9)
    settle(a)
    hit.seq += 1
    click(a, (10, -60, 8), 1, hit.seq)
    collect(a)
    w = a.window
    assert (w["id"], w["type"], w["title"]) == (1, "kAnvil", {"translate": "container.repair"}) and len(w["slots"]) == 39
    assert w["data"] == {0: 0}, w["data"]
    menu_click(a, 31, 0, QUICK_MOVE)
    menu_click(a, 32, 0, QUICK_MOVE)
    settle(a)
    assert w["slots"][0] == (I["kIronPickaxe"], 1, {"kDamage": 126}) and w["slots"][1] == plain("kIronIngot", 9), w["slots"][:3]
    assert w["slots"][2] == (I["kIronPickaxe"], 1, {"kRepairCost": 1}) and w["data"] == {0: 3}, (w["slots"][2], w["data"])
    # A name: a level more, and told at once. One of fifty-one characters is passed over.
    mark = len(a.menu_log)
    a.send("rename_item", mc.mc_str("Pick"))
    settle(a)
    named = (I["kIronPickaxe"], 1, {"kRepairCost": 1, "kCustomName": "Pick"})
    assert a.menu_log[mark:] == [("container_set_slot", 2, named), ("container_set_data", 0, 4)], a.menu_log[mark:]
    mark = len(a.menu_log)
    a.send("rename_item", mc.mc_str("x" * 51))
    settle(a)
    assert a.menu_log[mark:] == [], a.menu_log[mark:]
    # A creative player takes it for nothing; the anvil is heard, the ingots that were used are gone.
    events = len(a.level_events)
    menu_click(a, 2, 0, PICKUP)
    settle(a)
    assert a.cursor == named and w["slots"][:3] == [None, plain("kIronIngot", 6), None] and w["data"] == {0: 0}, w["slots"][:3]
    assert [e[:2] for e in a.level_events[events:]] == [(1030, (10, -60, 8))], a.level_events[events:]
    menu_click(a, 3, 0, PICKUP)
    settle(a)
    # What lies on it comes back when the screen closes.
    close_window(a)
    settle(a)
    assert server_menu(a)[37] == plain("kIronIngot", 6) and a.slots[9] == named, a.slots[36:39]     # (the first free slot)

    # ---- in survival the levels are paid, and who has too few gets nothing.
    a.send("set_creative_mode_slot", struct.pack(">h", 37) + mc.item_stack(I["kIronPickaxe"], 1, {"kDamage": varint(100)}))
    give(a, 38, I["kIronIngot"], 6)
    settle(a)
    run_command(a, "experience set @s 2 levels")
    change_mode(a, "gamemode survival")
    hit.seq += 1
    click(a, (10, -60, 8), 1, hit.seq)
    collect(a)
    w = a.window
    menu_click(a, 31, 0, QUICK_MOVE)
    menu_click(a, 32, 0, QUICK_MOVE)
    settle(a)
    assert w["data"] == {0: 2}, w["data"]       # two ingots: 62 and the last 38
    xp = len(a.xp_log)
    menu_click(a, 2, 0, PICKUP)
    collect(a, ticks=4)     # (twelve times in a hundred the anvil chips of it)
    assert a.cursor == (I["kIronPickaxe"], 1, {"kRepairCost": 1}) and w["slots"][:3] == [None, plain("kIronIngot", 4), None]
    assert a.xp_log[xp:] and a.xp[2] == 0, a.xp_log[xp:]
    # It goes back onto the anvil with a name: a level, and the two its repair cost is by now - which she has not.
    # (Beside the ingots it would be nothing at all: it is whole, and they have nothing to mend.)
    menu_click(a, 0, 0, PICKUP)
    settle(a)
    assert w["data"] == {0: 0} and w["slots"][2] is None, (w["data"], w["slots"][:3])
    menu_click(a, 1, 0, QUICK_MOVE)
    a.send("rename_item", mc.mc_str("Pick"))
    settle(a)
    assert w["data"] == {0: 2} and w["slots"][2] is not None, (w["data"], w["slots"][:3])
    menu_click(a, 2, 0, PICKUP)
    settle(a)
    menu_click(a, -1, 0, PICKUP, state=(a.state_id + 1000) & 32767)     # (a stale click: the whole menu, the cursor with it)
    settle(a)
    assert a.cursor is None and w["slots"][0] is not None and w["slots"][2] is not None, (a.cursor, w["slots"][:3])
    close_window(a)
    settle(a)


@test()
def a_brush(srv: Server):
    """Suspicious sand holds a stack, or names the table it is drawn from. Held to it, a brush strokes it every tenth
    tick: the first, the third and the sixth stroke show (`dusted`), the tenth brings the stack out before the side
    that was brushed, and sand is left. Left alone it settles again; with nothing under it it falls, and is gone
    where it lands (server/brushing.cpp)."""
    a, put, hit, hold = block_start(srv)
    B, BE = mc.BLOCK, mc.BLOCK_ENTITY
    sand, gravel = B["kSuspiciousSand"], B["kSuspiciousGravel"]      # (`dusted` 0..3)
    spot = (8, -60, 11)         # three blocks south of Alice: what comes out lies two from her

    def shown() -> dict:
        return [tag for where, kind, tag in a.block_entity_data if where == spot and kind == BE["kBrushableBlock"]][-1]

    def brush() -> None:
        # (Her eyes are 1.62 over the ground; the middle of the block's north face is 2.5 off and 1.12 below them.)
        look(a, 0.0, math.degrees(math.atan2(1.12, 2.5)))
        hit.seq += 1
        click(a, spot, 2, hit.seq, cursor=(0.5, 0.5, 0.0))

    def let_go() -> None:
        a.send("player_action", varint(6) + mc.pack_block_pos(0, 0, 0) + b"\x00" + varint(0))     # RELEASE_USE_ITEM

    # Placed, it is a block entity that holds nothing; set in the air it falls, and breaks where it lands (2001).
    hold(1, "kSuspiciousSand")
    assert hit((10, -61, 8)).get((10, -60, 8)) == sand
    events = len(a.level_events)
    put((12, -56, 8), "suspicious_gravel")
    for _ in range(40):
        if any(e[0] == 2001 for e in a.level_events[events:]):
            break
        collect(a, ticks=1)
    assert [e[:3] for e in a.level_events[events:] if e[0] == 2001] == [(2001, (12, -60, 8), gravel)], a.level_events[events:]
    collect(a)
    assert not of_type(a, "kFallingBlock") and not of_type(a, "kItem")

    # One that holds three diamonds, brushed out. (A player ticks once a loop of the server: so many strokes as it
    # takes - one counts every ten ticks of the game.)
    put(spot, 'suspicious_sand{item:{id:"minecraft:diamond",count:3}}')
    assert shown() == {"item": {"id": "minecraft:diamond", "count": 3}}, shown()
    a.send("set_creative_mode_slot", struct.pack(">h", 36) + mc.item_stack(I["kBrush"], 1))
    hold(0)
    settle(a)
    seen, events = {}, len(a.level_events)
    brush()
    for _ in range(400):
        seen.update(collect(a, ticks=1))
        if seen.get(spot) == B["kSand"]:
            break
    assert seen.get(spot) == B["kSand"], seen
    assert [e[:3] for e in a.level_events[events:] if e[0] == 3008] == [(3008, spot, sand + 3)], a.level_events[events:]
    assert shown() == {"hit_direction": mc.Byte(2), "item": {"id": "minecraft:diamond", "count": 3}}, shown()
    collect(a)
    (out,) = items_of(a, "kDiamond")
    assert out.data[D_ITEM][1][:2] == (I["kDiamond"], 3) and out.spawned[0] == (8.5, -59.375, 10.5), (out.data, out.spawned)
    let_go()
    run_command(a, "kill @e[type=item]")

    # One that names its table: the first stroke draws the stack. Left alone for forty ticks it settles, and what it
    # holds stays.
    put(spot, 'suspicious_gravel{LootTable:"minecraft:archaeology/trail_ruins_common",LootTableSeed:7L}')
    assert shown() == {}, shown()
    seen = {}
    brush()
    for _ in range(100):
        seen.update(collect(a, ticks=1))
        if seen.get(spot) == gravel + 1:
            break
    let_go()
    assert seen.get(spot) == gravel + 1, seen
    assert shown() == {"hit_direction": mc.Byte(2), "item": {"id": "minecraft:white_dye", "count": 1}}, shown()
    seen = until(a, lambda ch: ch.get(spot) == gravel, ticks=80)
    assert shown() == {"item": {"id": "minecraft:white_dye", "count": 1}}, shown()
    said = run_command(a, f"data get block {spot[0]} {spot[1]} {spot[2]} item.id")["said"]
    assert "minecraft:white_dye" in mc.snbt(said), said

    # In survival the stroke that brings it out wears the brush.
    change_mode(a, "gamemode survival")
    seen = {}
    brush()
    for _ in range(400):
        seen.update(collect(a, ticks=1))
        if seen.get(spot) == B["kGravel"]:
            break
    let_go()
    assert seen.get(spot) == B["kGravel"], seen
    settle(a)
    assert server_menu(a)[36] == (I["kBrush"], 1, {"kDamage": 1}), a.slots[36]


@test()
def suspicious_sand_is_kept():
    """What suspicious sand holds - a stack, or the table it is still to be drawn from - is there when its chunk
    comes back, and nothing else of it: how far it was brushed is nobody's to keep."""
    world = tempfile.mkdtemp(prefix="world-brushable-")
    srv = None
    try:
        srv = Server(EXE, world=world)
        a = srv.client()
        join(a, "Alice")
        a.send("player_loaded")
        settle(a)
        make_op(srv, a, "Alice")
        run_command(a, 'setblock 8 -60 11 suspicious_sand{item:{id:"minecraft:diamond",count:3}}')
        run_command(a, 'setblock 10 -60 11 suspicious_gravel{LootTable:"minecraft:archaeology/desert_well",LootTableSeed:5L}')
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)

        srv = Server(EXE, world=world)
        c = srv.client()
        join(c, "Carol")
        c.send("player_loaded")
        settle(c)
        make_op(srv, c, "Carol")
        said = mc.snbt(run_command(c, "data get block 8 -60 11")["said"])
        assert 'text:"minecraft:diamond"' in said and 'text:"count"' in said and "LootTable" not in said, said
        said = mc.snbt(run_command(c, "data get block 10 -60 11")["said"])
        assert ('text:"LootTable"' in said and 'text:"minecraft:archaeology/desert_well"' in said and
                'text:"LootTableSeed"' in said and 'text:"item"' not in said), said
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def a_decorated_pot(srv: Server):
    """A decorated pot is turned as its placer looks and has its item's sherds - four bricks, of a plain one. A click
    puts one of the hand's item in, and the pot wobbles, heard; an empty hand makes it wobble the other way. Broken
    by hand it drops as itself, with its sherds; by a tool, or hit by what flies, as its sherds alone; what it held
    lies there either way (server/decorated_pots.cpp)."""
    a, put, hit, hold = block_start(srv)
    B, BE, S = mc.BLOCK, mc.BLOCK_ENTITY, mc.SOUND
    look(a, 0.0, 0.0)       # south
    settle(a)
    pot = B["kDecoratedPot"]        # whole, north, dry (`cracked` x 8, `facing` x 2, `waterlogged`)

    def shown(at: tuple) -> dict:
        told = [tag for where, kind, tag in a.block_entity_data if where == at and kind == BE["kDecoratedPot"]]
        assert told, f"nothing was told about {at}"
        return told[-1]

    def lying(item: str) -> list:
        return [e.data[D_ITEM][1] for e in items_of(a, item)]

    def broken(at: tuple) -> None:
        hit.seq += 1
        dig(a, at, hit.seq)
        assert collect(a, ticks=4).get(at) == AIR

    hold(0, "kDecoratedPot")
    at = (8, -60, 11)
    assert hit((8, -61, 11)).get(at) == pot + 2
    brick = {"id": "minecraft:brick"}
    assert shown(at) == {"sherds": {"back": brick, "left": brick, "right": brick, "front": brick}}, shown(at)
    # Three stones, one a click; then an empty hand.
    hold(1, "kStone")
    a.sounds.clear()
    before = len(a.block_events)
    for _ in range(3):
        hit(at)
    heard = [s[0] for s in a.sounds]
    assert heard.count(S["kBlockDecoratedPotInsert"]) == 3 and S["kBlockDecoratedPotInsertFail"] not in heard, a.sounds
    assert [e[:3] for e in a.block_events[before:]] == [(at, 1, 0)] * 3, a.block_events[before:]
    a.send("set_carried_item", struct.pack(">h", 8))
    hit(at)
    assert S["kBlockDecoratedPotInsertFail"] in [s[0] for s in a.sounds] and a.block_events[-1][:3] == (at, 1, 1)
    # A comparator behind it reads the three of sixty-four.
    put((8, -60, 13), "redstone_wire")
    assert after(a, "setblock 8 -60 12 comparator[facing=north]", lambda ch: (8, -60, 13) in ch, ticks=8)
    # Broken by an empty hand, in survival: itself with its sherds, and the stones beside it.
    change_mode(a, "gamemode survival")
    broken(at)
    (stack,) = lying("kDecoratedPot")
    assert "kPotDecorations" not in stack[2], stack     # (four bricks: what its item has anyway)
    assert sum(st[1] for st in lying("kStone")) == 3
    run_command(a, "kill @e[type=item]")
    # ...one with sherds of its own: back, left, right, front.
    sherds = 'decorated_pot{sherds:{front:"minecraft:angler_pottery_sherd",back:{id:"minecraft:brick"}}}'
    at = (8, -60, 11)
    put(at, sherds)
    assert shown(at) == {"sherds": {"back": brick, "front": {"id": "minecraft:angler_pottery_sherd"}}}, shown(at)
    broken(at)
    (stack,) = lying("kDecoratedPot")
    assert [side and side[0] for side in stack[2]["kPotDecorations"]] == [I["kBrick"], None, None, I["kAnglerPotterySherd"]], stack
    run_command(a, "kill @e[type=item]")
    # By a pickaxe: its sherds, and no pot.
    at = (10, -60, 11)
    put(at, sherds)
    change_mode(a, "gamemode creative")
    hold(2, "kIronPickaxe", 1)
    change_mode(a, "gamemode survival")
    settle(a)
    broken(at)
    assert not lying("kDecoratedPot") and len(lying("kAnglerPotterySherd")) == 1 and len(lying("kBrick")) == 1
    run_command(a, "kill @e[type=item]")
    # Hit by a snowball: the same - of one without sherds, nothing but what it held.
    at = (12, -60, 11)
    put(at, 'decorated_pot{item:{id:"minecraft:stone",count:1}}')
    assert shown(at) == {"item": {"id": "minecraft:stone", "count": 1}}, shown(at)
    assert after(a, "summon snowball 12.5 -58.0 11.5 {Motion:[0.0d,-0.5d,0.0d]}", lambda ch: ch.get(at) == AIR, ticks=20)
    settle(a)
    assert not lying("kDecoratedPot") and not lying("kBrick") and [st[1] for st in lying("kStone")] == [1]


# ----------------------------------------------------------------------------- the menus without a block entity
#
# StonecutterMenu, LoomMenu, GrindstoneMenu, SmithingMenu (server/stations.cpp, server/inventory.cpp "stations").
# A station's window: its inputs, its result, then the inventory's 27 and the hotbar's 9 - `inv(w, slot)` is the
# window's slot for a slot of the player's own menu.

def open_station(c: Client, block: str, ground: tuple = (8, -61, 10)) -> tuple:
    """Place `block` on the ground with hotbar slot 0 and click it: (its position, the state it was placed as)."""
    pos = (ground[0], ground[1] + 1, ground[2])
    give(c, 36, I[block])
    c.send("set_carried_item", struct.pack(">h", 0))
    click(c, ground, 1, seq=1)
    state = collect(c)[pos]
    click(c, pos, 1, seq=2)
    collect(c)
    return pos, state


def inv(w: dict, slot: int) -> int:
    return w["base"] + slot - 9


def menu_button(c: Client, index: int) -> None:
    """ServerboundContainerButtonClickPacket: ByteBufCodecs.CONTAINER_ID, VAR_INT."""
    c.send("container_button_click", varint(c.window["id"]) + varint(index))


@test()
def stonecutter(srv: Server):
    """StonecutterMenu: the recipes of what lies in it are the client's to list (update_recipes); a button
    chooses one, the result is cut one input at a time, a shift-click cuts all of it."""
    c = srv.client()
    join(c, "Alice")
    c.send("player_loaded")
    give(c, 37, I["kStone"], 3)
    settle(c)
    pos, state = open_station(c, "kStonecutter")
    w = c.window
    assert (w["type"], w["title"]) == ("kStonecutter", {"translate": "container.stonecutter"}) and len(w["slots"]) == 38
    assert w["data"] == {0: 0}, w["data"]          # a DataSlot begins at 0
    cuts = [made for ingredient, made in c.stonecutter_list if ingredient == [I["kStone"]]]
    brick = cuts.index(plain("kStoneBricks"))
    assert len(cuts) > 3 and brick > 0

    menu_click(c, inv(w, 37), 0, PICKUP)
    menu_click(c, 0, 0, PICKUP)
    settle(c)
    assert w["slots"][0] == plain("kStone", 3) and w["slots"][1] is None and w["data"][0] == -1   # setupRecipeList
    mark = len(c.menu_log)
    menu_button(c, brick)
    settle(c)
    assert c.menu_log[mark:] == [("container_set_slot", 1, plain("kStoneBricks")), ("container_set_data", 0, brick)], c.menu_log[mark:]
    menu_button(c, brick)             # the one that is chosen already: nothing
    menu_button(c, len(cuts))         # one there is none of: nothing
    settle(c)
    assert len(c.menu_log) == mark + 2, c.menu_log[mark:]

    # One is taken: an input less, the result is there again, and the saw is heard at the block.
    sounds = len(c.sounds)
    menu_click(c, 1, 0, PICKUP)
    settle(c)
    assert c.cursor == plain("kStoneBricks") and w["slots"][:2] == [plain("kStone", 2), plain("kStoneBricks")], w["slots"][:2]
    assert [(s[0], s[2]) for s in c.sounds[sounds:]] == [(mc.SOUND["kUiStonecutterTakeResult"], (pos[0] + 0.5, pos[1] + 0.5, pos[2] + 0.5))]
    menu_click(c, inv(w, 9), 0, PICKUP)
    # A shift-click cuts the rest; with nothing left to cut, nothing is chosen.
    menu_click(c, 1, 0, QUICK_MOVE)
    settle(c)
    assert w["slots"][:2] == [None, None] and w["data"][0] == -1, (w["slots"][:2], w["data"])
    assert sum(s[1] for s in w["slots"] if s and s[0] == I["kStoneBricks"]) == 3, w["slots"]

    # What lies in it when it closes goes back to its player; a stone that is no stonecutter's is taken too.
    give(c, 38, I["kDirt"], 2)
    settle(c)
    menu_click(c, inv(w, 38), 0, PICKUP)
    menu_click(c, 0, 0, PICKUP)
    settle(c)
    assert w["slots"][0] == plain("kDirt", 2) and w["slots"][1] is None
    close_window(c)
    settle(c)
    assert plain("kDirt", 2) in server_menu(c)

    # Its block gone, the menu closes.
    click(c, pos, 1, seq=3)
    collect(c)
    assert c.window["type"] == "kStonecutter"
    dig(c, pos, seq=4)
    assert collect(c)[pos] == 0 and c.window is None


@test()
def loom(srv: Server):
    """LoomMenu: a banner and a dye offer the patterns no item is needed for; a pattern item offers its own, and
    one alone is chosen by itself. The result is the banner with a layer more."""
    c = srv.client()
    join(c, "Alice")
    c.send("player_loaded")
    give(c, 37, I["kWhiteBanner"], 2)
    give(c, 38, I["kRedDye"], 2)
    give(c, 39, I["kFlowerBannerPattern"])
    settle(c)
    pos, state = open_station(c, "kLoom")
    w = c.window
    assert (w["type"], w["title"]) == ("kLoom", {"translate": "container.loom"}) and len(w["slots"]) == 40
    assert w["data"] == {0: 0}
    patterns, red = mc.load_registry("banner_pattern"), 14      # DyeColor.RED

    menu_click(c, inv(w, 37), 0, PICKUP)
    menu_click(c, 0, 0, PICKUP)
    settle(c)
    assert w["slots"][0] == plain("kWhiteBanner", 2) and w["data"][0] == -1 and w["slots"][3] is None
    menu_click(c, inv(w, 38), 0, PICKUP)
    menu_click(c, 1, 0, PICKUP)
    settle(c)
    assert w["slots"][1] == plain("kRedDye", 2) and w["data"][0] == -1 and w["slots"][3] is None    # nothing is chosen
    menu_button(c, 2)                 # the third of #no_item_required
    settle(c)
    woven = (I["kWhiteBanner"], 1, {"kBannerPatterns": [(patterns.index("minecraft:square_top_left"), red)]})
    assert w["slots"][3] == woven and w["data"][0] == 2, (w["slots"][3], w["data"])
    menu_button(c, 32)                # the tag has thirty-two
    settle(c)
    assert w["data"][0] == 2

    # Taken: a banner and a dye less - and the same again of what is left.
    sounds = len(c.sounds)
    menu_click(c, 3, 0, PICKUP)
    settle(c)
    assert c.cursor == woven and w["slots"][:4] == [plain("kWhiteBanner"), plain("kRedDye"), None, woven], w["slots"][:4]
    assert [s[0] for s in c.sounds[sounds:]] == [mc.SOUND["kUiLoomTakeResult"]]
    menu_click(c, inv(w, 9), 0, PICKUP)
    # A pattern item: its one pattern is the one.
    menu_click(c, inv(w, 39), 0, PICKUP)
    menu_click(c, 2, 0, PICKUP)
    settle(c)
    flower = (I["kWhiteBanner"], 1, {"kBannerPatterns": [(patterns.index("minecraft:flower"), red)]})
    assert w["slots"][3] == flower and w["data"][0] == 0, (w["slots"][3], w["data"])
    menu_click(c, 3, 0, QUICK_MOVE)
    settle(c)
    assert w["slots"][:4] == [None, None, plain("kFlowerBannerPattern"), None] and w["data"][0] == -1, (w["slots"][:4], w["data"])
    assert flower in w["slots"]
    # A banner that has a layer goes back in, and gets its second on top; a dye is no banner.
    at = w["slots"].index(woven)
    menu_click(c, at, 0, QUICK_MOVE)
    settle(c)
    assert w["slots"][0] == woven and w["slots"][at] is None
    close_window(c)
    settle(c)
    assert woven in server_menu(c) and plain("kFlowerBannerPattern") in server_menu(c)


@test()
def grindstone(srv: Server):
    """GrindstoneMenu: one stack loses what is no curse, two of one item are repaired into one; what was ground off
    lies at the block as experience. The block is placed as a lever is: on the face its placer looks at."""
    c = srv.client()
    join(c, "Alice")
    c.send("player_loaded")
    look(c, 0.0, DOWN)
    give_stack(c, 37, "kIronPickaxe", {**enchantments(efficiency=3, vanishing_curse=1), "kDamage": varint(100)})
    give_stack(c, 38, "kIronPickaxe", {"kDamage": varint(200)})
    give(c, 39, I["kStone"])
    settle(c)
    pos, state = open_station(c, "kGrindstone")
    # face (floor, wall, ceiling) x facing (north, south, west, east); the default is on a wall, to the north.
    assert state == mc.BLOCK["kGrindstone"] - 4 + 1, state      # on the floor, facing as its placer does: south
    w = c.window
    assert (w["type"], w["title"]) == ("kGrindstone", {"translate": "container.grindstone_title"}) and len(w["slots"]) == 39
    assert w["data"] == {}
    curse, efficiency = ENCHANTMENT["minecraft:vanishing_curse"], ENCHANTMENT["minecraft:efficiency"]

    menu_click(c, inv(w, 39), 0, PICKUP)       # a stone: nothing a grindstone takes
    menu_click(c, 0, 0, PICKUP)
    menu_click(c, inv(w, 39), 0, PICKUP)
    menu_click(c, inv(w, 37), 0, PICKUP)
    menu_click(c, 0, 0, PICKUP)
    settle(c)
    assert w["slots"][0][2] == {"kEnchantments": {efficiency: 3, curse: 1}, "kDamage": 100}, w["slots"][0]
    # The curse stays, and with it a cost of working on the pickaxe again.
    assert w["slots"][2] == (I["kIronPickaxe"], 1, {"kEnchantments": {curse: 1}, "kDamage": 100, "kRepairCost": 1}), w["slots"][2]
    menu_click(c, inv(w, 38), 0, PICKUP)
    menu_click(c, 1, 0, PICKUP)
    settle(c)
    # 250 of durability: 150 and 50 are left, and a twentieth more - 38 short of whole.
    assert w["slots"][2] == (I["kIronPickaxe"], 1, {"kEnchantments": {curse: 1}, "kDamage": 38, "kRepairCost": 1}), w["slots"][2]

    events = len(c.level_events)
    menu_click(c, 2, 0, PICKUP)
    settle(c)
    assert c.cursor[2]["kDamage"] == 38 and w["slots"][:3] == [None, None, None], w["slots"][:3]
    assert [e[:3] for e in c.level_events[events:]] == [(1042, pos, 0)], c.level_events[events:]
    # Efficiency III costs 21 at the least: 11 points, and up to 10 more.
    for _ in range(40):          # (orbs of several sizes, picked up one every other tick)
        if c.xp and c.xp[1] >= 11:
            break
        settle(c)
    settle(c, ticks=12)
    assert 11 <= c.xp[1] <= 21, c.xp
    close_window(c)
    settle(c)
    assert c.window is None


@test()
def smithing_table(srv: Server):
    """SmithingMenu: the first recipe whose three ingredients take the three stacks - a transform keeps what the
    base was, a trim puts the pattern of the template on it in the material of the addition; three stacks that make
    nothing are told (hasRecipeError)."""
    c = srv.client()
    join(c, "Alice")
    c.send("player_loaded")
    give(c, 37, I["kNetheriteUpgradeSmithingTemplate"], 2)
    give_stack(c, 38, "kDiamondAxe", {"kDamage": varint(7)})
    give(c, 39, I["kNetheriteIngot"], 2)
    give(c, 40, I["kIronChestplate"])
    give(c, 41, I["kCoastArmorTrimSmithingTemplate"])
    give(c, 42, I["kStone"])
    settle(c)
    pos, state = open_station(c, "kSmithingTable")
    w = c.window
    assert (w["type"], w["title"]) == ("kSmithing", {"translate": "container.upgrade"}) and len(w["slots"]) == 40
    assert w["data"] == {0: 0}

    menu_click(c, inv(w, 42), 0, PICKUP)       # a stone is nothing any of the three slots takes
    for slot in (0, 1, 2):
        menu_click(c, slot, 0, PICKUP)
    menu_click(c, inv(w, 42), 0, PICKUP)
    for k in range(3):
        menu_click(c, inv(w, 37 + k), 0, PICKUP)
        menu_click(c, k, 0, PICKUP)
    settle(c)
    assert w["slots"][:3] == [plain("kNetheriteUpgradeSmithingTemplate", 2), (I["kDiamondAxe"], 1, {"kDamage": 7}),
                              plain("kNetheriteIngot", 2)], w["slots"][:3]
    assert w["slots"][3] == (I["kNetheriteAxe"], 1, {"kDamage": 7}) and w["data"][0] == 0, (w["slots"][3], w["data"])
    events = len(c.level_events)
    menu_click(c, 3, 0, PICKUP)
    settle(c)
    assert c.cursor == (I["kNetheriteAxe"], 1, {"kDamage": 7})
    assert w["slots"][:4] == [plain("kNetheriteUpgradeSmithingTemplate"), None, plain("kNetheriteIngot"), None], w["slots"][:4]
    assert [e[:3] for e in c.level_events[events:]] == [(1044, pos, 0)], c.level_events[events:]
    menu_click(c, inv(w, 9), 0, PICKUP)

    # A chestplate under the template of netherite: three stacks, no recipe.
    menu_click(c, inv(w, 40), 0, QUICK_MOVE)
    settle(c)
    assert w["slots"][1] == plain("kIronChestplate") and w["slots"][3] is None and w["data"][0] == 1, (w["slots"][:4], w["data"])
    # ...and under the coast's: a trim of netherite.
    menu_click(c, 0, 0, QUICK_MOVE)
    menu_click(c, inv(w, 41), 0, QUICK_MOVE)
    settle(c)
    materials, trims = mc.load_registry("trim_material"), mc.load_registry("trim_pattern")
    trimmed = (I["kIronChestplate"], 1, {"kTrim": (materials.index("minecraft:netherite"), trims.index("minecraft:coast"))})
    assert w["slots"][0] == plain("kCoastArmorTrimSmithingTemplate") and w["slots"][3] == trimmed and w["data"][0] == 0, (w["slots"][:4], w["data"])
    menu_click(c, 3, 0, QUICK_MOVE)
    settle(c)
    assert w["slots"][:4] == [None, None, None, None] and trimmed in w["slots"] and w["data"][0] == 0, (w["slots"][:4], w["data"])
    # The same trim again makes nothing: the chestplate has it.
    give(c, 37, I["kCoastArmorTrimSmithingTemplate"])
    give(c, 38, I["kNetheriteIngot"])
    settle(c)
    for slot in (w["slots"].index(trimmed), inv(w, 37), inv(w, 38)):
        menu_click(c, slot, 0, QUICK_MOVE)
    settle(c)
    assert w["slots"][1] == trimmed and w["slots"][3] is None and w["data"][0] == 1, (w["slots"][:4], w["data"])
    close_window(c)
    settle(c)
    assert trimmed in server_menu(c)


@test()
def cartography_table(srv: Server):
    """EmptyMapItem.use makes a map of where its holder stands; CartographyTableMenu marks a copy of a map to be
    made larger (paper) or locked (a pane of glass) - and what is taken is that map, under the next number - or
    hands out two of it for an empty map."""
    c = srv.client()
    join(c, "Alice")
    c.send("player_loaded")
    give(c, 37, I["kMap"], 3)
    give(c, 38, I["kPaper"], 2)
    give(c, 39, I["kGlassPane"])
    c.send("set_carried_item", struct.pack(">h", 1))
    settle(c)
    heard = len(c.entity_sounds)
    c.ignore.add("block_changed_ack")
    c.send("use_item", varint(0) + varint(1) + struct.pack(">ff", 0.0, 0.0))
    settle(c)
    # "playSound(null, player, UI_CARTOGRAPHY_TABLE_TAKE_RESULT, player.getSoundSource(), 1, 1)": its own, too
    assert [s[:3] for s in c.entity_sounds[heard:]] == [(mc.SOUND["kUiCartographyTableTakeResult"], 7, c.entity_id)], c.entity_sounds[heard:]

    def a_map(number: int, count: int = 1, **more) -> tuple:
        return (I["kFilledMap"], count, {"kMapId": number, **more})

    # A creative player keeps its empty maps; the map lies in the first slot that was free - and is told at once.
    assert c.slots[36] == a_map(0) and server_menu(c)[36:38] == [a_map(0), plain("kMap", 3)], server_menu(c)[36:38]
    assert (c.maps[0]["scale"], c.maps[0]["locked"]) == (0, False), c.maps
    menu_click(c, 36, 0, PICKUP)
    menu_click(c, 40, 0, PICKUP)
    settle(c)
    pos, state = open_station(c, "kCartographyTable")
    w = c.window
    assert (w["type"], w["title"]) == ("kCartographyTable", {"translate": "container.cartography_table"}) and len(w["slots"]) == 39
    assert w["data"] == {}

    menu_click(c, inv(w, 38), 0, QUICK_MOVE)       # paper: the lower slot's
    menu_click(c, inv(w, 39), 0, QUICK_MOVE)       # a pane: the lower slot is taken
    menu_click(c, inv(w, 40), 0, QUICK_MOVE)       # the map: the upper slot's
    settle(c)
    assert w["slots"][:2] == [a_map(0), plain("kPaper", 2)], w["slots"][:3]
    assert w["slots"][2] == a_map(0, kMapPostProcessing=1), w["slots"][2]              # MapPostProcessing.SCALE
    sounds = len(c.sounds)
    menu_click(c, 2, 0, PICKUP)
    settle(c)
    assert c.cursor == a_map(1) and w["slots"][:3] == [None, plain("kPaper"), None], (c.cursor, w["slots"][:3])
    assert [s[0] for s in c.sounds[sounds:]] == [mc.SOUND["kUiCartographyTableTakeResult"]]
    # The larger map goes in: larger again with the paper, locked with the pane.
    menu_click(c, 0, 0, PICKUP)
    settle(c)
    assert w["slots"][2] == a_map(1, kMapPostProcessing=1)
    menu_click(c, 1, 0, QUICK_MOVE)
    settle(c)
    assert w["slots"][1] is None and w["slots"][2] is None
    menu_click(c, inv(w, 39), 0, QUICK_MOVE)
    settle(c)
    assert w["slots"][:3] == [a_map(1), plain("kGlassPane"), a_map(1, kMapPostProcessing=0)], w["slots"][:3]   # LOCK
    menu_click(c, 2, 0, QUICK_MOVE)
    settle(c)
    assert w["slots"][:3] == [None, None, None] and a_map(2) in w["slots"], w["slots"]
    # Carried, a map is told to who carries it: the second is a size larger, the third is that one locked.
    assert (c.maps[2]["scale"], c.maps[2]["locked"]) == (1, True), {k: (m["scale"], m["locked"]) for k, m in c.maps.items()}
    # A locked map is not made larger; an empty map makes two of it.
    locked = w["slots"].index(a_map(2))
    menu_click(c, locked, 0, QUICK_MOVE)
    menu_click(c, w["slots"].index(plain("kPaper")), 0, QUICK_MOVE)
    settle(c)
    assert w["slots"][:3] == [a_map(2), plain("kPaper"), None], w["slots"][:3]
    menu_click(c, 1, 0, QUICK_MOVE)
    menu_click(c, inv(w, 37), 0, QUICK_MOVE)
    settle(c)
    assert w["slots"][:3] == [a_map(2), plain("kMap", 3), a_map(2, 2)], w["slots"][:3]
    menu_click(c, 2, 0, PICKUP)
    settle(c)
    assert c.cursor == a_map(2, 2) and w["slots"][:3] == [None, plain("kMap", 2), None], (c.cursor, w["slots"][:3])
    close_window(c)
    settle(c)
    assert a_map(2, 2) in server_menu(c) and plain("kMap", 2) in server_menu(c)


# ----------------------------------------------------------------------------- mobs that think

def _mob(a: Client, kind: str, line: str):
    """Summons a mob and hands back the entity the client was shown for it."""
    before = set(of_type(a, kind))
    assert run_command(a, line)["said"][0]["translate"] == "commands.summon.success", line
    (eid,) = set(of_type(a, kind)) - before
    return a.entities[eid]


def _flat_distance(e, x: float, z: float) -> float:
    return math.hypot(e.pos[0] - x, e.pos[2] - z)


@test()
def a_cow_comes_to_wheat(srv: Server):
    """A cow follows a player who holds wheat (TemptGoal): it finds its way there (GroundPathNavigation), walks it
    (MoveControl) and stands two and a half blocks off, looking at the player. An operator who asks is told what it
    thinks - which of its goals run (goal_selectors: every goal of its class, in the order registerGoals adds them),
    and the path it follows with the search that found it (entity_paths) - as a vanilla server tells it."""
    a = wet_start(srv)
    GOALS, PATHS = mc.DEBUG_SUBSCRIPTION["kGoalSelectors"], mc.DEBUG_SUBSCRIPTION["kEntityPaths"]
    a.send("debug_subscription_request", mc.debug_subscription_request("kEntityPaths", "kGoalSelectors"))
    settle(a)
    cow = _mob(a, "kCow", f'summon cow {SPAWN[0] + 7} {SPAWN[1]} {SPAWN[2]} {{Tags:["c"]}}')
    step_game(a, 3)
    names = ["FloatGoal", "PanicGoal", "BreedGoal", "TemptGoal", "FollowParentGoal", "WaterAvoidingRandomStrollGoal",
             "LookAtPlayerGoal", "RandomLookAroundGoal"]
    told = a.debug_values[(cow.id, GOALS)]
    assert [(priority, name) for priority, _, name in told] == list(enumerate(names)), told
    assert not any(runs for _, runs, name in told if name in ("TemptGoal", "BreedGoal", "FollowParentGoal", "FloatGoal", "PanicGoal"))
    assert a.debug_values.get((cow.id, PATHS)) is None      # (no path, and none told)

    # Wheat in a hand: within its tempt range (ten blocks) it comes.
    give(a, 36, I["kWheat"])
    hold(a, 0)
    settle(a)
    mark = len(a.entity_log)
    step_game(a, 8)
    running = [name for _, runs, name in a.debug_values[(cow.id, GOALS)] if runs]
    assert "TemptGoal" in running and "WaterAvoidingRandomStrollGoal" not in running, running
    path = a.debug_values[(cow.id, PATHS)]
    # The path: from the block it stands in to the player's, reached with a block to spare (reach 1), every node
    # WALKABLE on the grass - and what the search looked at beside it.
    assert path is not None and path["reached"] and path["target"] == (math.floor(SPAWN[0]), -60, math.floor(SPAWN[2])), path
    assert path["nodes"][0]["pos"] == (math.floor(SPAWN[0]) + 7, -60, math.floor(SPAWN[2])) and len(path["nodes"]) == 7, path["nodes"]
    assert all(n["type"] == mc.PATH_TYPE["kWalkable"] for n in path["nodes"]) and path["closed"] and len(path["targets"]) == 1
    assert path["nodes"][-1]["pos"] == (math.floor(SPAWN[0]) + 1, -60, math.floor(SPAWN[2]))
    step_game(a, 100)
    # It stands two and a half blocks off (TemptGoal stops its navigation there, and what speed it had carries it a
    # little further), is turned to the player - west - and its path is told to be gone.
    far = _flat_distance(cow, SPAWN[0], SPAWN[2])
    assert 1.6 < far < 2.5 and abs(cow.pos[2] - SPAWN[2]) < 0.2, cow.pos
    assert abs((cow.yaw - 90.0 + 180.0) % 360.0 - 180.0) < 15.0, cow.yaw
    assert a.debug_values[(cow.id, PATHS)] is None
    assert any(name == "rotate_head" and eid == cow.id for name, eid, _ in a.entity_log[mark:])
    was = cow.pos
    step_game(a, 40)
    assert cow.pos == was

    # The wheat put away: it follows no more (and may not be tempted again for a hundred ticks: calmDown).
    hold(a, 1)
    settle(a)
    step_game(a, 4)
    assert "TemptGoal" not in [name for _, runs, name in a.debug_values[(cow.id, GOALS)] if runs]


@test()
def a_mob_that_does_not_think(srv: Server):
    """NoAI: a mob whose tag says so is not asked what it wants, and is not moved at all - it does not fall, and a
    hit throws it nowhere (LivingEntity.aiStep travels only what "isEffectiveAi"). It is hurt all the same. A pig
    without the tag falls beside it."""
    a = wet_start(srv)
    still = _mob(a, "kPig", f"summon pig {SPAWN[0] + 3} {SPAWN[1] + 3} {SPAWN[2]} {{NoAI:1b}}")
    falls = _mob(a, "kPig", f"summon pig {SPAWN[0] + 3} {SPAWN[1] + 3} {SPAWN[2] + 3} {{{NO_SPEED}}}")
    step_game(a, 30)
    assert still.pos == (SPAWN[0] + 3, SPAWN[1] + 3, SPAWN[2]), still.pos
    assert falls.pos == (SPAWN[0] + 3, SPAWN[1], SPAWN[2] + 3), falls.pos
    # One on the ground that is hit: hurt, and where it was.
    low = _mob(a, "kPig", f"summon pig {SPAWN[0] + 2} {SPAWN[1]} {SPAWN[2]} {{NoAI:1b}}")
    hits = len(a.damage_events)
    a.send_together(("attack", varint(low.id)), ("punch",))
    settle(a)
    step_game(a, 10)
    assert len(a.damage_events) == hits + 1 and a.damage_events[-1][0] == low.id, a.damage_events[hits:]
    assert low.pos == (SPAWN[0] + 2, SPAWN[1], SPAWN[2]), low.pos


@test()
def a_cow_keeps_itself_up(srv: Server):
    """FloatGoal: a mob in water deeper than it may stand in jumps - four ticks in five - and so comes up and
    stays up; one that is hit runs (PanicGoal), and is told to be running."""
    a = wet_start(srv)
    GOALS = mc.DEBUG_SUBSCRIPTION["kGoalSelectors"]
    a.send("debug_subscription_request", mc.debug_subscription_request("kGoalSelectors"))
    x, z = int(SPAWN[0]) + 6, int(SPAWN[2])
    run_command(a, f"fill {x - 1} -64 {z - 1} {x + 1} -61 {z + 1} stone")
    run_command(a, f"fill {x} -63 {z} {x} -61 {z} water")
    cow = _mob(a, "kCow", f"summon cow {x + 0.5} -63 {z + 0.5} {{{NO_SPEED}}}")
    step_game(a, 80)
    # (The water's surface is eight ninths up the top block, at -60.11. A cow jumps while the water stands deeper over
    # its feet than its threshold - 0.4 - and sinks while it does not: it floats about there.)
    assert -60.9 < cow.pos[1] < -60.15, cow.pos
    # (It runs while the water is deep enough over the cow's feet, and so on and off.)
    assert any(eid == cow.id and any(runs and name == "FloatGoal" for _, runs, name in value) for eid, _, value in a.debug_log)

    # A cow on the grass that is hit: it panics, and runs from where it stood.
    hit = _mob(a, "kCow", f"summon cow {SPAWN[0] + 2} {SPAWN[1]} {SPAWN[2] + 3}")
    step_game(a, 2)
    a.send_together(("attack", varint(hit.id)), ("punch",))
    settle(a)
    step_game(a, 36)
    # (It asks for a place to run to with every look for the forty ticks the hit is remembered, and most places
    # that are drawn will not do: when it starts is drawn too.)
    assert any(eid == hit.id and any(runs and name == "PanicGoal" for _, runs, name in value) for eid, _, value in a.debug_log)
    # (Where to is drawn - a place within five blocks: it is not where it stood.)
    assert math.hypot(hit.pos[0] - (SPAWN[0] + 2), hit.pos[2] - (SPAWN[2] + 3)) > 0.5, hit.pos


@test()
def a_herd_strolls(srv: Server):
    """Cows with nothing to do: now and then one walks somewhere (WaterAvoidingRandomStrollGoal: one look in sixty
    while a player is near), looks at a player or about (LookAtPlayerGoal, RandomLookAroundGoal), says something
    (Mob.playAmbientSound) - and none leaves the ground or the world. Sixty of them for four hundred ticks: how
    often is drawn, so what is asked is that each of these happens, and to more than one."""
    a = wet_start(srv)
    GOALS = mc.DEBUG_SUBSCRIPTION["kGoalSelectors"]
    a.send("debug_subscription_request", mc.debug_subscription_request("kGoalSelectors"))
    for i in range(60):
        run_command(a, f"summon cow {SPAWN[0] + 4 + i % 10 * 2} {SPAWN[1]} {SPAWN[2] - 9 + i // 10 * 3}", ticks=1)
    settle(a)
    cows = of_type(a, "kCow")
    assert len(cows) == 60
    start = {eid: e.pos for eid, e in cows.items()}
    ran: dict = {}
    for _ in range(20):
        step_game(a, 20)
        for (eid, sub), value in a.debug_values.items():
            if sub == GOALS and value:
                for _, runs, name in value:
                    if runs:
                        ran.setdefault(name, set()).add(eid)
    assert len(ran.get("WaterAvoidingRandomStrollGoal", ())) > 5, {k: len(v) for k, v in ran.items()}
    assert len(ran.get("LookAtPlayerGoal", ())) > 1 and len(ran.get("RandomLookAroundGoal", ())) > 1, {k: len(v) for k, v in ran.items()}
    assert not set(ran) - {"WaterAvoidingRandomStrollGoal", "LookAtPlayerGoal", "RandomLookAroundGoal"}, set(ran)
    moved = [eid for eid, e in cows.items() if math.hypot(e.pos[0] - start[eid][0], e.pos[2] - start[eid][2]) > 1.0]
    # (One that walked out of the view is where it was last shown: on the ground like the rest.)
    assert len(moved) > 5 and all(e.pos[1] == SPAWN[1] for e in cows.values()), (len(moved), [e.pos for e in cows.values()][:5])
    assert len(a.ambient_sounds) > 5 and {s[0] for s in a.ambient_sounds} == {mc.SOUND["kEntityCowAmbient"]}, (len(a.ambient_sounds), a.ambient_sounds[:3])


def _use_on(c: Client, e, item: int | None, hand: int = 0) -> None:
    """The right button on an entity, with an item in the hand."""
    if item is not None:
        give(c, 36, item)
        hold(c, 0)
    c.send("interact", mc.interact(e.id, hand))
    settle(c)


def _entity_tag(a: Client, selector: str, path: str) -> str:
    """`/data get entity`: what an operator is told of a tag of the entity."""
    got = run_command(a, f"data get entity {selector} {path}")["said"]
    assert len(got) == 1 and got[0].get("translate") == "commands.data.entity.query", got
    return shown(got[0]["with"][-1])


@test()
def animals_fall_in_love(srv: Server):
    """Two cows that are fed wheat fall in love (Animal.mobInteract: hearts, six hundred ticks), go to each other
    (BreedGoal) and have a calf where one of them stands - a baby of its kind, small, with a little experience -
    and are not to be bred again for five minutes. The calf follows a grown one (FollowParentGoal), is a tenth
    nearer to grown for every wheat it is fed, and sparkles for it. What was fed is used up - of who is not
    creative."""
    a = wet_start(srv)
    b = srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    settle(a, b)
    GOALS = mc.DEBUG_SUBSCRIPTION["kGoalSelectors"]
    a.send("debug_subscription_request", mc.debug_subscription_request("kGoalSelectors"))
    x, y, z = SPAWN[0] + 3, SPAWN[1], SPAWN[2]
    one = _mob(a, "kCow", f'summon cow {x} {y} {z - 2} {{Tags:["one"]}}')
    two = _mob(a, "kCow", f'summon cow {x} {y} {z + 3} {{Tags:["two"]}}')
    # A survivor's wheat: one less for each cow, and hearts over both - shown to Bob, who only looks.
    change_mode(a, "gamemode survival")
    b.expect("player_info_update")
    run_command(a, "give @s wheat 5")
    hold(a, 0)
    mark = len(b.entity_log)
    _use_on(a, one, None)
    _use_on(a, two, None)
    settle(a, b)
    hearts = [eid for name, eid, what in b.entity_log[mark:] if name == "entity_event" and what == 18]
    assert sorted(hearts) == sorted([one.id, two.id]), b.entity_log[mark:]
    assert server_menu(a)[36] == (I["kWheat"], 3, {}), server_menu(a)[36]
    assert _entity_tag(a, "@e[tag=one,limit=1]", "InLove") == "600"
    # An arm swung for it: Alice's own client is shown too (SUCCESS_SERVER).
    assert sum(1 for name, eid, _ in b.entity_log[mark:] if name == "swing_animation" and eid == a.entity_id) >= 1
    # One that is in love is not fed again.
    _use_on(a, one, None)
    assert server_menu(a)[36] == (I["kWheat"], 3, {})
    # They go to each other, and there is a calf: small, where a parent stands, with an orb beside it.
    born, ran = None, set()
    for _ in range(40):
        step_game(a, 5)
        ran |= {name for (eid, sub), value in a.debug_values.items() if sub == GOALS and value for _, runs, name in value if runs}
        calves = [e for e in of_type(a, "kCow").values() if e.id not in (one.id, two.id)]
        if calves:
            born = calves[0]
            break
    assert born is not None, "no calf in two hundred ticks"
    assert born.data[mc.AGEABLE_DATA["kBaby"]] == (mc.SERIALIZER["kBoolean"], True), born.data
    assert min(math.dist(born.spawned[0], one.pos), math.dist(born.spawned[0], two.pos)) < 1.5, (born.spawned, one.pos, two.pos)
    orbs = of_type(a, "kExperienceOrb")
    assert len(orbs) == 1 and 1 <= next(iter(orbs.values())).data[mc.ORB_DATA["kValue"]][1] <= 7, orbs
    assert _entity_tag(a, "@e[tag=one,limit=1]", "InLove") == "0"
    assert 5800 < int(_entity_tag(a, "@e[tag=one,limit=1]", "Age")) <= 6000
    assert -24000 <= int(_entity_tag(a, "@e[type=cow,tag=!one,tag=!two,limit=1]", "Age")) < -23800
    # A parent is not fed into love again (its age is not nought): nothing is used up.
    _use_on(a, one, None)
    assert server_menu(a)[36] == (I["kWheat"], 3, {}) and _entity_tag(a, "@e[tag=one,limit=1]", "InLove") == "0"
    # The calf, fed: a tenth of what it lacks (two minutes of its twenty), counted as forced - and it sparkles.
    age = int(_entity_tag(a, "@e[type=cow,tag=!one,tag=!two,limit=1]", "Age"))
    del a.particles[:]
    _use_on(a, born, None)
    assert server_menu(a)[36] == (I["kWheat"], 2, {})
    fed = int(_entity_tag(a, "@e[type=cow,tag=!one,tag=!two,limit=1]", "Age"))
    assert fed == age + (-age // 20 // 10) * 20, (age, fed)
    assert _entity_tag(a, "@e[type=cow,tag=!one,tag=!two,limit=1]", "ForcedAge") == str(fed - age)
    step_game(a, 45)
    assert sum(1 for p in a.particles if p[0] == mc.PARTICLE["kHappyVillager"]) == 10, a.particles
    assert "BreedGoal" in ran, ran


@test()
def a_calf_follows(srv: Server):
    """A young one keeps near a grown one of its kind (FollowParentGoal: it goes to the nearest that is three blocks
    off or more), and what is young is small: a body its class says the size of, told to who sees it."""
    a = wet_start(srv)
    GOALS = mc.DEBUG_SUBSCRIPTION["kGoalSelectors"]
    a.send("debug_subscription_request", mc.debug_subscription_request("kGoalSelectors"))
    x, y, z = SPAWN[0] + 4, SPAWN[1], SPAWN[2]
    cow = _mob(a, "kCow", f"summon cow {x} {y} {z - 3} {{{NO_SPEED}}}")
    calf = _mob(a, "kCow", f'summon cow {x} {y} {z + 3} {{Age:-24000,Tags:["calf"]}}')
    assert calf.data[mc.AGEABLE_DATA["kBaby"]] == (mc.SERIALIZER["kBoolean"], True)
    began = False
    for _ in range(30):
        step_game(a, 5)
        began |= any(runs and name == "FollowParentGoal" for _, runs, name in a.debug_values.get((calf.id, GOALS)) or [])
        if began and _flat_distance(calf, cow.pos[0], cow.pos[2]) < 3.5:
            break
    assert began and _flat_distance(calf, cow.pos[0], cow.pos[2]) < 3.5, (began, calf.pos, cow.pos)
    # A grown one follows nobody.
    assert not any(runs and name == "FollowParentGoal" for _, runs, name in a.debug_values.get((cow.id, GOALS)) or [])
    # A golden dandelion keeps it young - told, shown for forty ticks, and the mob is kept - and lets it grow again.
    del a.particles[:]
    _use_on(a, calf, I["kGoldenDandelion"])
    assert calf.data[mc.AGEABLE_DATA["kAgeLocked"]] == (mc.SERIALIZER["kBoolean"], True), calf.data
    assert _entity_tag(a, "@e[tag=calf,limit=1]", "AgeLocked") == "1b" and _entity_tag(a, "@e[tag=calf,limit=1]", "PersistenceRequired") == "1b"
    step_game(a, 45)
    assert sum(1 for p in a.particles if p[0] == mc.PARTICLE["kPauseMobGrowth"]) == 20, a.particles
    assert _entity_tag(a, "@e[tag=calf,limit=1]", "Age") == "-24000"       # (kept: it does not count)
    _use_on(a, calf, I["kGoldenDandelion"])
    assert calf.data[mc.AGEABLE_DATA["kAgeLocked"]] == (mc.SERIALIZER["kBoolean"], False)
    step_game(a, 10)
    assert int(_entity_tag(a, "@e[tag=calf,limit=1]", "Age")) > -24000
    # The egg of its kind, used on a cow: a calf where it stands.
    give(a, 36, I["kCowSpawnEgg"])
    hold(a, 0)
    before = set(of_type(a, "kCow"))
    a.send("interact", mc.interact(cow.id))
    settle(a)
    (young,) = set(of_type(a, "kCow")) - before
    # (Where the cow stands - which the calf that came to it may have pushed, and a client knows to a 4096th.)
    assert math.dist(a.entities[young].spawned[0], cow.pos) < 0.01 and a.entities[young].data[mc.AGEABLE_DATA["kBaby"]][1] is True


@test()
def a_sheep_is_shorn_and_dyed(srv: Server):
    """A sheep's wool (Sheep.DATA_WOOL_ID): shears take one to three of its colour and leave it shorn - and wear a
    survivor's shears; a dye gives it another colour, unless it is shorn; and what dies leaves wool of the colour
    it had. Two sheep that are bred have a lamb of the colour their two dyes make."""
    a = wet_start(srv)
    b = srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    settle(a, b)
    WOOL = mc.SHEEP_DATA["kWool"]
    x, y, z = SPAWN[0] + 3, SPAWN[1], SPAWN[2]
    sheep = _mob(a, "kSheep", f'summon sheep {x} {y} {z} {{{NO_SPEED},Color:4b,Tags:["s"]}}')
    assert sheep.data[WOOL] == (mc.SERIALIZER["kByte"], 4), sheep.data
    change_mode(a, "gamemode survival")
    b.expect("player_info_update")
    run_command(a, "give @s shears")
    hold(a, 0)
    mark = len(b.entity_sounds)
    _use_on(a, sheep, None)
    step_game(a, 2)
    settle(a, b)
    wool = [e for e in of_type(a, "kItem").values()]
    assert 1 <= len(wool) <= 3 and all(e.data[mc.ITEM_DATA["kItem"]][1][:2] == (I["kYellowWool"], 1) for e in wool), [e.data for e in wool]
    assert sheep.data[WOOL] == (mc.SERIALIZER["kByte"], 4 | 16) and _entity_tag(a, "@e[tag=s,limit=1]", "Sheared") == "1b"
    assert any(s[0] == mc.SOUND["kEntitySheepShear"] and s[2] == sheep.id for s in b.entity_sounds[mark:]), b.entity_sounds[mark:]
    assert server_menu(a)[36][2].get("kDamage") == 1, server_menu(a)[36]
    # Shorn, it gives nothing more, and takes no dye.
    _use_on(a, sheep, None)
    step_game(a, 2)
    assert set(of_type(a, "kItem")) <= {e.id for e in wool} and server_menu(a)[36][2].get("kDamage") == 1    # (no new wool)
    change_mode(a, "gamemode creative")
    b.expect("player_info_update")
    _use_on(a, sheep, I["kRedDye"])
    assert sheep.data[WOOL][1] == 4 | 16
    # One with its wool takes the dye's colour - once: the same colour again is nothing.
    other = _mob(a, "kSheep", f'summon sheep {x} {y} {z + 3} {{{NO_SPEED},Tags:["t"]}}')
    assert WOOL not in other.data       # (white, and not shorn: what a sheep is made as)
    mark = len(b.entity_sounds)
    _use_on(a, other, I["kRedDye"])
    settle(a, b)
    assert other.data[WOOL] == (mc.SERIALIZER["kByte"], 14) and _entity_tag(a, "@e[tag=t,limit=1]", "Color") == "14b"
    assert [s[0] for s in b.entity_sounds[mark:]] == [mc.SOUND["kItemDyeUse"]], b.entity_sounds[mark:]
    _use_on(a, other, I["kRedDye"])
    settle(a, b)
    assert len(b.entity_sounds) == mark + 1
    # A red sheep and a yellow one: an orange lamb.
    run_command(a, "kill @e[type=item]")
    red = other
    yellow = _mob(a, "kSheep", f'summon sheep {x + 3} {y} {z + 3} {{Color:4b,Tags:["u"]}}')
    _use_on(a, red, I["kWheat"])
    _use_on(a, yellow, I["kWheat"])
    give(a, 36, 0, 0)
    lamb = None
    for _ in range(40):
        step_game(a, 5)
        lambs = [e for e in of_type(a, "kSheep").values() if e.id not in (sheep.id, red.id, yellow.id)]
        if lambs:
            lamb = lambs[0]
            break
    assert lamb is not None and lamb.data[WOOL] == (mc.SERIALIZER["kByte"], 1), lamb and lamb.data


@test()
def a_chicken_lays_and_flutters(srv: Server):
    """A chicken falls slowly (Chicken.aiStep: what is left of the speed it falls with is cut every tick) and lays
    an egg when its time has come (the table of what a chicken lays: an egg of its variant's colour), which is
    heard; a chick lays none."""
    a = wet_start(srv)
    x, y, z = SPAWN[0] + 3, SPAWN[1], SPAWN[2]
    hen = _mob(a, "kChicken", f"summon chicken {x} {y + 8} {z} {{{NO_SPEED}}}")
    cow = _mob(a, "kCow", f"summon cow {x} {y + 8} {z + 3} {{{NO_SPEED}}}")
    step_game(a, 20)
    # After twenty ticks a cow has fallen its eight blocks; the chicken, not three.
    assert cow.pos[1] == y and y + 5.0 < hen.pos[1] < y + 8.0, (cow.pos, hen.pos)
    step_game(a, 80)
    assert hen.pos[1] == y
    run_command(a, "kill @e[type=!player]")
    step_game(a, 25)                            # (what they leave as they die is gone too)
    run_command(a, "kill @e[type=!player]")
    step_game(a, 2)
    layer = _mob(a, "kChicken", f'summon chicken {x} {y} {z} {{{NO_SPEED},EggLayTime:5,variant:"minecraft:warm",Tags:["h"]}}')
    assert layer.data[mc.AGEABLE_DATA["kVariant"]][0] == mc.SERIALIZER["kChickenVariant"], layer.data
    chick = _mob(a, "kChicken", f'summon chicken {x} {y} {z + 3} {{{NO_SPEED},EggLayTime:5,Age:-24000,Tags:["c"]}}')
    mark = len(a.sounds)
    step_game(a, 4)
    assert not of_type(a, "kItem")
    step_game(a, 2)
    (egg,) = of_type(a, "kItem").values()
    assert egg.data[mc.ITEM_DATA["kItem"]][1][:2] == (I["kBrownEgg"], 1), egg.data     # (a warm chicken's)
    assert math.dist(egg.spawned[0], layer.pos) < 0.5
    assert any(s[0] == mc.SOUND["kEntityChickenEgg"] for s in a.sounds[mark:]), a.sounds[mark:]
    assert 6000 <= int(_entity_tag(a, "@e[tag=h,limit=1]", "EggLayTime")) < 12000
    step_game(a, 20)
    assert len(of_type(a, "kItem")) == 1 and _entity_tag(a, "@e[tag=c,limit=1]", "EggLayTime") == "5"


@test()
def a_cow_is_milked(srv: Server):
    """A bucket on a cow is a bucket of milk (AbstractCow.mobInteract), a bowl on a mooshroom a mushroom stew; shears
    make a cow of a mooshroom (Mob.convertTo) and leave five of its mushrooms; neither works on a young one. A
    name tag names what it is used on."""
    a = wet_start(srv)
    b = srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    settle(a, b)
    x, y, z = SPAWN[0] + 3, SPAWN[1], SPAWN[2]
    cow = _mob(a, "kCow", f"summon cow {x} {y} {z} {{{NO_SPEED}}}")
    calf = _mob(a, "kCow", f"summon cow {x} {y} {z + 3} {{{NO_SPEED},Age:-24000}}")
    change_mode(a, "gamemode survival")
    b.expect("player_info_update")
    run_command(a, "give @s bucket 2")
    hold(a, 0)
    mark = len(b.sounds)
    _use_on(a, cow, None)
    settle(a, b)
    menu = server_menu(a)
    assert menu[36] == (I["kBucket"], 1, {}) and (I["kMilkBucket"], 1, {}) in menu, menu[36:]
    assert any(s[0] == mc.SOUND["kEntityCowMilk"] for s in b.sounds[mark:]), b.sounds[mark:]     # (heard by the others)
    _use_on(a, calf, None)
    assert server_menu(a)[36] == (I["kBucket"], 1, {})
    # A mooshroom.
    change_mode(a, "gamemode creative")
    b.expect("player_info_update")
    run_command(a, "clear @s")
    moo = _mob(a, "kMooshroom", f'summon mooshroom {x + 3} {y} {z} {{{NO_SPEED},CustomName:"Moo",Tags:["m"]}}')
    change_mode(a, "gamemode survival")
    b.expect("player_info_update")
    run_command(a, "give @s bowl")
    hold(a, 0)
    _use_on(a, moo, None)
    assert server_menu(a)[36] == (I["kMushroomStew"], 1, {}), server_menu(a)[36]
    change_mode(a, "gamemode creative")
    b.expect("player_info_update")
    mark = len(b.entity_sounds)
    del a.particles[:]
    _use_on(a, moo, I["kShears"])
    step_game(a, 2)
    settle(a, b)
    assert not of_type(a, "kMooshroom")
    made = [e for e in of_type(a, "kCow").values() if e.id not in (cow.id, calf.id)]
    assert len(made) == 1 and made[0].spawned[0] == (x + 3, y, z), [e.spawned for e in made]
    assert _entity_tag(a, "@e[tag=m,limit=1]", "CustomName") == '"Moo"'        # (what it was called, and its tags, go over)
    mushrooms = [e.data[mc.ITEM_DATA["kItem"]][1][:2] for e in of_type(a, "kItem").values()]
    assert mushrooms == [(I["kRedMushroom"], 1)] * 5, mushrooms
    assert any(p[0] == mc.PARTICLE["kExplosion"] for p in a.particles)
    assert any(s[0] == mc.SOUND["kEntityMooshroomShear"] for s in b.entity_sounds[mark:]), b.entity_sounds[mark:]
    # A name tag with a name: the cow has it, and is kept.
    a.send("set_creative_mode_slot", struct.pack(">h", 36) + mc.item_stack(I["kNameTag"], 1, {"kCustomName": mc.nbt("Elsie")}))
    hold(a, 0)
    a.send("interact", mc.interact(cow.id))
    settle(a)
    assert cow.data[mc.DATA["kCustomName"]][1] == "Elsie", cow.data
    assert _entity_tag(a, "@e[name=Elsie,limit=1]", "PersistenceRequired") == "1b"


@test()
def animals_are_kept():
    """What an animal is beside its goals is there when the server starts again: a sheep's colour and that it is
    shorn, a cow's variant and the sound it has, the love it is in and whose hand it was, a calf that is kept
    young, a chicken's egg and the tick it comes in."""
    world = tempfile.mkdtemp(prefix="world-animals-")
    srv = None
    try:
        srv = Server(EXE, world=world)
        a = srv.client()
        join(a, "Alice", view=3)
        a.send("player_loaded")
        settle(a)
        make_op(srv, a, "Alice")
        assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
        x, y, z = SPAWN[0] + 3, SPAWN[1], SPAWN[2]
        run_command(a, f'summon sheep {x} {y} {z} {{{NO_SPEED},Color:11b,Sheared:1b,Tags:["s"]}}')
        cow = _mob(a, "kCow", f'summon cow {x} {y} {z + 3} {{{NO_SPEED},variant:"minecraft:warm",sound_variant:"minecraft:moody",Tags:["c"]}}')
        run_command(a, f'summon chicken {x + 3} {y} {z} {{{NO_SPEED},EggLayTime:7000,Tags:["h"]}}')
        run_command(a, f'summon pig {x + 3} {y} {z + 3} {{{NO_SPEED},Age:-9000,AgeLocked:1b,Tags:["p"]}}')
        run_command(a, f'summon mooshroom {x + 6} {y} {z} {{{NO_SPEED},Type:"brown",Tags:["m"]}}')
        _use_on(a, cow, I["kWheat"])
        step_game(a, 10)
        assert _entity_tag(a, "@e[tag=c,limit=1]", "InLove") == "590"
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)

        srv = Server(EXE, world=world)
        c = srv.client()
        join(c, "Carol", view=3)
        c.send("player_loaded")
        settle(c)
        make_op(srv, c, "Carol")
        assert run_command(c, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
        (sheep,) = of_type(c, "kSheep").values()
        assert sheep.data[mc.SHEEP_DATA["kWool"]] == (mc.SERIALIZER["kByte"], 11 | 16), sheep.data
        (cow,) = of_type(c, "kCow").values()
        assert cow.data[mc.COW_DATA["kVariant"]][0] == mc.SERIALIZER["kCowVariant"] and cow.data[mc.COW_DATA["kSoundVariant"]][0] == \
            mc.SERIALIZER["kCowSoundVariant"], cow.data
        assert _entity_tag(c, "@e[tag=c,limit=1]", "variant") == '"minecraft:warm"'
        assert _entity_tag(c, "@e[tag=c,limit=1]", "sound_variant") == '"minecraft:moody"'
        love = int(_entity_tag(c, "@e[tag=c,limit=1]", "InLove"))
        assert 400 < love <= 590, love       # (the game ran on a little as the one left and the other came)
        assert _entity_tag(c, "@e[tag=c,limit=1]", "LoveCause").startswith("[I;")
        assert 6800 < int(_entity_tag(c, "@e[tag=h,limit=1]", "EggLayTime")) <= 7000
        assert _entity_tag(c, "@e[tag=p,limit=1]", "Age") == "-9000" and _entity_tag(c, "@e[tag=p,limit=1]", "AgeLocked") == "1b"
        assert _entity_tag(c, "@e[tag=m,limit=1]", "Type") == '"brown"'
        (moo,) = of_type(c, "kMooshroom").values()
        assert moo.data[mc.MOOSHROOM_DATA["kType"]] == (mc.SERIALIZER["kInt"], 1), moo.data
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


def _hurt_by(name: str) -> str:
    """The keys of a tag that make a mob one this player has just hurt (LivingEntity's `last_hurt_by_mob`): its
    HurtByTargetGoal takes the player for its target with its first look, and draws nothing for it. `OnGround`: a mob
    in the air - a summoned one's first tick - is asked for no path."""
    ints = struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(name)))
    return "OnGround:1b,last_hurt_by_mob:[I;%d,%d,%d,%d],ticks_since_last_hurt_by_mob:1" % ints


def _running(a: Client, e) -> list:
    return [name for _, runs, name in a.debug_values.get((e.id, mc.DEBUG_SUBSCRIPTION["kGoalSelectors"])) or [] if runs]


def monster_start(srv: Server, night: bool = True) -> Client:
    """An operator who is told what mobs think, in a game that stands still - by night, where the sun burns nothing -
    and is twenty ticks old (a MeleeAttackGoal looks for the first time then)."""
    a = wet_start(srv)
    run_command(a, "difficulty normal")
    run_command(a, "time set 18000" if night else "time set 6000")
    a.send("debug_subscription_request", mc.debug_subscription_request("kEntityPaths", "kGoalSelectors"))
    settle(a)
    step_game(a, 24)
    return a


@test()
def a_zombie_comes_and_hits(srv: Server):
    """A zombie is after who hurt it (HurtByTargetGoal) and, by itself, after a player it sees
    (NearestAttackableTargetGoal): it goes to it (ZombieAttackGoal: a MeleeAttackGoal), raises its arms and hits when
    it is within reach - three points on normal - and lets be one who has become somebody it may not attack. A baby is
    smaller and half as fast again. An operator is told its goals as its two methods add them."""
    a = monster_start(srv)
    x, y, z = SPAWN
    quiet = _mob(a, "kZombie", f"summon zombie {x + 6} {y} {z + 5} {{{NO_SPEED}}}")
    step_game(a, 3)
    told = a.debug_values[(quiet.id, mc.DEBUG_SUBSCRIPTION["kGoalSelectors"])]
    assert [(priority, name) for priority, _, name in told] == [
        (4, "ZombieAttackTurtleEggGoal"), (8, "LookAtPlayerGoal"), (8, "RandomLookAroundGoal"), (2, "SpearUseGoal"),
        (3, "ZombieAttackGoal"), (6, "MoveThroughVillageGoal"), (7, "WaterAvoidingRandomStrollGoal")], told
    # Alice has everything: it is after nobody, however long it looks.
    step_game(a, 60)
    assert "ZombieAttackGoal" not in _running(a, quiet)
    run_command(a, "kill @e[type=zombie]")
    step_game(a, 22)

    # A survivor, and a zombie six blocks off that she has hurt: it comes at once, and hits.
    change_mode(a, "gamemode survival")
    zombie = _mob(a, "kZombie", f"summon zombie {x + 6} {y} {z} {{{_hurt_by('Alice')}}}")
    step_game(a, 2)
    assert "ZombieAttackGoal" in _running(a, zombie), _running(a, zombie)
    path = a.debug_values[(zombie.id, mc.DEBUG_SUBSCRIPTION["kEntityPaths"])]
    assert path["reached"] and path["target"] == (math.floor(x), -60, math.floor(z)) and len(path["nodes"]) == 7, path
    had = a.health
    arms = False
    for tick in range(60):
        step_game(a, 1)
        arms = arms or bool(zombie.data.get(mc.MOB_DATA["kMobFlags"], (0, 0))[1] & 4)
        if a.health < had:
            break
    # ...from as far as its reach is (Mob.isWithinMeleeAttackRange: 0.83 beyond its box), by three points.
    assert a.health == had - 3.0, (a.health, had)
    assert 1.0 < _flat_distance(zombie, x, z) < 1.45 and arms, (zombie.pos, zombie.data)
    assert any(name == "swing_animation" and eid == zombie.id for name, eid, _ in a.entity_log), "its arm did not swing"
    # She has everything again: it lets her be, and its arms come down.
    change_mode(a, "gamemode creative")
    step_game(a, 6)
    assert "ZombieAttackGoal" not in _running(a, zombie)
    assert not zombie.data[mc.MOB_DATA["kMobFlags"]][1] & 4
    run_command(a, "kill @e[type=zombie]")
    step_game(a, 22)

    # It finds a survivor it sees by itself (one look in five) - and none behind a wall.
    change_mode(a, "gamemode survival")
    finds = _mob(a, "kZombie", f"summon zombie {x + 6} {y} {z} {{{NO_SPEED}}}")
    step_game(a, 100)
    assert "ZombieAttackGoal" in _running(a, finds)
    change_mode(a, "gamemode creative")
    run_command(a, "kill @e[type=zombie]")
    step_game(a, 22)
    run_command(a, f"fill {math.floor(x) + 3} -60 {math.floor(z) - 4} {math.floor(x) + 3} -57 {math.floor(z) + 4} stone")
    change_mode(a, "gamemode survival")
    blind = _mob(a, "kZombie", f"summon zombie {x + 6} {y} {z} {{{NO_SPEED}}}")
    step_game(a, 100)
    assert "ZombieAttackGoal" not in _running(a, blind)
    change_mode(a, "gamemode creative")
    run_command(a, "kill @e[type=zombie]")
    step_game(a, 22)

    # A baby: shown as one, half as fast again (a modifier of its speed), and it is there much sooner.
    run_command(a, f"fill {math.floor(x) + 3} -60 {math.floor(z) - 4} {math.floor(x) + 3} -57 {math.floor(z) + 4} air")
    change_mode(a, "gamemode survival")
    baby = _mob(a, "kZombie", f"summon zombie {x + 6} {y} {z} {{IsBaby:1b,Tags:[\"b\"],{_hurt_by('Alice')}}}")
    assert baby.data[mc.ZOMBIE_DATA["kBaby"]] == (mc.SERIALIZER["kBoolean"], True), baby.data
    assert _entity_tag(a, "@e[tag=b,limit=1]", "IsBaby") == "1b"
    had = a.health
    for tick in range(1, 40):
        step_game(a, 1)
        if a.health < had:
            break
    assert a.health < had and tick < 25, (tick, a.health)


@test()
def the_sun_burns_what_is_undead(srv: Server):
    """By day, under the sky, a zombie is set alight (Mob.burnUndead: a draw a tick, in the light) - unless it wears
    something on its head, which wears for it; a skeleton burns too, a spider and a creeper do not. By night
    nothing does."""
    a = monster_start(srv, night=False)
    x, y, z = SPAWN
    burning = lambda e: bool(e.data.get(mc.DATA["kSharedFlags"], (0, 0))[1] & 1)
    bare = _mob(a, "kZombie", f"summon zombie {x + 4} {y} {z} {{{NO_SPEED}}}")
    hat = _mob(a, "kZombie", f"summon zombie {x + 4} {y} {z + 3} {{{NO_SPEED},Tags:[\"hat\"],equipment:{{head:{{id:\"minecraft:leather_helmet\"}}}}}}")
    bones = _mob(a, "kSkeleton", f"summon skeleton {x + 4} {y} {z - 3} {{{NO_SPEED}}}")
    spider = _mob(a, "kSpider", f"summon spider {x - 4} {y} {z} {{{NO_SPEED}}}")
    creeper = _mob(a, "kCreeper", f"summon creeper {x - 4} {y} {z + 3} {{{NO_SPEED}}}")
    lit = set()
    for _ in range(40):
        step_game(a, 10)
        lit |= {e.id for e in (bare, hat, bones, spider, creeper) if burning(e)}
        if {bare.id, bones.id} <= lit:
            break
    assert lit == {bare.id, bones.id}, lit
    step_game(a, 100)
    assert "damage" in _entity_tag(a, "@e[tag=hat,limit=1]", "equipment.head"), "the helmet did not wear"
    run_command(a, "kill @e[type=!player]")
    run_command(a, "time set 18000")
    step_game(a, 24)
    dark = _mob(a, "kZombie", f"summon zombie {x + 4} {y} {z} {{{NO_SPEED}}}")
    step_game(a, 200)
    assert not burning(dark)


@test()
def a_creeper_goes_off(srv: Server):
    """A creeper goes to its target, stands within three blocks of it and swells (SwellGoal) - heard, and shown - for
    thirty ticks, and is gone in a blast that breaks the ground and hurts who stands there; its fuse burns back when
    its target is more than seven blocks off. A flint and steel lights one for good, whoever holds it."""
    a = monster_start(srv)
    x, y, z = SPAWN
    S = mc.SOUND
    quiet = _mob(a, "kCreeper", f"summon creeper {x + 6} {y} {z + 5} {{{NO_SPEED}}}")
    step_game(a, 3)
    told = a.debug_values[(quiet.id, mc.DEBUG_SUBSCRIPTION["kGoalSelectors"])]
    assert [(priority, name) for priority, _, name in told] == [
        (1, "FloatGoal"), (2, "SwellGoal"), (3, "AvoidEntityGoal"), (3, "AvoidEntityGoal"), (4, "MeleeAttackGoal"),
        (5, "WaterAvoidingRandomStrollGoal"), (6, "LookAtPlayerGoal"), (6, "RandomLookAroundGoal")], told
    # A flint and steel on it: lit, and thirty ticks later it is gone - with a hole where it stood.
    _use_on(a, quiet, I["kFlintAndSteel"])
    assert quiet.data[mc.CREEPER_DATA["kIsIgnited"]] == (mc.SERIALIZER["kBoolean"], True), quiet.data
    assert S["kItemFlintandsteelUse"] not in [snd[0] for snd in a.sounds], "her own client makes that sound"
    mark = len(a.sounds)
    step_game(a, 29)
    # (With nobody it is after its SwellGoal says "not swelling" behind every tick's "swelling": a client is shown
    # that it is lit, and counts the fuse itself.)
    assert quiet.id in a.entities
    assert S["kEntityCreeperPrimed"] in [snd[0] for snd in a.sounds[mark:]]
    blasts = len(a.explosions)
    step_game(a, 2)
    assert quiet.id not in a.entities and len(a.explosions) == blasts + 1, a.explosions
    assert a.explosions[-1]["radius"] == 3.0 and a.explosions[-1]["blocks"] > 0, a.explosions[-1]

    # A survivor it is after: it comes, swells beside her, and she is hurt.
    change_mode(a, "gamemode survival")
    run_command(a, "effect give @s resistance 100 3 true")
    creeper = _mob(a, "kCreeper", f"summon creeper {x + 6} {y} {z} {{{_hurt_by('Alice')}}}")
    had = a.health
    swelled = False
    for tick in range(1, 120):
        step_game(a, 1)
        swelled = swelled or creeper.data.get(mc.CREEPER_DATA["kSwellDir"], (0, -1))[1] == 1
        if creeper.id not in a.entities:
            break
    assert swelled and creeper.id not in a.entities and 40 < tick < 80, tick
    assert had - 8.0 < a.health < had - 2.0, (a.health, had)        # (a fifth of what a blast at arm's length is)

    # One whose target goes away while it swells: its fuse burns back, and it is still there.
    run_command(a, "effect give @s instant_health 1 20 true")
    step_game(a, 2)
    stays = _mob(a, "kCreeper", f"summon creeper {x + 2} {y} {z + 6} {{{NO_SPEED},Tags:[\"s\"],{_hurt_by('Alice')}}}")
    a.send("move_player_pos", struct.pack(">dddB", x + 2, y, z + 4, 1))
    settle(a)
    step_game(a, 15)
    assert stays.data[mc.CREEPER_DATA["kSwellDir"]][1] == 1 and "SwellGoal" in _running(a, stays)
    a.send("move_player_pos", struct.pack(">dddB", x + 2, y, z - 4, 1))
    settle(a)
    step_game(a, 60)
    assert stays.id in a.entities and stays.data[mc.CREEPER_DATA["kSwellDir"]][1] == -1, stays.data


@test()
def a_spider_goes_up_a_wall(srv: Server):
    """A spider goes for its target the straight way (WallClimberNavigation), up what is in it (Spider.onClimbable:
    what it ran into) - shown at the wall, a twelfth of a block a tick - and over. By day it is after nobody it was
    not after already."""
    a = monster_start(srv, night=False)
    x, y, z = SPAWN
    change_mode(a, "gamemode survival")
    lazy = _mob(a, "kSpider", f"summon spider {x + 6} {y} {z} {{{NO_SPEED}}}")
    step_game(a, 3)
    told = a.debug_values[(lazy.id, mc.DEBUG_SUBSCRIPTION["kGoalSelectors"])]
    assert [(priority, name) for priority, _, name in told] == [
        (1, "FloatGoal"), (2, "AvoidEntityGoal"), (3, "LeapAtTargetGoal"), (4, "SpiderAttackGoal"),
        (5, "WaterAvoidingRandomStrollGoal"), (6, "LookAtPlayerGoal"), (6, "RandomLookAroundGoal")], told
    step_game(a, 100)
    assert "SpiderAttackGoal" not in _running(a, lazy)
    run_command(a, "kill @e[type=spider]")
    run_command(a, "time set 18000")
    step_game(a, 24)
    # A wall three blocks high between the two, right across: no way round - it goes up, and over.
    run_command(a, "effect give @s resistance 100 4 true")
    wall = math.floor(x) + 4
    run_command(a, f"fill {wall} -60 {math.floor(z) - 12} {wall} -58 {math.floor(z) + 12} stone")
    spider = _mob(a, "kSpider", f"summon spider {x + 9} {y} {z} {{{_hurt_by('Alice')}}}")
    climbed, top, over = False, y, False
    for _ in range(300):
        step_game(a, 1)
        climbed = climbed or spider.data.get(mc.SPIDER_DATA["kFlags"], (0, 0))[1] == 1
        top = max(top, spider.pos[1])
        if spider.pos[0] < wall - 0.5 and spider.pos[1] < y + 0.1:
            over = True
            break
    assert climbed and top >= y + 3.0 and over, (climbed, top, spider.pos)
    assert "SpiderAttackGoal" in _running(a, spider)


@test()
def a_skeleton_shoots(srv: Server):
    """A skeleton with a bow draws on its target for twenty ticks - shown - and shoots: an arrow that is nobody's to
    pick up, heard, and another every sixty ticks (RangedBowAttackGoal; on normal). One without a bow has its melee
    goal instead - an anonymous class's, told by no name - and takes the bow goal when it is given a bow."""
    a = monster_start(srv)
    x, y, z = SPAWN
    S = mc.SOUND
    bow = 'equipment:{mainhand:{id:"minecraft:bow"}}'
    common = [(2, "RestrictSunGoal"), (3, "FleeSunGoal"), (3, "AvoidEntityGoal"), (5, "WaterAvoidingRandomStrollGoal"),
              (6, "LookAtPlayerGoal"), (6, "RandomLookAroundGoal")]
    armed = _mob(a, "kSkeleton", f"summon skeleton {x + 6} {y} {z + 5} {{{NO_SPEED},{bow}}}")
    bare = _mob(a, "kSkeleton", f"summon skeleton {x + 6} {y} {z - 5} {{{NO_SPEED},Tags:[\"bare\"]}}")
    step_game(a, 3)
    goals = lambda e: [(priority, name) for priority, _, name in a.debug_values[(e.id, mc.DEBUG_SUBSCRIPTION["kGoalSelectors"])]]
    assert goals(armed) == common + [(4, "RangedBowAttackGoal")], goals(armed)
    assert goals(bare) == common + [(4, "")], goals(bare)
    run_command(a, "kill @e[type=skeleton]")
    step_game(a, 22)

    change_mode(a, "gamemode survival")
    run_command(a, "effect give @s resistance 100 4 true")
    skeleton = _mob(a, "kSkeleton", f"summon skeleton {x + 9} {y} {z} {{{bow},{_hurt_by('Alice')}}}")
    marks = len(a.sounds)
    drew, arrows, first, flying = False, 0, None, set()
    for tick in range(1, 150):
        step_game(a, 1)
        drew = drew or bool(skeleton.data.get(mc.DATA["kLivingEntityFlags"], (0, 0))[1] & 1)
        now = set(of_type(a, "kArrow"))
        arrows += len(now - flying)     # (an id comes again here: an arrow is one that was not there a tick ago)
        flying = now
        if arrows and first is None:
            first = tick
    # (It draws with its first tick and looses with its twenty-first; then forty ticks, and twenty more of drawing.)
    assert drew and first == 21 and arrows == 3, (drew, first, arrows)
    assert [snd[0] for snd in a.sounds[marks:]].count(S["kEntitySkeletonShoot"]) == 3
    assert "RangedBowAttackGoal" in _running(a, skeleton) and skeleton.data[mc.MOB_DATA["kMobFlags"]][1] & 4


@test()
def monsters_are_kept():
    """What a monster is beside its goals is there when the server starts again: a zombie that is a baby, a creeper's
    charge and fuse, the bow a skeleton holds - and with it its bow goal."""
    world = tempfile.mkdtemp(prefix="world-monsters-")
    srv = None
    try:
        srv = Server(EXE, world=world)
        a = srv.client()
        join(a, "Alice", view=3)
        a.send("player_loaded")
        settle(a)
        make_op(srv, a, "Alice")
        assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
        run_command(a, "time set 18000")
        x, y, z = SPAWN[0] + 3, SPAWN[1], SPAWN[2]
        run_command(a, f'summon zombie {x} {y} {z} {{{NO_SPEED},PersistenceRequired:1b,IsBaby:1b,CanBreakDoors:1b,Tags:["z"]}}')
        run_command(a, f'summon creeper {x} {y} {z + 3} {{{NO_SPEED},PersistenceRequired:1b,powered:1b,Fuse:20s,ExplosionRadius:5b,Tags:["c"]}}')
        run_command(a, f'summon skeleton {x + 3} {y} {z} {{{NO_SPEED},PersistenceRequired:1b,Tags:["s"],'
                       'equipment:{mainhand:{id:"minecraft:bow"}}}')
        # (...and a mob of which nothing is told but a fuse that is not thirty ticks: kept for that alone.)
        run_command(a, f'summon creeper {x + 3} {y} {z + 3} {{Fuse:44s}}')
        step_game(a, 5)
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)

        srv = Server(EXE, world=world)
        c = srv.client()
        join(c, "Carol", view=3)
        c.send("player_loaded")
        settle(c)
        make_op(srv, c, "Carol")
        assert run_command(c, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
        c.send("debug_subscription_request", mc.debug_subscription_request("kGoalSelectors"))
        settle(c)
        (zombie,) = of_type(c, "kZombie").values()
        assert zombie.data[mc.ZOMBIE_DATA["kBaby"]] == (mc.SERIALIZER["kBoolean"], True), zombie.data
        assert _entity_tag(c, "@e[tag=z,limit=1]", "IsBaby") == "1b" and _entity_tag(c, "@e[tag=z,limit=1]", "CanBreakDoors") == "1b"
        creepers = list(of_type(c, "kCreeper").values())
        assert len(creepers) == 2 and _entity_tag(c, "@e[type=creeper,tag=!c,limit=1]", "Fuse") == "44s"
        (creeper,) = [e for e in creepers if e.data]
        assert creeper.data[mc.CREEPER_DATA["kIsPowered"]] == (mc.SERIALIZER["kBoolean"], True), creeper.data
        assert _entity_tag(c, "@e[tag=c,limit=1]", "Fuse") == "20s" and _entity_tag(c, "@e[tag=c,limit=1]", "ExplosionRadius") == "5b"
        (skeleton,) = of_type(c, "kSkeleton").values()
        step_game(c, 3)
        told = c.debug_values[(skeleton.id, mc.DEBUG_SUBSCRIPTION["kGoalSelectors"])]
        assert (4, "RangedBowAttackGoal") in [(priority, name) for priority, _, name in told], told
    finally:
        if srv is not None:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test(alone=True, slow=True)
def a_herd_of_a_thousand(srv: Server):
    """What a thousand cows cost a tick, with a player among them: every one thinks every tick - most of them
    nothing much - some stroll, and each search for a way is a search. Six hundred ticks as fast as the server
    goes (`/tick sprint`), and the server's own account of them: the herd keeps the tick with room to spare.
    (The number is printed for docs/conventions/mob-ai.md; a vanilla server's, for the same herd:
    tools/vanilla/mob_probe.py does not time - see "Speed" there.)"""
    a = wet_start(srv)
    for i in range(1000):
        srv.console(f"summon cow {SPAWN[0] - 24 + i % 40 * 1.25} {SPAWN[1]} {SPAWN[2] - 24 + i // 40 * 2}")
    settle(a, ticks=8)
    step_game(a, 5)
    mark = len(srv.read_log())
    srv.console("tick sprint 600")
    log = srv.wait_log("Sprint completed", timeout=120, since=mark)
    report = re.search(r"Sprint completed with ([0-9.]+) ticks per second, or ([0-9.]+) ms per tick", log[mark:])
    assert report, log[mark:][-400:]
    print(f"            a thousand cows: {float(report.group(2)):.3f} ms a tick")
    assert float(report.group(2)) < 10.0, report.group(0)
    a.mark_chat_read()
    settle(a)


def main() -> int:
    global EXE
    ap = argparse.ArgumentParser()
    ap.add_argument("exe", nargs="+", help="the server binary; several are tested side by side, in one pool")
    ap.add_argument("-k", action="append", default=[], help="only tests whose name contains this (may be given more than once)")
    ap.add_argument("-j", type=int, default=1, help="scenarios at a time (0: two a core, sixteen at most)")
    ap.add_argument("--failed", action="store_true", help="only the tests that failed the last time a binary was tested")
    ap.add_argument("-q", action="store_true", help="print only what failed, and the last line")
    ap.add_argument("--slow", action="store_true", help="include tests that wait on real timers")
    ap.add_argument("--keep-log", action="store_true")
    ap.add_argument("--one", help=argparse.SUPPRESS)    # (a scenario by its whole name: what -j starts)
    ap.add_argument("--label", default="", help=argparse.SUPPRESS)  # (...and what it says before that name)
    args = ap.parse_args()
    exes = [plat.exe(os.path.abspath(e)) for e in args.exe]
    plat.fine_timers()

    if args.one:
        if len(exes) != 1:
            ap.error("--one takes one binary")
        EXE = exes[0]
        for fn, _, _, sargs in TESTS:
            if fn.__name__ == args.one:
                return 0 if run_one(fn, sargs, args.keep_log, args.label) else 1
        print(f"FAIL {args.label}{args.one}: no such scenario")
        return 1

    # Who failed and how long each took are kept beside the binary: a build directory is a preset, and
    # each has its own. With more than one binary, a scenario is named by its preset too.
    label = {exe: (os.path.basename(os.path.dirname(exe)) + ":" if len(exes) > 1 else "") for exe in exes}
    failed_file = {exe: os.path.join(os.path.dirname(exe), "integration-failed.txt") for exe in exes}
    times_file = {exe: os.path.join(os.path.dirname(exe), "integration-times.json") for exe in exes}
    before, times = {}, {}
    for exe in exes:
        before[exe] = set()
        if os.path.exists(failed_file[exe]):
            with open(failed_file[exe]) as f:
                before[exe] = set(f.read().split())
        times[exe] = {}
        try:
            with open(times_file[exe]) as f:
                times[exe] = json.load(f)
        except (OSError, ValueError):
            pass
    chosen = []
    for exe in exes:
        for fn, slow, apart, sargs in TESTS:
            name = fn.__name__
            if args.failed:
                if name not in before[exe] or (args.k and not any(k in name for k in args.k)):
                    continue
            elif (args.k and not any(k in name for k in args.k)) or (slow and not args.slow):
                continue
            chosen.append((exe, fn, apart, sargs))
    if args.failed and not chosen:
        print("OK: nothing failed the last time")
        return 0

    t0 = time.time()
    # A scenario mostly waits for ticks to pass, its client blocked in recv: all 67 of them, eight at a
    # time on four cores with two threads each, took 78 s; sixteen at a time 58 s and 0.9 of a core,
    # with each scenario as long as before (2026-11-22).
    jobs = args.j if args.j > 0 else max(1, min(16, 2 * (os.cpu_count() or 1)))
    if jobs > 1 or args.q or len(exes) > 1:
        # Longest first (as long as they took the last time; one never timed counts as longest): the
        # pool is over when its last scenario is, and a long one that starts last is all of the tail.
        longest_first = lambda job: -times[job[0]].get(job[1], math.inf)  # noqa: E731
        pool = sorted(((exe, fn.__name__) for exe, fn, apart, _ in chosen if not apart or jobs == 1), key=longest_first)
        heavy = sorted(((exe, fn.__name__) for exe, fn, apart, _ in chosen if apart == "heavy" and jobs > 1), key=longest_first)
        alone = [(exe, fn.__name__) for exe, fn, apart, _ in chosen if apart == "alone" and jobs > 1]
        failed, took = run_apart(pool, heavy, alone, jobs, args.q, args.keep_log, label)
    else:
        EXE = exes[0]
        failed, took = [], {}
        for exe, fn, _, sargs in chosen:
            t1 = time.time()
            if run_one(fn, sargs, args.keep_log):
                took[(exe, fn.__name__)] = time.time() - t1
            else:
                failed.append((exe, fn.__name__))

    for exe in exes:
        still = (before[exe] - {fn.__name__ for e, fn, _, _ in chosen if e == exe}) | {name for e, name in failed if e == exe}
        times[exe].update({name: round(seconds, 2) for (e, name), seconds in took.items() if e == exe})
        try:
            if still:
                with open(failed_file[exe], "w") as f:
                    f.write("\n".join(sorted(still)) + "\n")
            elif os.path.exists(failed_file[exe]):
                os.unlink(failed_file[exe])
            with open(times_file[exe], "w") as f:
                json.dump(dict(sorted(times[exe].items())), f, indent=0)
        except OSError:  # (a binary somewhere that cannot be written to: there is no "last time" for it)
            pass
    if failed:
        names = " ".join(sorted(label[exe] + name for exe, name in failed))
        print(f"FAILED: {len(failed)} failed of {len(chosen)} in {time.time() - t0:.0f}s: {names}")
    else:
        print(f"OK: 0 failed of {len(chosen)} in {time.time() - t0:.0f}s")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())

