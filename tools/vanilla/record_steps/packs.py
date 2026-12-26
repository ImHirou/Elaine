# SPDX-License-Identifier: GPL-3.0-or-later
"""Data packs (docs/conventions/data-packs.md): /datapack, /reload and /schedule in every form and with every error, what a client is told when
the packs are read anew, and what of a pack runs, when and in which order.

The world of either server has a folder of packs, and the recording writes into it: `/datapack create` makes one, by whose name the
folder is found (vanilla's world is called after its console, ours lies beside the recording). A pack is another only once it has been read, so
whatever is written is followed by a /reload."""
import json
import shutil
import sys
import time
from pathlib import Path

import mcproto as mc

PARTS = {"datapack_command", "datapack_places", "packs_reload", "packs_functions", "packs_formats", "schedule_command", "schedule_time"}
VANILLA = Path(__file__).resolve().parents[3] / ".cache" / "vanilla-server"
META = {"min_format": 121, "max_format": 121}


def told(p, line: str, answers: int = 1, client=None) -> list:
    """What the operator is answered: a line about packs is answered when a worker has read, and vanilla stands still meanwhile."""
    client = client or p.a
    mark = len(client.chat)
    client.send("chat_command", mc.mc_str(line))
    for _ in range(400):
        p.sync()
        if len(said := [m for m in client.said(mark) if not _of_console(m)]) >= answers:
            break
    p.sync()
    return [m for m in client.said(mark) if not _of_console(m)] or said


def put_off(p, line: str, **kw) -> list:
    """...to a line that puts something off. The game time is the run's own: what is told of it is how far off it is."""
    now = told(p, "time query gametime")[0]["with"][0]
    said = told(p, line, **kw)
    for m in said:
        if isinstance(m, dict) and m.get("translate", "").startswith("commands.schedule.created"):
            m["with"][2] = f"now + {int(str(m['with'][2]).rstrip('L')) - int(str(now).rstrip('L'))}"
    return said


def _of_console(m) -> bool:
    return isinstance(m, dict) and m.get("translate") == "chat.type.admin" and "Server" in json.dumps(m.get("with", [None])[0])


def packs_folder() -> Path:
    out, console = Path(sys.argv[3]), Path(sys.argv[6])
    ours, theirs = out.parent / "world" / "datapacks", VANILLA / f"compare-probe-{console.stem}" / "datapacks"
    return theirs if theirs.is_dir() and "vanilla" in out.name else ours


def write(name: str, files: dict, meta: dict | None = None) -> None:
    root = packs_folder() / name
    (root / "data").mkdir(parents=True, exist_ok=True)
    (root / "pack.mcmeta").write_text(json.dumps({"pack": {"description": f"pack {name}", **META}} if meta is None else meta))
    for path, what in files.items():
        at = root / path
        at.parent.mkdir(parents=True, exist_ok=True)
        at.write_text(what if isinstance(what, str) else "\n".join(what) if path.endswith(".mcfunction") else json.dumps(what))


def anew(p) -> None:
    """The packs are read again, and that is over."""
    told(p, "reload")
    told(p, "datapack list available")


def off(p, *names: str) -> None:
    for name in names:
        told(p, f'datapack disable "file/{name}"')
    told(p, "datapack list available")


def suggested(p, line: str) -> list:
    mark = len(p.a.log)
    p.a.send("command_suggestion", mc.varint(5) + mc.mc_str(line))
    p.sync()
    p.sync()
    for name, data in p.a.log[mark:]:
        if name == "command_suggestions":
            r = mc.Reader(bytes.fromhex(data))
            head = (r.varint(), r.varint(), r.varint())
            return [head[1:], [(r.str(), r.nbt() if r.bool() else None)[0] for _ in range(r.varint())]]
    return ["nothing"]


def command(p) -> list:
    out = p.steps("datapack_command")

    def step(line: str, answers: int = 1) -> None:
        name = line if line not in {n for n, _ in out} else line + " (again)"
        out.append((name, {"said": told(p, line, answers)}))
    step("datapack list", 2)
    for line in ("datapack", "datapack list nothing", "datapack enable", "datapack enable nothing", "datapack enable vanilla", "datapack disable nothing",
                 "datapack enable minecart_improvements", "datapack disable minecart_improvements", "datapack enable trade_rebalance last",
                 "datapack create", "datapack create Made \"x\"", "datapack create \"a/b\" \"x\"", "datapack create .. \"x\"", "datapack create con \"x\"",
                 "datapack create lpt1.x \"x\"", "datapack create end. \"x\"", "datapack create made {", "datapack create made {text:\"Made\",color:\"red\",bold:true}",
                 "datapack create made \"x\"", "datapack list available", "datapack enable \"file/made\"", "datapack enable \"file/made\"", "datapack list enabled",
                 "datapack create made \"x\"", "datapack enable nothing after \"file/made\"", "datapack disable \"file/made\"", "datapack disable \"file/made\"",
                 "datapack enable \"file/made\" after nothing", "datapack enable \"file/made\" before minecart_improvements", "datapack enable \"file/made\" after \"file/made\"",
                 "datapack enable \"file/made\" sideways", "datapack list available"):
        step(line)
    out.append(("the file it made", {"it": (packs_folder() / "made" / "pack.mcmeta").read_text().split("\n")}))
    step("datapack create plain \"q\\\"\\\\ \u2028\u00e9\"")
    out.append(("...of a name and no more", {"it": (packs_folder() / "plain" / "pack.mcmeta").read_text(encoding="utf-8").split("\n")}))
    step("datapack create styled {hover_event:{action:show_text,value:{bold:true,text:h}},click_event:{action:open_url,url:'https://a.b'},insertion:i,underlined:true,"
         "extra:[{color:red,text:c},'d'],with:[{text:w,italic:true}],translate:'x.y',fallback:f}")
    out.append(("...of one with everything", {"it": (packs_folder() / "styled" / "pack.mcmeta").read_text(encoding="utf-8").split("\n")}))
    for name in ("plain", "styled"):
        shutil.rmtree(packs_folder() / name)
    for line in ("/datapack ", "/datapack enable ", "/datapack enable f", "/datapack disable ", "/datapack disable v", "/datapack enable \"file/made\" ",
                 "/datapack enable \"file/made\" after "):
        out.append((f"suggested for {line!r}", {"it": suggested(p, line)}))
    out.append(("one who is no operator", {"said": told(p, "datapack list", 2, p.b)}))
    return out


def places(p) -> list:
    """Where each stands after it was switched on: the list of those that are on."""
    out = p.steps("datapack_places")
    for name in ("one", "two", "three"):
        write(name, {})
    anew(p)
    out.append(("what is new is switched on", {"said": told(p, "datapack list enabled")}))
    for line in ('disable "file/two"', 'enable "file/two" first', 'disable "file/one"', 'enable "file/one" after vanilla', 'disable "file/three"',
                 'enable "file/three" before "file/two"', 'disable "file/one"', 'enable "file/one" last', 'disable "file/two"', 'enable "file/two"'):
        out.append((line, {"said": told(p, "datapack " + line), "then": told(p, "datapack list enabled")}))
    off(p, "one", "two")
    anew(p)
    out.append(("what was switched off stays off", {"said": told(p, "datapack list", 2)}))
    off(p, "three")
    return out


def reload(p) -> list:
    """What a reload says, and what is there behind one that failed. (What the clients are told of it is another here than there, and is not recorded:
    data-packs.md, "What a client is told". That a command tree is not sent anew is.)"""
    out = p.steps("packs_reload")
    for client in (p.a, p.b):
        client.order = []
    out.append(("reload", {"said": told(p, "reload")}))
    told(p, "datapack list available")
    p.run(2)
    for label, client in (("the operator", p.a), ("the other", p.b)):
        out.append((f"what {label} is told of the commands", {"packets": [n for n in client.order if n == "commands"]}))
        client.order = None
    out.append(("one who is no operator", {"said": told(p, "reload", client=p.b)}))
    # A predicate that is none: the packs stay what they were.
    write("wrong", {"data/x/function/there.mcfunction": ["say there"]})
    anew(p)
    write("wrong", {"data/x/predicate/p.json": "{", "data/x/function/new.mcfunction": ["say new"]})
    out.append(("a predicate that is no JSON", {"said": told(p, "reload", 2)}))
    out.append(("...what there was", {"said": put_off(p, "schedule function x:there 1000")}))
    out.append(("...what is new", {"said": put_off(p, "schedule function x:new 1000")}))
    (packs_folder() / "wrong" / "data" / "x" / "predicate" / "p.json").unlink()
    # An item modifier is one function; a list of them is what somebody types.
    one = {"type": "minecraft:set_count", "count": 1}
    for name, what in (("an item modifier that is a list", [one]), ("...that is one", one)):
        write("wrong", {"data/x/item_modifier/m.json": what})
        out.append((name, {"said": told(p, "reload", 1 if what is one else 2)}))
    told(p, "schedule clear x:there")
    # A function names what the same pack holds; a filter that takes what the jar's own tables name, and one that takes what nothing names.
    write("wrong", {"data/x/loot_table/t.json": {"pools": [{"rolls": 1, "entries": [{"type": "minecraft:item", "name": "minecraft:stone"}]}]},
                    "data/x/function/loots.mcfunction": ["loot give @a loot x:t"], "data/x/function/nobodys.mcfunction": ["loot give @a loot x:none"]})
    anew(p)
    for name in ("loots", "nobodys"):
        out.append((f"a function that names a table: {name}", {"said": put_off(p, f"schedule function x:{name} 100000")}))
    told(p, "schedule clear x:loots")
    for name, path in (("a predicate that tables name", "^predicate/tool/can_shear"), ("a table that nothing names", "^loot_table/blocks/dirt\\.json$")):
        write("wrong_filter", {}, {"pack": {"description": "d", **META}, "filter": {"block": [{"path": path}]}})
        out.append((f"a filter over {name}", {"said": told(p, "reload", 2 if "predicate" in path else 1), "then": told(p, "loot give @a loot minecraft:blocks/dirt")}))
    off(p, "wrong", "wrong_filter")
    return out


def score(p, *holders: str) -> dict:
    return {h: told(p, f"scoreboard players get {h} packs") for h in holders}


def functions(p) -> list:
    """Which functions there are, of files that are right and wrong; `load` and `tick`, and what a tag holds."""
    out = p.steps("packs_functions")
    p.console("scoreboard objectives add packs dummy")
    count = "scoreboard players add {} packs 1".format
    write("low", {
        "data/x/function/both.mcfunction": [count("low")], "data/x/function/lines.mcfunction": ["  " + count("lines") + "  ", "# no line", "", "\t" + count("lines")],
        "data/x/function/joined.mcfunction": ["scoreboard players \\", "   add joined \\", "packs 1"], "data/x/function/bad.mcfunction": [count("bad"), "nothing of this"],
        "data/x/function/slash.mcfunction": ["/" + count("slash")], "data/x/function/open.mcfunction": [count("open") + " \\"], "data/x/function/empty.mcfunction": "",
        "data/x/function/macro.mcfunction": ["$say $(a)"], "data/x/function/no_macro.mcfunction": ["$say a"], "data/x/function/stop.mcfunction": ["stop"],
        "data/x/function/Upper.mcfunction": [count("upper")], "data/x/function/deep/er.mcfunction": [count("deep")],
        "data/x/tags/function/all.json": {"values": ["x:both", "x:lines", "x:both"]}, "data/x/tags/function/lacks.json": {"values": ["x:both", "x:bad"]},
        "data/x/tags/function/may_lack.json": {"values": [{"id": "x:bad", "required": False}, "#x:all"]},
        "data/x/tags/function/nothing.json": "", "data/x/tags/function/blank.json": " \n", "data/x/tags/function/broken.json": "{",
        "data/x/tags/function/needs_nothing.json": {"values": ["#x:nothing", "#x:blank", "x:both"]}, "data/x/tags/function/needs_broken.json": {"values": ["#x:broken", "x:both"]},
        "data/minecraft/tags/function/load.json": {"values": ["x:both"]}, "data/minecraft/tags/function/tick.json": {"values": ["x:lines"]}})
    write("over", {"data/x/function/both.mcfunction": [count("over")], "data/x/tags/function/all.json": {"values": ["x:joined"]}})
    anew(p)
    for name in ("both", "lines", "joined", "bad", "slash", "open", "empty", "macro", "no_macro", "stop", "Upper", "upper", "deep/er", "none"):
        out.append((f"there is {name}", {"said": put_off(p, f"schedule function x:{name} 100000")}))
    out.append(("ahead of the first tick", score(p, "low", "over", "lines")))
    p.run(1)
    out.append(("one tick", score(p, "low", "over", "lines")))
    p.run(3)
    out.append(("three more", score(p, "low", "over", "lines")))
    for tag in ("all", "lacks", "may_lack", "none", "nothing", "blank", "broken", "needs_nothing", "needs_broken"):
        before = f"scoreboard players set {{}} packs {0}"
        for holder in ("low", "over", "joined"):
            p.console(before.format(holder))
        said = told(p, f"schedule function #x:{tag} 1")
        p.run(1)
        out.append((f"#{tag}", {"said": [m if m.get("translate") else m for m in said][0].get("translate"), **score(p, "low", "over", "joined")}))
    out.append(("suggested", {"it": suggested(p, "/schedule function "), "of x": suggested(p, "/schedule function x:"), "of a tag": suggested(p, "/schedule function #x:m")}))
    for name in ("both", "lines", "joined", "empty", "stop", "deep/er"):
        p.console(f"schedule clear x:{name}")
    off(p, "low", "over")
    return out


def formats(p) -> list:
    """What a pack.mcmeta may be: whether there is a pack, what it says, and which of its overlays are laid over it."""
    out = p.steps("packs_formats")
    p.console("scoreboard objectives add packs dummy")
    say = {"description": "d"}
    metas = {
        "none": {}, "no_formats": {"pack": say}, "old": {"pack": {**say, "pack_format": 48}}, "new_as_old": {"pack": {**say, "pack_format": 121}},
        "min_alone": {"pack": {**say, "min_format": 121}}, "later": {"pack": {**say, "min_format": 130, "max_format": [130, 2]}},
        "range": {"pack": {**say, "pack_format": 48, "supported_formats": [41, 57]}}, "number": {"pack": {"description": 5, **META}},
        "component": {"pack": {"description": [{"text": "a", "color": "red"}, {"translate": "block.minecraft.stone"}], **META}},
        "feature": {"pack": {**say, **META}, "features": {"enabled": ["minecraft:trade_rebalance"]}},
        "features": {"pack": {**say, **META}, "features": {"enabled": ["minecart_improvements", "trade_rebalance", "vanilla", "redstone_experiments"]}},
        "null_pack": {"pack": None}, "null_features": {"pack": {**say, **META}, "features": None}, "null_overlays": {"pack": {**say, **META}, "overlays": None},
        "null_filter": {"pack": {**say, **META}, "filter": None}, "self_overlay": {"pack": {**say, **META}, "overlays": {"entries": [{"directory": ".", **META}]}},
        "no_feature": {"pack": {**say, **META}, "features": {"enabled": ["minecraft:nothing"]}},
        "bad_filter": {"pack": {**say, **META}, "filter": {"block": [{"path": "("}]}},
        "overlays": {"pack": {**say, **META}, "overlays": {"entries": [{"directory": "a", **META}, {"directory": "b", "min_format": 122, "max_format": 130}]}},
        "bad_overlay": {"pack": {**say, **META}, "overlays": {"entries": [{"directory": "a/b", **META}]}},
        "old_overlay": {"pack": {**say, **META}, "overlays": {"entries": [{"directory": "a", "formats": [48, 57]}, {"directory": "b", **META}]}}}
    for name, meta in metas.items():
        write("m_" + name, {}, meta)
    write("m_overlays", {"data/o/function/f.mcfunction": ["scoreboard players set overlay packs 1"], "a/data/o/function/f.mcfunction": ["scoreboard players set overlay packs 2"],
                         "b/data/o/function/f.mcfunction": ["scoreboard players set overlay packs 3"]}, metas["overlays"])
    (packs_folder() / "no_pack").mkdir(exist_ok=True)
    (packs_folder() / "file.txt").write_text("")
    (packs_folder() / "no.zip").write_text("no archive")
    anew(p)
    out.append(("which there are", {"said": told(p, "datapack list", 2)}))
    for name in ("feature", "features"):
        out.append((f"enable {name}", {"said": told(p, f'datapack enable "file/m_{name}"')}))
    told(p, "schedule function o:f 1")
    p.run(1)
    out.append(("the overlay of this version", score(p, "overlay")))
    # What a filter takes of the packs below it.
    write("n_filter", {}, {"pack": {**say, **META}, "filter": {"block": [{"namespace": "^o$", "path": "f\\.mcfunction$"}]}})
    anew(p)
    out.append(("a filter", {"said": put_off(p, "schedule function o:f 1")}))
    off(p, "n_filter", *("m_" + name for name in metas))
    return out


def schedule(p) -> list:
    out = p.steps("schedule_command")
    write("sched", {"data/s/function/f.mcfunction": ["say f"], "data/s/function/m.mcfunction": ["$say $(a)"], "data/s/tags/function/t.json": {"values": ["s:f"]}})
    anew(p)

    def step(line: str) -> None:
        said = put_off(p, line)
        name = line if line not in {n for n, _ in out} else line + " (again)"
        out.append((name, {"said": said}))
    for line in ("schedule", "schedule function", "schedule function s:f", "schedule function s:none 5", "schedule function s:f 0", "schedule function s:f -1", "schedule function s:f 5x",
                 "schedule function s:f 5", "schedule function s:f 1s append", "schedule function s:f 1s append", "schedule function s:f 1.5d append", "schedule function s:f 7 replace",
                 "schedule function s:m 5", "schedule function #s:t 9", "schedule function #s:none 9", "schedule function s:f 2147483647 append", "schedule function s:F 5",
                 "schedule function #s:f:g 5", "execute in minecraft:the_nether run schedule function s:f 11 append", "schedule clear s:none"):
        step(line)
    p.console("schedule clear s:t")
    # (While a tag is put off vanilla suggests nothing for `clear`: an identifier has no '#'. Here those are left out.)
    p.run(12)
    out.append(("suggested for clear", {"it": suggested(p, "/schedule clear "), "with a letter": suggested(p, "/schedule clear f"), "...of another": suggested(p, "/schedule clear x")}))
    for line in ("schedule clear s:f", "schedule clear s:f", "schedule clear #s:t", "schedule clear"):
        step(line)
    out.append(("one who is no operator", {"said": told(p, "schedule clear s:f", client=p.b)}))
    off(p, "sched")
    return out


def times(p) -> list:
    """In which tick each is run, and in what order: every function writes the number of those that were run before it."""
    out = p.steps("schedule_time")
    p.console("scoreboard objectives add packs dummy")
    note = ["scoreboard players add count packs 1", "scoreboard players operation {} packs = count packs"]
    files = {f"data/t/function/{n}.mcfunction": [line.format(n) for line in note] for n in "abcd"}
    files["data/t/function/again.mcfunction"] = ["scoreboard players add again packs 1", "schedule function t:again 2"]
    write("times", {**files, "data/t/tags/function/two.json": {"values": ["t:d", "t:c"]}})
    anew(p)
    for line in ("t:b 3", "t:a 3", "#t:two 2", "t:again 1"):
        told(p, f"schedule function {line}")
    for tick in range(1, 6):
        p.run(1)
        out.append((f"tick {tick}", score(p, "a", "b", "c", "d", "again")))
    told(p, "schedule function t:a 2")
    for _ in range(4):
        p.sync()
    out.append(("in a game that stands", score(p, "a")))
    p.run(2)
    out.append(("...and when it goes on", score(p, "a")))
    p.console("schedule clear t:again")
    off(p, "times")
    return out


def record(p) -> dict:
    parts = {"datapack_command": command, "datapack_places": places, "packs_reload": reload, "packs_functions": functions, "packs_formats": formats,
             "schedule_command": schedule, "schedule_time": times}
    began = time.time()
    found = {}
    for name, play in parts.items():
        if not p.only or name in p.only:
            found[name] = play(p)
            print(f"{name}: {time.time() - began:.1f} s so far", flush=True)
    return found
