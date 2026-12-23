# SPDX-License-Identifier: GPL-3.0-or-later
# Advancements: what a player's client is told of them, what one gives, /advancement, a selector that asks for them
# (docs/conventions/records.md, "Advancements").
#
# Whoever is there makes some without anybody's doing - the crafting table's recipe in its first tick, the biome it stands in -, so a
# scenario looks at the tree it is about (_advancements_of, _advancements_told), and never at how many packets came. Who has made which
# is no answer to a command: Client.said() passes over it, and it is read from Client.chat (_advancements_made).

# What its first tick gives whoever joins (`tick`: unlock_right_away), and the root of the recipes' with it, which nobody makes.
ADVANCEMENTS_AT_ONCE = {"minecraft:recipes/decorations/crafting_table", "minecraft:recipes/root"}


def _advancements_start(srv: Server) -> tuple:
    """Alice, an operator, and Bob, whom the advancements are given to."""
    a, b = srv.client(), srv.client()
    join(a, "Alice"), join(b, "Bob")
    a.expect("player_info_update")
    for c in (a, b):
        c.send("player_loaded")
    settle(a, b)
    make_op(srv, a, "Alice")
    return a, b


def _advancements_made(c: Client, mark: int) -> list:
    """Who has made which, as it was said to everybody since `mark` of its chat."""
    return [m[1] for m in c.chat[mark:] if m[0] == "system" and isinstance(m[1], dict) and str(m[1].get("translate")).startswith("chat.type.advancement.")]


def _advancements_rest(*clients: Client, ticks: int = 4) -> None:
    """So many ticks pass: settle(), but that what else comes - a chunk of the level somebody has just gone to is lit - is passed over."""
    for _ in range(ticks):
        pass_ticks(clients, lambda _: True)


def _advancements_say(c: Client, line: str, *others: Client) -> dict:
    """/advancement, and the one thing it answers - some loops later, if it is about somebody in another dimension. What comes of it
    has come by then, to `others` too."""
    mark = len(c.chat)
    c.send("chat_command", mc.mc_str("advancement " + line))
    pass_ticks((c, *others), lambda _: c.said(mark))
    _advancements_rest(c, *others)
    (answer,) = c.said(mark)
    return answer


def _advancement(key: str, color: str = "green") -> dict:
    """Advancement.name: the title in brackets, in the colour of its frame; pointed at, it shows itself so, and below it what it asks for."""
    title = tr(f"advancements.{key}.title")
    shows = title | {"color": color, "extra": ["\n", tr(f"advancements.{key}.description")]}
    return tr("chat.square_brackets", title | {"hover_event": {"action": "show_text", "value": shows}}) | {"color": color}


def _advancement_made(name: str, key: str, frame: str = "task") -> dict:
    """AdvancementType.createAnnouncement."""
    return tr("chat.type.advancement." + frame, player_name(name), _advancement(key, "dark_purple" if frame == "challenge" else "green"))


def _advancements_of(c: Client, tree: str) -> dict:
    """What its client has of a tree, and whether it is done with each."""
    return {name.split("/", 1)[1]: c.advancement_done(name) for name in c.advancements if name.startswith(f"minecraft:{tree}/")}


def _advancements_told(c: Client, mark: int, tree: str) -> list:
    """The packets since `mark` that were about a tree: which of it each added, which it took away, of which it said how far they are -
    and whether what is done may slide in at the corner of the screen. (None of them begins anew but the first of all: that is for who comes
    to the server.)"""
    told = []
    for packet in c.advancement_packets[mark:]:
        assert not packet["reset"] or packet is c.advancement_packets[0], packet
        added, removed, progress = ({name.split("/", 1)[1] for name in packet[what] if name.startswith(f"minecraft:{tree}/")}
                                    for what in ("added", "removed", "progress"))
        if added or removed or progress:
            told.append((added, removed, progress, packet["show"]))
    return told


def _advancements_slid_in(c: Client) -> list:
    return [name.removeprefix("minecraft:") for what, name in c.toasts if what == "advancement"]


@test()
def advancements_are_told_and_announced(srv: Server):
    """PlayerAdvancements.award, flushDirty: with the root of a tree a client is sent it and the two below it, how far it is with each -
    when, to the millisecond - and where they lie. A root is said to nobody and slides in on no screen, as its display has it; the next
    one does both, everybody reads who made it, and one more is there to be seen. Whoever typed the command reads that first and the answer
    behind it, and her client is told nothing of the tree."""
    a, b = _advancements_start(srv)
    mark, tell, hear = len(b.advancement_packets), len(a.chat), len(b.chat)
    began = time.time() * 1000
    bob, three = player_name("Bob"), {"root", "mine_stone", "upgrade_tools"}
    assert _advancements_say(a, "grant Bob only story/root", b) == tr("commands.advancement.grant.one.to.one.success", _advancement("story.root"), bob)
    assert _advancements_told(b, mark, "story") == [(three, set(), three, True)], b.advancement_packets[mark:]
    assert _advancements_of(b, "story") == {"root": True, "mine_stone": False, "upgrade_tools": False}
    root = b.advancements["minecraft:story/root"]
    assert root == {"parent": None, "requirements": [["crafting_table"]], "telemetry": True, "criteria": {"crafting_table": True}, "display": {
        "title": tr("advancements.story.root.title"), "description": tr("advancements.story.root.description"), "icon": plain("kGrassBlock"),
        "frame": "task", "background": "minecraft:gui/advancements/backgrounds/stone", "toast": False, "hidden": False}}, root
    assert b.advancements["minecraft:story/mine_stone"]["parent"] == "minecraft:story/root"
    (packet,) = [p for p in b.advancement_packets[mark:] if "minecraft:story/root" in p["added"]]
    when = packet["progress"]["minecraft:story/root"]["crafting_table"]
    assert began - 50 <= when <= time.time() * 1000 + 1, (began, when)       # (one reading of the clock serves a whole loop)
    assert packet["progress"]["minecraft:story/mine_stone"] == {"get_stone": None}
    # TreeNodePosition: a step to the right for each below another, and an only child as high as who is above it.
    lies = [packet["at"]["minecraft:story/" + name] for name in ("root", "mine_stone", "upgrade_tools")]
    assert [x for x, _ in lies] == [0.0, 1.0, 2.0] and len({y for _, y in lies}) == 1, lies
    assert _advancements_made(a, tell) == _advancements_made(b, hear) == [] == _advancements_slid_in(b)

    mark = len(b.advancement_packets)
    answer = _advancements_say(a, "grant Bob only minecraft:story/mine_stone", b)
    assert answer == tr("commands.advancement.grant.one.to.one.success", _advancement("story.mine_stone"), bob), answer
    assert _advancements_told(b, mark, "story") == [({"smelt_iron"}, set(), {"mine_stone", "smelt_iron"}, True)], b.advancement_packets[mark:]
    assert _advancements_slid_in(b) == ["story/mine_stone"]
    made = _advancement_made("Bob", "story.mine_stone")
    assert _advancements_made(a, tell) == _advancements_made(b, hear) == [made], a.chat[tell:]
    assert [m[1] for m in a.chat[-2:]] == [made, answer], a.chat[-2:]
    assert not _advancements_told(a, 0, "story") and not _advancements_of(a, "story")


@test()
def advancements_by_every_way_of_naming_them(srv: Server):
    """AdvancementCommands: one, one of its criteria, up to one, from one on, through one - granted and revoked, for one player and for two.
    What is answered counts the advancements that were named, not those that changed; for how many players any did - one of them by its
    name -; and is an error where none did for anybody. What Bob has of the tree after each is what is above and below it. What there is
    not is said: a player first, then the advancement, then the criterion."""
    a, b = _advancements_start(srv)
    alice, bob, shiny = player_name("Alice"), player_name("Bob"), _advancement("story.shiny_gear")

    def says(line: str, key: str, *args, refused: bool = False) -> dict:
        """What it answers, and what Bob has then: which of the tree are done, and which are only there."""
        answer = tr(f"commands.advancement.{line.split()[0]}.{key}", *args)
        got = _advancements_say(a, line, b)
        assert got == (failure(answer) if refused else answer), (line, got)
        has = _advancements_of(b, "story")
        return {name for name in has if has[name]}, {name for name in has if not has[name]}

    to_iron = {"root", "mine_stone", "upgrade_tools", "smelt_iron"}
    below_iron = {"iron_tools", "lava_bucket", "obtain_armor", "mine_diamond", "form_obsidian", "deflect_arrow"}
    assert says("grant Bob until story/smelt_iron", "many.to.one.success", 4, bob) == (to_iron, below_iron)
    assert says("revoke Bob from story/iron_tools", "many.to.one.failure", 4, bob, refused=True) == (to_iron, below_iron)
    beyond = {"form_obsidian", "enter_the_nether", "cure_zombie_villager", "follow_ender_eye", "enter_the_end"}
    assert says("grant Bob from story/form_obsidian", "many.to.one.success", 5, bob) == (to_iron | beyond, below_iron - beyond)
    assert says("revoke Bob through story/enter_the_nether", "many.to.one.success", 10, bob) == (set(), set())
    assert says("revoke Bob through story/enter_the_nether", "many.to.one.failure", 10, bob, refused=True) == (set(), set())
    # One of its four is enough; another may be met behind it, and holds it when the first is taken away.
    above = to_iron | {"iron_tools", "mine_diamond"}
    assert says("grant Bob only story/shiny_gear diamond_boots", "criterion.to.one.success", "diamond_boots", shiny, bob) == ({"shiny_gear"}, above)
    says("grant Bob only story/shiny_gear diamond_boots", "criterion.to.one.failure", "diamond_boots", shiny, bob, refused=True)
    says("grant Bob only story/shiny_gear", "one.to.one.failure", shiny, bob, refused=True)
    says("grant Bob only story/shiny_gear diamond_helmet", "criterion.to.one.success", "diamond_helmet", shiny, bob)
    assert says("revoke Bob only story/shiny_gear diamond_boots", "criterion.to.one.success", "diamond_boots", shiny, bob) == ({"shiny_gear"}, above)
    # Of two of whom one has it: the other is named. Of two who both have it, or neither: how many there are.
    says("grant @a only story/shiny_gear", "one.to.one.success", shiny, alice)
    says("grant @a only story/shiny_gear", "one.to.many.failure", shiny, 2, refused=True)
    assert says("revoke @a only story/shiny_gear", "one.to.many.success", shiny, 2) == (set(), set())
    says("revoke @a only story/shiny_gear diamond_boots", "criterion.to.many.failure", "diamond_boots", shiny, 2, refused=True)
    says("grant @a only story/shiny_gear diamond_boots", "criterion.to.many.success", "diamond_boots", shiny, 2)
    says("grant @a until story/mine_stone", "many.to.many.success", 2, 2)
    says("grant @a until story/mine_stone", "many.to.many.failure", 2, 2, refused=True)

    for line, why in (("grant Carol only story/none", tr("argument.entity.notfound.player")),
                      ("grant Bob only story/none x", tr("advancement.advancementNotFound", "minecraft:story/none")),
                      ("revoke Bob only story/shiny_gear gold_boots", tr("commands.advancement.criterionNotFound", shiny, "gold_boots"))):
        assert _advancements_say(a, line, b) == failure(why), line
    assert run_command(b, "advancement grant Bob only story/root")["said"][0] == failure(tr("command.unknown.command"))   # (no operator)


@test()
def advancements_all_at_once(srv: Server):
    """/advancement grant ... everything: 1866, those of the recipes among them, in one packet of which nothing slides in (`show` is false) -
    but what there was to be told before it is told as ever. Everybody reads of each that is announced, which are all that have a display
    but the five roots, by what kind it is; and what they give comes with them: 3590 points of experience. All revoked, nothing is left -
    but what the next tick gives him, as it did when he came."""
    a, b = _advancements_start(srv)
    mark, tell, hear, bob = len(b.advancement_packets), len(a.chat), len(b.chat), player_name("Bob")
    a.send_together(("chat_command", mc.mc_str("advancement grant Bob only story/mine_stone")),
                    ("chat_command", mc.mc_str("advancement grant Bob everything")))
    settle(a, b)
    assert a.said(tell) == [tr("commands.advancement.grant.one.to.one.success", _advancement("story.mine_stone"), bob),
                            tr("commands.advancement.grant.many.to.one.success", 1866, bob)]
    assert len(b.advancements) == 1866 and all(b.advancement_done(name) for name in b.advancements)
    assert _advancements_slid_in(b) == ["story/mine_stone"]
    (quiet,) = [p for p in b.advancement_packets[mark:] if not p["show"]]
    # (All but those that were done before: that one, and what his first tick gave him.)
    assert set(b.advancements) - set(quiet["progress"]) == {"minecraft:story/mine_stone", "minecraft:recipes/decorations/crafting_table"}, len(quiet["progress"])
    made = [m["translate"].rsplit(".", 1)[1] for m in _advancements_made(b, hear)]
    assert {kind: made.count(kind) for kind in set(made)} == {"task": 86, "goal": 10, "challenge": 25}
    assert _advancements_made(a, tell) == _advancements_made(b, hear)
    assert b.xp[1] == 3590, b.xp

    assert _advancements_say(a, "revoke Bob everything", b) == tr("commands.advancement.revoke.many.to.one.success", 1866, bob)
    assert set(b.advancements) == ADVANCEMENTS_AT_ONCE, set(b.advancements)


@test()
def advancements_that_are_hidden_show_once_they_are_made(srv: Server):
    """A hidden one is not there with the others below what is done, nor is what stands behind it; made, it is there, and all above it
    with it (AdvancementVisibilityEvaluator). This one is a challenge: it is announced as one and gives 85 points. Revoked, all of them
    go, and it is paid for again when it is made again."""
    a, b = _advancements_start(srv)
    _advancements_say(a, "grant Bob only adventure/root", b)
    has = _advancements_of(b, "adventure")
    assert has["root"] and has.get("ol_betsy") is has.get("two_birds_one_arrow") is False, has
    assert not {"arbalistic", "voluntary_exile", "hero_of_the_village"} & set(has), has
    _advancements_say(a, "revoke Bob only adventure/root", b)
    assert not _advancements_of(b, "adventure")

    tell, hear = len(a.chat), len(b.chat)
    for points in (85, 170):
        _advancements_say(a, "grant Bob only adventure/arbalistic", b)
        assert _advancements_of(b, "adventure") == {"root": False, "ol_betsy": False, "arbalistic": True}
        assert b.xp[1] == points, b.xp
        _advancements_say(a, "revoke Bob only adventure/arbalistic", b)
        assert not _advancements_of(b, "adventure") and b.xp[1] == points
    made = [_advancement_made("Bob", "adventure.arbalistic", "challenge")] * 2
    assert _advancements_made(a, tell) == _advancements_made(b, hear) == made, b.chat[hear:]
    assert _advancements_slid_in(b) == ["adventure/arbalistic"] * 2


@test()
def advancements_that_are_not_shown_are_not_told_of(srv: Server):
    """How far a client is with an advancement that it does not have it is not told; when it is there, all of that is. From then on each
    criterion is told by itself, and one of forty makes nothing done."""
    a, b = _advancements_start(srv)
    mark, bob, diet = len(b.advancement_packets), player_name("Bob"), "minecraft:husbandry/balanced_diet"
    assert _advancements_say(a, "grant Bob only husbandry/balanced_diet apple", b) == tr(
        "commands.advancement.grant.criterion.to.one.success", "apple", _advancement("husbandry.balanced_diet", "dark_purple"), bob)
    assert not _advancements_told(b, mark, "husbandry")
    _advancements_say(a, "grant Bob only husbandry/root", b)
    ((added, removed, progress, show),) = _advancements_told(b, mark, "husbandry")
    assert {"root", "plant_seed", "balanced_diet"} <= added == progress and not removed and show
    eaten = b.advancements[diet]["criteria"]
    assert len(eaten) == 40 and [name for name in eaten if eaten[name]] == ["apple"] and not b.advancement_done(diet), eaten

    mark = len(b.advancement_packets)
    _advancements_say(a, "grant Bob only husbandry/balanced_diet beef", b)
    _advancements_say(a, "revoke Bob only husbandry/balanced_diet apple", b)
    assert _advancements_told(b, mark, "husbandry") == [(set(), set(), {"balanced_diet"}, True)] * 2, b.advancement_packets[mark:]
    eaten = b.advancements[diet]["criteria"]
    assert [name for name in eaten if eaten[name]] == ["beef"] and not _advancements_slid_in(b)


@test()
def advancements_slide_in_in_vanillas_order(srv: Server):
    """ClientAdvancements.update takes what is done in the order of a map: by the buckets of its hashes, and of two that share one whoever was
    awarded first - as smelt_iron and lava_bucket do, the one above the other. (PlayerAdvancements.progressChanged, and the packet's own.)"""
    a, b = _advancements_start(srv)
    _advancements_say(a, "grant Bob until story/lava_bucket", b)
    assert _advancements_slid_in(b) == ["story/smelt_iron", "story/lava_bucket", "story/mine_stone", "story/upgrade_tools"], b.toasts


@test()
def advancements_are_told_while_nothing_else_goes_on(srv: Server):
    """flushDirty is the end of ServerPlayer.tick, and a player ticks in a game that stands. Who is dead and out of the level does not, and
    waits for what it is given - but for `everything`, which the command tells itself (Action.perform): what waited first, and that slides
    in, then all the others at once, of which nothing does."""
    a, b = _advancements_start(srv)
    run_command(a, "tick freeze")
    _advancements_say(a, "grant Bob only story/mine_stone", b)
    assert _advancements_of(b, "story")["mine_stone"] and _advancements_slid_in(b) == ["story/mine_stone"]
    run_command(a, "tick unfreeze")

    run_command(a, "kill Bob")
    _advancements_rest(a, b, ticks=24)
    mark = len(b.advancement_packets)
    _advancements_say(a, "grant Bob only story/upgrade_tools", b)
    assert b.advancement_packets[mark:] == [], b.advancement_packets[mark:]
    assert _advancements_say(a, "grant Bob everything", b) == tr("commands.advancement.grant.many.to.one.success", 1866, player_name("Bob"))
    waited, everything = b.advancement_packets[mark:]
    assert waited["show"] and "minecraft:story/upgrade_tools" in waited["progress"] and not everything["show"], (waited, everything["show"])
    assert len(b.advancements) == 1866 and _advancements_slid_in(b) == ["story/mine_stone", "story/upgrade_tools"]
    mark = len(b.advancement_packets)
    come_back(b)
    b.send("player_loaded")
    _advancements_rest(a, b)
    assert b.advancement_packets[mark:] == [], b.advancement_packets[mark:]


@test()
def advancements_are_told_in_the_tick_that_makes_them(srv: Server):
    """ServerPlayer.tick: TICK, LEVITATION, a fall, a ride through lava - and flushDirty behind them. So the first packet of a newcomer, which
    begins anew, has in it what its first tick gives it; and who has risen fifty blocks is told of it with what everybody reads. (By way
    of the triggers: Game::Criteria.)"""
    a, b = _advancements_start(srv)
    for c in (a, b):
        first = c.advancement_packets[0]
        assert first["reset"] and set(first["added"]) == set(first["progress"]) == ADVANCEMENTS_AT_ONCE, first
        assert first["progress"]["minecraft:recipes/decorations/crafting_table"]["unlock_right_away"], first
    run_command(a, "effect give Bob minecraft:levitation 1000 0")
    mark, hear = len(b.advancement_packets), len(b.chat)
    a.send("chat_command", mc.mc_str(f"tp Bob {SPAWN[0]} {SPAWN[1] + 60} {SPAWN[2]}"))
    made = told = []
    for _ in range(200):
        # A ping is answered as a loop begins: what has come by then is whole loops, and whatever one of them says is there or is not.
        pass_ticks((b,), lambda _: True)
        made, told = _advancements_made(b, hear), _advancements_told(b, mark, "end")
        if made or told:
            break
    assert made == [_advancement_made("Bob", "end.levitate", "challenge")] and [("levitate" in progress) for _, _, progress, _ in told] == [True], (made, told)


@test()
def advancements_push_nothing_out_of_what_is_said(srv: Server):
    """Who is between two dimensions while something is said hears it where it arrives, once (what_everyone_hears_is_heard_on_the_way) - and
    does so when whoever said it has somebody granted everything behind it: a hundred and twenty-one lines of one loop (Game::said_log_).
    Bob keeps going to the nether and back, and Alice speaks a loop or some after he has left for home."""
    a, b = _advancements_start(srv)
    c = srv.client()
    join(c, "Carol")
    for client in (a, b):
        client.expect("player_info_update")
    c.send("player_loaded")
    settle(a, b, c)
    make_op(srv, b, "Bob")
    settle(a, b, c)
    a.mark_chat_read(), b.mark_chat_read()
    carol = player_name("Carol")
    for i in range(16):
        home, mark, tell, went = i % 2 == 1, len(b.chat), len(a.chat), len(b.respawns)
        b.send("chat_command", mc.mc_str(f"execute in minecraft:{'overworld' if home else 'the_nether'} run tp @s 8.5 80 8.5"))
        if home:
            for _ in range(i // 2 % 4):
                pass_ticks((a,), lambda _: True)
            a.send_together(("chat", chat_body(f"line {i}")), ("chat_command", mc.mc_str("advancement grant Carol everything")),
                            ("chat_command", mc.mc_str("advancement revoke Carol everything")))
        # He is there, she has been answered - and what crosses is there a loop or two later.
        # (An operator reads what Bob's own command answered him, too.)
        got = pass_ticks((a, b, c), lambda _: len(b.respawns) > went and
                         sum(str(m.get("translate")).startswith("commands.advancement.") for m in a.said(tell)) == (2 if home else 0))
        for _ in range(6):
            got += pass_ticks((a, b, c), lambda _: True)
        for client, name, r in got:
            if client is b and name == "player_position":
                accept_teleport(b, {"id": r.varint(), "pos": (r.f64(), r.f64(), r.f64()), "delta": (r.f64(), r.f64(), r.f64()), "rot": (r.f32(), r.f32()),
                                    "relative": r.i32()})
        of_carol = [m for m in _advancements_made(b, mark) if m["with"][0] == carol]
        assert (len(spoken(b, mark)), len(of_carol)) == ((1, 121) if home else (0, 0)), (i, len(spoken(b, mark)), len(of_carol))
        assert not home or spoken(b, mark) == [by_player("Alice", f"line {i}")], (i, spoken(b, mark))


@test()
def advancements_teach_their_recipe(srv: Server):
    """AdvancementRewards: a recipe's advancement puts it into the book. It is told of as others are - it has no display, and nothing is
    drawn of it -, by itself: the root of them, which nobody makes, is there since the first of them was. And it is announced to nobody."""
    a, b = _advancements_start(srv)
    mark, hear, name = len(b.advancement_packets), len(b.chat), "minecraft:recipes/building_blocks/oak_planks"

    def knows() -> bool:
        return any(entry["recipe"]["type"] == "minecraft:crafting_shapeless" and entry["recipe"]["result"].get("item") == plain("kOakPlanks", 4)
                   for entry in b.book.values())

    assert not knows() and set(b.advancements) == ADVANCEMENTS_AT_ONCE, set(b.advancements)
    assert _advancements_say(a, "grant Bob only recipes/building_blocks/oak_planks", b) == tr(
        "commands.advancement.grant.one.to.one.success", name, player_name("Bob"))
    assert knows(), b.book
    it, root = b.advancements[name], b.advancements["minecraft:recipes/root"]
    assert it == {"parent": "minecraft:recipes/root", "display": None, "requirements": [["has_the_recipe", "has_logs"]], "telemetry": False,
                  "criteria": {"has_the_recipe": True, "has_logs": True}}, it
    assert root["display"] is None and root["criteria"] == {"impossible": False}, root
    assert _advancements_told(b, mark, "recipes") == [({"building_blocks/oak_planks"}, set(), {"building_blocks/oak_planks"}, True)], b.advancement_packets[mark:]
    assert not _advancements_made(b, hear) and not _advancements_slid_in(b)


@test()
def advancements_are_kept():
    """A player's file: whoever comes back - to this server, or to one that is started on its world - is told all it has in the first packet,
    which begins anew and lets nothing slide in, by the second in which it was made. The server knows what it has, what its client is not
    shown of it too; which tab it had open is forgotten. A newcomer has nothing of that."""
    world = tempfile.mkdtemp(prefix="world-advancements-")
    srv, bob, stone = None, player_name("Bob"), _advancement("story.mine_stone")
    had = {"root": True, "mine_stone": True, "upgrade_tools": False, "smelt_iron": False}

    def times(progress: dict) -> dict:
        return {name: progress["minecraft:story/" + name] for name in had}

    def comes_back(a: Client) -> Client:
        """Bob again, with a new client."""
        b = srv.client()
        join(b, "Bob")
        a.expect("player_info_update")
        b.send("player_loaded")
        settle(a, b)
        first = b.advancement_packets[0]
        assert first["reset"] and not any(p["reset"] or p["added"] for p in b.advancement_packets[1:]), b.advancement_packets
        assert times(first["progress"]) == made and _advancements_of(b, "story") == had and not _advancements_slid_in(b), first
        assert "minecraft:husbandry/balanced_diet" not in b.advancements
        assert _advancements_say(a, "grant Bob only story/mine_stone", b) == failure(tr("commands.advancement.grant.one.to.one.failure", stone, bob))
        assert _advancements_say(a, "grant Bob only husbandry/balanced_diet apple", b) == failure(tr(
            "commands.advancement.grant.criterion.to.one.failure", "apple", _advancement("husbandry.balanced_diet", "dark_purple"), bob))
        b.open_tab("minecraft:story/root")
        settle(a, b)
        assert b.tab_packets == ["minecraft:story/root"]
        return b

    try:
        srv = Server(EXE, world=world)
        a, b = _advancements_start(srv)
        mark = len(b.advancement_packets)
        _advancements_say(a, "grant Bob until story/mine_stone", b)
        _advancements_say(a, "grant Bob only husbandry/balanced_diet apple", b)
        b.open_tab("minecraft:story/root")
        settle(a, b)
        assert b.tab_packets == ["minecraft:story/root"] and _advancements_of(b, "story") == had
        (told,) = [p for p in b.advancement_packets[mark:] if "minecraft:story/root" in p["progress"]]
        made = {name: {criterion: when and when // 1000 * 1000 for criterion, when in of.items()} for name, of in times(told["progress"]).items()}
        assert made["root"]["crafting_table"] and made["mine_stone"]["get_stone"] and made["upgrade_tools"] == {"stone_pickaxe": None}, made
        b.close()
        a.expect("player_info_remove")
        comes_back(a)
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)

        srv = Server(EXE, world=world)
        a, c = srv.client(), srv.client()
        join(a, "Alice"), join(c, "Carol")
        a.expect("player_info_update")
        for client in (a, c):
            client.send("player_loaded")
        settle(a, c)
        make_op(srv, a, "Alice")
        assert not _advancements_of(c, "story") and not _advancements_of(a, "story")
        c.close()
        a.expect("player_info_remove")
        comes_back(a)
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def advancements_go_where_the_player_goes(srv: Server):
    """PlayerAdvancements outlives a change of dimension, and a life: neither tells anything again, and the tab that was open is. One made
    in the nether is told there, and everybody reads of it wherever they are; a line about players in two dimensions is answered with one
    sentence. Who is dead and out of its level has no ticks: what it makes meanwhile it is told when it is back."""
    a, b = _advancements_start(srv)
    alice, bob = player_name("Alice"), player_name("Bob")
    for line in ("only nether/root", "only story/enter_the_nether", "until story/mine_stone"):    # (the first two the way there makes)
        _advancements_say(a, "grant Bob " + line, b)
    b.open_tab("minecraft:nether/root")
    _advancements_rest(b)
    assert b.tab_packets == ["minecraft:nether/root"]

    def goes(dimension: str, x: float, y: float, z: float) -> None:
        """Alice sends Bob there; of what he has nothing is told again, and nothing is taken away."""
        mark, tell = len(b.advancement_packets), len(a.chat)
        b.order = []
        a.send("chat_command", mc.mc_str(f"execute in minecraft:{dimension} run tp Bob {x} {y} {z}"))
        crossed(b, said=False)
        pass_ticks((a, b), lambda _: a.said(tell))
        again = [p for p in b.advancement_packets[mark:] if p["reset"] or p["added"] or p["removed"]]
        assert b.dimension == "minecraft:" + dimension and not again, again

    goes("the_nether", 8.5, 70, 8.5)
    b.open_tab("minecraft:nether/root")         # (it is that one already)
    _advancements_rest(b)
    assert b.tab_packets == ["minecraft:nether/root"]
    mark, tell, hear = len(b.advancement_packets), len(a.chat), len(b.chat)
    tools, iron = _advancement("story.upgrade_tools"), _advancement("story.smelt_iron")
    assert _advancements_say(a, "grant Bob only story/upgrade_tools", b) == tr("commands.advancement.grant.one.to.one.success", tools, bob)
    ((_, removed, progress, show),) = _advancements_told(b, mark, "story")
    assert "upgrade_tools" in progress and not removed and show and _advancements_slid_in(b)[-1] == "story/upgrade_tools"
    assert _advancements_made(a, tell) == _advancements_made(b, hear) == [_advancement_made("Bob", "story.upgrade_tools")]
    for line, key, whom in (("grant @a only story/smelt_iron", "grant.one.to.many.success", 2), ("revoke Bob only story/smelt_iron", "revoke.one.to.one.success", bob),
                            ("grant @a only story/smelt_iron", "grant.one.to.one.success", bob), ("revoke Alice only story/smelt_iron", "revoke.one.to.one.success", alice),
                            ("grant @a[advancements={story/smelt_iron=false}] only story/smelt_iron", "grant.one.to.one.success", alice)):
        assert _advancements_say(a, line, b) == tr("commands.advancement." + key, iron, whom), line
    assert _advancements_say(a, "grant @a only story/smelt_iron", b) == failure(tr("commands.advancement.grant.one.to.many.failure", iron, 2))

    goes("overworld", SPAWN[0] + 2, SPAWN[1], SPAWN[2])
    run_command(a, "kill Bob")
    _advancements_rest(a, b, ticks=24)
    mark = len(b.advancement_packets)
    armor = _advancement("story.obtain_armor")
    assert _advancements_say(a, "grant Bob only story/obtain_armor", b) == tr("commands.advancement.grant.one.to.one.success", armor, bob)
    assert not _advancements_told(b, mark, "story"), b.advancement_packets[mark:]
    come_back(b)
    b.send("player_loaded")
    _advancements_rest(a, b)
    assert _advancements_told(b, mark, "story") == [(set(), set(), {"obtain_armor"}, True)], b.advancement_packets[mark:]
    b.open_tab("minecraft:nether/root")
    _advancements_rest(b)
    assert b.tab_packets == ["minecraft:nether/root"]


@test()
def advancements_show_the_tab_that_is_open(srv: Server):
    """handleSeenAdvancements, PlayerAdvancements.setSelectedTab: a client that opens the tree of a root is told that it is that one - once, and
    whether it has it or not; one that opens what is no such root is told that it is none. Of what there is not, and of a screen that is
    closed, nothing is said. A third thing to have done with the screen does not decode."""
    c = srv.client()
    join(c, "Alice")
    c.send("player_loaded")
    settle(c)
    for tab, told in (("minecraft:story/root", ["minecraft:story/root"]), ("minecraft:story/root", []), ("minecraft:end/root", ["minecraft:end/root"]),
                      ("minecraft:story/none", []), ("other:story/root", []), ("story/mine_stone", [None]), ("minecraft:recipes/root", []),
                      ("story/root", ["minecraft:story/root"]), ("minecraft:recipes/root", [None])):
        mark = len(c.tab_packets)
        c.open_tab(tab)
        settle(c)
        assert c.tab_packets[mark:] == told, (tab, c.tab_packets[mark:])
    c.open_tab("minecraft:end/root")
    c.close_advancements()
    settle(c)
    assert c.selected_tab == "minecraft:end/root"
    c.send("seen_advancements", varint(2))
    assert c.expect("disconnect").nbt() == not_decoded("seen_advancements")
    c.expect_closed()


@test()
def advancements_a_selector_asks_for(srv: Server):
    """EntitySelectorOptions, "advancements": done or not, and a criterion of one met or not, all of what is asked for at once; players alone
    are named, by an @e too. Whoever is asked for one that there is not is nobody, whichever way it is asked."""
    a, b = _advancements_start(srv)
    _advancements_say(a, "grant Bob until story/mine_stone", b)
    _advancements_say(a, "grant Bob only husbandry/balanced_diet apple", b)
    run_command(a, f"summon armor_stand {SPAWN[0] + 4} {SPAWN[1]} {SPAWN[2]}")
    alice, bob, nobody, both = player_name("Alice"), player_name("Bob"), failure(tr("argument.entity.notfound.player")), 2

    def who(options: str, kind: str = "a"):
        """Whom it names: one by its name, two by their number."""
        got = said_one(a, f"experience add @{kind}[advancements={{{options}}}] 0 points")
        return got if got == nobody else got["with"][1]

    for options, named in (("story/root=true", bob), ("story/root=false", alice), ("story/upgrade_tools=false", both), ("story/upgrade_tools=true", nobody),
                           ("minecraft:story/root=true,story/mine_stone=true", bob), ("story/root=true,story/upgrade_tools=true", nobody),
                           ("husbandry/balanced_diet={apple=true}", bob), ("husbandry/balanced_diet={apple=true,beef=true}", nobody),
                           ("husbandry/balanced_diet={apple=true,beef=false},husbandry/balanced_diet=false", both), ("husbandry/balanced_diet={apple=false}", alice),
                           ("story/none=true", nobody), ("story/none=false", nobody), ("story/root={none=false}", nobody), ("story/none={}", nobody),
                           ("story/root={}", both), ("", both)):
        assert who(options) == named, (options, who(options))
    assert who("story/root=false", "e") == alice
    wrong = "experience add @a[advancements={story/root=perhaps}] 0 points"
    assert run_command(a, wrong)["said"] == [failure(tr("parsing.bool.invalid", "perhaps")), here(wrong, wrong.index("perhaps"))]


@test()
def advancements_need_not_be_announced(srv: Server):
    """The rule show_advancement_messages off: nobody reads who made which. It slides in all the same; and on again, it is said."""
    a, b = _advancements_start(srv)
    hear = len(b.chat)
    assert said_one(a, "gamerule show_advancement_messages false") == tr("commands.gamerule.set", "show_advancement_messages", "false")
    _advancements_say(a, "grant Bob only story/mine_stone", b)
    assert not _advancements_made(b, hear) and _advancements_slid_in(b) == ["story/mine_stone"]
    assert said_one(a, "gamerule show_advancement_messages true") == tr("commands.gamerule.set", "show_advancement_messages", "true")
    _advancements_say(a, "grant Bob only nether/create_full_beacon", b)
    assert _advancements_made(b, hear) == [_advancement_made("Bob", "nether.create_full_beacon", "goal")]


@test()
def advancements_are_suggested(srv: Server):
    """What the server offers for an advancement (its client has no registry of them) - by the path as well as whole; with nothing typed the
    first thousand (limitSuggestionCount) - and for a criterion: those of the advancement the line names, by any of their words; of one
    that there is not, none."""
    a, _ = _advancements_start(srv)
    for line, texts in (("grant Bob only story/mi", ["minecraft:story/mine_diamond", "minecraft:story/mine_stone"]),
                        ("revoke Bob until minecraft:end/e", ["minecraft:end/elytra", "minecraft:end/enter_end_gateway"]),
                        ("grant Bob only adventure/salvage_sherd ruin", ["ocean_ruin_cold", "ocean_ruin_warm", "trail_ruins_common", "trail_ruins_rare"])):
        line = "/advancement " + line
        word = line.rsplit(" ", 1)[1]
        assert suggestions(a, line) == (len(line) - len(word), len(word), texts), line
    assert suggestions(a, "/advancement grant Bob only story/none a")[2] == []
    texts = suggestions(a, "/advancement grant Bob only ")[2]
    assert len(texts) == 1000 and texts == sorted(texts), (len(texts), texts[:3])
    assert texts[0] == "minecraft:adventure/adventuring_time" and texts[-1].startswith("minecraft:recipes/"), (texts[0], texts[-1])
