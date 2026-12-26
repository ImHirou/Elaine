# SPDX-License-Identifier: GPL-3.0-or-later
"""What a client says about its chat being signed, to a server that has no keys to check it by (docs/conventions/chat.md): which arguments of a
line it says it signed, what it says it has seen, a key that is none. (The probes' vanilla server runs offline and asks for no client's key: what
is said with signatures is the scenarios' to say, chat_*.)"""
import struct

import mcproto as mc

PARTS = {"chat_signed_lines", "chat_out_of_step"}
SIGNATURE = bytes(range(256))
NOTHING = b"\x00\x00\x00\x00\x00"       # LastSeenMessages.Update: no offset, none of the twenty, no checksum


def record(p) -> dict:
    wanted = {"chat_signed_lines": lines, "chat_out_of_step": out_of_step}
    return {part: play(p) for part, play in wanted.items() if not p.only or part in p.only}


def signed(line: str, *names: str, seen: bytes = NOTHING) -> bytes:
    """ServerboundChatCommandSignedPacket: the line, when, a salt, a signature for each of these arguments, what was seen."""
    return mc.mc_str(line) + struct.pack(">qq", 5, 7) + mc.varint(len(names)) + b"".join(mc.mc_str(n) + SIGNATURE for n in names) + seen


def spoken(message: str, seen: bytes = NOTHING) -> bytes:
    return mc.mc_str(message) + struct.pack(">qq", 5, 7) + b"\x00" + seen


def lines(p) -> list:
    out = p.steps("chat_signed_lines")
    for line, *names in (("me waves",), ("me waves", "action"), ("me waves", "message"), ("me waves", "action", "other"), ("me", "action"),
                         ("say hello @s", "message"), ("list", "message"), ("list",), ("execute run say hi",), ("execute run say hi", "message"),
                         ("execute in minecraft:overworld run me waves", "action"), ("tell @s psst", "message"), ("tell @s psst", "targets"),
                         ("nonsense at all", "message")):
        marks = len(p.a.chat), len(p.b.chat)
        p.a.send("chat_command_signed", signed(line, *names))
        for _ in range(4):
            p.sync()
        out.append((f"{line} [{', '.join(names)}]", {who: _new(p, c, mark) for who, c, mark in zip("ab", (p.a, p.b), marks)}))
    return out


def _new(p, c, mark: int) -> list:
    from records_probe import of_console, plain
    return [plain(entry, p.names) for entry in c.chat[mark:] if not of_console(entry[1])]


def out_of_step(p) -> list:
    out = p.steps("chat_out_of_step")
    key = mc.varint(294) + bytes(294)
    for step, name, body in (("nothing seen", "chat", spoken("x")),
                             ("one further on than it was sent", "chat", spoken("x", b"\x01\x00\x00\x00\x00")),
                             ("the first of twenty, which is none", "chat", spoken("x", b"\x00\x01\x00\x00\x00")),
                             ("the twenty-first", "chat", spoken("x", b"\x00\x00\x00\x10\x00")),
                             ("the sum of nothing", "chat", spoken("x", b"\x00\x00\x00\x00\x01")),
                             ("another sum", "chat", spoken("x", b"\x00\x00\x00\x00\x02")),
                             ("...with a line", "chat_command_signed", signed("list", seen=b"\x03\x00\x00\x00\x00")),
                             ("moved by none", "chat_ack", mc.varint(0)), ("moved by one", "chat_ack", mc.varint(1)),
                             ("moved back", "chat_ack", mc.varint(0xFFFFFFFF)),
                             ("a key that is none", "chat_session_update", bytes(16) + struct.pack(">q", 1 << 41) + key + mc.varint(1) + b"\x00")):
        c = p.third("speaker")
        mark = len(p.b.chat)
        c.send(name, body)
        p.lock.leave(c)                 # (it keeps step no more: it may be gone)
        try:
            for _ in range(8):
                p.sync()
                c.pump(0.05)
        except (ConnectionError, OSError):
            pass
        out.append((step, {"told": c.put_out, "the others": _new(p, p.b, mark)}))
        p.gone(c)
    return out
