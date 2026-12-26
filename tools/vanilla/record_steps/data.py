# SPDX-License-Identifier: GPL-3.0-or-later
"""/data (docs/conventions/commands.md, "/data"): every way of writing it on a storage with each of its errors, what each kind of node of a path
does, a player as its target, and what a text shows of data. `compare.py records_probe -k data`. (What a block entity and an entity of each
kind are behind a merge: data_kinds.py.)"""
import mcproto as mc
from record_steps.loot import words

PARTS = {"data_forms", "data_paths", "data_players", "data_texts", "data_computed"}

KEYS = ("a", "b", "c", "d", "e", "list", "s", "t", "ints", "bytes", "longs", "objs", "made", "deep", "text", "texts", "me", "n", "nested")


def record(p) -> dict:
    out: dict[str, list] = {part: p.steps(part) for part in PARTS}
    a, b = p.a, p.b
    it = "storage probe:data"

    def wants(part: str) -> bool:
        return not p.only or part in p.only

    def data(part: str, line: str, name: str = "", more: dict | None = None) -> None:
        out[part].append((name or line, {"said": p.said(a, "data " + line)} | (more or {})))

    def emptied() -> None:
        """The storage, as nobody has written it: a vanilla server's world has what the last run left in it."""
        mark = len(a.chat)
        for key in KEYS:
            a.send("chat_command", mc.mc_str(f"data remove {it} {key}"))
        for _ in range(40):
            p.sync()
            if len([m for m in a.said(mark) if m.get("translate") != "chat.type.admin"]) >= len(KEYS):
                break

    def forms() -> None:
        part = "data_forms"
        emptied()
        for n, line in enumerate((
                f"get {it}", f"merge {it} {{a:1,b:{{c:[1,2]}},s:'some text',ints:[I;1,2]}}", f"merge {it} {{a:1}}", f"merge {it} {{}}", f"get {it}", f"get {it} a", f"get {it} a 2.5",
                f"get {it} a -1", f"get {it} a 1e300", f"get {it} b", f"get {it} b.c", f"get {it} ints", f"get {it} s", f"get {it} s 1", f"get {it} nope", f"get {it} b.nope.x", f"get {it} b.c[]",
                f"get {it} {{a:1}}", f"get {it} {{a:2}}", f"get {it}  1", f"modify {it} b.c append value 3", f"modify {it} b.c prepend value 0", f"modify {it} b.c insert 1 value 9",
                f"modify {it} b.c insert -1 value 8", f"modify {it} b.c insert -9 value 8", f"modify {it} b.c insert 99 value 8", f"modify {it} b.c insert x value 8", f"modify {it} a append value 1",
                f"modify {it} b append value 1", f"modify {it} ints append value 7b", f"modify {it} ints append value 'x'", f"modify {it} d append value 1", f"modify {it} d append from {it} nope",
                f"modify {it} d append from {it} b.c[]", f"modify {it} b merge value {{x:1}}", f"modify {it} b merge value {{x:1}}", f"modify {it} b merge value 1", f"modify {it} a merge value {{x:1}}",
                f"modify {it} e merge from {it} b", f"modify {it} t set value {{q:1b}}", f"modify {it} t set value {{q:1b}}", f"modify {it} t set value {{q:1}}", f"modify {it} t set from {it}",
                f"modify {it} t set from {it} b.c[0]", f"modify {it} t set from {it} b.c[]", f"modify {it} t set string {it} s", f"modify {it} t set string {it} s 5", f"modify {it} t set string {it} s -4",
                f"modify {it} t set string {it} s 0 4", f"modify {it} t set string {it} s 1 -1", f"modify {it} t set string {it} s 9 9", f"modify {it} t set string {it} s 10", f"modify {it} t set string {it} s 3 2",
                f"modify {it} t set string {it} s 0 99", f"modify {it} t set string {it} a", f"modify {it} t set string {it} b", f"modify {it} t set string {it}", f"modify {it} list append string {it} b.c[]",
                f"modify {it} made[0] set value 1", f"get {it} made", f"modify {it} made[{{x:1}}].y set value 2", f"get {it} made", f"remove {it} b.c[0]", f"remove {it} b.c[]", f"remove {it} b.c[]",
                f"remove {it} b", f"remove {it} b", f"remove {it} {{a:1}}", f"get {it}", "get storage probe:nobody", "modify storage probe:nobody x[0] set value 1", "get storage probe:nobody",
                "get storage", "get storage Upper:case", "merge storage probe:data", "merge storage probe:data [1]", "modify storage probe:data", "modify storage probe:data a", "modify storage probe:data a set",
                "modify storage probe:data a set value", "modify storage probe:data a set from", "modify storage probe:data a..b set value 1", "modify storage probe:data a swap value 1", "remove storage probe:data")):
            data(part, line, f"{n}: {line}")
        out[part].append(("who is no operator", {"said": p.said(b, f"data get {it}")}))
        emptied()

    def paths() -> None:
        """What each kind of node finds, makes, sets and takes away."""
        part = "data_paths"
        emptied()
        begins = "{objs:[{s:0,v:1},{s:1,v:1},{s:1}],ints:[I;1,2,3],bytes:[B;1b,2b],longs:[L;5L],list:[[1],[2,3],[]],n:5,nested:{a:{b:1}}}"
        nodes = ("n", "nested.a", "nested.a.b", "nested.x.y", "objs[0]", "objs[-1]", "objs[9]", "objs[]", "objs[{s:1}]", "objs[{s:7}]", "objs[{s:1}].v", "objs[{s:7}].v", "objs[].v", "ints[1]", "ints[]", "bytes[0]",
                 "longs[]", "list[]", "list[][]", "list[][0]", "nested{a:{b:1}}", "nested{a:{b:1}}.z", "nested{a:{b:2}}.z", "nested{a:{}}.a", "{n:5}", "{n:5}.n", "{n:6}.n", '"n"', "'nested'.\"a\"", "n.x", "n[0]")
        for how, what in (("set value 7", "set"), ("set value {k:1}", "set a compound"), ("append value 4", "append"), ("merge value {m:1}", "merge")):
            for node in nodes:
                p.console(f"data merge {it} {begins}")
                said = p.said(a, f"data modify {it} {node} {how}")
                out[part].append((f"{what}: {node}", {"said": said, "then": p.said(a, f"data get {it}")}))
                emptied()
        for node in nodes:
            p.console(f"data merge {it} {begins}")
            said = p.said(a, f"data remove {it} {node}")
            out[part].append((f"remove: {node}", {"said": said, "then": p.said(a, f"data get {it}")}))
            emptied()

    def players() -> None:
        part = "data_players"
        for line in (f"merge entity {b.name} {{Health:3f}}", f"merge entity {b.name} {{}}", f"remove entity {b.name} Health", f"remove entity {b.name} Nothing", f"modify entity {b.name} Health set value 1f",
                     f"get entity {b.name} Health", f"get entity {b.name} Health 10", "merge entity @a {a:1}", "merge entity @e[type=pig] {a:1}", "merge entity @e[type=pig,limit=1] {a:1}", "get entity Nobody",
                     f"modify {it} a set from entity {b.name} Health", f"modify {it} s set string entity {b.name} Dimension 10", f"get {it}"):
            data(part, line, line.replace(b.name, "B"))
        emptied()

    def texts() -> None:
        part = "data_texts"
        emptied()
        p.console(f"data merge {it} {{n:5,s:'x',list:[1,2b],text:{{text:'T',color:'red'}},texts:['p',{{text:'q',bold:1b}},7],me:{{nbt:'n',storage:'probe:data'}},nested:{{a:{{b:'\"'}}}}}}")
        p.console(f"setblock {p.w(4, 0, 2)} chest")
        p.console(f"summon armor_stand {p.w(6, 0, 3)} {{Tags:[it],CustomName:'Stand'}}")
        p.run(1)
        for n, text in enumerate((
                "{nbt:'n',storage:'probe:data'}", "{nbt:'n',storage:'probe:data',plain:true}", "{nbt:'nested',storage:'probe:data'}", "{nbt:'nested',storage:'probe:data',plain:true}",
                "{nbt:'list[]',storage:'probe:data'}", "{nbt:'list[]',storage:'probe:data',separator:{text:'+',color:'red'}}", "{nbt:'text',storage:'probe:data',interpret:true}",
                "{nbt:'text',storage:'probe:data',interpret:true,color:'blue',extra:['!']}", "{nbt:'texts[]',storage:'probe:data',interpret:true}", "{nbt:'me',storage:'probe:data',interpret:true}",
                "{nbt:'nope',storage:'probe:data'}", "{nbt:'n',storage:'no:body'}", f"{{nbt:'id',block:'{p.w(4, 0, 2)}'}}", f"{{nbt:'id',block:'{p.w(4, 5, 2)}'}}", "{nbt:'CustomName',entity:'@e[tag=it]'}",
                "{nbt:'CustomName',entity:'@e[tag=nobody]'}", "{selector:'@e[tag=it]'}", "{selector:'@e[tag=nobody]'}", "{selector:'@a[limit=2,sort=arbitrary]',separator:'/'}", "{selector:'@a[limit=2,sort=arbitrary]'}",
                "{translate:'%s and %s',with:[{selector:'@s'},{nbt:'n',storage:'probe:data'}]}", "{text:'a',hover_event:{action:'show_text',value:{nbt:'n',storage:'probe:data'}}}",
                "{selector:'@x'}", "{nbt:'a..b',storage:'probe:data'}", "{nbt:'a',storage:'probe:data',plain:1b,interpret:1b}", "{nbt:'a'}")):
            said = p.said(a, f"tellraw @s {text}")
            # (What is wrong with a component vanilla says in DataFixerUpper's words, which are not repeated here.)
            wrong = "argument.component.invalid" in str(said)
            out[part].append((f"{n}: {text}".replace(p.w(4, 0, 2), "there").replace(p.w(4, 5, 2), "nowhere"), {"said": "no component" if wrong else said}))
        p.console("kill @e[type=!player]")
        p.run(22)
        p.console(f"setblock {p.w(4, 0, 2)} air")
        emptied()

    def computed() -> None:
        """`modify ... compute`: a number of each kind, of each context, in each way, and what is wrong with one."""
        part = "data_computed"
        emptied()
        p.console(f"setblock {p.w(4, 0, 2)} oak_log")
        p.console(f"summon armor_stand {p.w(6, 0, 3)} {{Tags:[it]}}")
        p.run(1)
        log = "{type:conditional,condition:{type:match_block,blocks:'#logs'},on_true:1,on_false:2}"
        for n, line in enumerate(("n set compute default integer 7", "n set compute default integer +7", "n set compute default integer +7", "n set compute default integer {type:add,inputs:[1,2,{type:mul,inputs:[3,4]}]}",
                                  "n set compute default float +2.5", "n set compute default float {type:constant,value:-0.0}", "n set compute default integer {type:div,left:1,right:0}", "n set compute default float {type:div,left:1,right:0}",
                                  "n set compute default float {type:mul,inputs:[1e30,1e30]}", "n set compute default integer +1e20", "list append compute default integer +1", "list append compute default float +1",
                                  "list prepend compute default integer +0", "list insert 1 compute default integer +5", "list insert 9 compute default integer +5", "list merge compute default integer +5", "n append compute default integer +5",
                                  "ints[0] set compute default integer +5", f"n set compute block {p.w(4, 0, 2)} integer {log}", f"n set compute block {p.w(4, 1, 2)} integer {log}", f"n set compute block {p.w(4, 1, 2)} float {log}",
                                  "n set compute block 30000000 0 0 integer +1", "n set compute entity @e[tag=it,limit=1] integer +4", "n set compute entity @e[tag=nobody,limit=1] integer +1", "n set compute entity @a integer +1",
                                  "n set compute default integer minecraft:brewing/uses_default", "n set compute default float minecraft:cooking/fast_speed_multiplier", "n set compute default integer nonsense",
                                  "n set compute", "n set compute default", "n set compute default integer", "n set compute default float +2.5 10")):
            out[part].append((f"{n}: {line}".replace(p.w(4, 0, 2), "there").replace(p.w(4, 1, 2), "above"), {"said": words(p.said(a, f"data modify {it} {line}")), "then": p.said(a, f"data get {it}")}))
        p.console("kill @e[type=!player]")
        p.run(22)
        p.console(f"setblock {p.w(4, 0, 2)} air")
        emptied()

    for part, play in (("data_computed", computed), ("data_forms", forms), ("data_paths", paths), ("data_players", players), ("data_texts", texts)):
        if wants(part):
            play()
    return out
