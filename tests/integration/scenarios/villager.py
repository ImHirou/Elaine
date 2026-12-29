# SPDX-License-Identifier: GPL-3.0-or-later
# The villager itself (server/mobs/mob_villager.cpp): a hand on it, what it sells and for how much, what it thinks of whom, what it
# takes up, its young of an egg, and whose its bed is when it is gone. What it does by itself all day is its Brain's.
#
# (Who trades and with what is clicked as in trader.py, whose helpers these are. A villager with an AI and neither a workplace nor
# any experience gives up its trade - ResetProfession -: here one has NoAI, or some experience.)

VILLAGER_AT = f"{SPAWN[0] + 2} {SPAWN[1]} {SPAWN[2]}"
VILLAGER_ONE = "@e[type=villager,limit=1]"
VILLAGER_ANGRY, VILLAGER_HAPPY, VILLAGER_LOVES = 13, 14, 18         # EntityEvent


def _villager(a: Client, more: str = "", at: str = VILLAGER_AT, how: str = NO_SPEED):
    """A villager that goes nowhere, two ticks old."""
    e = _mob(a, "kVillager", f"summon villager {at} {{OnGround:1b,{how}{more}}}")
    step_game(a, 2)
    return e


def _villager_and_bob(srv: Server) -> tuple:
    """Alice, an operator in a game that stands still, and Bob beside her."""
    a = wet_start(srv)
    b = srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    settle(a, b)
    return a, b


def _villager_data(trade: str, level: int = 1, kind: str = "plains") -> str:
    return f',VillagerData:{{type:"minecraft:{kind}",profession:"minecraft:{trade}",level:{level}}}'


def _villager_heard(*said: tuple) -> str:
    """Its `Gossips`, of (kind, how much, of whom)."""
    return ",Gossips:[" + ",".join(f'{{Type:"{kind}",Value:{n},Target:{of}}}' for kind, n, of in said) + "]"


def _villager_knows(a: Client, who: str) -> dict:
    """...and what of that an operator is told it has heard by now: {(of whom, kind): how much}."""
    rows: dict = {}
    while _trader_is(a, who, f"Gossips[{len(rows)}]"):
        of, kind, n = _gossip(a, who, len(rows))
        rows[of, kind.strip('"')] = int(n)
    return rows


def _villager_remembers(**places: tuple) -> str:
    """Its `Brain`, that knows these places: job_site=(x, y, z)."""
    return ",Brain:{memories:{" + ",".join(f'"minecraft:{key}":{{value:{{dimension:"minecraft:overworld",pos:[I;{at[0]},{at[1]},{at[2]}]}}}}'
                                           for key, at in places.items()) + "}}"


def _villager_events(c: Client, e, what: int, mark: int = 0) -> int:
    return sum(entry == ("entity_event", e.id, what) for entry in c.entity_log[mark:])


def _villager_counts_down(a: Client, e, mark: int) -> None:
    """It says no, and its head shakes for forty ticks, a tick less in each (setUnhappy; Villager.tick)."""
    unhappy = lambda: e.data.get(mc.VILLAGER_DATA["kUnhappyCounter"], (0, 0))[1]            # noqa: E731
    assert [s[0] for s in a.sounds[mark:]].count(mc.SOUND["kEntityVillagerNo"]) == 1 and unhappy() == 40, (a.sounds[mark:], e.data)
    step_game(a, 1)
    assert unhappy() == 39
    step_game(a, 38)
    assert unhappy() == 1
    step_game(a, 5)
    assert unhappy() == 0


@test()
def test_villager_has_the_trades_of_its_level(srv: Server):
    """The first who asks a villager for its offers has them made (AbstractVillager.getOffers, Villager.updateTrades): two of the trade
    set its profession has for its level - of a farmer's first, of four crops and bread; of its second, and nothing of the first,
    where a tag says that it is there -, none twice, and it has the same ever after. Its client is told its level, its experience, that
    there is a bar of it, and that what is sold out comes again; the screen has the name of its trade."""
    a = wet_start(srv)
    emerald = I["kEmerald"]
    buys = lambda crop, n, xp: ((I[crop], n, {}), plain("kEmerald"), xp)        # noqa: E731
    sells = lambda what, n, xp: ((emerald, 1, {}), plain(what, n), xp)          # noqa: E731
    first = [buys("kWheat", 20, 2), buys("kPotato", 26, 2), buys("kCarrot", 22, 2), buys("kBeetroot", 15, 2), sells("kBread", 6, 1)]
    second = [buys("kPumpkin", 6, 10), sells("kPumpkinPie", 4, 5), sells("kApple", 4, 5)]
    for level, xp, trades in ((1, 0, first), (2, 10, second)):
        v = _villager(a, _villager_data("farmer", level) + f",Xp:{xp}", how="NoAI:1b")
        assert not _trader_is(a, VILLAGER_ONE, "Offers"), "nobody has asked it"
        w = _trader_click(a, v)
        assert w and w["type"] == "kMerchant" and w["title"]["translate"] == "entity.minecraft.villager.farmer", w
        t = w["trades"]
        assert (t["level"], t["xp"], t["progress"], t["restocks"]) == (level, xp, True, True), t
        sold = [(o["a"], o["result"], o["xp"]) for o in t["offers"]]
        assert len(sold) == 2 and sold[0] != sold[1] and all(s in trades for s in sold), sold
        assert all((o["b"], o["out"], o["uses"], o["special"], o["demand"]) == (None, False, 0, 0, 0) for o in t["offers"]), t["offers"]
        close_window(a)
        settle(a)
        assert _trader_click(a, v)["trades"]["offers"] == t["offers"], "they are made once"
        close_window(a)
        settle(a)
        run_command(a, "kill @e[type=villager]")
        step_game(a, 22)


@test()
def test_villager_rises_with_what_it_sells(srv: Server):
    """Villager.rewardTradeXp: a trade is worth to the villager what its offer says, and three to six points to who trades, in one orb.
    The trade that brings it to the next level's experience (ten, for the second) puts it there at once: with two more offers behind
    those it has, shown in the screen that is open, regeneration for ten seconds, and five points more in the orb. That is one level a
    trade, whatever it has, and none behind the fifth. A tick later it thinks two points of `trading` better of who bought, however
    often that was, and stars rise from it (customServerAiStep: event 14)."""
    a = wet_start(srv)
    farmer, plains = mc.VILLAGER_PROFESSION["kFarmer"], mc.VILLAGER_TYPE["kPlains"]
    emerald = I["kEmerald"]
    deal = _trader_offers(_trader_offer("stick*1", "bone*1", ",xp:1,maxUses:99"))
    alice = _uuid_shown(mc.offline_uuid("Alice"))

    def opened(more: str):
        v = _villager(a, more + deal)
        give(a, 37, I["kStick"], 9)
        settle(a)
        w = _trader_click(a, v)
        menu_click(a, inv(w, 37), 0, PICKUP)
        menu_click(a, 0, 0, PICKUP)
        settle(a)
        return v, w

    def buys() -> int:
        """One more is bought: what the orb is worth that comes of it."""
        menu_click(a, 2, 0, PICKUP)
        settle(a)
        (orb,) = of_type(a, "kExperienceOrb").values()
        worth = orb.data[mc.ORB_DATA["kValue"]][1]
        run_command(a, "kill @e[type=experience_orb]")
        return worth

    def gone() -> None:
        close_window(a)
        run_command(a, "kill @e[type=villager]")
        run_command(a, "clear @s")
        step_game(a, 22)

    v, w = opened(_villager_data("farmer") + ",Xp:8")
    assert 3 <= buys() <= 6 and _entity_tag(a, VILLAGER_ONE, "Xp") == "9" and _of_a_villager(v) == (plains, farmer, 1)
    assert len(w["trades"]["offers"]) == 1 and not _trader_is(a, VILLAGER_ONE, "active_effects") and not _villager_events(a, v, VILLAGER_HAPPY)
    assert 8 <= buys() <= 11 and _entity_tag(a, VILLAGER_ONE, "Xp") == "10" and _of_a_villager(v) == (plains, farmer, 2)
    t = w["trades"]
    assert (t["level"], t["xp"], len(t["offers"]), t["offers"][0]["uses"]) == (2, 10, 3, 2), t
    assert all(o["result"] in (plain("kEmerald"), plain("kPumpkinPie", 4), plain("kApple", 4)) for o in t["offers"][1:]), t["offers"]
    assert all(o["a"][0] in (emerald, I["kPumpkin"]) for o in t["offers"][1:]), t["offers"]
    effect = _entity_tag(a, VILLAGER_ONE, "active_effects[0]")
    assert '"minecraft:regeneration"' in effect and "duration: 200" in effect and "amplifier" not in effect.replace("amplifier: 0b", ""), effect
    assert 3 <= buys() <= 6 and _of_a_villager(v) == (plains, farmer, 2) and len(w["trades"]["offers"]) == 3, "the third takes seventy"
    assert not _trader_is(a, VILLAGER_ONE, "Gossips[0]")
    step_game(a, 1)
    assert _gossip(a, VILLAGER_ONE, 0) == (alice, '"trading"', "2") and _villager_events(a, v, VILLAGER_HAPPY) == 1
    assert w["trades"]["xp"] == 11, "what it thinks of who trades is in its prices: they are shown again"
    step_game(a, 3)
    assert _gossip(a, VILLAGER_ONE, 0)[2] == "2" and _villager_events(a, v, VILLAGER_HAPPY) == 1
    gone()

    # One that a tag gave all of it at once: a level a trade - the fifth takes two hundred and fifty.
    v, w = opened(_villager_data("farmer") + ",Xp:200")
    levels = []
    for _ in range(4):
        buys()
        levels.append(_of_a_villager(v)[2])
    assert levels == [2, 3, 4, 4] and len(w["trades"]["offers"]) == 7, (levels, w["trades"]["offers"])
    gone()
    v, w = opened(_villager_data("farmer", 5) + ",Xp:9999")
    assert 3 <= buys() <= 6 and _of_a_villager(v) == (plains, farmer, 5) and len(w["trades"]["offers"]) == 1


@test()
def test_villager_shakes_its_head_at_who_asks_in_vain(srv: Server):
    """Villager.mobInteract: one with nothing to sell - without a trade, or a nitwit -, and a child whatever it has, says no and shakes
    its head for two seconds (DATA_UNHAPPY_COUNTER), and nothing opens. The other hand's click on one that sells nothing is taken, and
    nobody sees it do anything. One that is asked while it trades with somebody else does nothing, and trades on."""
    a, b = _villager_and_bob(srv)
    goods = _trader_offers(_trader_offer("stick*1", "bone*1"))
    for more in (_villager_data("none"), _villager_data("nitwit", 2), ",Age:-20000" + _villager_data("farmer") + goods):
        v = _villager(a, more, how="NoAI:1b")
        mark = len(a.sounds)
        assert _trader_click(a, v) is None, more
        _villager_counts_down(a, v, mark)
        mark = len(a.sounds)
        a.send("interact", mc.interact(v.id, 1))
        settle(a)
        young = "Age" in more
        # (A child is asked by either hand.)
        assert a.window is None and [s[0] for s in a.sounds[mark:]].count(mc.SOUND["kEntityVillagerNo"]) == young, (more, a.sounds[mark:])
        run_command(a, "kill @e[type=villager]")
        step_game(a, 22)
    v = _villager(a, goods, how="NoAI:1b")
    settle(b)
    assert _trader_click(a, v)
    mark = len(b.sounds)
    assert _trader_click(b, b.entities[v.id]) is None and mc.SOUND["kEntityVillagerNo"] not in [s[0] for s in b.sounds[mark:]]
    assert a.window and v.data.get(mc.VILLAGER_DATA["kUnhappyCounter"], (0, 0))[1] == 0


@test()
def test_villager_asks_less_of_whom_it_likes(srv: Server):
    """Villager.updateSpecialPrices, as its screen opens: all that it has heard of who trades, each kind by what it weighs (GossipType: -5,
    -1, 1, 5, 1), times the offer's multiplier, is taken off the price or put onto it - floored -; and whoever is a hero of a village is let
    off three tenths, and a sixteenth more a level, of what the offer asks, one at the least. Of who it has heard nothing it asks
    what the offer says. What changes what it thinks while its screen is open - a blow - changes the prices at once."""
    a, b = _villager_and_bob(srv)
    alice, bob = (_uuid_shown(mc.offline_uuid(name)) for name in ("Alice", "Bob"))
    goods = _trader_offers(_trader_offer("emerald*20", "bone*1", ",priceMultiplier:0.05f"),
                           _trader_offer("emerald*1", "stick*1", ",priceMultiplier:0.2f"))

    def asked(c: Client, *heard: tuple) -> list:
        """By how much one that has heard this asks another price of them, of each of its two offers."""
        v = _villager(a, goods + _villager_heard(*heard), how="NoAI:1b")
        settle(a, b)
        special = [o["special"] for o in _trader_click(c, c.entities[v.id])["trades"]["offers"]]
        close_window(c)
        run_command(a, "kill @e[type=villager]")
        step_game(a, 22)
        settle(a, b)
        return special

    # 5 * 20 + 25 + 25 = 150: seven and a half, and thirty.
    likes = (("major_positive", 20, alice), ("minor_positive", 25, alice), ("trading", 25, alice))
    assert asked(a, *likes) == [-7, -30] and asked(b, *likes) == [0, 0]
    # -75: three and three quarters, and fifteen. (A tag's own numbers are held to nothing.)
    assert asked(a, ("minor_negative", 75, alice)) == [4, 15] and asked(b, ("minor_negative", 75, alice), ("trading", 40, bob)) == [-2, -8]
    assert asked(a, ("major_negative", 10, alice), ("major_positive", 10, alice)) == [0, 0]
    run_command(a, "effect give Alice hero_of_the_village 1000 0")
    assert asked(a) == [-6, -1] and asked(b) == [0, 0]
    run_command(a, "effect clear Alice")
    run_command(a, "effect give Alice hero_of_the_village 1000 2")
    assert asked(a) == [-8, -1] and asked(a, *likes) == [-15, -31]
    run_command(a, "effect clear Alice")

    v = _villager(a, goods, how="NoAI:1b")
    w = _trader_click(a, v)
    assert [o["special"] for o in w["trades"]["offers"]] == [0, 0]
    run_command(a, f"damage {VILLAGER_ONE} 1 minecraft:player_attack by Bob")
    assert [o["special"] for o in w["trades"]["offers"]] == [0, 0] and _villager_events(a, v, VILLAGER_ANGRY) == 1
    step_game(a, 11)
    run_command(a, f"damage {VILLAGER_ONE} 1 minecraft:player_attack by Alice")
    # (-25: one and a quarter, and five.)
    assert [o["special"] for o in w["trades"]["offers"]] == [2, 5] and _villager_events(a, v, VILLAGER_ANGRY) == 2, w["trades"]


@test()
def test_villager_restocks_where_it_works(srv: Server):
    """Villager.shouldRestock and restock, which WorkAtPoi asks at every villager's workplace: one that sold something has all it sells again -
    the first time on a day, and a second time when two minutes have gone by since the first; not a third time -, and asks more for
    what was bought (MerchantOffer.updateDemand: what was, less what was left). Half a day behind the last time is another day: what
    it did not restock on the one before, twice at the most, makes it ask less, each time by all that it might have sold
    (catchUpDemand)."""
    a = brain_start(srv)
    run_command(a, "time set 2500")                 # (WORK, until 9000)
    x, y, z = (math.floor(v) for v in SPAWN)
    now = _game_time(a)
    # Of four it had so many sold, and asked for by five more than it has: how often it has restocked today, and how long ago - and what
    # comes of it: sold, asked for, how often.
    cases = {"first": (3, 0, 0, (0, 7, 1)), "again": (3, 1, 2401, (0, 7, 2)), "waits": (3, 1, 0, (3, 5, 1)), "twice": (3, 2, 5000, (3, 5, 2)),
             "next_day": (3, 2, 12001, (0, 7, 1)), "missed": (3, 0, 12001, (0, -3, 0)), "unsold": (0, 0, 0, (0, 5, 0))}
    those = {}
    for i, (name, (sold, times, ago, _)) in enumerate(cases.items()):
        dz = 3 * ((i + 1) // 2) * (1 if i % 2 else -1)
        run_command(a, f"setblock {x + 3} {y} {z + dz} composter")
        works = f'{{value:{{dimension:"minecraft:overworld",pos:[I;{x + 3},{y},{z + dz}]}}}}'
        those[name] = _villager(a, _villager_data("farmer") + f',Xp:1,RestocksToday:{times},LastRestock:{now - ago}L,Tags:["{name}"]'
                                + _trader_offers(_trader_offer("stick*1", "bone*1", f",maxUses:4,uses:{sold},demand:5"))
                                + f',Brain:{{memories:{{"minecraft:job_site":{works}}}}}', at=f"{x + 2.5} {y} {z + dz + 0.5}")
    one = lambda name: f"@e[tag={name},limit=1]"          # noqa: E731
    number = lambda name, path: int(_entity_tag(a, one(name), path)) if _trader_is(a, one(name), path) else 0        # noqa: E731
    WORKS = mc.SOUND["kEntityVillagerWorkFarmer"]
    # Everybody hears one work, and it restocks in that tick. (Once in three hundred ticks, when nothing else of its day is begun: WorkAtPoi.)
    worked = lambda: {name for name, v in those.items() if any(s[0] == WORKS and math.dist(s[2], v.pos) < 1.0 for s in a.sounds)}       # noqa: E731
    for _ in range(40):
        step_game(a, 40)
        if len(worked()) == len(cases):
            break
    assert worked() == set(cases), "in sixteen hundred ticks not all of them have worked"
    got = {name: (number(name, "Offers.Recipes[0].uses"), number(name, "Offers.Recipes[0].demand"), number(name, "RestocksToday")) for name in cases}
    assert got == {name: case[3] for name, case in cases.items()}, got
    last = lambda name: int(_entity_tag(a, one(name), "LastRestock").rstrip("L"))         # noqa: E731
    assert last("first") > now and last("waits") == now and last("missed") > now, [last(name) for name in cases]
    (offer,) = _trader_click(a, those["first"])["trades"]["offers"]
    assert (offer["uses"], offer["demand"], offer["out"]) == (0, 7, False), offer


@test()
def test_villager_has_its_goods_again_on_another_day(srv: Server):
    """Villager.shouldRestock goes by the clock of the days too: one that has restocked twice and sold some more waits at its work, and restocks
    with the first work of the next day, though not half a day of ticks has gone by - as behind a night that was slept through. Whoever has
    its screen open is shown there and then what it has again, and what is asked for more (restock: updateSpecialPrices)."""
    a = brain_start(srv)
    run_command(a, "time set 26500")            # (the second day, at work: "lastRestockCheckDay > 0", or it knows of no day before)
    x, y, z = (math.floor(v) for v in SPAWN)
    run_command(a, f"setblock {x + 3} {y} {z} composter")
    v = _villager(a, _villager_data("farmer") + f",Xp:1,RestocksToday:2,LastRestock:{_game_time(a)}L" + _villager_remembers(job_site=(x + 3, y, z))
                  + _trader_offers(_trader_offer("stick*1", "bone*1", ",maxUses:4,uses:3,demand:5")))
    w = _trader_click(a, v)
    sold = lambda: [(o["uses"], o["demand"]) for o in w["trades"]["offers"]]           # noqa: E731
    worked = lambda: [s[0] for s in a.sounds].count(mc.SOUND["kEntityVillagerWorkFarmer"])          # noqa: E731
    assert sold() == [(3, 5)] and worked() == 0
    assert _until_by(a, lambda: worked() == 1, 1600, 10), "it does not work"
    assert _entity_tag(a, VILLAGER_ONE, "RestocksToday") == "2" and sold() == [(3, 5)], sold()
    run_command(a, "time add 24000")
    assert _until_by(a, lambda: worked() == 2, 1600, 10), "it does not work on the third day"
    assert _entity_tag(a, VILLAGER_ONE, "RestocksToday") == "1" and sold() == [(0, 7)] and a.window is w, (sold(), a.window)


@test()
def test_villager_loses_its_trade_with_its_workplace(srv: Server):
    """ResetProfession: one that never sold anything has no trade any more when its workplace is gone, and with it no offers (setVillagerData:
    "offers = null"). Whoever has its screen open then has it shut by that (customServerAiStep: "offers == null && isTrading()"), gets
    back what they had laid down, and nothing for it."""
    a = brain_start(srv)
    run_command(a, "time set 2500")
    x, y, z = (math.floor(v) for v in SPAWN)
    run_command(a, f"setblock {x + 3} {y} {z} composter")
    works = f'{{value:{{dimension:"minecraft:overworld",pos:[I;{x + 3},{y},{z}]}}}}'
    v = _villager(a, _villager_data("farmer") + _trader_offers(_trader_offer("stick*1", "bone*1")) + f',Brain:{{memories:{{"minecraft:job_site":{works}}}}}')
    give(a, 37, I["kStick"], 1)
    settle(a)
    w = _trader_click(a, v)
    menu_click(a, inv(w, 37), 0, PICKUP)
    menu_click(a, 0, 0, PICKUP)
    step_game(a, 5)
    assert a.window is w and w["slots"][:3] == [plain("kStick"), None, plain("kBone")], w["slots"][:3]
    run_command(a, f"setblock {x + 3} {y} {z} air")
    step_game(a, 5)
    assert a.window is None and _of_a_villager(v) == (mc.VILLAGER_TYPE["kPlains"], mc.VILLAGER_PROFESSION["kNone"], 1), (a.window, v.data)
    has = _entity_tag(a, "@s", "Inventory")
    assert "minecraft:stick" in has and "minecraft:bone" not in has, has
    assert not of_type(a, "kItem") and _trader_click(a, v) is None and v.data[mc.VILLAGER_DATA["kUnhappyCounter"]][1] == 40, "it sells nothing now"


@test(heavy=True, level_type="minecraft:normal", level_seed=20261123)
def test_villager_has_its_maps_looked_for(srv: Server):
    """A level that sells maps is there some ticks after the trade that brings it, when a worker knows where they lead
    (docs/conventions/trading.md): what it comes to offer is asked for at the price of who trades, as if it had been there at once
    (updateTrades: "if (tradingPlayer != null) updateSpecialPrices(tradingPlayer)"). And one that works before anybody has asked for its
    offers, half a day behind the last time it did, holds two missed days against all of them, twelve sales each, the maps too, which are
    drawn after that (catchUpDemand). Of a cartographer's three of the third level two are drawn, and two of the three are maps."""
    srv.console("tick freeze")
    a = srv.client()
    ja = join(a, "Alice")
    a.ignore = {"block_changed_ack", "block_update", "section_blocks_update", "light_update"}       # (the land's water runs, and says so)
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    x, y, z = (math.floor(v) for v in ja["teleport"]["pos"])
    y += 9
    run_command(a, f"fill {x - 3} {y - 1} {z - 3} {x + 4} {y - 1} {z + 3} stone")
    run_command(a, f"tp @s {x + 0.5} {y} {z + 0.5}")
    alice = _uuid_shown(mc.offline_uuid("Alice"))
    at, trade = f"{x + 2.5} {y} {z + 0.5}", _villager_data("cartographer", 2) + ",Xp:69" + _villager_heard(("major_positive", 20, alice))
    v = _villager(a, trade + _trader_offers(_trader_offer("stick*1", "bone*1", ",xp:1,maxUses:99")), at=at, how="NoAI:1b")
    give(a, 37, I["kStick"], 1)
    settle(a)
    w = _trader_click(a, v)
    menu_click(a, inv(w, 37), 0, PICKUP)
    menu_click(a, 0, 0, PICKUP)
    menu_click(a, 2, 0, PICKUP)
    settle(a)
    assert _of_a_villager(v) == (mc.VILLAGER_TYPE["kPlains"], mc.VILLAGER_PROFESSION["kCartographer"], 3), v.data
    for _ in range(2000):
        if len(w["trades"]["offers"]) == 3:
            break
        settle(a)
    t = w["trades"]
    is_map = lambda o: len(o["result"]) > 2 and "kMapId" in o["result"][2]          # noqa: E731
    assert (t["level"], t["xp"], len(t["offers"])) == (3, 70, 3) and any(is_map(o) for o in t["offers"]), t
    # (A hundred it thinks of her: a fifth of that of a map's price, a twentieth of what a compass is bought for.)
    assert [o["special"] for o in t["offers"]] == [0] + [-20 if is_map(o) else -5 for o in t["offers"][1:]], t["offers"]
    close_window(a)
    run_command(a, "kill @e[type=villager]")
    step_game(a, 22)

    run_command(a, "time set 2500")
    run_command(a, f"setblock {x + 3} {y} {z} cartography_table")
    works = f'{{value:{{dimension:"minecraft:overworld",pos:[I;{x + 3},{y},{z}]}}}}'
    del a.sounds[:]
    _villager(a, _villager_data("cartographer", 3) + f',LastRestock:{_game_time(a) - 12001}L,Brain:{{memories:{{"minecraft:job_site":{works}}}}}', at=at)
    assert _until_by(a, lambda: mc.SOUND["kEntityVillagerWorkCartographer"] in [s[0] for s in a.sounds], 1200, 10), "it does not work"
    for _ in range(2000):
        if _trader_is(a, VILLAGER_ONE, "Offers.Recipes[1]"):
            break
    got = [_entity_tag(a, VILLAGER_ONE, f"Offers.Recipes[{i}].{key}") for i in range(2) for key in ("demand", "maxUses")]
    assert got == ["-24", "12", "-24", "12"] and not _trader_is(a, VILLAGER_ONE, "Offers.Recipes[2]"), got


@test()
def test_villager_sweats_while_there_is_a_raid():
    """customServerAiStep: in one tick of a hundred, and only while a raid goes on where it is, drops of sweat fly from it (EntityEvent 42)."""
    SWEATS = 42
    with _raid_village([_raid()]) as village:
        a = monster_start(village.srv)
        calm = _villager(a, ",Invulnerable:1b")
        step_game(a, 460)           # (in which one that always did would have but for one time in a hundred)
        assert not _villager_events(a, calm, SWEATS)
        _raid_come(a)
        v = _villager(a, ",Invulnerable:1b", at="154.5 -60 12.5")
        assert _until(a, lambda: _villager_events(a, v, SWEATS), 1500) is not None and a.bars


@test()
def test_villager_forgets_a_little_every_day(srv: Server):
    """Villager.maybeDecayGossip: when a day has gone by since it last did, all that it has heard is worth less, each kind by what that loses in
    a day (GossipType.decayPerDay: 10, 20, 1, 0, 2), and what is worth less than two then is forgotten. Once: the next time is a day
    from there. One with no AI, too."""
    a = wet_start(srv)
    A, B = "[I; 1, 2, 3, 4]", "[I; 5, 6, 7, 8]"
    now = _game_time(a)
    v = _villager(a, _villager_heard(("major_negative", 40, A), ("minor_negative", 40, A), ("minor_positive", 20, A), ("major_positive", 20, A),
                                     ("trading", 20, A), ("trading", 3, B)) + f",LastGossipDecay:{now + 40 - 24000}L", how="NoAI:1b")

    heard = lambda: _villager_knows(a, _dashed(v))          # noqa: E731
    before = {(A, "major_negative"): 40, (A, "minor_negative"): 40, (A, "minor_positive"): 20, (A, "major_positive"): 20, (A, "trading"): 20,
              (B, "trading"): 3}
    step_game(a, now + 39 - _game_time(a))
    assert heard() == before
    step_game(a, 1)
    after = {(A, "major_negative"): 30, (A, "minor_negative"): 20, (A, "minor_positive"): 19, (A, "major_positive"): 20, (A, "trading"): 18}
    assert heard() == after and _entity_tag(a, _dashed(v), "LastGossipDecay") == f"{now + 40}L"
    step_game(a, 5)
    assert heard() == after


@test()
def test_villager_talks_once_a_minute_and_five_call_for_a_golem(srv: Server):
    """Villager.gossip: one that stands with another hears what that has heard - worth less to it, by twenty of this kind (GossipType.
    decayPerTransfer) -, and in the twelve hundred ticks behind that neither hears or tells a thing: not each other, nor a third that comes
    there. With every talk it calls for an iron golem (spawnGolemIfNeeded), if five want one: itself and whoever else is within ten blocks of
    it, has slept within a day and seen none lately - not if they are four, with one that has not slept and one that is farther off. When it
    comes all about have seen one, who wanted it and who did not (GolemSensor.golemDetected). And who has its screen open by then is
    asked for what it heard of them, there and then."""
    a = brain_start(srv)
    run_command(a, "tick rate 1000")
    step_game(a, 1210)                          # (nobody tells anybody anything in the first minute of a world: it counts from nought)
    run_command(a, "time set 1000")             # (idle until 12000: who has no workplace and no bell has nothing else to do)
    x, y, z = (math.floor(v) for v in SPAWN)
    alice, stranger = _uuid_shown(mc.offline_uuid("Alice")), "[I; 1, 2, 3, 4]"
    SLEPT = ',Brain:{memories:{"minecraft:last_slept":{value:1L}}}'
    # (Six blocks from her: while somebody is within four it shows them what it has, and as it turns to another it forgets whom it turned to
    # with that, before it has said a word - ShowTradesToPlayer.stop.)
    at = lambda dx, dz: f"{x + 6.5 + dx} {y} {z + 0.5 + dz}"            # noqa: E731
    talks = _villager(a, ',Tags:["talks"]' + SLEPT + _trader_offers(_trader_offer("emerald*1", "bone*1", ",priceMultiplier:1.0f")), at=at(0, 0))
    those = {tag: _villager(a, f',Tags:["{tag}"]' + more, at=at(dx, dz), how="NoAI:1b") for tag, dx, dz, more in (
        ("tells", 0, 1.5, SLEPT + _villager_heard(("minor_negative", 25, stranger))),
        # (Over eight blocks from it: it goes to none of these to talk - InteractWith.)
        ("east", 9.3, 0, SLEPT), ("west", -9.3, 0, SLEPT), ("sleepless", 0, 9.3, ""), ("far", 9.3, 11.5, SLEPT))}
    one = lambda tag: f"@e[tag={tag},limit=1]"          # noqa: E731
    golems = lambda: len(of_type(a, "kIronGolem"))          # noqa: E731
    first = {(stranger, "minor_negative"): 5}
    # (What it does next is drawn, two times in five or six this; a walk that it begins and has no speed for holds it up for 250 ticks.)
    assert _until_by(a, lambda: _villager_knows(a, one("talks")), 3000, 5), "they do not talk"
    assert _villager_knows(a, one("talks")) == first and golems() == 0, "four are not five"
    since = _game_time(a)
    those["fifth"] = _villager(a, ',Tags:["fifth"]' + SLEPT, at=at(0, -9.3), how="NoAI:1b")
    _villager(a, ',Tags:["third"]', at=at(0, 3))
    for _ in range(4):
        run_command(a, f"damage {one('tells')} 1 minecraft:player_attack by Alice")
        step_game(a, 11)
    assert _villager_knows(a, one("tells")) == {(stranger, "minor_negative"): 25, (alice, "minor_negative"): 100}
    step_game(a, 1190 - (_game_time(a) - since))
    assert _villager_knows(a, one("talks")) == first and not _villager_knows(a, one("third")) and golems() == 0, "it is no minute yet"

    # The next talk begins four blocks apart: it has turned to it - for sixty ticks -, and is asked for its goods before they are together.
    run_command(a, "kill @e[tag=third]")
    run_command(a, f"tp {one('tells')} {at(0, 4)}")
    assert _until_by(a, lambda: _memories(a, talks)["interaction_target"] != "-", 3000, 10), "it wants to talk to nobody"
    w = _trader_click(a, talks)
    assert [o["special"] for o in w["trades"]["offers"]] == [0]
    run_command(a, f"tp {one('tells')} {at(0, 1.5)}")
    assert _until(a, lambda: len(_villager_knows(a, one("talks"))) == 2, 20), (_villager_knows(a, one("talks")), _brain(a, talks))
    assert _villager_knows(a, one("talks")) == first | {(alice, "minor_negative"): 80}
    assert a.window is w and [o["special"] for o in w["trades"]["offers"]] == [80], w["trades"]
    assert golems() == 1
    seen = {tag: _memories(a, e)["golem_detected_recently"].partition(" ")[0] for tag, e in {**those, "talks": talks}.items()}
    assert seen == {tag: "-" if tag == "far" else "true" for tag in seen}, seen


@test()
def test_villager_loves_nobody_who_is_hungry_asleep_or_weary(srv: Server):
    """Villager.canBreed, which is asked of both: twelve points of food, in it or with it, awake, and of an age of nought. Of five that are fed, with
    one beside each, two find love (VillagerMakeLove.start: event 18, of the two of them): whose other is fed, or carries three loaves.
    Not in all that time and a thousand ticks more the three whose other has had eleven points, lies in a bed, or had a child lately."""
    a = brain_start(srv)
    run_command(a, "tick rate 1000")
    run_command(a, "time set 1000")
    x, y, z = (math.floor(v) for v in SPAWN)
    bed = (x + 10, y, z + 6)
    run_command(a, f"setblock {bed[0]} {bed[1]} {bed[2] + 1} red_bed[facing=north]")
    run_command(a, f"setblock {bed[0]} {bed[1]} {bed[2]} red_bed[facing=north,part=head]")
    pairs = {}
    for i, (name, more) in enumerate({"fed": ",FoodLevel:12b", "with_bread": ',Inventory:[{id:"minecraft:bread",count:3}]', "hungry": ",FoodLevel:11b",
                                      "asleep": f",FoodLevel:12b,sleeping_pos:[I;{bed[0]},{bed[1]},{bed[2]}]", "weary": ",FoodLevel:12b,Age:6000"}.items()):
        # (Ten blocks from pair to pair: whom one goes to is within eight - InteractWith.)
        at = lambda dz: f"{x + 10 * (i - 2) + 0.5} {y} {z + dz}"           # noqa: B023, E731
        pairs[name] = (_villager(a, ",FoodLevel:12b", at=at(4.5)), _villager(a, more, at=at(6.0), how="NoAI:1b"))
    loves = lambda name: [_villager_events(a, e, VILLAGER_LOVES) > 0 for e in pairs[name]]           # noqa: E731
    assert _until_by(a, lambda: all(loves("fed") + loves("with_bread")), 4000, 10), {name: loves(name) for name in pairs}
    step_game(a, 1000)
    assert not any(loves("hungry") + loves("asleep") + loves("weary")), {name: loves(name) for name in pairs}


@test()
def test_villager_is_heard_and_wakes(srv: Server):
    """Villager.getAmbientSound: what one says now and then is another sound while it trades, and nothing while it sleeps. A hand on the bed of one
    that sleeps has it up (AbstractBedBlock.kickVillagerOutOfBed), and it remembers when that was (stopSleeping: LAST_WOKEN)."""
    a = wet_start(srv)
    x, y, z = (math.floor(v) for v in SPAWN)
    run_command(a, f"setblock {x + 3} {y} {z + 3} red_bed[facing=south,occupied=true]")
    run_command(a, f"setblock {x + 3} {y} {z + 4} red_bed[facing=south,part=head,occupied=true]")
    those = {"trades": _villager(a, _trader_offers(_trader_offer("stick*1", "bone*1")), how="NoAI:1b"),
             "idles": _villager(a, at=f"{x + 2.5} {y} {z - 3.5}", how="NoAI:1b"),
             "sleeps": _villager(a, f",sleeping_pos:[I;{x + 3},{y},{z + 4}]", at=f"{x + 3.5} {y + 0.6875} {z + 4.5}", how="NoAI:1b")}
    w = _trader_click(a, those["trades"])
    del a.heard[:]
    step_game(a, 600)           # (Mob.baseTick: one in a thousand eighty ticks behind the last, and one more with each)
    said = {name: {sound for sound, _, at, _, _ in a.heard if math.dist(at, e.pos) < 1.0} for name, e in those.items()}
    assert said == {"trades": {mc.SOUND_IDS["entity.villager.trade"]}, "idles": {mc.SOUND_IDS["entity.villager.ambient"]}, "sleeps": set()}, said
    assert a.window is w
    close_window(a)
    who, pose = _dashed(those["sleeps"]), lambda: those["sleeps"].data.get(D_POSE, (POSE_T, mc.POSE["kStanding"]))[1]
    LAST_WOKEN = 'Brain.memories."minecraft:last_woken"'
    assert pose() == mc.POSE["kSleeping"] and not _trader_is(a, who, LAST_WOKEN)
    click(a, (x + 3, y, z + 4), 1, seq=1)
    collect(a)
    assert pose() == mc.POSE["kStanding"] and _entity_tag(a, who, LAST_WOKEN) == f"{{value: {_game_time(a)}L}}", _entity_tag(a, who, "Brain")


@test()
def test_villager_goes_to_work_when_it_is_grown(srv: Server):
    """Villager.ageBoundaryReached: its Brain is made anew with its age. A child's day has no work in it, whatever trade and workplace it
    has (`baby_villager_activity`); from the tick that it is grown in it is at work, as every farmer is at that time of the day, and as
    large as one."""
    a = brain_start(srv)
    run_command(a, "time set 4000")
    x, y, z = (math.floor(v) for v in SPAWN)
    run_command(a, f"setblock {x + 4} {y} {z} composter")
    works = f'{{value:{{dimension:"minecraft:overworld",pos:[I;{x + 4},{y},{z}]}}}}'
    v = _villager(a, _villager_data("farmer") + f',Xp:1,Age:-40,Brain:{{memories:{{"minecraft:job_site":{works}}}}}')
    small = lambda: v.data.get(mc.AGEABLE_DATA["kBaby"], (0, False))[1]         # noqa: E731
    step_game(a, 30)
    assert small() and "work" not in _brain(a, v)["activities"], (v.data, _brain(a, v))
    step_game(a, 10)
    assert not small() and sorted(_brain(a, v)["activities"]) == ["core", "work"], (v.data, _brain(a, v))


@test()
def test_villager_tells_of_who_killed_another(srv: Server):
    """Villager.tellWitnessesThatIWasMurdered: whoever of the villagers one sees when it is killed thinks the worst of who did it
    (MAJOR_NEGATIVE, 25) - not one in a cell with no window, and nobody where nobody did it. That weighs five times as much, and is more
    than the hundred below nothing at which an iron golem is after a player: one beside the witness is, for this one killing
    (DefendVillageTargetGoal), and was not for one that was nobody's."""
    a = monster_start(srv, night=False)
    x, y, z = (math.floor(v) for v in SPAWN)
    alice = _uuid_shown(mc.offline_uuid("Alice"))
    run_command(a, f"fill {x + 4} {y - 1} {z + 6} {x + 6} {y + 2} {z + 8} stone hollow")
    for tag, at in (("dies", f"{x + 5.5} {y} {z + 0.5}"), ("sees", f"{x + 10.5} {y} {z + 0.5}"), ("walled", f"{x + 5.5} {y} {z + 7.5}"),
                    ("next", f"{x + 5.5} {y} {z - 5.5}")):
        _villager(a, f',Tags:["{tag}"]', at=at)
    one = lambda tag: f"@e[tag={tag},limit=1]"          # noqa: E731
    run_command(a, "effect give @s resistance 1000 4 true")
    change_mode(a, "gamemode survival")
    golem = _mob(a, "kIronGolem", f"summon iron_golem {x + 5.5} {y} {z + 3.5} {{{NO_SPEED}}}")

    def after_somebody(ticks: int) -> bool:
        for _ in range(ticks):
            step_game(a, 1)
            if "MeleeAttackGoal" in _running(a, golem):
                return True
        return False

    step_game(a, SETTLED)
    run_command(a, f"kill {one('next')}")
    assert not any(_trader_is(a, one(tag), "Gossips[0]") for tag in ("dies", "sees", "walled")), "of a death that is nobody's"
    assert not after_somebody(45)
    run_command(a, f"damage {one('dies')} 100 minecraft:player_attack by Alice")
    assert _gossip(a, one("sees"), 0) == (alice, '"major_negative"', "25") and not _trader_is(a, one("sees"), "Gossips[1]")
    assert not _trader_is(a, one("walled"), "Gossips[0]")
    assert after_somebody(45)


@test()
def test_villager_takes_up_what_it_can_use(srv: Server):
    """InventoryCarrier.pickUpItem: what feeds a villager, and what its trade asks for (Villager.wantsToPickUp: bone meal, of a farmer),
    goes from the ground into the eight stacks it carries, and whoever sees it sees it go; what it has no room for lies on, and so does what
    is of no use to it - a diamond, a nitwit's bone meal. One whose tag does not say `CanPickUpLoot` takes nothing (Mob: false, where
    a tag says nothing)."""
    a = wet_start(srv)
    x, y, z = SPAWN

    def lies(item: str, count: int = 1):
        return _mob(a, "kItem", f'summon item {x + 2.4} {y} {z} {{Item:{{id:"minecraft:{item}",count:{count}}}}}')

    def takes(e, v) -> int:
        """How many of it the villager takes in five ticks."""
        mark = len(a.entity_log)
        step_game(a, 5)
        took = [what for name, eid, what in a.entity_log[mark:] if name == "take_item_entity" and eid == e.id]
        assert all(who == v.id for who, _ in took), took
        return sum(n for _, n in took)

    def gone() -> None:
        run_command(a, "kill @e[type=!player]")
        step_game(a, 22)
        run_command(a, "kill @e[type=item]")

    PICKS = ",CanPickUpLoot:1b"
    v = _villager(a, PICKS + _villager_data("nitwit"), how="NoAI:1b")
    bread, diamond = lies("bread", 3), lies("diamond")
    assert takes(bread, v) == 3 and bread.id not in a.entities and diamond.id in a.entities
    assert _entity_tag(a, VILLAGER_ONE, "Inventory[0].id") == '"minecraft:bread"' and _entity_tag(a, VILLAGER_ONE, "Inventory[0].count") == "3"
    assert takes(lies("bone_meal"), v) == 0
    # (A stick, of itself, is no food; this one says that it is.)
    assert takes(lies("stick"), v) == 0
    fed = 'Item:{id:"minecraft:stick",count:1,components:{"minecraft:villager_food":{nutrition:6}}}'
    assert takes(_mob(a, "kItem", f"summon item {x + 2.4} {y} {z} {{{fed}}}"), v) == 1
    more = lies("bread", 2)
    assert takes(more, v) == 2 and _entity_tag(a, VILLAGER_ONE, "Inventory[0].count") == "5"
    assert _entity_tag(a, VILLAGER_ONE, "Inventory[1].id") == '"minecraft:stick"' and not _trader_is(a, VILLAGER_ONE, "Inventory[2]")
    gone()
    v = _villager(a, PICKS + _villager_data("farmer"), how="NoAI:1b")
    assert takes(lies("bone_meal"), v) == 1
    gone()
    sticks = ",".join(['{id:"minecraft:stick",count:64}'] * 7)
    v = _villager(a, PICKS + f',Inventory:[{{id:"minecraft:bread",count:60}},{sticks}]', how="NoAI:1b")
    bread = lies("bread", 10)
    assert takes(bread, v) == 4 and _entity_tag(a, "@e[type=item,limit=1]", "Item.count") == "6"
    assert takes(bread, v) == 0 and _entity_tag(a, VILLAGER_ONE, "Inventory[0].count") == "64"
    gone()
    v = _villager(a, _villager_data("farmer"), how="NoAI:1b")
    assert _entity_tag(a, VILLAGER_ONE, "CanPickUpLoot") == "0b" and takes(lies("bread"), v) == 0
    gone()
    v = _mob(a, "kVillager", f"summon villager {VILLAGER_AT}")
    assert _entity_tag(a, VILLAGER_ONE, "CanPickUpLoot") == "0b", "(SummonCommand loads {id}, which says nothing of it)"


@test()
def test_villager_has_a_child_of_an_egg(srv: Server):
    """The egg of a villager on a villager (Villager.getBreedOffspring): a child, a day from grown, without a trade, of the kind of the
    biome or of the one it is of - which it is for good -, and it takes things up as every new one does. Its parent is not asked for its
    trades, and shakes no head."""
    a = wet_start(srv)
    T, P = mc.VILLAGER_TYPE, mc.VILLAGER_PROFESSION
    parent = _villager(a, _villager_data("librarian", 2, "desert") + ",Xp:20", how="NoAI:1b")
    give(a, 36, I["kVillagerSpawnEgg"])
    hold(a, 0)
    kinds = set()
    for i in range(24):         # (that all of them are of one kind is one time in eight million)
        known = set(of_type(a, "kVillager"))
        _use_on(a, parent, None)
        (child,) = (a.entities[eid] for eid in set(of_type(a, "kVillager")) - known)
        assert child.data[mc.AGEABLE_DATA["kBaby"]] == (mc.SERIALIZER["kBoolean"], True) and child.pos == parent.pos, child.data
        # (One of the plains with no trade is what a client makes of it by itself.)
        kind, trade, level = child.data.get(mc.VILLAGER_DATA["kVillagerData"], (0, (T["kPlains"], P["kNone"], 1)))[1]
        assert (trade, level) == (P["kNone"], 1), child.data
        kinds.add(kind)
        if i == 0:
            asked = lambda path: _entity_tag(a, _dashed(child), path)           # noqa: E731
            assert (asked("Age"), asked("VillagerDataFinalized"), asked("CanPickUpLoot"), asked("Xp")) == ("-24000", "1b", "1b", "0")
    assert kinds == {T["kPlains"], T["kDesert"]}, kinds
    assert a.window is None and not _trader_is(a, _dashed(parent), "Offers")
    assert mc.VILLAGER_DATA["kUnhappyCounter"] not in parent.data, parent.data


@test()
def test_villager_leaves_its_bed_to_another(srv: Server):
    """Villager.releaseAllPois: a bed is one villager's for as long as it is there, and the next one's when it is dead, or a witch by a bolt
    (thunderHit) - and when that was in another dimension too, whose game says so to this one's (Note::kPlaceFree; vanilla:
    "server.getLevel(memory.dimension())")."""
    a, b = _villager_and_bob(srv)
    run_command(a, "difficulty normal")
    run_command(a, "gamerule minecraft:fire_spread_radius_around_player 0")
    x, y, z = (math.floor(v) for v in SPAWN)
    run_command(a, f"setblock {x + 4} {y} {z} red_bed[facing=south]")
    run_command(a, f"setblock {x + 4} {y} {z + 1} red_bed[facing=south,part=head]")

    def comes(tag: str, dz: float) -> str:
        _villager(a, f',Tags:["{tag}"]', at=f"{x + 6.5} {y} {z + dz}")
        return tag

    def reads() -> None:
        """Bob takes what he was told meanwhile, blocks among it, and answers what is to be answered."""
        pass_ticks((b,), lambda _: True)

    def housed(tag: str, ticks: int = 160) -> bool:
        """Whether it has the bed for its own (HOME) in so many ticks - AcquirePoi looks every twenty to forty."""
        for _ in range(ticks // 10):
            step_game(a, 10)
            reads()
            # (With a distance @e asks nobody in another dimension, where Bob will be: an answer from there comes some loops later.)
            if _trader_is(a, f"@e[tag={tag},limit=1,distance=..64]", 'Brain.memories."minecraft:home"'):
                return True
        return False

    assert housed(comes("one", 0.5))
    assert not housed(comes("two", 8.5)), "it is taken"
    run_command(a, "kill @e[tag=one]")
    assert housed("two")
    assert not housed(comes("three", -8.5))
    _mob(a, "kLightningBolt", f"summon lightning_bolt {x + 6.5} {y} {z + 8.5}")
    step_game(a, 1)
    assert len(of_type(a, "kWitch")) == 1
    run_command(a, "kill @e[type=witch]")
    assert housed("three")
    # Dead in the nether, where Bob is with it, on a floor of its own.
    comes("four", 0.5)
    reads()
    b.order, answers = [], len(a.chat)
    a.send("chat_command", mc.mc_str("execute in minecraft:the_nether run tp Bob 8.5 70 8.5"))
    crossed(b, said=False)
    b.send("player_loaded")
    pass_ticks((a, b), lambda _: len(a.chat) > answers)
    reaches(a, "execute in minecraft:the_nether run fill 9 69 7 12 69 10 stone", (b,))
    reaches(a, "execute in minecraft:the_nether run tp @e[tag=three] 10.5 70 8.5", (b,))
    pass_ticks((a, b), lambda _: len(of_type(b, "kVillager")) == 1)
    assert not housed("four"), "it is its own as long as it lives, wherever it is"
    assert len(of_type(b, "kVillager")) == 1
    reaches(a, "kill @e[tag=three]", (b,))
    assert housed("four")


@test()
def test_villager_rides_and_sells(srv: Server):
    """A villager gets into a boat, and into a cart, that is put to it, stays in it, and sells from there."""
    a = wet_start(srv)
    x, y, z = SPAWN
    goods = _trader_offers(_trader_offer("stick*1", "bone*1"))
    for kind, line in (("kOakBoat", "oak_boat"), ("kMinecart", "minecart")):
        v = _villager(a, ",Xp:1" + goods)
        ride = _mob(a, kind, f"summon {line} {x + 2.2} {y} {z}")
        step_game(a, 40)
        if kind == "kMinecart":         # (one that rolls takes up who it runs into: OldMinecartBehavior.pushAndPickupEntities)
            run_command(a, f"ride {VILLAGER_ONE} mount @e[type=minecart,limit=1]")
        assert ride.passengers == [v.id], (kind, ride.passengers)
        assert _trader_click(a, v), kind
        close_window(a)
        run_command(a, "kill @e[type=!player]")
        step_game(a, 22)
        run_command(a, "kill @e[type=item]")


@test()
def test_villager_tells_a_debug_screen_what_it_knows(srv: Server):
    """DebugBrainDump.takeBrainDump, of a villager: beside what anybody's brain holds its trade, its experience, what it carries, whether it
    wants a golem - it has slept within a day -, what it has heard of whom, and its places: those it has, and the one it may come to
    have."""
    a = brain_start(srv)
    place = lambda key, x: f'"minecraft:{key}":{{value:{{dimension:"minecraft:overworld",pos:[I;{x},-60,3]}}}}'         # noqa: E731
    more = (_villager_data("farmer") + ',Xp:12,Inventory:[{id:"minecraft:bread",count:3},{id:"minecraft:stick",count:1}]'
            + _villager_heard(("trading", 9, "[I;1,2,3,4]"), ("minor_negative", 25, "[I;1,2,3,4]"))
            + f',Brain:{{memories:{{{place("home", 1)},{place("meeting_point", 5)},{place("potential_job_site", 7)}}}}}')
    v = _villager(a, more.replace("Brain:{memories:{", 'Brain:{memories:{"minecraft:last_slept":{value:1L},'), how="NoAI:1b")
    told = _brain(a, v)
    assert (told["profession"], told["xp"], told["wants_golem"]) == ("minecraft:farmer", 12, True), told
    assert told["inventory"] == "[3 minecraft:bread, 1 minecraft:stick]", told
    names = {line.partition(": ")[0] for line in told["gossips"]}
    assert len(names) == 1 and sorted(line.partition(": ")[2] for line in told["gossips"]) == ["MINOR_NEGATIVE: 25", "TRADING: 9"], told["gossips"]
    assert sorted(told["pois"]) == [(1, -60, 3), (5, -60, 3)] and told["potential_pois"] == [(7, -60, 3)], told
    other = _villager(a, _villager_data("nitwit"), at=f"{SPAWN[0] - 4} {SPAWN[1]} {SPAWN[2]}", how="NoAI:1b")
    told = _brain(a, other)
    assert (told["profession"], told["xp"], told["wants_golem"], told["gossips"], told["pois"]) == ("minecraft:nitwit", 0, False, [], []), told
    assert told["inventory"] == "", told


@test()
def test_villager_is_left_under_the_ceiling_it_stands_in(srv: Server):
    """Some of a village's people come down on what stands in a room two blocks high, a fiftieth over its edge, and have their eyes in the ceiling:
    it hurts them every ten ticks, they panic, and no way leads from there, for it would begin in the block over the floor, which the
    ceiling is in (WalkNodeEvaluator.getStart). Nobody moves them: they are dead in tick 191, where they came down, as in vanilla (mob_probe,
    villager_own). One that comes down on the floor beside that is hurt once, on its way, and walks off."""
    a = brain_start(srv)
    run_command(a, "time set 1000")
    x, y, z = (math.floor(v) for v in SPAWN)
    x += 4
    run_command(a, f"fill {x - 3} {y + 2} {z - 4} {x + 5} {y + 2} {z + 4} stone")
    DIES = 3
    for block, high in (("smooth_stone_slab", 0.5), ("spruce_log", 1.0), ("air", 0.0)):
        run_command(a, f"setblock {x + 1} {y} {z} {block}")
        mark = len(a.entity_log)
        v = _mob(a, "kVillager", f"summon villager {x + 0.72} {y + 1} {z + 0.5}")
        step_game(a, 190)
        assert not _villager_events(a, v, DIES, mark), block
        stands = v.pos == (x + 0.72, y + high, z + 0.5)
        if high:
            assert stands and "panic" in _brain(a, v)["activities"] and _entity_tag(a, _dashed(v), "Health") == "1.0f", (block, v.pos, _brain(a, v))
        else:
            assert not stands and _entity_tag(a, _dashed(v), "Health") == "19.0f", (v.pos, _brain(a, v))
        step_game(a, 1)
        assert _villager_events(a, v, DIES, mark) == bool(high), block
        run_command(a, "kill @e[type=!player]")
        step_game(a, 22)


@test()
def test_villager_turns_into_another_as_one_is_made(srv: Server):
    """Mob.convertTo, of a villager and into one: the new one stands and looks where the old one did (Entity.copyPosition: its yaw and its pitch),
    but its head is where its constructor turned it, anywhere at all, for nobody says otherwise; and which hand it uses is drawn
    anew (Mob.finalizeSpawn: "setLeftHanded(random.nextFloat() < 0.05f)") - of six that were left-handed not all are, but once in sixty-four
    million times. By one bolt six witches, by a zombie's blows six zombie villagers, by their cure six villagers."""
    a = wet_start(srv)
    run_command(a, "difficulty hard")           # (who a zombie kills is one of them for certain)
    run_command(a, "gamerule minecraft:fire_spread_radius_around_player 0")
    x, y, z = (math.floor(v) for v in SPAWN)
    TURNED = "Rotation:[90.0f,20.0f],LeftHanded:1b"
    LEFT = lambda e: e.data.get(mc.MOB_DATA["kMobFlags"], (0, 0))[1] >> 1 & 1          # noqa: E731

    def six(kind: str, line: str, more: str, becomes: str, how) -> None:
        for i in range(6):
            _mob(a, kind, f'summon {line} {x + 6 + i % 3} {y} {z + i // 3} {{NoAI:1b,Tags:["it{i}"],{TURNED}{more}}}')
        assert all(LEFT(e) and e.head == 64 for e in of_type(a, kind).values())
        how()
        made = list(of_type(a, becomes).values())
        assert len(made) == 6 and not of_type(a, kind), (becomes, len(made))
        assert all(e.faced[:2] == (64, packed_degrees(20.0)) for e in made), [e.faced for e in made]
        # ("this.setYRot(this.random.nextFloat() * 360.0f); this.yHeadRot = this.getYRot()": up to 26.3 it was 6.28 for 360, a step of 0 to 4.)
        assert len({e.faced[2] for e in made}) > 1 and not all(0 <= e.faced[2] <= 4 for e in made), [e.faced for e in made]
        assert not all(LEFT(e) for e in made), "each of them is left-handed as who it was"
        run_command(a, "kill @e[type=!player]")
        step_game(a, 22)
        run_command(a, "kill @e[type=item]")

    def bolt() -> None:
        run_command(a, f"summon lightning_bolt {x + 7} {y} {z}")
        step_game(a, 1)
        run_command(a, "kill @e[type=lightning_bolt]")

    def blows() -> None:
        run_command(a, f'summon zombie {x + 7} {y} {z + 4} {{NoAI:1b,Tags:["zombie"]}}')
        for i in range(6):
            run_command(a, f"damage @e[tag=it{i},limit=1] 100 minecraft:mob_attack by @e[tag=zombie,limit=1]")

    six("kVillager", "villager", "", "kWitch", bolt)
    six("kVillager", "villager", "", "kZombieVillager", blows)
    six("kZombieVillager", "zombie_villager", ",ConversionTime:2", "kVillager", lambda: step_game(a, 3))


@test()
def test_villager_is_cured_with_what_it_cannot_take_off(srv: Server):
    """ZombieVillager.finishConversion: what a curse binds to it goes into the place of its inventory that has the number of what it was worn on
    ("villager.getSlot(slot.getIndex() + 300)": a helmet into the fourth, boots into the first) - so what it takes up then goes before the
    helmet, and behind the boots."""
    a = wet_start(srv)
    bound = lambda on, what: f'{on}:{{id:"minecraft:{what}",count:1,components:{{"minecraft:enchantments":{{"minecraft:binding_curse":1}}}}}}'          # noqa: E731
    x, y, z = SPAWN
    _mob(a, "kZombieVillager", f"summon zombie_villager {VILLAGER_AT} {{NoAI:1b,ConversionTime:2,"
                               f"equipment:{{{bound('head', 'iron_helmet')},{bound('feet', 'iron_boots')}}}}}")
    step_game(a, 3)
    carries = lambda: re.findall(r'id: "minecraft:(\w+)"', _entity_tag(a, VILLAGER_ONE, "Inventory"))         # noqa: E731
    assert carries() == ["iron_boots", "iron_helmet"] and not of_type(a, "kItem"), carries()
    _mob(a, "kItem", f'summon item {x + 2.4} {y} {z} {{Item:{{id:"minecraft:bread",count:3}}}}')
    step_game(a, 5)
    assert carries() == ["iron_boots", "bread", "iron_helmet"], carries()


def _villager_places(world: str) -> dict:
    """{where a point of interest is: how many may still have it}, as a server that has stopped left poi.bin (docs/conventions/villages.md)."""
    with open(os.path.join(world, "chunks", "minecraft", "overworld", "poi.bin"), "rb") as f:
        r = mc.Reader(f.read())
    lowest = _poi_head(r)
    free = {}
    for _ in range(r.varint()):
        cx, cz = r.i32(), r.i32()
        for _ in range(r.u8()):
            section = r.u8()
            for _ in range(r.varint()):
                record = int.from_bytes(r.take(3), "little")            # the place, 12 bits; the type, 5; the tickets that are left
                free[16 * cx + (record & 15), 16 * (section + lowest) + (record >> 8 & 15), 16 * cz + (record >> 4 & 15)] = record >> 17
    r.done()
    return free


@test()
def test_villager_is_what_it_was_when_the_server_comes_back():
    """A stop and a start. Villager.releaseAllPois: of who is dead nobody holds a place - not the bell, one of whose thirty-two it was, nor the
    workplace it was on its way to (POTENTIAL_JOB_SITE) -; but what is no workplace of its trade is not given back for it, for that may be
    somebody's (POI_MEMORIES): a librarian keeps the lectern that a dead farmer remembered for its own. What somebody had laid down before a
    villager lies where they stood (MerchantMenu.removed, of one that is gone); it has sold what it had sold, and sells. And a zombie villager on
    its way back is on it still, and thanks who fed it, whom its tag names (ConversionPlayer)."""
    world = tempfile.mkdtemp(prefix="world-villager-")
    srv = None
    x, y, z = (math.floor(v) for v in SPAWN)
    bell, lectern, composter = (x - 7, y, z - 3), (x - 3, y, z + 8), (x - 6, y, z + 3)
    alice = _uuid_shown(mc.offline_uuid("Alice"))
    sells, turns = "@e[tag=sells,limit=1]", "@e[tag=turns,limit=1]"
    try:
        srv = Server(EXE, world=world)
        a = brain_start(srv)
        run_command(a, "time set 1000")
        setblock(a, lectern, "lectern")
        reads = _villager(a, at=f"{lectern[0] + 1.5} {y} {lectern[2] + 0.5}")
        # (One of the plains with no trade is what a client makes of it by itself.)
        assert _until_by(a, lambda: mc.VILLAGER_DATA["kVillagerData"] in reads.data, 400, 5), _brain(a, reads)
        assert _of_a_villager(reads)[1] == mc.VILLAGER_PROFESSION["kLibrarian"], reads.data
        setblock(a, bell, "bell")
        setblock(a, composter, "composter")
        # (It has no speed, and does not get there: for a minute the composter is what it may come to have - GoToPotentialJobSite.)
        dies = _villager(a, ',Tags:["dies"]', at=f"{x - 1.5} {y} {z - 0.5}")
        holds = lambda e, key, at: f"x={at[0]}, y={at[1]}, z={at[2]}" in _memories(a, e)[key]           # noqa: E731
        assert _until_by(a, lambda: holds(dies, "potential_job_site", composter) and holds(dies, "meeting_point", bell)
                         and holds(reads, "meeting_point", bell), 600, 5), (_brain(a, dies), _brain(a, reads))
        run_command(a, "kill @e[tag=dies]")
        _villager(a, ',Tags:["errs"]' + _villager_data("farmer") + _villager_remembers(job_site=lectern), at=f"{x + 6.5} {y} {z + 4.5}", how="NoAI:1b")
        run_command(a, "kill @e[tag=errs]")
        v = _villager(a, ',Tags:["sells"]' + _trader_offers(_trader_offer("stick*1", "bone*1", ",uses:2,maxUses:9")), how="NoAI:1b")
        # (With a hat: it is day.)
        _mob(a, "kZombieVillager", f'summon zombie_villager {x + 6} {y} {z - 4} {{NoAI:1b,Tags:["turns"],ConversionTime:60,ConversionPlayer:{alice},'
                                   'equipment:{head:{id:"minecraft:stone_button"}}}')
        step_game(a, 5)
        give(a, 37, I["kStick"], 4)
        settle(a)
        w = _trader_click(a, v)
        menu_click(a, inv(w, 37), 0, PICKUP)
        menu_click(a, 0, 0, PICKUP)
        settle(a)
        assert w["slots"][:3] == [plain("kStick", 4), None, plain("kBone")], w["slots"][:3]
        left = _entity_tag(a, turns, "ConversionTime")
        assert int(left) == 55 and srv.stop() == 0, (left, srv.read_log())
        os.unlink(srv.log.name)
        srv = None
        assert _villager_places(world) == {bell: 31, lectern: 0, composter: 1}, _villager_places(world)

        srv = Server(EXE, world=world)
        srv.console("tick freeze")          # (before anybody is there: nothing ticks until it is read)
        a = srv.client()
        join(a, "Alice")
        a.send("player_loaded")
        settle(a)
        make_op(srv, a, "Alice")
        (lies,) = items_of(a, "kStick")
        assert lies.data[D_ITEM][1][:2] == (I["kStick"], 4) and math.dist(lies.pos, SPAWN) < 2.5, (lies.data, lies.pos)
        assert "minecraft:stick" not in _entity_tag(a, "@s", "Inventory")
        assert _entity_tag(a, sells, "Offers.Recipes[0].uses") == "2"
        (same,) = (e for e in of_type(a, "kVillager").values() if e.pos == v.pos)
        assert [o["uses"] for o in _trader_click(a, same)["trades"]["offers"]] == [2]
        close_window(a)
        assert (_entity_tag(a, turns, "ConversionTime"), _entity_tag(a, turns, "ConversionPlayer")) == (left, alice)
        step_game(a, 56)
        assert not of_type(a, "kZombieVillager")
        assert _villager_knows(a, turns) == {(alice, "major_positive"): 20, (alice, "minor_positive"): 25}
    finally:
        if srv is not None:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)
