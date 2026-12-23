# SPDX-License-Identifier: GPL-3.0-or-later
"""Advancements: each of them as a client is sent it; which of a tree are shown with one of it made; every way of writing /advancement and
what comes of it; a selector that asks for them; what somebody is told who dies, goes to another dimension, leaves and comes back; the tab.

Where one lies among its siblings is each run's own on a vanilla server (AdvancementNode keeps them in a set by their addresses): of its
place there is only how far to the right it is, and what a command gives of those below one is read in the order of their names (made).
What a player makes by itself - the crafting table's recipe in its first tick, the biome it
stands in - comes in no loop that two servers have in common: a step looks at the tree it is about."""
import itertools

import mcproto as mc

PARTS = {"advancement_table", "advancement_shown", "advancement_command", "advancement_selector", "advancement_kept", "advancement_tab"}
TREES = ("story", "nether", "end", "adventure", "husbandry", "recipes")


def of(tree: str, names) -> set:
    return {name for name in names if name.startswith(f"minecraft:{tree}/")}


def has(c, tree: str) -> dict:
    """What its client has of a tree, and whether it is done with each."""
    return {name: c.advancement_done(name) for name in of(tree, c.advancements)}


def told(c, mark: int, tree: str) -> list:
    """The packets since then that had anything of a tree in them, and what."""
    out = []
    for packet in c.advancement_packets[mark:]:
        about = {what: of(tree, packet[what]) for what in ("added", "removed", "progress")}
        if any(about.values()):
            out.append(about | {"progress": {name: packet["progress"][name] for name in about["progress"]}, "reset": packet["reset"], "show": packet["show"]})
    return out


def made(p, c, mark: int) -> list:
    """Who has made which, in the order in which everybody reads it - but that those right below one, each with its own behind it, go by their
    names: a vanilla server comes to them in another order after each start (AdvancementCommands.addChildren, over AdvancementNode.children).
    An order that no such walk has stays as it came: `everything` goes by id - and a mistake is to be seen."""
    said = [m[1] for m in c.chat[mark:] if m[0] == "system" and isinstance(m[1], dict) and str(m[1].get("translate")).startswith("chat.type.advancement.")]
    parents = {name: it["parent"] for client in (p.a, p.b) for name, it in client.advancements.items()}

    def path(message: dict) -> tuple:           # from the root of its tree down to it, which is "advancements.story.mine_stone.title"
        title = message["with"][1]["with"][0]["translate"]
        way = ["minecraft:" + title.removeprefix("advancements.").removesuffix(".title").replace(".", "/", 1)]
        while parents.get(way[0]):
            way.insert(0, parents[way[0]])
        return tuple(way)

    def by_name(walk: list, depth: int) -> list:
        below: dict[str, list] = {}
        last = None
        for one in walk:
            name = one[0][depth]
            if name != last and name in below or len(one[0]) == depth + 1 and below.get(name):
                raise LookupError               # (it comes back to what it had left, or to one behind what is below that)
            below.setdefault(last := name, []).append(one)
        return [one for name in sorted(below) for own in [len(below[name][0][0]) == depth + 1]
                for one in below[name][:own] + by_name(below[name][own:], depth + 1)]

    out = []
    for _, group in itertools.groupby(said, lambda message: str(message["with"][0])):
        walk, top = [(path(message), message) for message in group], 0
        while top + 1 < len(walk) and len(walk[top + 1][0]) < len(walk[top][0]) and walk[top][0][:len(walk[top + 1][0])] == walk[top + 1][0]:
            top += 1                            # (first those above the one that was named, from its parent up)
        try:
            walk[top:] = by_name(walk[top:], 0)
        except LookupError:
            pass
        out += [message for _, message in walk]
    return out


def slid_in(c, mark: int) -> list:
    return [name for what, name in c.toasts[mark:] if what == "advancement"]


def points(c) -> int:
    return c.xp[1] if c.xp else 0


def forget(p) -> None:
    """Both are as they came: what their first tick gives them they are given again."""
    for line in ("recipe take @a *", "advancement revoke @a everything", "experience set @a 0 levels", "experience set @a 0 points"):
        p.console(line)
    p.sync()


def suggested(p, line: str) -> list:
    """What the server offers for the end of a line: from where, how much of it that would replace, and what."""
    mark = len(p.a.log)
    p.a.send("command_suggestion", mc.varint(7) + mc.mc_str(line))
    p.sync()
    out = []
    for name, raw in p.a.log[mark:]:
        if name == "command_suggestions":
            r = mc.Reader(bytes.fromhex(raw))
            r.varint()
            out.append((r.varint(), r.varint(), [(r.str(), r.bool())[0] for _ in range(r.varint())]))
    return out


def table(p) -> None:
    """All of them at once: what each is, how many packets that takes, what they give."""
    steps, c = p.steps("advancement_table"), p.b
    p.console("gamerule minecraft:show_advancement_messages false")
    mark, before = len(c.advancement_packets), points(c)
    p.console(f"advancement grant {c.name} everything")
    p.sync()
    steps.append(("how many there are, and what they give", {
        "advancements": len(c.advancements), "points": points(c) - before, "ways to make what it knows": len(c.book),
        "packets": [{what: len(packet[what]) for what in ("added", "removed", "progress")} | {"reset": packet["reset"], "show": packet["show"]}
                    for packet in c.advancement_packets[mark:]]}))
    right = {name: at[0] for packet in c.advancement_packets for name, at in packet["at"].items()}
    for tree in TREES:
        steps.append((tree, {name: c.advancements[name] | {"steps to the right": right[name]} for name in of(tree, c.advancements)}))
    p.console(f"advancement revoke {c.name} everything")
    p.sync()
    steps.append(("all taken away", {tree: has(c, tree) for tree in TREES}))


def shown(p) -> None:
    """Each that has a display made by itself, and taken away again: what is there of its tree."""
    steps, c = p.steps("advancement_shown"), p.b
    p.console("gamerule minecraft:show_advancement_messages false")
    p.console(f"advancement grant {c.name} everything")
    p.sync()
    names = sorted(name for name, it in c.advancements.items() if it["display"])
    p.console(f"advancement revoke {c.name} everything")
    p.sync()
    for name in names:
        tree = name.removeprefix("minecraft:").split("/")[0]
        p.console(f"advancement grant {c.name} only {name}")
        there = has(c, tree)
        p.console(f"advancement revoke {c.name} only {name}")
        steps.append((name, {"with it": there, "without": has(c, tree)}))


def command(p) -> None:
    """Every way of writing it: what is answered, and what each of the two is told of the tree, has of it, reads in the chat and sees
    sliding in. ({b}: the second client's name. A step is called what was typed, behind its number: some lines are typed twice.)"""
    steps = p.steps("advancement_command")
    p.console("gamerule minecraft:show_advancement_messages true")

    def says(line: str, tree: str = "story", who=None) -> None:
        marks = [(c, len(c.advancement_packets), len(c.chat), len(c.toasts), points(c)) for c in (p.a, p.b)]
        out = {"said": p.said(who or p.a, "advancement " + line.format(b=p.b.name))}
        p.sync()
        for c, packets, chat, toasts, had in marks:
            out[p.names[c.name]] = {"is told": told(c, packets, tree), "has": has(c, tree), "reads": made(p, c, chat), "slides in": slid_in(c, toasts),
                                    "points": points(c) - had}
        steps.append((f"{len(steps) + 1}. {line}", out))

    for line in ("grant {b} only story/root", "grant {b} only minecraft:story/root",                    # one, which it has then
                 "grant @a only story/root", "grant @a only story/root",                                # ...two, of whom one has it; both
                 "grant {b} only story/mine_stone",
                 # one criterion of four of which any is enough; again; another; for two of whom one has that; and away with them
                 "grant {b} only story/shiny_gear diamond_boots", "grant {b} only story/shiny_gear diamond_boots",
                 "grant {b} only story/shiny_gear diamond_helmet", "grant @a only story/shiny_gear diamond_helmet",
                 "revoke {b} only story/shiny_gear diamond_boots", "revoke {b} only story/shiny_gear diamond_boots",
                 "revoke @a only story/shiny_gear diamond_boots", "revoke @a only story/shiny_gear diamond_helmet",
                 "grant {b} only story/obtain_armor", "revoke {b} only story/obtain_armor", "revoke {b} only story/obtain_armor",
                 # up to one, from one on, through one: for one player and for two, given and taken, and where there is nothing to be done
                 "grant {b} until story/mine_diamond", "grant {b} from story/form_obsidian", "grant {b} through story/smelt_iron",
                 "grant {b} through story/smelt_iron", "grant @a through story/enter_the_nether", "grant @a through story/enter_the_nether",
                 "revoke {b} from story/enter_the_nether",
                 "revoke {b} until story/lava_bucket", "revoke {b} through story/iron_tools", "revoke {b} through story/iron_tools",
                 "revoke @a through story/enter_the_nether", "revoke @a through story/enter_the_nether"):
        says(line)
    # A hidden challenge with a reward, twice; a goal; two lists of criteria; one that is begun before it is shown; those of recipes.
    # (The root of its tree not made, nobody is shown how many biomes they have seen: that goes on by itself.)
    for tree, lines in (("adventure", ("grant {b} only adventure/arbalistic", "revoke {b} only adventure/arbalistic", "grant {b} only adventure/arbalistic",
                                       "grant {b} only adventure/salvage_sherd desert_well", "grant {b} only adventure/salvage_sherd has_sherd")),
                        ("nether", ("grant {b} only nether/create_full_beacon",)),
                        ("husbandry", ("grant {b} only husbandry/balanced_diet apple", "grant {b} only husbandry/root",
                                       "grant {b} only husbandry/balanced_diet beef")),
                        ("recipes", ("grant {b} only recipes/building_blocks/oak_planks", "grant {b} only recipes/building_blocks/birch_planks has_logs",
                                     "grant {b} only recipes/root"))):
        for line in lines:
            says(line, tree)
    # What there is not, what is no name, what is not whole, whom it may not be about, who may not.
    for line in ("grant {b} only story/none", "grant {b} only story/none anything", "grant @a[name=nobody] only story/none",
                 "grant {b} only story/root nothing at all", "revoke {b} only recipes/root nothing", "grant {b} only story/Root",
                 "grant {b} sometimes story/root", "grant {b} only", "grant {b}", "grant @e only story/root"):
        says(line)
    says("grant {b} only story/root", who=p.b)

    # (Of all of them what is told is in the part advancement_table: here it is who reads what, in which order.)
    p.console("advancement revoke @a everything")
    for line in ("grant @s everything", "grant @s everything", "revoke @s everything", "grant @a everything", "revoke @a everything"):
        says(line, "end")
    p.console("gamerule minecraft:show_advancement_messages false")
    says("grant {b} only story/mine_stone")
    p.console("gamerule minecraft:show_advancement_messages true")

    for line in ("grant @s only ", "grant @s only story/", "grant @s only mine_", "grant @s until minecraft:end/e", "revoke @s from nothing",
                 "grant @s only story/shiny_gear ", "grant @s only story/shiny_gear dia", "grant @s only story/shiny_gear boots",
                 "revoke @s only adventure/salvage_sherd ruin",
                 "grant @s only adventure/adventuring_time old", "grant @s only adventure/adventuring_time minecraft:old", "grant @s only story/none a",
                 "grant @s ", "grant @s everything "):
        steps.append((f"suggested for {line!r}", {"answers": suggested(p, "/advancement " + line)}))


def selector(p) -> None:
    """@a[advancements=...], by whom it names: B has the first two of a tree, and one of forty criteria."""
    steps, b = p.steps("advancement_selector"), p.b.name
    p.console("gamerule minecraft:show_advancement_messages false")
    p.console(f"advancement grant {b} until story/mine_stone")
    p.console(f"advancement grant {b} only husbandry/balanced_diet apple")

    def names(selected: str) -> None:
        steps.append((selected, {"said": p.said(p.a, f"experience add {selected} 0 points")}))

    for options in ("{story/root=true}", "{story/root=false}", "{minecraft:story/root=true}", "{:story/root=true}",
                    "{story/mine_stone=true,story/root=true}", "{story/root=true,story/upgrade_tools=true}",
                    "{story/root=true,story/upgrade_tools=false}", "{story/upgrade_tools=false}",
                    "{husbandry/balanced_diet=false}", "{husbandry/balanced_diet={apple=true}}", "{husbandry/balanced_diet={apple=false}}",
                    "{husbandry/balanced_diet={apple=true,beef=false}}", "{husbandry/balanced_diet={apple=true,beef=true}}",
                    "{husbandry/balanced_diet={apple=true,apple=false}}", "{story/root=true,story/root=false}",
                    "{story/root={crafting_table=true},story/root=false}", "{story/none=true}", "{story/none=false}", "{story/none={}}",
                    "{story/none={a=false}}", "{story/root={}}", "{story/root={none=true}}", "{story/root={none=false}}", "{}", "{ }",
                    " { story/root = true , story/mine_stone = { get_stone = true } } ", "{story/root=true story/mine_stone=true}",
                    '{story/root="true"}', "{story/root='false'}", "{story/root=TRUE}", "{story/root=perhaps}", '{story/root=""}', "{story/root=}",
                    "{story/root}", "{story/root=true", "{story/root={a=true", "{story/root={a}}", "{story/root={a=}}",
                    "{story/root={minecraft:plains=true}}", "{story/root=true,}",
                    "{story/root=true, }", "{,}", "{=true}", "{Story=true}", "{a:b:c=true}", "true", "", "!{story/root=true}", "{},advancements={}",
                    "{story/root=true},advancements={story/root=true}"):
        names(f"@a[advancements={options}]")
    names("@e[advancements={story/root=true}]")
    names("@e[advancements={}]")
    names("@s[advancements={story/root=false}]")
    names("@s[advancements={story/root=true}]")
    names("@p[advancements={story/root=true}]")


def kept(p) -> None:
    """What is told again, and what is not: to who dies and lives again, goes to another dimension and comes back, leaves and joins."""
    steps = p.steps("advancement_kept")
    p.console("gamerule minecraft:show_advancement_messages false")
    c = p.third("maker")

    def tells(name: str, mark: int, tab: int, **more) -> None:
        """(Of the nether there is no progress here: which biome it stands in is a world's own.)"""
        steps.append((name, {"story": told(c, mark, "story"), "husbandry": told(c, mark, "husbandry"), "tabs": c.tab_packets[tab:],
                             "nether": [{what: of("nether", packet[what]) for what in ("added", "removed")} for packet in c.advancement_packets[mark:]
                                        if of("nether", packet["added"]) or of("nether", packet["removed"])],
                             "begins anew": any(packet["reset"] for packet in c.advancement_packets[mark:]),
                             "has": has(c, "story") | has(c, "nether") | has(c, "husbandry"), **more}))

    def arrives(before: int) -> None:
        """It is in a level that has been made anew for its client, which has its chunks and says so."""
        for _ in range(100):
            if len(c.respawns) > before:
                break
            p.sync()
        p.sync()
        p.lock.chunks(c)
        c.send("player_loaded")
        p.sync()

    tells("comes", 0, 0)
    mark = len(c.advancement_packets)
    p.console(f"advancement grant {c.name} until story/mine_stone")
    p.console(f"advancement grant {c.name} only husbandry/balanced_diet apple")
    c.open_tab("minecraft:story/root")
    p.sync()
    tells("makes two, begins one that it is not shown, and opens a tab", mark, 0)

    mark, tab, lives = len(c.advancement_packets), len(c.tab_packets), len(c.respawns)
    p.console(f"kill {c.name}")
    p.run(25)
    p.console(f"advancement grant {c.name} only story/upgrade_tools")
    p.sync()
    tells("dies, and is given one when it is gone", mark, tab)
    c.send("client_command", mc.varint(0))              # PERFORM_RESPAWN
    arrives(lives)
    c.open_tab("minecraft:story/root")
    p.sync()
    tells("lives again, and opens the same tab", mark, tab)

    for where, line in (("the nether", "execute in minecraft:the_nether run tp {} 8.5 200 8.5"),
                        ("the overworld", "execute in minecraft:overworld run tp {} " + p.w(0, 0, 0))):
        mark, tab, levels = len(c.advancement_packets), len(c.tab_packets), len(c.respawns)
        p.console(line.format(c.name))
        arrives(levels)
        c.open_tab("minecraft:story/root")
        p.sync()
        tells(f"goes to {where}", mark, tab)

    for again in ("once", "twice"):
        p.gone(c)
        c = p.third("maker")
        times = [when for packet in c.advancement_packets for name in of("story", packet["progress"]) for when in packet["progress"][name].values() if when]
        tells(f"has left {again}", 0, 0,
              **{"when, in whole seconds": bool(times) and all(when % 1000 == 0 for when in times), "slides in": slid_in(c, 0)})
        c.open_tab("minecraft:story/root")
        p.sync()
        steps.append((f"has left {again}, and opens the tab", {"tabs": list(c.tab_packets)}))
    p.gone(c)


def tab(p) -> None:
    """What the advancements screen says of itself, and what is answered."""
    steps, c = p.steps("advancement_tab"), p.third("reader")
    for name, tabs in (("a root", ["story/root"]), ("...the same", ["minecraft:story/root"]), ("another", ["end/root"]),
                       ("two at once", ["nether/root", "adventure/root"]), ("there and back at once", ["nether/root", "adventure/root"]),
                       ("one that there is not", ["story/none"]), ("...of another namespace", ["a:story/root"]), ("what is no root", ["story/mine_stone"]),
                       ("...another", ["story/smelt_iron"]), ("the root of the recipes", ["recipes/root"]), ("a root again", ["husbandry/root"]),
                       ("the root of the recipes, from that", ["recipes/root"])):
        mark = len(c.tab_packets)
        for one in tabs:
            c.open_tab(one)
        p.sync()
        steps.append((name, {"is told": c.tab_packets[mark:]}))
    c.open_tab("story/root")
    p.sync()
    mark = len(c.tab_packets)
    c.close_advancements()
    p.sync()
    c.open_tab("story/root")
    p.sync()
    steps.append(("shut, and opened where it was", {"is told": c.tab_packets[mark:]}))
    p.gone(c)


def record(p) -> dict:
    for part, play in (("advancement_table", table), ("advancement_shown", shown), ("advancement_command", command), ("advancement_selector", selector),
                       ("advancement_kept", kept), ("advancement_tab", tab)):
        if not p.only or part in p.only:
            forget(p)
            play(p)
    forget(p)
    p.console("gamerule minecraft:show_advancement_messages true")
    return {part: p.steps(part) for part in PARTS if p.steps(part)}
