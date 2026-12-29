#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What does a server tell a client that sends what it should not? Record it, on vanilla and on ours, and diff.

    tools/vanilla/compare.py refusal_probe              # both servers, both recordings, the diff
    tools/vanilla/compare.py refusal_probe -k keep      # the cases with this in their names
    refusal_probe.py record <port> <out.json> <nameA> <nameB> <console> [--only=word,word]
    refusal_probe.py diff <vanilla.json> <ours.json>

A case is a connection of its own. It goes as far as the state the case is about, sends one packet - one that is cut
short, goes on behind its end or holds what there is not, or an answer to what nobody asked - and, in play, asks for
its statistics behind it. The record is what came of it: the words of the disconnect, "closed" without any, or "stays":
those were sent. (Beside them stand packets that look as wrong and that vanilla skips, and the longest that it takes.)

Nothing here waits for a time. Vanilla decodes on its network's thread and answers a ping there, but what a handler
throws it finds out in the tick that handles the packet - which is the server's thread, and the one that sends the
statistics, behind it. (With a ping for them, a player whom the next tick puts out had "stayed".) Every case joins
under a name of its own, made of the first that compare.py hands over.

Reading the diff:
  * Of a packet with bytes left over vanilla says which class it is and how many there are (PacketDecoder), and of an
    answer that throws, what it threw. Ours says of all of them what both say of a packet that does not decode. The key
    is the same - "disconnect.genericReason" - and that is what counts: such a case is "same, in other words".
"""
from __future__ import annotations

import json
import socket
import struct
import sys
import time
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tests" / "integration"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import plat  # noqa: E402
plat.utf8_mode()  # (before mcproto reads the generated headers)
import mcproto as mc  # noqa: E402
from entity_probe import Bot  # noqa: E402
from pace import console_of  # noqa: E402
from mcproto import varint  # noqa: E402

NO_SUCH_ID = 0x7E
WIDE = "\u4e16"   # a character of three bytes
COOKIE = mc.mc_str("minecraft:crumb") + b"\x00"
BLOCK = mc.pack_block_pos(0, 0, 0)
PROTOCOL = mc.META["protocol"]
SURVIVAL = "survival"   # play, as one who has no infinite materials


def intention(protocol: int, intent: int, host: str = "localhost") -> bytes:
    return varint(protocol) + mc.mc_str(host) + struct.pack(">H", 25565) + varint(intent)


# (what, the state it is sent in, the packet - or an id -, its payload)
CASES = [
    ("handshake: an older client", "handshake", "intention", intention(PROTOCOL - 1, 2)),
    ("handshake: a newer client", "handshake", "intention", intention(PROTOCOL + 1, 2)),
    ("handshake: a client of 1.16.4", "handshake", "intention", intention(754, 2)),
    ("handshake: one before that", "handshake", "intention", intention(753, 2)),
    ("handshake: a transfer", "handshake", "intention", intention(PROTOCOL, 3)),
    ("handshake: a transfer of an older client", "handshake", "intention", intention(753, 3)),
    ("handshake: a host as long as it may be", "handshake", "intention", intention(753, 2, WIDE * 1024)),
    ("handshake: a host too long", "handshake", "intention", intention(753, 2, "x" * 1025)),
    ("handshake: an intent there is not", "handshake", "intention", intention(PROTOCOL, 4)),
    ("login: a name with a space in it", "login", "hello", mc.mc_str("has space") + bytes(16)),
    ("login: a name with a letter that is not ASCII", "login", "hello", mc.mc_str("Zo\u00eb") + bytes(16)),
    ("login: a name that is too long", "login", "hello", mc.mc_str("x" * 17) + bytes(16)),
    ("login: a hello cut short", "login", "hello", mc.mc_str("Short")),
    ("login: a key", "login", "key", mc.key_body(mc.X25519_HEAD + b"\x09" + bytes(31), bytes(32))),
    ("login: a key of nought", "login", "key", mc.key_body(mc.X25519_HEAD + bytes(32), bytes(32))),
    ("login: a key of another curve", "login", "key", mc.key_body(bytes.fromhex("3042300506032b656f033900") + bytes(56), bytes(32))),
    ("login: a key that is none", "login", "key", mc.key_body(b"\x00", bytes(32))),
    ("login: a key cut short", "login", "key", mc.key_body(mc.X25519_HEAD + b"\x09" + bytes(31), bytes(31))),
    ("login: options applied too soon", "login", "options_applied", b""),
    ("login: acknowledged too soon", "login", "login_acknowledged", b""),
    ("login: no such id", "login", NO_SUCH_ID, b""),
    ("login: a cookie", "login", "cookie_response", COOKIE),
    ("login: an answer to a query", "login", "custom_query_answer", varint(0) + b"\x00"),
    ("configuration: a keep-alive", "configuration", "keep_alive", bytes(8)),
    ("configuration: a cookie", "configuration", "cookie_response", COOKIE),
    ("configuration: options cut short", "configuration", "client_information", mc.mc_str("en_us")),
    ("configuration: a code of conduct accepted", "configuration", "accept_code_of_conduct", b""),
    ("configuration: no such id", "configuration", NO_SUCH_ID, b""),
    ("configuration: finished too soon", "configuration", "finish_configuration", b""),
    ("configuration: a pack loaded that nobody sent", "configuration", "resource_pack", bytes(16) + varint(0)),
    ("configuration: a pack accepted that nobody sent", "configuration", "resource_pack", bytes(16) + varint(3)),
    ("a keep-alive", "play", "keep_alive", bytes(8)),
    ("a keep-alive cut short", "play", "keep_alive", bytes(7)),
    ("a cookie", "play", "cookie_response", COOKIE),
    ("a configuration acknowledged", "play", "configuration_acknowledged", b""),
    ("no such id", "play", NO_SUCH_ID, b"\x01"),
    ("a move cut short", "play", "move_player_pos", struct.pack(">dd", 8.5, -60.0)),
    ("a turn and a byte", "play", "move_player_rot", struct.pack(">ffB", 90.0, 0.0, 1) + b"\x00"),
    ("a punch and a byte", "play", "punch", b"\x00"),
    ("a slot and 100000 bytes", "play", "set_carried_item", struct.pack(">h", 1) + bytes(100000)),
    ("a payload too long", "play", "custom_payload", mc.mc_str("minecraft:x") + bytes(140000)),
    ("a payload as long as it may be", "play", "custom_payload", mc.mc_str("minecraft:register") + bytes(32767)),
    ("the eleventh of ten actions", "play", "player_action", varint(10) + BLOCK + b"\x00" + varint(0)),
    ("an action with a number below nought", "play", "player_action", varint(1) + BLOCK + b"\x00" + varint(0xFFFFFFFF)),
    ("a brand said a second time", "play", "custom_payload", mc.mc_str("minecraft:brand") + mc.mc_str("vanilla")),
    ("a brand cut short", "play", "custom_payload", mc.mc_str("minecraft:brand") + varint(9) + b"van"),
    ("no mods at all", "play", "custom_payload", mc.mc_str("minecraft:mod_list") + varint(0)),
    ("a mod with a name that is none", "play", "custom_payload", mc.mc_str("minecraft:mod_list") + varint(1) + mc.mc_str("A mod") + varint(0)),
    *((what, "play", "custom_payload", mc.mc_str("minecraft:mod_list") + varint(1) + mc.mc_str("x:" + "m" * mod) + varint(1) +
       mc.mc_str("x:" + "p" * name) + mc.mc_str(WIDE * value)) for what, mod, name, value in (
           ("a mod with the longest names", 254, 62, 128), ("a mod with a name too long", 255, 1, 1),
           ("a mod with a property's name too long", 1, 63, 1), ("a mod with a property too long", 1, 1, 129))),
    ("a game rule there is not", "play", "set_game_rule", mc.set_game_rule((len(mc.GAME_RULE), "true"))),
    ("a game rule below nought", "play", "set_game_rule", mc.set_game_rule((0xFFFFFFFF, "true"))),
    ("game rules, 256 of them", "play", "set_game_rule", mc.set_game_rule(*[(0, WIDE * 64)] * 256)),
    ("game rules, 257 of them", "play", "set_game_rule", mc.set_game_rule(*[(0, "true")] * 257)),
    ("a game rule with a text too long", "play", "set_game_rule", mc.set_game_rule((0, "x" * 65))),
    ("the eighth of seven commands", "play", "player_command", varint(0) + varint(7) + varint(0)),
    ("the fourth of three client commands", "play", "client_command", varint(3)),
    ("a subscription there is not", "play", "debug_subscription_request", varint(1) + varint(99)),
    ("a line cut short", "play", "chat_command", varint(5) + b"list"),
    ("a name too long", "play", "rename_item", mc.mc_str("x" * 32768)),
    ("a name as long as it may be", "play", "rename_item", mc.mc_str(WIDE * 32767)),
    ("a click with an item there is not", "play", "container_click",
     varint(0) + varint(0) + struct.pack(">hb", 9, 0) + varint(0) + varint(0) + b"\x01" + varint(99999) + varint(1) +
     varint(0) + varint(0)),
    ("a number key pressed beside the slots", "play", "container_click",     # (throws in its handler)
     varint(0) + varint(0) + struct.pack(">hb", -999, 0) + varint(2) + varint(0) + b"\x00"),
    ("a click with 129 slots", "play", "container_click",
     varint(0) + varint(1) + struct.pack(">hb", 9, 0) + varint(0) + varint(129)),
    ("a beacon's effect there is not", "play", "set_beacon", b"\x01" + varint(999) + b"\x00"),
    ("a creative slot that is no stack", "play", "set_creative_mode_slot", struct.pack(">h", 36) + b"\xff" * 40),
    ("the same of who is not creative", SURVIVAL, "set_creative_mode_slot", struct.pack(">h", 36) + b"\xff" * 40),
    ("a suggestion longer than a line", SURVIVAL, "command_suggestion", varint(1) + mc.mc_str("/" + "x" * 256)),
    ("a suggestion cut short", SURVIVAL, "command_suggestion", varint(1) + varint(200) + b"/x"),
    ("a suggestion and a byte", SURVIVAL, "command_suggestion", varint(1) + mc.mc_str("/x") + b"\x00"),
]


def frame(c: mc.Client, packet, payload: bytes) -> bytes:
    """A packet as it goes over the wire - by its name, or by an id that has none."""
    if isinstance(packet, str):
        return c.frame(packet, payload)
    body = varint(packet) + payload
    if c.threshold >= 0:
        body = varint(len(body)) + zlib.compress(body) if len(body) >= c.threshold else b"\x00" + body
    return varint(len(body)) + body


def reach(port: int, name: str, state: str, type_line) -> mc.Client:
    """A connection in this state."""
    if state in ("play", SURVIVAL):
        bot = Bot(port, name)
        bot.join()
        if state == SURVIVAL:
            type_line(f"gamemode survival {name}")
            while True:
                got, r = bot.c.recv_any()
                if got == "game_event" and r.u8() == 3:   # ClientboundGameEventPacket.CHANGE_GAME_MODE
                    break
        return bot.c
    c = mc.Client("127.0.0.1", port, timeout=10)
    if state == "configuration":
        c.login(name)
    elif state != "handshake":
        c.handshake(1 if state == "status" else 2)
    return c


def outcome(c: mc.Client) -> list:
    """What the server makes of what it was sent."""
    while True:
        try:
            got, r = c.recv_any()
        except (socket.timeout, TimeoutError):
            return ["silence"]
        except (ConnectionError, OSError):
            return ["closed"]
        if got == "login_disconnect":
            return ["told", json.loads(r.str())]
        if got == "disconnect":
            return ["told", r.nbt()]
        if got == "award_stats":
            return ["stays"]
        if got == "keep_alive":
            c.send("keep_alive", r.take(8))


def record(port: int, out: str, name: str, console: str, only: list[str]) -> None:
    type_line = console_of(console)
    rows = []

    def wanted(what: str) -> bool:
        return not only or any(word in what for word in only)

    if wanted("status asked for twice"):
        c = reach(port, name, "status", type_line)
        answers = 0
        c.send_together(("status_request",), ("status_request",))
        try:
            while True:
                got, _ = c.recv_any()
                assert got == "status_response", got
                answers += 1
        except (socket.timeout, TimeoutError):
            rows.append(["status asked for twice", ["silence", answers]])
        except (ConnectionError, OSError):
            rows.append(["status asked for twice", ["closed", answers]])
        c.close()
    if wanted("the game rule behind each number"):
        c = reach(port, name, "play", type_line)
        type_line(f"op {name}")

        def screen() -> dict:
            """Every rule by its name, as the screen of the rules is told them: asked for until it is answered (the console's line may be read later)."""
            for _ in range(200):
                c.send("client_command", varint(2))
                c.send("client_command", varint(1))     # REQUEST_STATS: answered by the game behind that (a ping is not, by vanilla)
                told = None
                while (got := c.recv_any())[0] != "award_stats":
                    if got[0] == "game_rule_values":
                        told = {got[1].str(): got[1].str() for _ in range(got[1].varint())}
                    elif got[0] == "keep_alive":
                        c.send("keep_alive", got[1].take(8))
                if told:
                    return told
                time.sleep(0.05)
            raise AssertionError("no operator, or no screen")

        was = screen()
        for number, rule in enumerate(mc.GAME_RULE):
            for value in ("true", "false", "3", "4"):       # (what it is not, of its own kind: the others are passed over, or change nothing)
                c.send("set_game_rule", mc.set_game_rule((number, value)))
                now = screen()
                if changed := {k: v for k, v in now.items() if v != was[k]}:
                    break
            rows.append([f"the game rule behind the number {number}", ["set", sorted(changed)]])        # (what it was may be another here: ours is started with spawn_mobs off)
            for k in changed:
                c.send("set_game_rule", mc.set_game_rule((number, was[k])))
            back = screen()
            assert back == was or len(changed) != 1, (rule, {k: v for k, v in back.items() if v != was[k]})
            was = back
        type_line(f"deop {name}")
        c.close()
    for i, (what, state, packet, payload) in enumerate(CASES):
        if not wanted(what):
            continue
        c = reach(port, f"{name}{i:02d}", state, type_line)
        data = frame(c, packet, payload)
        if state == "handshake":
            c.state = "login"      # (what is said to it is said in the state it asked for)
        if c.state == "play":
            data += c.frame("client_command", varint(1))      # REQUEST_STATS
        c.send_raw(data)
        if packet == "login_acknowledged":  # (what it would have switched on is, before it is asked whether it was its turn)
            c.threshold = 256
        rows.append([what, outcome(c)])
        c.close()
    Path(out).write_text(json.dumps(rows, indent=1))
    print(f"{len(rows)} cases")


def key_of(got: list):
    """What of an outcome counts: how it ended, and the key of the words."""
    said = got[1] if got[0] == "told" else None
    return [got[0], said.get("translate", said) if isinstance(said, dict) else said if got[0] == "told" else got[1:]]


def diff(path_ref: str, path_ours: str) -> int:
    ref, ours = json.loads(Path(path_ref).read_text()), dict(json.loads(Path(path_ours).read_text()))
    different = 0
    for what, got in ref:
        mine = ours.get(what, ["not asked"])
        same = key_of(got) == key_of(mine)
        different += not same
        print(f"== {what}: " + ("same" if got == mine else "same, in other words" if same else "DIFFERENT"))
        if got != mine:
            print(f"   vanilla: {json.dumps(got)[:300]}\n   ours:    {json.dumps(mine)[:300]}")
    print(f"{different} cases differ")
    return different


def main() -> int:
    only = [w for a in sys.argv if a.startswith("--only=") for w in a[7:].split(",") if w]
    args = [a for a in sys.argv[1:] if not a.startswith("--only=")]
    if len(args) == 6 and args[0] == "record":
        record(int(args[1]), args[2], args[3], args[5], only)
        return 0
    if len(args) >= 3 and args[0] == "diff":
        return 1 if diff(args[1], args[2]) else 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
