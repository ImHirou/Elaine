# SPDX-License-Identifier: GPL-3.0-or-later
"""Who may come in: /ban, /pardon, /ban-ip, /pardon-ip, /banlist, /whitelist, /op and /deop, what each answers and suggests, what somebody
who is put out reads, and what a login is told.

A vanilla server keeps all of it - its lists, `white-list` in its server.properties: whatever a part does it undoes, whatever happens in
it. Nobody is named here who has not been on the server (asked for a name it has not seen, vanilla asks Mojang), and no address is banned
from which a probe comes: 192.0.2.0/24 is nobody's, and 127.0.0.77 the machine's own, from which one client is sent."""
import json
import socket

import mcproto as mc

PARTS = {"bans", "ban_addresses", "whitelist", "operators"}
NOBODY = "192.0.2.7"
OTHER = "127.0.0.77"


def record(p) -> dict:
    wanted = {"bans": bans, "ban_addresses": addresses, "whitelist": whitelist, "operators": operators}
    return {part: play(p) for part, play in wanted.items() if not p.only or part in p.only}


def suggested(c, line: str) -> list:
    """What the server offers for the end of this line. (The answer is in the client's log.)"""
    since = len(c.log)
    c.send("command_suggestion", mc.varint(1) + mc.mc_str(line))
    for _ in range(200):
        c.pump(0.05)
        for name, data in c.log[since:]:
            if name == "command_suggestions":
                r = mc.Reader(bytes.fromhex(data))
                r.varint()
                start, length = r.varint(), r.varint()
                texts = []
                for _ in range(r.varint()):
                    texts.append(r.str())
                    if r.bool():
                        r.nbt()
                return [start, length, sorted(texts)]
    raise AssertionError(f"no answer to {line!r}")


def comes(p, label: str, ip: str | None = None) -> dict:
    """That player comes: what a login is told that is refused, or that it is let in."""
    connect = socket.create_connection
    if ip:
        socket.create_connection = lambda to, timeout=None: connect(to, timeout=timeout, source_address=(ip, 0))
    try:
        c = p.third(label)
    except ConnectionRefusedError as e:
        return {"told": json.loads(str(e))}
    finally:
        socket.create_connection = connect
    p.gone(c)
    return {"told": "let in"}


def put_out(p, c, line: str) -> dict:
    """What the command answers, and what it tells the player that goes for it."""
    p.lock.leave(c)         # (it keeps step no more)
    said = p.said(p.a, line)
    try:
        for _ in range(100):
            if c.put_out is not None:
                break
            c.pump(0.1)
    except (ConnectionError, OSError):
        pass
    p.gone(c)
    return {"said": said, "told": c.put_out}


def bans(p) -> list:
    c = p.third("barred")
    name = c.name
    out = []
    try:
        for line in ("ban", f"ban {name}", "pardon", "banlist"):
            out.append((f"no operator: {line.split()[0]} of {len(line.split())} words", {"said": p.said(p.b, line)}))
        out.append(("nobody is banned", {"said": p.said(p.a, "banlist"), "players": p.said(p.a, "banlist players"), "ips": p.said(p.a, "banlist ips")}))
        out.append(("pardon of who is not banned", {"said": p.said(p.a, f"pardon {name}")}))
        out.append(("ban of who is playing", put_out(p, c, f"ban {name}")))
        out.append(("...comes back", comes(p, "barred")))
        out.append(("...is banned again", {"said": p.said(p.a, f"ban {name} another reason")}))
        out.append(("the list", {"all": p.said(p.a, "banlist"), "players": p.said(p.a, "banlist players"), "ips": p.said(p.a, "banlist ips")}))
        out.append(("suggested for pardon", {"all": suggested(p.a, "/pardon "), "nobody": suggested(p.a, "/pardon #")}))
        out.append(("pardon", {"said": p.said(p.a, f"pardon {name.lower()}")}))
        out.append(("...comes back, pardoned", comes(p, "barred")))
        out.append(("ban of who is not here, for a reason", {"said": p.said(p.a, f"ban {name.upper()} said by @s, \"so\"")}))
        out.append(("...comes back, and reads it", comes(p, "barred")))
        out.append(("the list, with a reason", {"said": p.said(p.a, "banlist")}))
        out.append(("a selector that names nobody", {"ban": p.said(p.a, "ban @a[name=nobody_here]"), "pardon": p.said(p.a, "pardon @a[name=nobody_here]")}))
        out.append(("a selector that names entities", {"said": p.said(p.a, "ban @e")}))
        out.append(("a selector that names who is not banned", {"said": p.said(p.a, "pardon @a")}))
    finally:
        p.console(f"pardon {name}")
    return out


def addresses(p) -> list:
    c = p.third("neighbour")        # (it has been here, so that a login of its is an old friend's)
    p.gone(c)
    out = []
    try:
        for line in ("ban-ip nobody_here", "ban-ip 192.0.2", "ban-ip 192.0.2.256", "ban-ip 192.0.02.7", "ban-ip ::1", "pardon-ip nobody_here",
                     f"pardon-ip {NOBODY}", "ban-ip"):
            out.append((line, {"said": p.said(p.a, line)}))
        out.append(("ban of an address", {"said": p.said(p.a, f"ban-ip {NOBODY}")}))
        out.append(("...again", {"said": p.said(p.a, f"ban-ip {NOBODY} for a reason")}))
        out.append(("ban of another, for a reason", {"said": p.said(p.a, f"ban-ip {OTHER} for a reason")}))
        out.append(("who comes from there", comes(p, "neighbour", OTHER)))
        out.append(("...and from here", comes(p, "neighbour")))
        out.append(("the list", {"ips": p.said(p.a, "banlist ips"), "players": p.said(p.a, "banlist players"), "all": p.said(p.a, "banlist")}))
        out.append(("suggested for pardon-ip", {"all": suggested(p.a, "/pardon-ip "), "one": suggested(p.a, "/pardon-ip 192")}))
        out.append(("pardon-ip", {"said": p.said(p.a, f"pardon-ip {OTHER}")}))
        out.append(("who comes from there, pardoned", comes(p, "neighbour", OTHER)))
        out.append(("pardon-ip of the first", {"said": p.said(p.a, f"pardon-ip {NOBODY}")}))
    finally:
        for ip in (NOBODY, OTHER):
            p.console(f"pardon-ip {ip}")
    return out


def whitelist(p) -> list:
    c = p.third("guest")
    p.gone(c)
    out = []
    try:
        out.append(("before", {"list": p.said(p.a, "whitelist list"), "off": p.said(p.a, "whitelist off"), "remove": p.said(p.a, f"whitelist remove {c.name}"),
                               "no operator": p.said(p.b, "whitelist list")}))
        out.append(("suggested", {"add": suggested(p.a, "/whitelist add "), "remove": suggested(p.a, "/whitelist remove ")}))
        out.append(("add", {"said": p.said(p.a, f"whitelist add {p.b.name}")}))
        out.append(("...again", {"said": p.said(p.a, f"whitelist add {p.b.name}")}))
        out.append(("suggested, with one on it", {"add": suggested(p.a, "/whitelist add "), "remove": suggested(p.a, "/whitelist remove ")}))
        out.append(("on", {"said": p.said(p.a, "whitelist on")}))
        out.append(("on, twice", {"said": p.said(p.a, "whitelist on")}))
        out.append(("who is not on it", comes(p, "guest")))
        out.append(("add of who is not here", {"said": p.said(p.a, f"whitelist add {c.name.lower()}"), "list": len(p.said(p.a, "whitelist list"))}))
        out.append(("who is on it", comes(p, "guest")))
        out.append(("remove", {"said": p.said(p.a, f"whitelist remove {c.name}")}))
        out.append(("who is not on it any more", comes(p, "guest")))
        p.console(f"ban {c.name} first")
        out.append(("who is banned and not on it", comes(p, "guest")))
        p.console(f"pardon {c.name}")
        p.console(f"ban-ip {OTHER}")
        out.append(("who is not on it and comes from a banned address", comes(p, "guest", OTHER)))
        p.console(f"op {c.name}")
        out.append(("an operator from a banned address", comes(p, "guest", OTHER)))
        p.console(f"pardon-ip {OTHER}")
        out.append(("an operator who is not on it", comes(p, "guest")))
        p.console(f"deop {c.name}")
        out.append(("reload", {"said": p.said(p.a, "whitelist reload")}))
        p.sync()
        out.append(("the list, read again", {"said": p.said(p.a, "whitelist list")}))
        out.append(("off", {"said": p.said(p.a, "whitelist off")}))
        out.append(("who comes in then", comes(p, "guest")))
    finally:
        for line in ("whitelist off", f"pardon {c.name}", f"pardon-ip {OTHER}", f"deop {c.name}", f"whitelist remove {c.name}", f"whitelist remove {p.b.name}"):
            p.console(line)
    return out


def operators(p) -> list:
    c = p.third("helper")
    p.gone(c)
    out = []
    try:
        out.append(("suggested", {"op": suggested(p.a, "/op "), "deop of who is here": p.a.name in suggested(p.a, "/deop ")[2]}))
        out.append(("op of who is not here", {"said": p.said(p.a, f"op {c.name.upper()}"), "again": p.said(p.a, f"op {c.name}")}))
        c = p.third("helper")
        out.append(("...comes", {"level": c.permission_level}))
        p.gone(c)
        out.append(("deop of who is not here", {"said": p.said(p.a, f"deop {c.name}"), "again": p.said(p.a, f"deop {c.name}")}))
    finally:
        p.console(f"deop {c.name}")
    return out
