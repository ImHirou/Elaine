# SPDX-License-Identifier: GPL-3.0-or-later
# What the options of the server's own leave out or tune (src/server/options.*, docs/config.md, docs/conventions/options.md): what is
# off is off, what stands beside it works, and what was kept of it is there when it is on again. That each is vanilla's where nobody says
# otherwise, all the other scenarios say.

FEATURES_SWITCHED_OFF = failure("Advancements are switched off on this server")
FEATURES_NO_BOOK = failure("The recipe book is switched off on this server")
FEATURES_NOBODY = failure(tr("argument.entity.notfound.entity"))


def _features_start(srv: Server, view: int = 2, freeze: bool = True) -> Client:
    """Alice, an operator, who sees so far; in a game that stands still, unless it is not to."""
    a = srv.client()
    join(a, "Alice", view=view)
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    if freeze:
        assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
    return a


def _features_tag(a: Client, who: str, path: str) -> str:
    """A number of an entity's tag, as `/data get` shows it."""
    return shown(said_one(a, f"data get entity {who} {path}")["with"][1])


def _features_records(path: str) -> list:
    """The three runs of bytes of a player's file that say what it did - its statistics, its advancements, its recipes -, and ahead of
    them the number of ticks since it slept (server/save/player_data.hpp). Where they begin is where the three of them lie one
    behind the other, with versions of their own in front, and the statistics add up."""
    with open(path, "rb") as f:
        kept = f.read()
    assert kept[0] == PLAYER_VERSION, kept[0]
    found = []
    for at in range(1, len(kept) - 6):
        r = mc.Reader(kept)
        r.i = at
        try:
            awake, runs = r.i32(), []
            for _ in range(3):
                size = r.varint()
                assert size <= len(kept) - r.i
                runs.append(r.take(size))
            assert [run[0] for run in runs][::2] == [2, 2] and runs[1][0] in (1, 2) and runs[0][1:3] == PLAYER_DATA_VERSION  # (each run's own version; whose numbers)
            stats = mc.Reader(runs[0])
            stats.i = 3
            for kind, names in mc.STAT_TYPES:
                which = 0
                for _ in range(stats.varint()):
                    which += stats.varint() + 1
                    assert which <= len(names)
                    stats.svarint()
            stats.done()
            assert (len(runs[1]) - 5) % 12 == 0 and awake >= 0
        except (AssertionError, LookupError, struct.error):
            continue
        found.append([awake, *runs])
    assert len(found) == 1, (path, len(found))
    return found[0]


# ---------------------------------------------------------------------------- what players did

@test(gamemode="survival", options={"players.statistics": "false"})
def features_without_statistics_nothing_is_counted(srv: Server):
    """players.statistics off: whoever asks is answered, with nothing in it; an objective that counts by a statistic is made, and stays at
    nought, while one that counts deaths, which is no statistic, counts them."""
    a = _features_start(srv)
    a.go(11.5, SPAWN[1], 8.5)
    a.send("move_player_pos", struct.pack(">dddB", 11.5, SPAWN[1] + 1.0, 8.5, 0))
    a.send("move_player_pos", struct.pack(">dddB", 11.5, SPAWN[1], 8.5, 1))
    settle(a, ticks=30)
    assert a.ask_stats() == {} and a.ask_stats() == {} and a.stats == {}, a.stats
    for name, criterion in (("jumps", "minecraft.custom:minecraft.jump"), ("died", "minecraft.custom:minecraft.deaths"), ("deaths", "deathCount")):
        assert said_one(a, f"scoreboard objectives add {name} {criterion}")["translate"] == "commands.scoreboard.objectives.add.success"
        said_one(a, f"scoreboard players add Alice {name} 0")
    a.send("move_player_pos", struct.pack(">dddB", 11.5, SPAWN[1] + 1.0, 8.5, 0))
    a.send("move_player_pos", struct.pack(">dddB", 11.5, SPAWN[1], 8.5, 1))
    settle(a)
    run_command(a, "kill @s", ticks=6)
    come_back(a)
    scores = {name: said_one(a, f"scoreboard players get Alice {name}")["with"][1] for name in ("jumps", "died", "deaths")}
    assert scores == {"jumps": 0, "died": 0, "deaths": 1}, scores
    assert a.ask_stats() == {}


@test(options={"players.advancements": "false"})
def features_without_advancements_nothing_is_made(srv: Server):
    """players.advancements off: who joins is told once that it has none - a packet that begins anew, with nothing in it -, and nothing it
    does makes one: neither what it holds nor where it is is said to anybody. `/advancement` says that they are switched off; a selector that
    asks how far somebody is finds nobody, whichever way it asks. A recipe is learnt by crafting all the same."""
    a = _features_start(srv, freeze=False)
    nothing = {"reset": True, "added": [], "removed": [], "progress": {}, "show": False, "at": {}}
    assert a.advancement_packets == [nothing], a.advancement_packets
    mark = len(a.chat)
    for item in ("diamond", "cobblestone", "blaze_rod"):        # (of which each makes one: "Diamonds!")
        said_one(a, f"give @s {item}")
    a.open_tab("minecraft:story/root")
    settle(a, ticks=30)                                         # (a second of hers: where she is would be asked)
    assert a.advancement_packets == [nothing] and not a.advancements and not a.tab_packets, a.advancement_packets
    assert not _advancements_made(a, mark)
    for line in ("grant @s everything", "revoke @s everything", "grant @s only story/mine_stone"):
        assert said_one(a, "advancement " + line) == FEATURES_SWITCHED_OFF, line
    nobody = failure(tr("argument.entity.notfound.player"))
    for asked in ("true", "false"):
        assert said_one(a, "give @a[advancements={story/mine_stone=%s}] stone" % asked) == nobody, asked
    assert not any(e["recipe"]["result"].get("item") == plain("kStick", 4) for e in a.book.values())
    for slot in (1, 3):
        give(a, slot, I["kOakPlanks"], 1)
    settle(a)
    menu_click(a, 0, 0, PICKUP)
    settle(a)
    assert any(e["recipe"]["result"].get("item") == plain("kStick", 4) for e in a.book.values()), a.book_packets
    assert a.advancement_packets == [nothing]


@test(options={"players.recipe_book": "false"})
def features_without_a_recipe_book_nothing_is_learnt(srv: Server):
    """players.recipe_book off: a book is empty and stays so, whatever is crafted; `/recipe` and a knowledge book say why - and the
    knowledge book is not used up; a click on a recipe lays nothing. With the rule limited_crafting nobody could make anything, so
    everybody makes everything, and the log says that."""
    a = _features_start(srv, freeze=False)
    a.ignore = {"block_changed_ack"} | SURVIVES                 # (the rule's own event, and what a change of her mode tells)
    empty = {"replace": True, "added": {}, "removed": []}
    assert a.book_packets == [empty], a.book_packets
    mark = len(srv.read_log())
    assert said_one(a, "gamerule limited_crafting true")["translate"] == "commands.gamerule.set"
    srv.wait_log("everybody may craft everything", since=mark)
    for slot in (1, 3):
        give(a, slot, I["kOakPlanks"], 2)
    settle(a)
    assert a.slots[0] == plain("kStick", 4), a.slots[:5]
    menu_click(a, 0, 0, PICKUP)
    settle(a)
    assert a.cursor == plain("kStick", 4) and a.book_packets == [empty], a.book_packets
    for line in ("give @s *", "take @s *", "give @s stick"):
        assert said_one(a, "recipe " + line) == FEATURES_NO_BOOK, line
    said_one(a, "gamemode survival")                            # (whoever has infinite materials keeps a book in any case)
    said_one(a, 'give @s knowledge_book[recipes=["minecraft:torch"]]')
    settle(a)
    (slot,) = [i for i in range(36, 45) if a.slots[i] and a.slots[i][0] == I["kKnowledgeBook"]]
    hold(a, slot - 36)
    use(a, 1, 0.0, 0.0)
    settle(a, ticks=6)
    assert server_menu(a)[slot][:2] == (I["kKnowledgeBook"], 1), a.slots[slot]
    assert ("system", "The recipe book is switched off on this server", True) in a.chat, a.chat[-3:]
    before = server_menu(a)
    for display in range(0, 40):                                # (whichever recipes those are)
        a.place_recipe(display)
    settle(a)
    assert server_menu(a)[:5] == before[:5] and not a.ghosts and a.book_packets == [empty]


@test()
def features_what_was_kept_is_there_again():
    """A world whose server has statistics, advancements, recipe books and hunger, then has none of them, then has them again: the
    player's file is written on the way with the bytes it was read with, however much happened, and at the end she has walked as far as before,
    has made what she had made, knows what she knew and is as hungry. How long she has not slept is counted all the while: the phantoms ask."""
    world = tempfile.mkdtemp(prefix="world-features-")
    path = os.path.join(world, "playerstate", player_file("Alice"))
    off = {"players.statistics": "false", "players.advancements": "false", "players.recipe_book": "false", "players.hunger": "false"}
    srv = None

    def begins(options: dict) -> Client:
        nonlocal srv
        srv = Server(EXE, world=world, gamemode="survival", options=options)
        return _features_start(srv, freeze=False)

    def ends(a: Client) -> list:
        nonlocal srv
        since = len(srv.read_log())
        a.close()
        srv.wait_log("Alice left the game", since=since)
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
        return _features_records(path)

    try:
        a = begins({})
        a.go(11.5, SPAWN[1], 8.5)
        said_one(a, "advancement grant @s only story/mine_stone")
        said_one(a, "recipe give @s cake")
        run_command(a, "effect give @s hunger 1 255")
        until(a, lambda _: a.food is not None and a.food < 20, ticks=400)
        run_command(a, "effect clear @s")
        settle(a, ticks=20)                                     # (what it still cost is paid, a point of it a tick)
        hungry = a.food
        first = ends(a)

        slept = first[0]
        for visit in range(2):                                  # (...and what was kept is read, and kept, a second time)
            a = begins(off)
            assert a.ask_stats() == {} and not a.advancements and not a.book and a.food == 20, (a.stats, a.food)
            a.go(20.5, SPAWN[1], 8.5)
            for slot in (1, 3):
                give(a, slot, I["kOakPlanks"], 1)
            settle(a, ticks=20)
            if visit:                                           # ...and what is kept goes with her: to another dimension and back
                change_mode(a, "gamemode creative")
                cross_over(a, "execute in minecraft:the_nether run tp @s 8.5 70 8.5")
                cross_over(a, "execute in minecraft:overworld run tp @s 8.5 -60 8.5")
                settle(a, ticks=10)
            second = ends(a)
            assert second[1:] == first[1:], "what is switched off is written as it was read"
            assert second[0] > slept, (slept, second[0])
            slept = second[0]

        a = begins(off)                                         # ...and through a death, which has her awake anew
        run_command(a, "kill @s", ticks=6)
        come_back(a)
        settle(a, ticks=10)
        assert a.food == 20 and a.ask_stats() == {}, a.food
        second = ends(a)
        assert second[1:] == first[1:] and second[0] < slept, (slept, second[0])

        a = begins({})
        now = a.ask_stats()
        assert now["custom/minecraft:walk_one_cm"] == 300 and now["custom/minecraft:time_since_rest"] > second[0], (now, second[0])
        assert a.advancement_done("minecraft:story/mine_stone") and a.food == hungry, (a.advancements.keys(), a.food, hungry)
        assert any(e["recipe"]["result"].get("item") == plain("kCake") for e in a.book.values())
        ends(a)
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test(gamemode="survival", natural_health_regeneration="true", options={"players.hunger": "false"})
def features_nobody_gets_hungry(srv: Server):
    """players.hunger off: neither a way nor a jump nor the effect of that name costs anything, food and what is over of it stay as they
    begin, and an apple is not eaten, for its client says that it is full. A golden apple is - for what else it does. Health comes back as
    to who is full: a point in eighty ticks, and no sooner."""
    a = _features_start(srv, freeze=False)
    me = varint(a.entity_id)
    a.ignore = {"block_changed_ack"}
    a.send("player_command", me + varint(1) + varint(0))        # (she sprints)
    for i in range(60):
        a.send("move_player_pos", struct.pack(">dddB", SPAWN[0] + (9.0 if i % 2 == 0 else 0.0), SPAWN[1], SPAWN[2], 1))
        settle(a, ticks=1)
    a.send("player_command", me + varint(2) + varint(0))
    run_command(a, "effect give @s hunger 1 255")
    settle(a, ticks=30)
    run_command(a, "effect clear @s")
    keys = ("foodLevel", "foodSaturationLevel", "foodExhaustionLevel")
    assert [_features_tag(a, "@s", key) for key in keys] == ["20", "5.0f", "0.0f"]
    assert (a.food, a.saturation) == (20, 5.0) and a.health == 20.0
    # ---- she is hurt: a point, and eighty ticks to the next
    said_one(a, "damage @s 6 minecraft:cactus")
    settle(a)
    log, at = len(a.health_log), []
    for _ in range(2):
        health, n = a.health, 0
        while a.health == health:
            settle(a, ticks=1)
            n += 1
            assert n < 200, a.health_log[log:]                  # (no answer comes sooner than a tick)
        assert a.health == health + 1.0, a.health_log[log:]
        at.append(a.ask_stats()["custom/minecraft:play_time"])  # (which goes up with every tick of hers)
    assert 40 < at[1] - at[0] < 120, at                         # (and is asked some ticks behind that, either time)
    # ---- what she eats
    said_one(a, "give @s apple 2"), said_one(a, "give @s golden_apple 2")
    settle(a)
    hold(a, 0), use(a, 1, 0.0, 0.0)
    settle(a, ticks=50)
    assert server_menu(a)[36] == plain("kApple", 2)
    hold(a, 1), use(a, 2, 0.0, 0.0)
    until(a, lambda _: a.slots[37] == plain("kGoldenApple", 1), ticks=300)
    settle(a)
    assert float(_features_tag(a, "@s", "AbsorptionAmount").rstrip("f")) == 4.0
    assert [_features_tag(a, "@s", key) for key in keys] == ["20", "5.0f", "0.0f"]


@test(options={"players.join_messages": "false"})
def features_nobody_is_told_who_comes_and_goes(srv: Server):
    """players.join_messages off: who comes and who goes is in the tab list and in the log, and no line of the chat."""
    a = _features_start(srv, freeze=False)
    mark = len(a.chat)
    b = srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    b.close()
    a.expect("player_info_remove")
    settle(a)
    assert not a.chat[mark:], a.chat[mark:]
    log = srv.read_log()
    assert "Bob (" in log and "Bob left" in log and "Bob joined the game" not in log and "Bob left the game" not in log, log[-600:]


# ---------------------------------------------------------------------------- mobs

def _features_heads(a: Client, mobs: list, mark: int) -> int:
    """How often one of these has turned its head since then."""
    ids = {e.id for e in mobs}
    return sum(entry[0] == "rotate_head" and entry[1] in ids for entry in a.entity_log[mark:])


def _features_stirs(a: Client, mobs: list, since: tuple) -> bool:
    """Whether one of these has turned its head or gone anywhere since then (_features_now). (Where it is is told in 4096ths, and now and then
    whole: that is no way.)"""
    mark, were = since
    return _features_heads(a, mobs, mark) > 0 or any(math.dist(e.pos, was) > 0.01 for e, was in zip(mobs, were))


def _features_now(a: Client, mobs: list) -> tuple:
    return len(a.entity_log), [e.pos for e in mobs]


def _features_comes_to_rest(a: Client, mobs: list) -> None:
    """The game goes on until none of these has stirred for two hundred ticks. (Of six that think one looks about it in nearly every fifty:
    each time one of its looks comes to a draw in fifty.)"""
    for _ in range(20):
        since = _features_now(a, mobs)
        step_game(a, 200)
        if not _features_stirs(a, mobs, since):
            return
    raise AssertionError(f"they do not come to rest: {[e.pos for e in mobs]}")


def _features_herds(a: Client, kind: str, n: int = 6) -> tuple:
    """Some beside her and some eighty-eight blocks off, two blocks from each other."""
    return tuple([_mob(a, "k" + kind.capitalize(), f"summon {kind} {SPAWN[0] + far} {SPAWN[1]} {SPAWN[2] - 6 + 2 * i} {{OnGround:1b}}")
                  for i in range(n)] for far in (5, 88))


def _features_only_the_near_stir(a: Client, near: list, far: list) -> None:
    """For three hundred ticks, and until one of those beside her has."""
    here, there = _features_now(a, near), _features_now(a, far)
    for _ in range(20):
        step_game(a, 300)
        assert not _features_stirs(a, far, there), "those far off do not"
        if _features_stirs(a, near, here):
            return
    raise AssertionError("those beside her go about, and look about them")


@test(view_distance=10, options={"mobs.awake_within": "32"})
def features_a_mob_far_from_everybody_dozes(srv: Server):
    """mobs.awake_within: of two herds the one beside her goes about and looks about it, and the one eighty-eight blocks off does neither, once
    each of it has come to rest. Its body is as ever: what is hit is hurt, and runs, for something has happened to it; what has the ground taken
    from under it falls. Its time goes on: a calf is grown when it is time. Somebody comes near, and it looks about it again."""
    a = _features_start(srv, view=10)
    far_x = SPAWN[0] + 88
    near, far = _features_herds(a, "cow")
    run_command(a, f'summon cow {far_x + 6} {SPAWN[1]} {SPAWN[2]} {{Tags:["runs"],OnGround:1b}}')
    run_command(a, f'summon cow {far_x + 9} {SPAWN[1]} {SPAWN[2]} {{Tags:["calf"],Age:-300,OnGround:1b,{NO_SPEED}}}')
    _features_comes_to_rest(a, far)
    _features_only_the_near_stir(a, near, far)
    assert int(_features_tag(a, "@e[tag=calf,limit=1]", "Age")) >= 0, "it has grown up meanwhile"

    # ---- one that is hit
    where = lambda tag: [float(v.rstrip("d")) for v in _features_tag(a, f"@e[tag={tag},limit=1]", "Pos").strip("[]").split(", ")]  # noqa: E731
    was = where("runs")
    said_one(a, "damage @e[tag=runs,limit=1] 1 minecraft:cactus")
    assert _features_tag(a, "@e[tag=runs,limit=1]", "Health") == "9.0f"
    for _ in range(10):
        step_game(a, 10)
        if math.dist(where("runs"), was) > 1.0:
            break
    assert math.dist(where("runs"), was) > 1.0, "it is hit, and runs"
    # ---- one that stands on nothing
    x, y, z = where("calf")
    run_command(a, f"fill {math.floor(x) - 1} {SPAWN[1] - 1:.0f} {math.floor(z) - 1} {math.floor(x) + 1} {SPAWN[1] - 1:.0f} {math.floor(z) + 1} air")
    for _ in range(20):                                         # (once it is down it may hop: one that was on its way somewhere is so still)
        step_game(a, 1)
        if where("calf")[1] == y - 1.0:
            break
    assert where("calf")[1] == y - 1.0, where("calf")

    # ---- somebody comes
    run_command(a, f"tp @s {far_x - 20} {SPAWN[1]} {SPAWN[2]}", ticks=20)
    since = _features_now(a, far)
    for _ in range(40):
        step_game(a, 20)
        if _features_stirs(a, far, since):
            break
    assert _features_stirs(a, far, since), "they go about again"


@test(view_distance=10, options={"mobs.awake_within": "32"})
def features_who_dozes_may_go_as_ever(srv: Server):
    """Mob.checkDespawn, of a mob that dozes: a zombie eighty-eight blocks off is there; once everybody is further than 128 from it it is
    gone within a second, though it is asked nothing else - or the caps would be full of those nobody sees. One that is to stay stays; and
    a peaceful world has none of either."""
    a = _features_start(srv, view=10)
    run_command(a, "time set 18000")
    far_x = SPAWN[0] + 88
    for tag, more in (("goes", ""), ("stays", ",PersistenceRequired:1b")):
        run_command(a, f'summon zombie {far_x} {SPAWN[1]} {SPAWN[2]} {{Tags:["{tag}"],OnGround:1b,{NO_SPEED}{more}}}')
    step_game(a, 160)
    assert _features_tag(a, "@e[tag=goes,limit=1]", "Health") == "20.0f"
    run_command(a, f"tp @s {SPAWN[0] - 50} {SPAWN[1]} {SPAWN[2]}", ticks=20)
    step_game(a, 25)
    assert said_one(a, "data get entity @e[tag=goes,limit=1] Health") == FEATURES_NOBODY
    assert _features_tag(a, "@e[tag=stays,limit=1]", "Health") == "20.0f"
    run_command(a, "difficulty peaceful")
    step_game(a, 25)
    assert said_one(a, "data get entity @e[tag=stays,limit=1] Health") == FEATURES_NOBODY


@test(gamemode="survival", options={"mobs.think": "false"})
def features_a_mob_without_a_mind_is_a_body(srv: Server):
    """mobs.think off: a zombie two blocks from a player does nothing to it, a cow does not look about it. They fall, are pushed out of each
    other, are hurt and thrown back; and a dead one is dead."""
    a = _features_start(srv)
    run_command(a, "time set 18000")
    x, y, z = SPAWN
    zombie = _mob(a, "kZombie", f"summon zombie {x + 2} {y} {z} {{OnGround:1b}}")
    cow = _mob(a, "kCow", f'summon cow {x} {y + 3} {z + 5} {{Tags:["falls"]}}')         # (a fall of three blocks hurts nobody)
    pigs = [_mob(a, "kPig", f'summon pig {x - 5 + d} {y} {z} {{Tags:["pig"],OnGround:1b}}') for d in (0.0, 0.3)]
    mark = len(a.entity_log)
    step_game(a, 300)
    assert zombie.pos == (x + 2, y, z) and a.health in (None, 20.0), (zombie.pos, a.health)
    assert cow.pos == (x, y, z + 5) and not _features_heads(a, [zombie, cow, *pigs], mark), (cow.pos, a.entity_log[mark:])
    assert abs(pigs[0].pos[0] - pigs[1].pos[0]) > 0.6, [p.pos for p in pigs]
    said_one(a, "damage @e[tag=falls,limit=1] 4 minecraft:player_attack by @s")
    step_game(a, 40)
    assert _features_tag(a, "@e[tag=falls,limit=1]", "Health") == "6.0f"
    thrown = cow.pos
    assert 0.2 < math.dist(thrown, (x, y, z + 5)) < 2.0, thrown
    step_game(a, 200)
    assert cow.pos == thrown, "it flees from nobody"
    said_one(a, "kill @e[tag=falls]")
    step_game(a, 25)
    assert cow.id not in a.entities


@test(view_distance=10, options={"mobs.awake_within": "32"})
def features_one_that_dozes_grows_idle_as_ever(srv: Server):
    """Mob.checkDespawn asks who has been idle for six hundred ticks and no sooner: one zombie that dozes by itself, eighty-eight blocks from
    the only player, is there after five hundred and seventy, however often it was looked at."""
    a = _features_start(srv, view=10)
    run_command(a, "time set 14000")
    run_command(a, f'summon zombie {SPAWN[0] + 88} {SPAWN[1]} {SPAWN[2]} {{Tags:["z"],OnGround:1b,{NO_SPEED}}}')
    for ticks in (190, 190, 190):
        step_game(a, ticks)
        assert _features_tag(a, "@e[tag=z,limit=1]", "Health") == "20.0f"


@test(view_distance=10, options={"mobs.awake_within": "32"})
def features_what_is_tame_comes_after_whose_it_is(srv: Server):
    """FollowOwnerGoal, of a wolf that has stood beside her for long: she is a hundred blocks off all at once, and it is with her - who is
    tame and free to follow does not doze. One that was told to sit stays where it sits."""
    a = _features_start(srv, view=10)
    x, y, z = SPAWN
    hers = _wolf_owner("Alice") + ",OnGround:1b"
    follows = _mob(a, "kWolf", f'summon wolf {x + 2} {y} {z + 1} {{{hers},Tags:["follows"]}}')
    sits = _mob(a, "kWolf", f'summon wolf {x + 2} {y} {z - 8} {{{hers},Sitting:1b,Tags:["sits"]}}')
    step_game(a, 300)
    run_command(a, f"tp @s {x + 100} {y} {z}", ticks=20)
    for _ in range(12):
        step_game(a, 10)
        if math.dist(follows.pos, (x + 100, y, z)) < 12.0:
            break
    assert math.dist(follows.pos, (x + 100, y, z)) < 12.0, follows.pos
    # (Where it sits is where whoever ran into it has pushed it: nobody is there who would by now.)
    _features_comes_to_rest(a, [sits])
    since = _features_now(a, [sits])
    step_game(a, 600)
    assert not _features_stirs(a, [sits], since) and sits.pos[0] < x + 10, sits.pos


@test(view_distance=10, options={"mobs.awake_within": "32"})
def features_a_mob_with_a_brain_dozes_and_fights_on(srv: Server):
    """Mobs that think with a Brain: goats eighty-eight blocks off stand still once each of them has come to rest, and those beside her go on
    strolling. A piglin that has somebody before it whom it is after shoots on, however far everybody is."""
    a = _features_start(srv, view=10)
    x, y, z = SPAWN
    near, far = _features_herds(a, "goat")
    run_command(a, f"summon wither_skeleton {x + 88} {y} {z + 24} {{Tags:[\"prey\"],NoAI:1b,PersistenceRequired:1b,OnGround:1b,"
                   "attributes:[{id:\"minecraft:max_health\",base:1024d}],Health:1024f}")
    run_command(a, f'summon piglin {x + 81} {y} {z + 24} {{IsImmuneToZombification:1b,PersistenceRequired:1b,CannotHunt:1b,OnGround:1b,'
                   f'{NO_SPEED},equipment:{{mainhand:{{id:"minecraft:crossbow"}}}}}}')
    health = lambda: float(_features_tag(a, "@e[tag=prey,limit=1]", "Health").rstrip("f"))      # noqa: E731
    _features_comes_to_rest(a, far)
    had = health()
    _features_only_the_near_stir(a, near, far)
    for _ in range(10):
        if health() < had:
            break
        step_game(a, 100)
    assert health() < had < 1024.0, (had, health())


@test(options={"mobs.think": "false"})
def features_without_a_mind_what_has_begun_comes_to_its_end(srv: Server):
    """mobs.think off: what is only counted in a mob's own tick is counted all the same. A wither that gathers its strength is through with
    it and can be hurt from then on; a warden that is called up stands on the ground after a hundred and thirty-four ticks, and can be hurt;
    a wandering trader whose time is over is gone, and one that is to stay stays; a creeper that was lit goes off."""
    a = _features_start(srv, view=3)
    x, y, z = SPAWN
    run_command(a, "gamerule mob_griefing false")
    trader = _mob(a, "kWanderingTrader", f"summon wandering_trader {x - 4} {y} {z - 6} {{DespawnDelay:60,OnGround:1b}}")
    other = _mob(a, "kWanderingTrader", f"summon wandering_trader {x - 6} {y} {z - 6} {{OnGround:1b}}")
    step_game(a, 58)
    assert trader.id in a.entities
    step_game(a, 4)
    assert trader.id not in a.entities and other.id in a.entities

    setblock(a, (30, -60, 8), "sculk_shrieker[can_summon=true,shrieking=true]{warning_level:4}")
    setblock(a, (30, -60, 8), "air destroy")
    settle(a)
    (warden,) = of_type(a, "kWarden").values()
    hurt = lambda who: said_one(a, f"damage @e[type={who},limit=1] 10 minecraft:mob_attack").get("translate") == "commands.damage.success"  # noqa: E731
    assert _warden_pose(warden) == "Emerging" and not hurt("warden")
    step_game(a, 130)
    assert _warden_pose(warden) == "Emerging"
    step_game(a, 8)
    assert _warden_pose(warden) == "Standing" and hurt("warden"), warden.data

    wither = _mob(a, "kWither", f"summon wither {x + 14} {y} {z + 20} {{Invul:40}}")
    assert not hurt("wither")
    step_game(a, 45)
    assert _wither_shows(wither, WITHER_DATA["kIdInv"]) == 0 and hurt("wither"), wither.data

    creeper = _mob(a, "kCreeper", f"summon creeper {x - 14} {y} {z + 14} {{ignited:1b,OnGround:1b}}")
    step_game(a, 25)
    assert creeper.id in a.entities
    step_game(a, 10)
    assert creeper.id not in a.entities


@test(view_distance=6, options={"mobs.think": "false"})
def features_without_a_mind_who_hovers_or_swims_is_a_body_too(srv: Server):
    """mobs.think off, of what never comes to rest: ghasts hang where they were put, and are gone for being idle forty blocks from everybody as
    they would be with a mind - each at a draw in eight hundred a tick once it has been idle for six hundred -, but for the one that is
    to stay. A cod in its tank is alive and in it."""
    a = _features_start(srv, view=6)
    x, y, z = SPAWN
    ghasts = [_mob(a, "kGhast", f"summon ghast {x + 45} {y + 10} {z - 40 + 7 * i} {{OnGround:0b}}") for i in range(10)]
    stays = _mob(a, "kGhast", f"summon ghast {x + 45} {y + 20} {z} {{PersistenceRequired:1b}}")
    run_command(a, "fill 12 -60 4 14 -57 6 glass"), run_command(a, "fill 13 -59 5 13 -58 5 water")
    cod = _mob(a, "kCod", "summon cod 13.5 -58.5 5.5 {PersistenceRequired:1b}")
    where = [g.pos for g in ghasts]
    step_game(a, 500)
    assert [g.pos for g in ghasts] == where and all(g.id in a.entities for g in ghasts), "they hang there, and are not idle for long yet"
    for _ in range(10):
        mark = len(srv.read_log())
        srv.console("tick sprint 400")
        srv.wait_log("Sprint completed", timeout=60, since=mark, clients=(a,))
        settle(a)
        a.mark_chat_read()
    assert sum(g.id in a.entities for g in ghasts) < 5, "after four thousand ticks one in a hundred and thirty is left"
    assert stays.id in a.entities and cod.id in a.entities and -59.1 < cod.pos[1] < -57.0, cod.pos


def _features_night(srv: Server, at: int | None = None) -> Client:
    """The beginning of a night on flat ground, where monsters come by themselves, and nobody has come yet. `at`: so many ticks behind a
    whole four hundred of the world's time."""
    a = _features_start(srv, view=5)
    clear_mobs(a)
    if at is not None and (ticks := (at - _features_time(a)) % 400):
        step_game(a, ticks)
    run_command(a, "time set 14000")                            # (and nine thousand ticks of it are to come)
    run_command(a, "gamerule spawn_mobs true")
    run_command(a, "difficulty hard")                           # (whether monsters come is settled as it is set)
    return a


def _features_time(a: Client) -> int:
    return int(said_one(a, "time query gametime", ticks=1)["with"][0])


def _features_count(a: Client) -> int:
    """How many there are, of whatever kind, wherever they are - and there are no more of them."""
    said = run_command(a, "kill @e[type=!player]")["said"]
    if said == [FEATURES_NOBODY]:
        return 0
    return 1 if said[0]["translate"].endswith("single") else said[0]["with"][0]


@test(view_distance=5, spawn_mobs="true", options={"mobs.caps.monster": "2", "mobs.caps.creature": "0", "mobs.caps.ambient": "0"})
def features_there_are_as_many_as_the_caps_say(srv: Server):
    """mobs.caps: where there would be seventy monsters there are two, and those a round brought above that - it asks before it begins, and
    the chunks of one round three times four each."""
    a = _features_night(srv)
    for _ in range(12):
        mark = len(srv.read_log())
        srv.console("tick sprint 200")
        srv.wait_log("Sprint completed", since=mark, clients=(a,), timeout=60)
    settle(a)
    a.mark_chat_read()
    n = _features_count(a)
    assert 1 <= n <= 14, n


@test(view_distance=5, spawn_mobs="true", options={"mobs.spawn_every": "400"})
def features_a_round_of_spawning_comes_as_often_as_is_said(srv: Server):
    """mobs.spawn_every: in the three hundred and ninety-odd ticks between two rounds nobody comes, and with one of them somebody does."""
    a = _features_night(srv, at=5)
    for _ in range(12):
        step_game(a, 390)                                       # ...to five ticks before the next
        assert _features_time(a) % 400 == 395 and _features_count(a) == 0, _features_time(a)
        step_game(a, 10)
        if _features_count(a):
            break
    else:
        raise AssertionError("nobody came in twelve rounds")


# ---------------------------------------------------------------------------- what lies about, and who pushes whom

@test(options={"entities.item_seconds": "5", "entities.arrow_seconds": "1", "entities.orb_seconds": "3"})
def features_what_lies_about_lies_as_long_as_is_said(srv: Server):
    """entities.item_seconds, arrow_seconds, orb_seconds: an item is gone after a hundred ticks, at rest as it is, an arrow after twenty in
    the ground, an orb after sixty - and not before. (She stands too far off to take any of them.)"""
    a = _features_start(srv, view=3)
    x, y, z = SPAWN[0] + 20, SPAWN[1], SPAWN[2]
    item = _mob(a, "kItem", f'summon item {x} {y} {z} {{Item:{{id:"minecraft:stone",count:1}},OnGround:1b}}')
    orb = _mob(a, "kExperienceOrb", f"summon experience_orb {x} {y} {z + 4} {{Value:3}}")
    arrow = _mob(a, "kArrow", f"summon arrow {x} {y + 0.2} {z - 4} {{Motion:[0d,-1d,0d]}}")
    there = lambda: (item.id in a.entities, orb.id in a.entities, arrow.id in a.entities)      # noqa: E731
    step_game(a, 18)
    assert there() == (True, True, True), there()
    step_game(a, 10)
    assert there() == (True, True, False), there()
    step_game(a, 30)
    assert there() == (True, True, False), there()
    step_game(a, 4)
    assert there() == (True, False, False), there()
    step_game(a, 37)
    assert there() == (True, False, False), there()
    step_game(a, 3)
    assert there() == (False, False, False), there()


@test(options={"entities.item_seconds": "400"})
def features_an_item_may_lie_longer_than_vanillas(srv: Server):
    """entities.item_seconds of more than vanilla's three hundred: an item is there after 6100 ticks, and gone after 8000. The one that
    `/give` shows flying into her lives for a tick (ItemEntity.makeFakeItem), however long the others do."""
    a = _features_start(srv, view=3)
    item = _mob(a, "kItem", f'summon item {SPAWN[0] + 20} {SPAWN[1]} {SPAWN[2]} {{Item:{{id:"minecraft:stone",count:1}},OnGround:1b}}')

    def sprint(ticks: int) -> None:
        mark = len(srv.read_log())
        srv.console(f"tick sprint {ticks}")
        srv.wait_log("Sprint completed", timeout=120, since=mark, clients=(a,))
        a.mark_chat_read()
        settle(a)
        a.mark_chat_read()

    said_one(a, "give @s stone 3")
    step_game(a, 3)
    assert set(of_type(a, "kItem")) == {item.id}, of_type(a, "kItem")
    sprint(6100)
    assert item.id in a.entities
    sprint(1950)
    assert item.id not in a.entities


@test(options={"entities.push": "false"})
def features_nobody_pushes_anybody(srv: Server):
    """entities.push off: pigs that stand in each other go on doing so, and thirty in one place, who would crush each other, are not
    hurt."""
    a = _features_start(srv)
    x, y, z = SPAWN[0] + 5, SPAWN[1], SPAWN[2]
    pigs = [_mob(a, "kPig", f'summon pig {x + i % 2 * 0.25} {y} {z} {{Tags:["pig"],OnGround:1b,{NO_SPEED}}}') for i in range(30)]
    step_game(a, 60)
    assert [p.pos for p in pigs] == [(x + i % 2 * 0.25, y, z) for i in range(30)], [p.pos for p in pigs][:4]
    assert len(of_type(a, "kPig")) == 30 and not a.damage_events, a.damage_events[:3]


# ---------------------------------------------------------------------------- the world

@test()
def features_water_stays_where_it_is_put_until_it_may_flow():
    """world.fluids off: a source of water is one block of it, for as long as nobody says otherwise, and a restart changes nothing about
    that. On again it flows, as if it had just been put there."""
    world = tempfile.mkdtemp(prefix="world-features-water-")
    srv = None
    water, source = mc.BLOCK["kWater"], (8, -60, 12)
    try:
        for visit, flows in enumerate((False, False, True)):
            srv = Server(EXE, world=world, options={} if flows else {"world.fluids": "false"})
            srv.console("tick freeze")                          # (or what flows while she joins comes in the middle of that)
            srv.wait_log("The game is frozen")
            a = srv.client()
            join(a, "Alice", view=3)
            a.send("player_loaded")
            settle(a)
            srv.console("tick unfreeze")
            srv.typed()
            if visit == 0:
                make_op(srv, a, "Alice")
                assert run_command(a, "setblock 8 -60 12 water")["blocks"] == {source: water}
            if flows:                                           # (what has flowed before she came is in the chunk she was sent)
                until(a, lambda _: all(a.block_at(pos) == water + 7 for pos in ring(source, 7)), ticks=400)
            else:
                collect(a, ticks=60)
                assert [a.block_at(pos) for pos in [source, *ring(source, 1)]] == [water] + [AIR] * 4, visit
            assert srv.stop() == 0, srv.read_log()
            os.unlink(srv.log.name)
            srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test(options={"world.vibrations": "false"})
def features_a_sensor_hears_nothing(srv: Server):
    """world.vibrations off: a sculk sensor hears neither a stone that is set beside it nor who comes down on it, and a catalyst nobody
    die. (That each of them would, two scenarios of the sensor and the catalyst say.)"""
    a = _features_start(srv)
    sensor, catalyst = (8, -60, 13), (14, -61, 13)
    run_command(a, "setblock 8 -60 13 sculk_sensor"), run_command(a, "setblock 14 -61 13 sculk_catalyst")
    step_game(a, 3)
    run_command(a, "setblock 10 -60 13 stone")
    assert sensor not in step_game(a, 6)
    run_command(a, f"summon cow 8.5 -58 13.5 {{{NO_SPEED}}}")
    assert sensor not in step_game(a, 20)
    run_command(a, 'summon pig 14.5 -60 15.5 {Tags:["dies"],' + NO_SPEED + "}")
    run_command(a, "kill @e[tag=dies]")
    blocks = step_game(a, 6)
    assert catalyst not in blocks and not a.vibrations, (blocks, a.vibrations)


@test(gamemode="survival", options={"world.vibrations": "false"})
def features_a_shrieker_warns_nobody(srv: Server):
    """world.vibrations off: who steps on a shrieker that may call a warden is not warned, and it does not shriek; one that shrieked as its
    world was saved falls silent, and nobody comes. (Each does: a_sculk_shrieker_warns_of_a_warden, warden_comes_up.)"""
    a = _features_start(srv)
    at, calls = (8, -60, 14), mc.BLOCK["kSculkShrieker"] - 4    # can_summon: true, false; shrieking: true, false; waterlogged
    setblock(a, at, "sculk_shrieker[can_summon=true]")
    a.level_events.clear()
    got = run_command(a, "tp @s 8.5 -59.5 14.5", ticks=6)["blocks"]
    assert at not in got and at not in step_game(a, 5) and not [e for e in a.level_events if e[0] == 3007], (got, a.level_events)
    assert "warning_level: 0" in shown(said_one(a, "data get entity @s warden_spawn_tracker")["with"][1])
    setblock(a, at, "air")
    setblock(a, at, "sculk_shrieker[can_summon=true,shrieking=true]{warning_level:4}")
    setblock(a, at, "air destroy")
    step_game(a, 10)
    assert not of_type(a, "kWarden") and mc.EFFECT["kDarkness"] not in a.effects.get(a.entity_id, {}), a.effects


# ---------------------------------------------------------------------------- what it costs

def _features_memory(srv: Server) -> float:
    """The memory of the server's own, in KiB (its private pages: smaps_rollup)."""
    with open(f"/proc/{srv.proc.pid}/smaps_rollup") as f:
        return sum(float(line.split()[1]) for line in f if line.startswith(("Private_Dirty:", "Private_Clean:")))


@test(alone=True, slow=True)
def features_what_is_saved():
    """Prints what statistics, advancements and the recipe book cost, by the server's own account and the system's: with all three and
    without each - the memory of a hundred players, the bytes of the hundredth's join, and what the entities' own ticks and all else of a tick
    take with five hundred who stand and who walk. (For docs/config.md. Asserts only that there is less of it.)"""
    said = {}
    for name, off in (("all three", ()), ("no statistics", ("statistics",)), ("no advancements", ("advancements",)),
                      ("no recipe book", ("recipe_book",)), ("none", ("statistics", "advancements", "recipe_book"))):
        srv = Server(EXE, max_players=500, view_distance=2, tick_rate=20, options={f"players.{what}": "false" for what in off})
        try:
            one = join_many(srv, 1, view=2)
            settle(one[0])
            before = _features_memory(srv)
            clients = one + _features_crowd(srv, 1, 101)
            time.sleep(0.5)     # (a few ticks: what they are sent is dropped unread, so no answer can be waited for)
            still_here(clients)
            memory = (_features_memory(srv) - before) / 100
            joined = _features_join_bytes(srv, "Late")
            clients += _features_crowd(srv, 101, 499, clients)
            still = _features_tick(srv, clients, False)
            walking = _features_tick(srv, clients, True)
            said[name] = (memory, joined, still, walking)
            print(f"            {name:16} {memory:7.1f} KiB a player, {joined:6} bytes a join, {still:.3f} ms a tick standing, {walking:.3f} walking")
        finally:
            srv.stop()
    # (The memory is asked of a release: what a build with sanitizers keeps beside each allocation is more than what is measured, and by chance.)
    assert said["none"][1] < said["all three"][1], said
    assert said["none"][0] < said["all three"][0] or "release" not in EXE, said


@test(alone=True, slow=True)
def features_what_dozing_saves():
    """Prints what a tick costs with a thousand cows six chunks from the only player there is: where every mob thinks, and where one that is
    further than 32 blocks from everybody dozes. (For docs/config.md. Asserts only that it is less.)"""
    cost = {}
    for within in ("0", "32"):
        srv = Server(EXE, view_distance=10, options={"mobs.awake_within": within})
        try:
            a = _features_start(srv, view=10)
            for i in range(1000):
                srv.console(f"summon cow {SPAWN[0] + 84 + i % 25 * 1.25} {SPAWN[1]} {SPAWN[2] - 40 + i // 25 * 2} {{OnGround:1b}}")
            srv.typed()
            settle(a, ticks=8)
            step_game(a, 300)                                   # (who strolls comes to rest: nobody has been near it for a hundred ticks)
            mark = len(srv.read_log())
            srv.console("tick sprint 600")
            log = srv.wait_log("Sprint completed", timeout=120, since=mark, clients=(a,))
            report = re.search(r"Sprint completed with ([0-9.]+) ticks per second, or ([0-9.]+) ms per tick", log[mark:])
            assert report, log[mark:][-400:]
            cost[within] = float(report.group(2))
            print(f"            a thousand cows far off, awake within {within}: {cost[within]:.3f} ms a tick")
        finally:
            srv.stop()
    assert cost["32"] < cost["0"], cost


def _features_crowd(srv: Server, first: int, last: int, there: list = ()) -> list:
    """Bots by the numbers, thirty at a time, each with its first ticks behind it; those who are there already go on answering."""
    made = []
    for at in range(first, last, 30):
        def one(i: int, into: dict) -> None:
            c = srv.client(timeout=60)
            join(c, f"Walks{i:03d}", view=2)
            c.send("player_loaded")
            into[i] = c
        got: dict = {}
        threads = [threading.Thread(target=one, args=(i, got)) for i in range(at, min(at + 30, last))]
        for t in threads:
            t.start()
        for t in threads:
            t.join()
        assert len(got) == len(threads), "somebody could not join"
        made += [got[i] for i in sorted(got)]
        still_here([*there, *made])
    return made


def _features_join_bytes(srv: Server, name: str) -> int:
    """How many bytes the server sends one who joins, up to the end of its first ticks, without its chunks (the smallest view)."""
    c = srv.client()
    n = [0]
    fill = c._fill

    def counted() -> None:
        had = len(c.buf)
        fill()
        n[0] += len(c.buf) - had
    c._fill = counted
    join(c, name)
    c.send("player_loaded")
    settle(c, ticks=6)
    c.close()
    return n[0]


def _features_tick(srv: Server, clients: list, walks: bool, seconds: int = 11) -> float:
    """What a tick costs, on the average of two of the server's own accounts of a hundred."""
    before = len(tick_stats(srv))
    for tick in range(seconds * 20):
        begun = time.time()
        if walks:
            for i, c in enumerate(clients):
                # (None of them further than ten blocks from where all of them begin: no packet takes anybody further.)
                x, z = SPAWN[0] - 7 + i % 23 * 0.625 + tick % 4 * 0.25, SPAWN[2] - 6.5 + i // 23 * 0.59375
                c.send("move_player_pos", struct.pack(">dddB", x, SPAWN[1], z, 1))
        still_here(clients)
        time.sleep(max(0.0, 0.05 - (time.time() - begun)))
    told = tick_stats(srv)[before + 1:]
    assert told, "no account of its ticks"
    return sum(float(line[0]) for line in told) / len(told)
