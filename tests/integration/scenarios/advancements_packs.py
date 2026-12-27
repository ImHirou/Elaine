# SPDX-License-Identifier: GPL-3.0-or-later
# Advancements of a world's data packs (docs/conventions/records.md, "Advancements"): their tree as a client is told of it, what one gives,
# conditions that the jar's have none of, what a /reload and a start without the pack leave of what was earned. What a file may say and what
# is wrong with one is tests/unit/packs/advancements_test.cpp's; what a vanilla server makes of the same packs
# tools/vanilla/record_steps/advancements_packs.py's.

APACKS_NEVER = {"a": {"trigger": "minecraft:impossible"}}


def _apacks_shown(title, icon: str = "minecraft:stick", **more) -> dict:
    return {"icon": {"id": icon}, "title": title, "description": "what it asks", **more}


def _apacks_of(kind: str, files: dict) -> dict:
    return {f"x/{kind}/{name}.{'mcfunction' if kind == 'function' else 'json'}": what for name, what in files.items()}


def _apacks_put(c: Client, srv: Server, advancements: dict, functions: dict | None = None, name: str = "mine", **others) -> None:
    """The pack `mine` with these advancements of the namespace x, and functions; read by a /reload."""
    files = _apacks_of("advancement", advancements) | _apacks_of("function", functions or {})
    for path, what in others.items():
        files |= _apacks_of(path, what)
    shutil.rmtree(os.path.join(srv.world, "datapacks", name), ignore_errors=True)
    _ground_pack(srv.world, name, files)
    _ground_read(c)


def _apacks_said(c: Client, line: str) -> dict:
    """The one answer to a line, but for who has made what."""
    mark = len(c.chat)
    c.send("chat_command", mc.mc_str(line))
    _packs_until(lambda: c.said(mark), f"{line} was answered", c)
    _packs_hear(c, ticks=2)
    (answer,) = c.said(mark)
    return answer


def _apacks_yes(said: dict) -> bool:
    """What `execute if` answers: that it passed, or how many did - or, as a failure, that it did not."""
    yes = said.get("translate", "").startswith("commands.execute.conditional.pass")
    assert yes or said == failure(tr("commands.execute.conditional.fail")), said
    return yes


def _apacks_made(c: Client, name: str, criterion: str | None = None) -> bool:
    """Whether it has made one, asked of the server: of one that nobody is shown its client knows nothing."""
    asks = f"{{{criterion}=true}}" if criterion else "true"
    said = _apacks_said(c, f"execute if entity @s[advancements={{x:{name}={asks}}}]")
    return _apacks_yes(said)


@test()
def advancements_pack_a_tree_as_it_is_told(srv: Server):
    """A pack's tree, read by a /reload: whoever is there is told all it has anew - with the first packet that begins so -, and when its root
    is met that and the two below it, with the titles, the icon with its count and the background as the file has them, and where each lies. The
    announcement shows the title in its own colour; one that says so is announced to nobody, and one that is hidden is there when it is done.
    One below a parent that is not there can be granted and is shown to nobody."""
    a = _packs_op(srv)
    first = len(a.advancement_packets)
    title = {"text": "The root", "color": "gold", "extra": [" of all"]}
    _apacks_put(a, srv, {
        "root": {"display": {"icon": {"id": "minecraft:diamond", "count": 3}, "title": title, "description": {"text": "It begins", "italic": True},
                             "background": "x:gui/mine", "show_toast": False}, "criteria": APACKS_NEVER},
        "one": {"parent": "x:root", "display": _apacks_shown("One", frame="challenge"), "criteria": APACKS_NEVER},
        "two": {"parent": "x:one", "display": _apacks_shown("Two", announce_to_chat=False), "criteria": {
            "p": {"trigger": "minecraft:impossible"}, "q": {"trigger": "minecraft:impossible"}}, "requirements": [["p", "q"]]},
        "dark": {"parent": "x:root", "display": _apacks_shown("Dark", hidden=True), "criteria": APACKS_NEVER},
        "lost": {"parent": "x:nobody", "display": _apacks_shown("Lost"), "criteria": APACKS_NEVER},
    })
    _packs_until(lambda: any(p["reset"] for p in a.advancement_packets[first:]), "her advancements were told anew", a)
    assert not any(n.startswith("x:") for n in a.advancements) and "minecraft:recipes/root" in a.advancements, a.advancements.keys()

    mark, tell = len(a.advancement_packets), len(a.chat)
    assert _apacks_said(a, "advancement grant @s only x:root")["translate"] == "commands.advancement.grant.one.to.one.success"
    mine = {n: v for n, v in a.advancements.items() if n.startswith("x:")}
    assert set(mine) == {"x:root", "x:one", "x:two"}, mine
    assert mine["x:root"]["display"] == {"title": title, "description": {"text": "It begins", "italic": mc.Byte(1)}, "icon": plain("kDiamond", 3),
                                         "frame": "task", "background": "x:gui/mine", "toast": False, "hidden": False}, mine["x:root"]
    assert mine["x:one"]["display"]["frame"] == "challenge" and mine["x:two"]["requirements"] == [["p", "q"]]
    (packet,) = [p for p in a.advancement_packets[mark:] if "x:root" in p["added"]]
    # (dark lies above one, though it is not shown: each a row; a parent stands midway between its children.)
    assert {n: packet["at"][n] for n in packet["added"]} == {"x:root": (0.0, 0.5), "x:one": (1.0, 1.0), "x:two": (2.0, 1.0)}, packet["at"]
    (said,) = _advancements_made(a, tell)
    assert said["translate"] == "chat.type.advancement.task" and said["with"][1]["color"] == "green", said
    shown = said["with"][1]["with"][0]
    assert (shown["text"], shown["color"]) == ("The root", "gold"), shown
    assert shown["hover_event"]["value"] == title | {"extra": [" of all", "\n", {"text": "It begins", "italic": mc.Byte(1)}]}, shown

    tell, slid = len(a.chat), len(a.toasts)
    _apacks_said(a, "advancement grant @s only x:one")
    (said,) = _advancements_made(a, tell)
    assert said["translate"] == "chat.type.advancement.challenge" and said["with"][1]["color"] == "dark_purple", said
    assert ("advancement", "x:one") in a.toasts[slid:]
    tell = len(a.chat)
    _apacks_said(a, "advancement grant @s only x:two q")
    assert not _advancements_made(a, tell) and a.advancement_done("x:two")
    assert "x:dark" not in a.advancements
    _apacks_said(a, "advancement grant @s only x:dark")
    assert a.advancement_done("x:dark")
    assert _apacks_said(a, "advancement grant @s only x:lost")["translate"] == "commands.advancement.grant.one.to.one.success"
    assert _apacks_made(a, "lost") and "x:lost" not in a.advancements


@test()
def advancements_pack_what_one_gives(srv: Server):
    """AdvancementRewards: points, the stacks of two loot tables - a pack's, and one written out -, a recipe that the jar has beside one nobody
    has, and a function, which is run as its player where that stands, and answers nobody. What the function says comes ahead of the
    announcement where something that happened gave it, behind it where a command did - and there the announcement is ahead of what the
    command answers. Of two that one event brings the second is announced behind all of the first."""
    a = _packs_op(srv)
    run_command(a, "scoreboard objectives add n dummy")
    x, _, z = SPAWN
    _apacks_put(a, srv, {
        "all": {"display": _apacks_shown("All", background="x:a"), "criteria": APACKS_NEVER, "rewards": {
            "experience": 30, "loot": ["x:five", {"pools": [{"rolls": 1, "entries": [{"type": "minecraft:item", "name": "minecraft:emerald"}]}]}],
            "recipes": ["minecraft:anvil", "x:nothing"], "function": "x:given"}},
        "eaten": {"display": _apacks_shown("Eaten", background="x:a"), "criteria": {"a": {"trigger": "minecraft:inventory_changed", "conditions": {
            "items": [{"items": "minecraft:beacon"}]}}}, "rewards": {"function": "x:given"}},
        "nobodys": {"criteria": APACKS_NEVER, "rewards": {"function": "x:nothing", "experience": 2}},
        "also_eaten": {"display": _apacks_shown("Also eaten", background="x:a"), "criteria": {"a": {"trigger": "minecraft:inventory_changed", "conditions": {
            "items": [{"items": "minecraft:beacon"}]}}}},
    }, {"given": ["scoreboard players add @s n 1", 'tellraw @s "given"', f"execute if entity @s[x={x - 1},y=-70,z={z - 1},dx=2,dy=90,dz=2] run scoreboard players add @s n 10"]},
        loot_table={"five": {"pools": [{"rolls": 1, "entries": [{"type": "minecraft:item", "name": "minecraft:coal", "modifier": {
            "type": "minecraft:set_count", "count": 5}}]}]}})
    said = _apacks_said_all(a, "advancement grant @s only x:all")
    assert [s if isinstance(s, str) else s["translate"] for s in said] == [
        "chat.type.advancement.task", "commands.advancement.grant.one.to.one.success", "given"], said
    assert _packs_score(a, "Alice") == 11
    assert a.xp[1] == 30, a.xp
    assert [s for s in a.slots if s] == [plain("kCoal", 5), plain("kEmerald")], a.slots
    assert "kAnvil" in _asks_makes(a), a.book
    # A stack she comes to have, by no command: the function has run by then, and says so ahead of who has made what.
    tell = len(a.chat)
    a.send("set_creative_mode_slot", struct.pack(">h", 40) + mc.item_stack(I["kBeacon"], 1))
    _packs_hear(a, ticks=3)
    came = [m[1] for m in a.chat[tell:] if m[0] == "system"]
    kinds = [m if isinstance(m, str) else m.get("translate", m.get("text")) for m in came]
    titles = [m if isinstance(m, str) else m["with"][1]["with"][0]["text"] for m in came if isinstance(m, str) or m.get("translate") == "chat.type.advancement.task"]
    assert sorted(titles) == ["Also eaten", "Eaten", "given"] and titles.index("given") + 1 == titles.index("Eaten"), (titles, kinds)
    assert _packs_score(a, "Alice") == 22
    for name in ("eaten", "also_eaten"):
        run_command(a, f"advancement revoke @s only x:{name}")
    run_command(a, "clear @s beacon")
    said = [m if isinstance(m, str) else m["translate"] for m in _apacks_said_all(a, "give @s beacon")]
    assert said == ["chat.type.advancement.task"] * 2 + ["commands.give.success.single", "given"], said
    assert _packs_score(a, "Alice") == 33
    _apacks_said(a, "advancement grant @s only x:nobodys")
    assert a.xp[1] == 32 and _packs_score(a, "Alice") == 33, a.xp


def _apacks_said_all(c: Client, line: str) -> list:
    """All a line brought into the chat, who has made what with it, in its order."""
    mark = len(c.chat)
    c.send("chat_command", mc.mc_str(line))
    _packs_until(lambda: c.said(mark), f"{line} was answered", c)
    _packs_hear(c, ticks=3)
    return [m[1] for m in c.chat[mark:] if m[0] == "system"]


def _apacks_holds(c: Client) -> list:
    return sorted((s[0], s[1]) for s in c.slots if s)


@test()
def advancements_pack_rewards_that_award_one_another(srv: Server):
    """What a reward brings on is given within it, as in vanilla: two that give what the other one asks for, and take themselves back, come to
    an end by that. Thirty-four that each give what the next one asks for are all given - more than there are calls inside one another. Where all that comes of one is more than a run may have of
    commands the rest waits, a tick for each here, in its order, and nothing is lost; the log names one."""
    a = _packs_op(srv)
    run_command(a, "scoreboard objectives add n dummy")

    def stack(item: str, **more) -> dict:
        return {"pools": [{"rolls": 1, "entries": [{"type": "minecraft:item", "name": f"minecraft:{item}", **more}]}]}

    def has(what: dict) -> dict:
        return {"a": {"trigger": "minecraft:inventory_changed", "conditions": {"items": [what]}}}
    advancements = {
        "dirt": {"criteria": has({"items": "minecraft:dirt"}), "rewards": {"loot": [stack("stone")], "function": "x:dirt"}},
        "stone": {"criteria": has({"items": "minecraft:stone"}), "rewards": {"loot": [stack("dirt")], "function": "x:stone"}}}
    for i in range(34):
        numbered = {"modifier": {"type": "minecraft:set_custom_data", "tag": {"n": i + 1}}}
        advancements[f"c{i}"] = {"criteria": has({"items": "minecraft:stick", "predicates": {"minecraft:custom_data": {"n": i}}}),
                                 "rewards": {"loot": [stack("stick", **numbered)], "function": "x:one"}}
    for i, (item, gives) in enumerate((("coal", "flint"), ("flint", "clay_ball"), ("clay_ball", "brick"))):
        advancements[f"late{i}"] = {"display": _apacks_shown(f"Late {i}", background="x:a"), "criteria": has({"items": f"minecraft:{item}"}),
                                    "rewards": {"loot": [stack(gives)]}}
    _apacks_put(a, srv, advancements, {
        "dirt": ["clear @s dirt", "advancement revoke @s only x:dirt", "scoreboard players add @s n 100"],
        "stone": ["clear @s stone", "advancement revoke @s only x:stone", "scoreboard players add @s n 1000"], "one": ["scoreboard players add @s n 1"]})
    give(a, 40, I["kDirt"])
    _packs_hear(a, ticks=3)
    assert _apacks_holds(a) == [] and _packs_score(a, "Alice") == 1100, (_apacks_holds(a), _packs_score(a, "Alice"))
    assert not _apacks_made(a, "dirt") and not _apacks_made(a, "stone")

    run_command(a, "give @s stick[custom_data={n:0b}]", ticks=3)       # (what a file calls 0 is a byte)
    assert _packs_score(a, "Alice") == 1134 and _apacks_made(a, "c33"), _packs_score(a, "Alice")
    assert len([s for s in a.slots if s and s[0] == I["kStick"]]) == 35
    run_command(a, "clear @s")
    assert "What advancements give awards others" not in srv.read_log()

    run_command(a, "gamerule minecraft:max_command_sequence_length 1")
    tell = len(a.chat)
    give(a, 40, I["kCoal"])
    _packs_hear(a, ticks=6)
    holds = [h for h in _apacks_holds(a) if h[0] != I["kCoal"]]      # (what she put there herself nobody tells her of)
    assert holds == sorted((I[k], 1) for k in ("kFlint", "kClayBall", "kBrick")), holds
    said = [m["with"][1]["with"][0]["text"] for m in _advancements_made(a, tell)]
    assert sorted(said) == ["Late 0", "Late 1", "Late 2"], said
    log = srv.read_log()
    assert log.count("What advancements give awards others") == 1 and "x:late1 and what is behind it wait for the next" in log


@test()
def advancements_pack_a_purse_that_is_empty_is_no_answer(srv: Server):
    """Forty criteria of one event, each `inverted` over something that is so and costs a lot to find out: whoever has no time left for the last
    of them has not found that it is not so. None is met - not with the first event nor with any later one -, one that asks for nothing is, and
    the log says so once. A villager with sixty offers of which a hundred and twenty-five criteria each want one thing is asked for all of it in
    one event."""
    a = _packs_op(srv)
    run_command(a, "gamerule minecraft:show_advancement_messages false")

    def me(**predicate) -> dict:
        return {"type": "minecraft:entity_properties", "entity": "this", "predicate": {f"minecraft:{k}": v for k, v in predicate.items()}}
    knows_none = me(**{"type_specific/player": {"recipes": {f"x:r{i}": False for i in range(1000)}}})
    advancements = {f"no{i}": {"criteria": {"a": {"trigger": "minecraft:inventory_changed", "conditions": {
        "player": {"type": "minecraft:inverted", "term": knows_none}}}}} for i in range(40)}
    advancements["yes"] = {"criteria": {"a": {"trigger": "minecraft:inventory_changed"}}}
    wants = lambda i: me(nbt=f"{{Offers:{{Recipes:[{{buy:{{count:{i % 60 + 1}}},maxUses:12}}]}},VillagerData:{{level:3}}}}")
    advancements["trader"] = {"criteria": {f"w{i}": {"trigger": "minecraft:player_interacted_with_entity", "conditions": {"entity": wants(i)}} for i in range(125)}}
    _apacks_put(a, srv, advancements)
    for item in ("kDirt", "kStone", "kCoal"):
        give(a, 40, I[item])
        _packs_hear(a, ticks=2)
    assert _apacks_made(a, "yes") and not any(_apacks_made(a, f"no{i}") for i in range(40))
    log = srv.read_log()
    assert log.count("than this server has time for") == 1 and "minecraft:inventory_changed" in log[log.index("The advancements ask more of one"):], log[-2000:]

    x, y, z = (int(v) for v in SPAWN)
    offers = ",".join(f'{{buy:{{id:"minecraft:emerald",count:{i + 1}}},sell:{{id:"minecraft:book",count:1}},uses:0,maxUses:12,xp:1,priceMultiplier:0.05f}}' for i in range(60))
    line = f'summon villager {x} {y} {z + 2} {{NoAI:1b,VillagerData:{{type:"minecraft:plains",profession:"minecraft:farmer",level:3}},Offers:{{Recipes:[{offers}]}}}}'
    _apacks_put(a, srv, {}, {"it": [line]}, name="villager")
    before = set(of_type(a, "kVillager"))
    run_command(a, "function x:it", ticks=3)
    (villager,) = set(of_type(a, "kVillager")) - before
    assert not _apacks_made(a, "trader")
    give(a, 36, I["kStick"])
    a.send("interact", mc.interact(villager))
    _packs_hear(a, ticks=2)
    assert _apacks_made(a, "trader")
    assert srv.read_log().count("than this server has time for") == 1


@test()
def advancements_pack_a_reward_that_takes_its_player_away(srv: Server):
    """A function that kills the player it is run for, and one that sends it to the nether: it has what else it is given, it is announced, and
    whoever is behind it in the same tick has its own. Somebody who goes between two dimensions while the packs are read keeps what it has."""
    a = _packs_op(srv)
    b = srv.client()
    join(b, "Bob")
    b.send("player_loaded")
    _packs_hear(a, b, ticks=3)
    run_command(a, "gamerule minecraft:keep_inventory true")

    def has(item: str, **rewards) -> dict:
        return {"display": _apacks_shown(item, background="x:a"), "rewards": rewards, "criteria": {"a": {"trigger": "minecraft:inventory_changed",
                                                                                                         "conditions": {"items": [{"items": f"minecraft:{item}"}]}}}}
    two = {"dies": has("coal", function="x:dies", experience=7), "goes": has("flint", function="x:goes", experience=7), "stays": has("brick", experience=3),
           "kept": {"criteria": APACKS_NEVER}}
    _apacks_put(a, srv, two, {"dies": ["kill @s"], "goes": ["execute in minecraft:the_nether run tp @s 0 100 0"]})
    tell = len(a.chat)
    give(b, 40, I["kCoal"])
    give(a, 40, I["kBrick"])
    _packs_hear(a, b, ticks=3)
    assert b.health == 0 and _apacks_made(a, "stays"), b.health
    assert sorted(m["with"][1]["with"][0]["text"] for m in _advancements_made(a, tell)) == ["brick", "coal"], a.chat[tell:]
    b.send("client_command", varint(0))
    _packs_hear(a, b, ticks=5)

    _apacks_said(a, "advancement grant Bob only x:kept")
    give(b, 41, I["kFlint"])
    _packs_hear(a, b, ticks=10)
    assert _apacks_yes(said_one(a, "execute in minecraft:the_nether if entity @a[name=Bob,distance=0..]"))
    for i in range(6):
        # (One more each time: so that their numbers are others.)
        _ground_pack(srv.world, "mine", _apacks_of("advancement", {f"a{i}": {"criteria": APACKS_NEVER}}))
        a.send("chat_command", mc.mc_str("reload"))
        for where in ("overworld", "the_nether"):
            a.send("chat_command", mc.mc_str(f"execute in minecraft:{where} run tp Bob 0 100 {i}"))
            _packs_hear(a, b, ticks=2)
        mark = len(a.chat)          # (a list waits for what was asked ahead of it; and what became of Bob may be said late)
        a.send("chat_command", mc.mc_str("datapack list available"))
        _packs_until(lambda: "commands.datapack.list.available" in str(a.said(mark)), "the packs were read", a, b)
    _packs_hear(a, b, ticks=5)
    for name in ("kept", "dies", "goes"):
        assert _apacks_yes(said_one(a, f"execute if entity @a[name=Bob,advancements={{x:{name}=true}}]")), name
    assert not _apacks_yes(said_one(a, "execute if entity @a[name=Bob,advancements={x:stays=true}]"))


@test()
def advancements_pack_and_the_recipes_of_packs(srv: Server):
    """An advancement gives a recipe that the same pack has, one listens for it, and one for its being made. With the packs' recipes among them
    the jar's have other numbers: what the jar's advancements teach and listen for is the same as ever, in the pack's set too. Recipes that come
    by a /reload that brings no other advancement are there for who gives them by name. A filter over a recipe that one of the jar's asks for
    fails the reload."""
    a = _packs_op(srv)
    run_command(a, "gamerule minecraft:show_advancement_messages false")

    def of_recipe(trigger: str, *recipes: str) -> dict:
        return {"criteria": {"a": {"trigger": f"minecraft:{trigger}", "conditions": {"recipes": list(recipes)}}}}
    mine = {"aaa": _pr_shapeless("emerald", "dirt"), "mine": _pr_shapeless("bedrock", "bone", "bone")}
    _apacks_put(a, srv, {
        "teaches": {"criteria": APACKS_NEVER, "rewards": {"recipes": ["x:mine", "x:later"]}},
        "learnt": of_recipe("recipe_unlocked", "x:mine"), "either": of_recipe("recipe_unlocked", "x:aaa", "minecraft:torch"),
        "crafted": of_recipe("recipe_crafted", "x:aaa"), "sticks": of_recipe("recipe_crafted", "minecraft:stick"),
    }, recipe=mine)
    run_command(a, "advancement revoke @s everything")
    run_command(a, "recipe take @s *")
    _packs_hear(a, ticks=3)

    def made() -> list:
        return [n for n in ("learnt", "either", "crafted", "sticks") if _apacks_made(a, n)]
    assert made() == [] and "kBedrock" not in _asks_makes(a)
    _apacks_said(a, "advancement grant @s only x:teaches")
    _packs_hear(a, ticks=2)
    assert "kBedrock" in _asks_makes(a) and made() == ["learnt"], (made(), _asks_makes(a))
    torch = "minecraft:recipes/decorations/torch"
    assert torch not in a.advancements or not a.advancement_done(torch)      # (one that nobody is shown is not told of)
    _pr_give(a, "Alice", "torch")
    _packs_hear(a, ticks=2)
    assert a.advancement_done(torch) and made() == ["learnt", "either"], made()
    # Made in her grid: dirt is an emerald, by the pack; two planks are sticks, by the jar.
    for slot, item, result, then in (([1], "kDirt", "kEmerald", ["learnt", "either", "crafted"]),
                                     ([1, 3], "kOakPlanks", "kStick", ["learnt", "either", "crafted", "sticks"])):
        for at in slot:
            give(a, at, I[item])
        _packs_hear(a, ticks=2)
        assert a.slots[0] and a.slots[0][0] == I[result], a.slots[:5]
        menu_click(a, 0, 0, QUICK_MOVE)
        _packs_hear(a, ticks=2)
        assert made() == then, made()

    # Another recipe and the same advancements: nobody is told of those again, and one that gives it by its name finds it.
    _apacks_said(a, "advancement revoke @s only x:teaches")
    told = sum(p["reset"] for p in a.advancement_packets)
    _packs_write(srv.world, "mine", {"x/recipe/later.json": json.dumps(_pr_shapeless("barrier", "bone"))})
    _pr_read(a)
    _packs_hear(a, ticks=5)
    assert sum(p["reset"] for p in a.advancement_packets) == told and "kBarrier" not in _asks_makes(a)
    _apacks_said(a, "advancement grant @s only x:teaches")
    _packs_hear(a, ticks=2)
    assert "kBarrier" in _asks_makes(a), _asks_makes(a)

    root = os.path.join(srv.world, "datapacks", "takes")
    os.makedirs(os.path.join(root, "data"))
    with open(os.path.join(root, "pack.mcmeta"), "w") as f:
        json.dump({"pack": {"description": "d", **PACKS_META}, "filter": {"block": [{"path": r"^recipe/stick\.json"}]}}, f)
    mark = len(a.chat)
    a.send("chat_command", mc.mc_str("reload"))
    _packs_until(lambda: "commands.reload.failure" in str(a.said(mark)), "the reload failed", a)
    assert "Unknown recipe 'minecraft:stick'" in srv.read_log()
    assert "commands.recipe.give" in str(_apacks_said(a, "recipe give @s stick"))       # (she knows it: that is a failure, of a recipe there is)


@test()
def advancements_pack_one_that_takes_itself_back(srv: Server):
    """`tick` with a function that takes the advancement back: it is run once in every tick of every player, and nobody is told of an
    advancement or shown a toast. `location` with one is run every twentieth."""
    a = _packs_op(srv)
    b = srv.client()
    join(b, "Bob")
    b.send("player_loaded")
    _packs_hear(a, b, ticks=3)
    for name in ("n", "far"):
        run_command(a, f"scoreboard objectives add {name} dummy")
    _apacks_put(a, srv, {
        "tick": {"criteria": {"a": {"trigger": "minecraft:tick"}}, "rewards": {"function": "x:tick"}},
        "far": {"criteria": {"a": {"trigger": "minecraft:location", "conditions": {"player": {
            "type": "minecraft:entity_properties", "entity": "this", "predicate": {"minecraft:location": {"dimension": "minecraft:overworld"}}}}}},
            "rewards": {"function": "x:far"}},
    }, {"tick": ["advancement revoke @s only x:tick", "scoreboard players add @s n 1"],
        "far": ["advancement revoke @s only x:far", "scoreboard players add @s far 1"]})
    _packs_hear(a, b, ticks=5)
    marks = len(a.toasts), len(b.toasts)
    packets = len(b.advancement_packets)
    before = [_packs_score(a, who) for who in ("Alice", "Bob")]
    _packs_hear(a, b, ticks=60)
    after = [_packs_score(a, who) for who in ("Alice", "Bob")]
    ran = [y - x for x, y in zip(before, after)]
    assert ran[0] == ran[1] or abs(ran[0] - ran[1]) <= 4, ran        # (each is asked for with a line of its own, three ticks apart)
    assert ran[0] >= 60, ran
    far = said_one(a, "scoreboard players get Bob far")["with"][1]
    assert after[1] // 20 - 2 <= far <= after[1] // 20 + 2, (far, after)
    assert (len(a.toasts), len(b.toasts)) == marks
    assert not [p for p in b.advancement_packets[packets:] if any(n.startswith("x:") for n in p["added"])]
    assert not _apacks_made(a, "tick")


@test()
def advancements_pack_conditions_of_its_own(srv: Server):
    """What no advancement of the jar's asks, each once with the answer no and once with yes: a stack's count and its own data, how many slots
    are full, two stacks at once, a score, a predicate by its name, a flower that somebody stands in, how strong an effect is, an item that
    somebody looks at, which others it has made, a tag of whom somebody kills."""
    a = _packs_op(srv)
    run_command(a, "gamerule minecraft:show_advancement_messages false")
    run_command(a, "scoreboard objectives add n dummy")

    def me(**predicate) -> dict:
        return {"type": "minecraft:entity_properties", "entity": "this", "predicate": {f"minecraft:{k}": v for k, v in predicate.items()}}

    def asks(trigger: str, **conditions) -> dict:
        return {"criteria": {"a": {"trigger": f"minecraft:{trigger}", "conditions": conditions}}}
    _apacks_put(a, srv, {
        "count": asks("inventory_changed", items=[{"items": "minecraft:coal", "count": {"min": 7}}]),
        "data": asks("inventory_changed", items=[{"predicates": {"minecraft:custom_data": {"k": 1}}}]),
        "slots": asks("inventory_changed", slots={"full": {"min": 2}}),
        "both": asks("inventory_changed", items=[{"items": "minecraft:coal"}, {"items": "minecraft:flint", "count": 3}]),
        "score": asks("inventory_changed", player={"type": "minecraft:entity_scores", "entity": "this", "scores": {"n": {"min": 5}}}),
        "named": asks("inventory_changed", player="x:is_tagged"),
        "flower": asks("enter_block", blocks="minecraft:dandelion"),
        "killed": asks("player_killed_entity", entity=me(nbt="{Tags:['boss']}")),
        "looks": asks("tick", player=me(**{"type_specific/player": {"looking_at": {"minecraft:entity_type": "minecraft:item"}}})),
        "one": {"criteria": {"p": {"trigger": "minecraft:impossible"}, "q": {"trigger": "minecraft:impossible"}}},
        "collects": asks("tick", player=me(**{"type_specific/player": {"advancements": {"x:one": True, "x:count": True}}})),
        "effect": asks("effects_changed", effects={"minecraft:speed": {"amplifier": {"min": 2}}}),
    }, predicate={"is_tagged": me(entity_tags={"any_of": ["blue"]})})

    def is_no_then_yes(name: str, no: list, yes: list) -> None:
        for line in no:
            run_command(a, line)
        _packs_hear(a, ticks=2)
        assert not _apacks_made(a, name), f"{name} after {no}"
        for line in yes:
            run_command(a, line)
        _packs_hear(a, ticks=2)
        assert _apacks_made(a, name), f"{name} after {yes}"
    is_no_then_yes("count", ["give @s coal 6", "give @s stick 20"], ["give @s coal"])
    # (A whole number of a file is the smallest tag that holds it - JsonOps over NbtOps: a byte -, and an int is another one.)
    is_no_then_yes("data", ["give @s stick[custom_data={k:2b}]", "give @s stick[custom_data={k:1}]"], ["give @s stick[custom_data={k:1b,m:3}]"])
    is_no_then_yes("both", ["give @s flint 2"], ["give @s flint"])
    is_no_then_yes("slots", ["clear @s", "give @s ender_pearl 16", "give @s stick 63"], ["give @s stick"])
    is_no_then_yes("score", ["scoreboard players set @s n 4", "give @s stone"], ["scoreboard players set @s n 5", "give @s stone"])
    is_no_then_yes("named", ["give @s stone"], ["tag @s add blue", "give @s stone"])
    x, y, z = (int(v) for v in SPAWN)
    is_no_then_yes("flower", [f"setblock {x} {y} {z} poppy"], [f"setblock {x} {y} {z} dandelion"])
    run_command(a, f"setblock {x} {y} {z} air")
    is_no_then_yes("effect", ["effect give @s speed 9 1"], ["effect give @s speed 9 2"])
    # (Of what does not live nobody keeps count: it is seen all the same.)
    is_no_then_yes("looks", ["execute at @s run summon item ~ ~5 ~ {Item:{id:stone},NoGravity:1b,PickupDelay:32767}"],
                   ["execute at @s anchored eyes run summon item ^ ^-0.1 ^3 {Item:{id:stone},NoGravity:1b,PickupDelay:32767}"])
    is_no_then_yes("collects", ["advancement grant @s only x:one p"], ["advancement grant @s only x:one q"])
    is_no_then_yes("killed", [f"summon pig {x} {y} {z + 1} {{NoAI:1b}}", "damage @e[type=pig,limit=1] 99 player_attack by @s"],
                   [f"summon pig {x} {y} {z + 1} {{NoAI:1b,Tags:['boss']}}", "damage @e[tag=boss,limit=1] 99 player_attack by @s"])


@test()
def advancements_pack_a_reload_keeps_what_was_earned(srv: Server):
    """What was earned is kept by name: a pack that is read anew with more in it, with one criterion less, leaves what there was; one that asks
    for more is done no more. With a mistake the /reload fails, and all is as it was. Whoever is in another dimension meanwhile, and whoever
    goes there, has it as well. Without the pack it is forgotten, and does not come back with it."""
    a = _packs_op(srv)
    b = srv.client()
    join(b, "Bob")
    b.send("player_loaded")
    _packs_hear(a, b, ticks=3)
    two = {"p": {"trigger": "minecraft:impossible"}, "q": {"trigger": "minecraft:impossible"}}
    _apacks_put(a, srv, {"kept": {"criteria": APACKS_NEVER}, "half": {"criteria": two}, "more": {"criteria": APACKS_NEVER}})
    for name in ("kept", "half p", "more"):
        _apacks_said(a, f"advancement grant @a only x:{name}")
    _apacks_said(a, "advancement grant @a only minecraft:end/root")
    a.send("chat_command", mc.mc_str("execute in minecraft:the_nether run tp Bob 0 60 0"))
    _packs_hear(a, b, ticks=10)

    def of(name: str) -> list:
        out = []
        for asks in ("x:kept=true", "x:half={p=true}", "x:half=true", "x:more=true", "minecraft:end/root=true"):
            said = _apacks_said(a, f"execute if entity @a[name={name},advancements={{{asks}}}]")
            out.append(_apacks_yes(said))
        return out
    assert of("Alice") == of("Bob") == [True, True, False, True, True], (of("Alice"), of("Bob"))
    # Others in front of them, one criterion less, one more.
    _apacks_put(a, srv, {"aaa": {"criteria": APACKS_NEVER}, "kept": {"criteria": APACKS_NEVER}, "half": {"criteria": {"p": two["p"]}},
                         "more": {"criteria": APACKS_NEVER | {"b": {"trigger": "minecraft:impossible"}}}})
    for who in ("Alice", "Bob"):
        assert of(who) == [True, True, True, False, True], (who, of(who))
    # A mistake.
    _ground_pack(srv.world, "mine", {"x/advancement/wrong.json": {"criteria": {"a": {"trigger": "x:mine"}}}})
    mark = len(a.chat)
    a.send("chat_command", mc.mc_str("reload"))
    _packs_until(lambda: any(isinstance(m, dict) and m.get("text") == "" and "commands.reload.failure" in str(m) for m in a.said(mark)), "the reload failed", a, b)
    assert of("Alice") == [True, True, True, False, True]
    assert "x:wrong" in srv.read_log()
    # Without the pack: what was the jar's is there.
    os.unlink(os.path.join(srv.world, "datapacks", "mine", "data", "x", "advancement", "wrong.json"))
    _ground_read(a, 'datapack disable "file/mine"')
    said = _apacks_said(a, "advancement grant @s only x:kept")
    assert "advancement.advancementNotFound" in str(said), said
    assert _apacks_yes(said_one(a, "execute if entity @a[name=Bob,advancements={minecraft:end/root=true}]"))
    _ground_read(a, 'datapack enable "file/mine"')
    assert of("Bob") == [False, False, False, False, True], of("Bob")


@test()
def advancements_pack_a_start_with_and_without_it():
    """A player's file has what is a pack's by its names: who comes back finds it done, and has done nothing of it once the server was
    started without the pack - what the jar's advancements are is there in both."""
    with _PacksWorld() as world:
        one = world.start()
        _ground_pack(world.path, "mine", {"x/advancement/kept.json": {"criteria": APACKS_NEVER | {"b": {"trigger": "minecraft:impossible"}}}})
        a = _packs_op(one)
        _ground_read(a)
        _apacks_said(a, "advancement grant @s only x:kept b")
        _apacks_said(a, "advancement grant @s only minecraft:end/root")
        world.stop()

        a = _packs_op(world.start())
        assert _apacks_made(a, "kept", "b") and not _apacks_made(a, "kept") and a.advancement_done("minecraft:end/root")
        world.stop()
        shutil.rmtree(os.path.join(world.path, "datapacks", "mine"))
        a = _packs_op(world.start())
        assert a.advancement_done("minecraft:end/root")
        log = world.stop()
        assert "are no longer any" in log, log
        _ground_pack(world.path, "mine", {"x/advancement/kept.json": {"criteria": APACKS_NEVER | {"b": {"trigger": "minecraft:impossible"}}}})
        a = _packs_op(world.start())
        assert not _apacks_made(a, "kept", "b") and a.advancement_done("minecraft:end/root")


@test()
def advancements_pack_a_reload_tells_a_few_a_tick(srv: Server):
    """Eight players and a pack that awards something with every tick: after a /reload each is told all its advancements anew once, and no more
    than two of them in one tick."""
    a = _packs_op(srv)
    others = []
    for i in range(7):
        c = srv.client()
        join(c, f"P{i}")
        c.send("player_loaded")
        others.append(c)
        _packs_hear(a, *others, ticks=2)
    everybody = [a, *others]
    marks = [len(c.advancement_packets) for c in everybody]
    files = _apacks_of("advancement", {"tick": {"criteria": {"a": {"trigger": "minecraft:tick"}}, "rewards": {"function": "x:tick"}}}) | \
        _apacks_of("function", {"tick": ["advancement revoke @s only x:tick"]})
    _ground_pack(srv.world, "mine", files)
    a.send("chat_command", mc.mc_str("reload"))
    told = []

    def anew() -> int:
        return sum(any(p["reset"] for p in c.advancement_packets[m:]) for c, m in zip(everybody, marks))
    for _ in range(400):
        _packs_hear(*everybody)
        told.append(anew())
        if told[-1] == len(everybody):
            break
    assert told[-1] == len(everybody), told
    # (A round of pings may see two ticks: so many a round at the most.)
    assert max(y - x for x, y in zip([0] + told, told)) <= 4, told
    _packs_hear(*everybody, ticks=5)
    assert all(sum(p["reset"] for p in c.advancement_packets[m:]) == 1 for c, m in zip(everybody, marks))


@test(alone=True, slow=True, max_players=500, view_distance=2, tick_rate=20)
def advancements_pack_crowd(srv: Server):
    """(Printed, not asserted.) What packs cost with five hundred who stand there. First the commonest: an advancement of `tick`, whose function
    takes it back and counts, one of `location` that does the same, and one of `tick` with a condition that nobody meets. Then beside it one that
    collects: 2600 criteria of `tick`, each asking whether another advancement is made."""
    def answer(clients: list) -> None:          # (whoever leaves a question unanswered for fifteen seconds is out)
        clients[0].pump(0.0)
        still_here(clients[1:])
    clients = join_many(srv, 500, view=2, at_once=30, between=answer)
    a = clients[0]

    def all_hear(seconds: float) -> None:
        ends = time.monotonic() + seconds
        while time.monotonic() < ends:
            answer(clients)
            time.sleep(0.05)
    srv.console("op Bot000")
    while "Made Bot000 a server operator" not in srv.read_log():
        all_hear(0.05)

    def answers(line: str, has: str) -> list:
        mark, ends = len(a.chat), time.monotonic() + 60
        a.send("chat_command", mc.mc_str(line))
        while not any(has in str(m) for m in a.said(mark)):
            assert time.monotonic() < ends, (line, a.said(mark))
            all_hear(0.05)
        return [m for m in a.said(mark) if has in str(m)]

    def costs(what: str) -> None:
        all_hear(6)
        cpu, began = srv.cpu_seconds(), time.monotonic()
        all_hear(10)
        spent, took = srv.cpu_seconds() - cpu, time.monotonic() - began
        (said,) = answers("tick query", "commands.tick.query.percentiles")
        print(f"    {what}: {1000 * spent / took / 20:.2f} ms of CPU a tick, all threads; the tick itself, P50 P95 P99: {said['with'][:3]} ms")

    def reads(files: dict) -> None:
        _ground_pack(srv.world, "mine", files)
        answers("reload", "commands.reload.success")
        answers("datapack list enabled", "commands.datapack.list")
        all_hear(18)            # (all of them are told their advancements anew, two in a tick)
    costs("500 who stand there")
    answers("scoreboard objectives add n dummy", "commands.scoreboard.objectives.add.success")
    files = _apacks_of("advancement", {
        "tick": {"criteria": {"a": {"trigger": "minecraft:tick"}}, "rewards": {"function": "x:tick"}},
        "far": {"criteria": {"a": {"trigger": "minecraft:location"}}, "rewards": {"function": "x:far"}},
        "never": {"criteria": {"a": {"trigger": "minecraft:tick", "conditions": {"player": {"type": "minecraft:entity_properties", "entity": "this",
                                                                                            "predicate": {"minecraft:entity_tags": {"any_of": ["x"]}}}}}}},
    }) | _apacks_of("function", {"tick": ["advancement revoke @s only x:tick", "scoreboard players add @s n 1"], "far": ["advancement revoke @s only x:far"]})
    reads(files)
    costs("...with a function for each in every tick")
    before = answers("scoreboard players get @s n", "commands.scoreboard.players.get.success")[0]["with"][1]
    assert before > 100, before

    def made(name: str) -> dict:
        return {"trigger": "minecraft:tick", "conditions": {"player": {"type": "minecraft:entity_properties", "entity": "this", "predicate": {
            "minecraft:type_specific/player": {"advancements": {name: True}}}}}}
    reads(files | _apacks_of("advancement", {f"head{i}": {"criteria": APACKS_NEVER} for i in range(2600)} | {
        "all": {"criteria": {f"h{i}": made(f"x:head{i}") for i in range(2600)}}}))
    costs("...and 2600 criteria that ask for others")
