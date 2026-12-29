# SPDX-License-Identifier: GPL-3.0-or-later
# Trading, as whoever trades is told of it, and the wandering trader (docs/conventions/trading.md).

TRADER_AT = f"{SPAWN[0] + 2} {SPAWN[1]} {SPAWN[2]}"
TRADER_ONE = "@e[type=wandering_trader,limit=1]"

# (what_is_a_mobs_own_is_kept: AbstractVillager's and WanderingTrader's)
OWN_KEYS["wandering_trader"] = {"DespawnDelay": "1234", "wander_target": "[I; 1, -60, 3]", "Offers": "{}", "Inventory": "[]"}


def _trader(a: Client, more: str = "", at: str = TRADER_AT):
    """A trader that goes nowhere, two ticks old: it stands, and what it asks of the ground is answered."""
    e = _mob(a, "kWanderingTrader", f"summon wandering_trader {at} {{OnGround:1b,{NO_SPEED}{more}}}")
    step_game(a, 2)
    return e


def _trader_offer(buy: str, sell: str, more: str = "") -> str:
    stack = lambda s: "{id:%s,count:%s}" % tuple(s.split("*"))      # noqa: E731
    return f"{{buy:{stack(buy)},sell:{stack(sell)}{more}}}"


def _trader_offers(*offers: str) -> str:
    return ",Offers:{Recipes:[" + ",".join(offers) + "]}"


def _trader_click(c: Client, e) -> dict | None:
    c.send("interact", mc.interact(e.id, 0))
    settle(c)
    return c.window


def _trader_is(a: Client, selector: str, path: str) -> bool:
    """Whether there is one, and its tag has that."""
    return run_command(a, f"data get entity {selector} {path}")["said"][0].get("translate") == "commands.data.entity.query"


@test()
def trader_sells_what_its_tag_says(srv: Server):
    """The screen of a merchant (MerchantMenu) and what it is told of its offers (merchant_offers): each with its two costs, what
    it gives, how often it was sold; a payment on the counter shows what it buys, a trade takes the payment and counts, and what is
    sold out gives nothing. Chosen from the list (select_trade), the payment comes out of the inventory; what lies on the counter
    comes back as the screen closes. A trade is worth three to six points of experience (WanderingTrader.rewardTradeXp: 3 +
    nextInt(4)) - but not where the offer says it is worth none."""
    a = wet_start(srv)
    trader = _trader(a, _trader_offers(_trader_offer("emerald*3", "diamond*2", ",maxUses:2,xp:5,priceMultiplier:0.5f"),
                                       _trader_offer("emerald*1", "apple*1", ",buyB:{id:stick,count:2},rewardExp:0b,maxUses:9,uses:9"),
                                       _trader_offer("stick*1", "bone*1", ",rewardExp:0b")))
    give(a, 37, I["kEmerald"], 10)
    give(a, 38, I["kStick"], 4)
    settle(a)
    w = _trader_click(a, trader)
    assert w and w["type"] == "kMerchant" and w["title"]["translate"] == "entity.minecraft.wandering_trader" and len(w["slots"]) == 39, w
    t = w["trades"]
    assert (t["level"], t["xp"], t["progress"], t["restocks"]) == (1, 0, False, False), t
    emerald, stick = I["kEmerald"], I["kStick"]
    # (Of what a tag leaves out: MerchantOffer.CODEC - four uses, one point of experience.)
    assert t["offers"] == [
        {"a": (emerald, 3, {}), "result": plain("kDiamond", 2), "b": None, "out": False, "uses": 0, "max": 2, "xp": 5, "special": 0,
         "multiplier": 0.5, "demand": 0},
        {"a": (emerald, 1, {}), "result": plain("kApple"), "b": (stick, 2, {}), "out": True, "uses": 9, "max": 9, "xp": 1, "special": 0,
         "multiplier": 0.0, "demand": 0},
        {"a": (stick, 1, {}), "result": plain("kBone"), "b": None, "out": False, "uses": 0, "max": 4, "xp": 1, "special": 0,
         "multiplier": 0.0, "demand": 0}], t["offers"]

    menu_click(a, inv(w, 37), 0, PICKUP)
    menu_click(a, 0, 0, PICKUP)
    settle(a)
    assert w["slots"][:3] == [plain("kEmerald", 10), None, plain("kDiamond", 2)], w["slots"][:3]
    menu_click(a, 2, 0, PICKUP)
    settle(a)
    assert a.cursor == plain("kDiamond", 2) and w["slots"][:3] == [plain("kEmerald", 7), None, plain("kDiamond", 2)], (a.cursor, w["slots"][:3])
    worth = [e.data[mc.ORB_DATA["kValue"]][1] for e in (a.entities[i] for i in of_type(a, "kExperienceOrb"))]
    assert len(worth) == 1 and 3 <= worth[0] <= 6, worth
    menu_click(a, 2, 0, PICKUP)
    settle(a)
    assert a.cursor == plain("kDiamond", 4) and w["slots"][:3] == [plain("kEmerald", 4), None, None], (a.cursor, w["slots"][:3])
    assert _entity_tag(a, TRADER_ONE, "Offers.Recipes[0].uses") == "2" and len(of_type(a, "kExperienceOrb")) == 2
    menu_click(a, inv(w, 40), 0, PICKUP)

    # The third of the list: what lay there goes back, and all the sticks come.
    a.send("select_trade", varint(2))
    settle(a)
    assert w["slots"][:3] == [plain("kStick", 4), None, plain("kBone")] and plain("kEmerald", 4) in w["slots"][3:], w["slots"]
    menu_click(a, 2, 0, QUICK_MOVE)
    settle(a)
    # (Moved with a shift-click it is sold as often as there is a payment for it.)
    assert w["slots"][:3] == [None, None, None] and sum(s[1] for s in w["slots"] if s and s[0] == I["kBone"]) == 4, w["slots"]
    assert _entity_tag(a, TRADER_ONE, "Offers.Recipes[2].uses") == "4" and len(of_type(a, "kExperienceOrb")) == 2, "this one is worth nothing"
    a.send("select_trade", varint(0))
    settle(a)
    assert w["slots"][:3] == [plain("kEmerald", 4), None, None], "sold out: it is paid for, and nothing comes"
    close_window(a)
    settle(a)
    assert plain("kEmerald", 4) in server_menu(a)


@test()
def trader_deals_with_one_at_a_time(srv: Server):
    """Who trades has the merchant for itself (WanderingTrader.mobInteract: isTrading): another's click opens nothing. A trade is
    over when the trader is hurt (TradeWithPlayerGoal), dies, or is sent elsewhere (AbstractVillager.teleport): the screen shuts -
    and the next may have it. With nothing to sell nothing opens; and a hand with the egg of a villager is a hand like any other."""
    a = wet_start(srv)
    b = srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    settle(a, b)
    goods = _trader_offers(_trader_offer("emerald*1", "bone*1"))
    trader = _trader(a, goods)
    assert _trader_click(a, trader)["type"] == "kMerchant"
    assert _trader_click(b, trader) is None
    step_game(a, 10)
    settle(a, b)
    assert a.window, "it goes on for as long as nothing happens"
    run_command(a, f"damage {TRADER_ONE} 1")
    step_game(a, 3)
    settle(a, b)
    assert a.window is None
    step_game(a, 10)        # (LivingEntity.hurtTime: ten ticks it trades with nobody)
    assert _trader_click(b, trader)["type"] == "kMerchant" and _trader_click(a, trader) is None
    run_command(a, f"tp {TRADER_ONE} {SPAWN[0] + 1} {SPAWN[1]} {SPAWN[2]}")
    step_game(a, 1)
    settle(a, b)
    assert b.window is None, "Entity.teleport: AbstractVillager's stops the trade first"
    assert _trader_click(b, trader)
    run_command(a, f"kill {TRADER_ONE}")
    step_game(a, 1)
    settle(a, b)
    assert b.window is None

    step_game(a, 30)
    none = _trader(a, _trader_offers())
    assert _trader_click(a, none) is None and _entity_tag(a, TRADER_ONE, "Offers") == "{}"
    run_command(a, f"kill {TRADER_ONE}")
    step_game(a, 30)
    trader = _trader(a, goods)
    _use_on(a, trader, I["kVillagerSpawnEgg"])      # (an egg of another kind is nothing to it: it sells)
    settle(a)
    assert a.window is not None
    close_window(a)
    settle(a)
    hold(a, 5)
    assert _trader_click(a, trader)


@test()
def trader_has_nine_offers_of_its_own(srv: Server):
    """A trader that nobody gave offers makes them when it is first asked (AbstractVillager.getOffers; WanderingTrader.updateTrades):
    two things it buys, two rare ones it sells, five others (the three trade sets `wandering_trader/*`, by their `amount`), none
    twice - and has the same ever after."""
    a = wet_start(srv)
    trader = _trader(a)
    assert not _trader_is(a, TRADER_ONE, "Offers"), "nobody has asked it"
    offers = _trader_click(a, trader)["trades"]["offers"]
    emerald = I["kEmerald"]
    assert len(offers) == 9 and [o["result"][0] == emerald for o in offers] == [True] * 2 + [False] * 7, offers
    assert all(o["a"][0] == emerald and o["b"] is None for o in offers[2:]) and all(o["a"][0] != emerald for o in offers[:2]), offers
    assert not any(o["out"] or o["uses"] for o in offers) and len({str((o["a"], o["result"])) for o in offers}) == 9, offers
    close_window(a)
    settle(a)
    assert _trader_click(a, trader)["trades"]["offers"] == offers


@test()
def trader_is_not_seen_by_night(srv: Server):
    """By night a trader drinks a potion not to be seen, and milk by day to be seen again (UseItemGoal): each is in its hand while it
    drinks, thirty-two ticks (Consumable: 1.6 seconds), and heard; then the hand is empty. It drinks twice, each time: its goals look
    every other tick, and so in the one it is done in - thirty-two is even -, and find it as it was, for what it drank shows in the
    next (ServerEntity.updateDataBeforeSync). What it drank by night has an hour of day to go, and milk takes all of it."""
    INVISIBLE, USES = 1 << 5, 1
    a = wet_start(srv)
    trader = _trader(a)
    flag = lambda: trader.data.get(D_FLAGS, (0, 0))[1] & INVISIBLE                                # noqa: E731
    uses = lambda: trader.data.get(mc.DATA["kLivingEntityFlags"], (0, 0))[1] & USES               # noqa: E731
    step_game(a, 40)
    assert not flag() and not trader.equipment, "it is day, and it is seen: nothing to drink"
    for time, item, drinks, done in ((18000, "kPotion", "kEntityWanderingTraderDrinkPotion", "kEntityWanderingTraderDisappeared"),
                                     (1000, "kMilkBucket", "kEntityWanderingTraderDrinkMilk", "kEntityWanderingTraderReappeared")):
        run_command(a, f"time set {time}")
        a.sounds.clear()
        was = flag()
        step_game(a, 5)
        assert trader.equipment[0][:2] == (I[item], 1) and uses() and flag() == was, (item, trader.equipment, trader.data)
        step_game(a, 70)        # (twice thirty-two, and the ticks between two looks)
        settle(a)
        heard = [s[0] for s in a.sounds]
        assert flag() == (INVISIBLE if time == 18000 else 0) and not uses() and 0 not in trader.equipment, (item, trader.equipment, trader.data)
        # (Consumable.shouldEmitParticlesAndSounds: with 24, 20 .. 4 of the thirty-two ticks to go, and once more as it is empty.)
        assert (heard.count(mc.SOUND[drinks]), heard.count(mc.SOUND[done])) == (14, 2), (item, heard)
        assert _trader_is(a, TRADER_ONE, "active_effects") == (time == 18000)
    step_game(a, 40)
    assert not trader.equipment


@test()
def trader_leaves_when_its_time_is_over(srv: Server):
    """A trader stays for its DespawnDelay (WanderingTrader.maybeDespawn) - nought is for good -, and no tick of it counts while it
    trades. Its llamas stay as long as it does, less a tick (TraderLlama.maybeDespawn: "getDespawnDelay() - 1"), so none of them
    leaves its lead behind."""
    a = wet_start(srv)
    x, y, z = SPAWN
    _trader(a, ',Tags:["stays"]', at=f"{x + 4} {y} {z + 4}")
    trader = _mob(a, "kWanderingTrader", f'summon wandering_trader {TRADER_AT} {{OnGround:1b,{NO_SPEED},DespawnDelay:12,UUID:[I;1,2,3,4],'
                                         f'Tags:["goes"]{_trader_offers(_trader_offer("emerald*1", "bone*1"))}}}')
    llama = _mob(a, "kTraderLlama", f"summon trader_llama {x + 2} {y} {z + 2} {{OnGround:1b,{NO_SPEED},DespawnDelay:900,leash:{{UUID:[I;1,2,3,4]}}}}")
    goes = "@e[tag=goes,limit=1]"
    step_game(a, 2)
    settle(a)
    assert llama.leash_holder == trader.id and _entity_tag(a, goes, "DespawnDelay") == "10"
    assert _entity_tag(a, "@e[type=trader_llama,limit=1]", "DespawnDelay") == "9"
    assert _trader_click(a, trader)
    step_game(a, 20)
    assert _entity_tag(a, goes, "DespawnDelay") == "10" and a.window
    close_window(a)
    settle(a)
    step_game(a, 8)
    assert _entity_tag(a, goes, "DespawnDelay") == "2" and llama.id in a.entities
    step_game(a, 1)
    settle(a)
    assert trader.id in a.entities and llama.id not in a.entities and not of_type(a, "kItem"), a.entities
    step_game(a, 1)
    settle(a)
    assert trader.id not in a.entities and _entity_tag(a, "@e[tag=stays,limit=1]", "DespawnDelay") == "0"


@test()
def trader_goes_where_it_was_sent(srv: Server):
    """A trader walks to where whoever brought it sent it (WanderToPositionGoal), until it is two blocks from there, and then has
    nowhere to go. One that sees a zombie within eight blocks goes from it (AvoidEntityGoal)."""
    a = wet_start(srv)
    x, y, z = (math.floor(v) for v in SPAWN)
    trader = _mob(a, "kWanderingTrader", f"summon wandering_trader {TRADER_AT} {{OnGround:1b,wander_target:[I;{x + 12},{y},{z + 5}]}}")
    assert _entity_tag(a, TRADER_ONE, "wander_target") == f"[I; {x + 12}, {y}, {z + 5}]"
    assert _until_by(a, lambda: not _trader_is(a, TRADER_ONE, "wander_target"), 400, 10), trader.pos
    settle(a)
    # (Nearer than two blocks to the middle of that block - and ten ticks further on its way at the most.)
    assert _flat_distance(trader, x + 12.5, z + 5.5) < 5.0, trader.pos
    run_command(a, f"kill {TRADER_ONE}")
    step_game(a, 30)
    trader = _mob(a, "kWanderingTrader", f"summon wandering_trader {TRADER_AT} {{OnGround:1b}}")
    run_command(a, f"summon zombie {x + 6.5} {y} {z + 0.5} {{OnGround:1b,NoAI:1b,equipment:{{head:{{id:stone_button}}}}}}")
    assert _flat_distance(trader, x + 6.5, z + 0.5) < 5.0
    assert _until_by(a, lambda: _flat_distance(trader, x + 6.5, z + 0.5) > 8.0, 400, 10), trader.pos


@test()
def trader_has_llamas_that_defend_it(srv: Server):
    """Who hurts a trader is spat at by the llamas it leads (TraderLlamaDefendWanderingTraderGoal), once for each hit - and by no
    other's. (TargetGoal.canAttack: whoever is within its home, and that is five blocks about who holds its lead.)"""
    a = wet_start(srv)
    x, y, z = SPAWN
    still = f"OnGround:1b,{NO_SPEED}"
    _mob(a, "kWanderingTrader", f"summon wandering_trader {TRADER_AT} {{{still},UUID:[I;1,2,3,4],DespawnDelay:9000}}")
    _mob(a, "kCow", f"summon cow {x + 4.5} {y} {z} {{{still}}}")
    hit = f"damage {TRADER_ONE} 1 minecraft:mob_attack by @e[type=cow,limit=1]"
    for lead, does in (("", False), (",leash:{UUID:[I;1,2,3,4]}", True)):
        _mob(a, "kTraderLlama", f"summon trader_llama {x + 2} {y} {z + 3} {{{still},DespawnDelay:9000{lead}}}")
        step_game(a, 3)
        settle(a)
        a.sounds.clear()
        assert run_command(a, hit)["said"][0]["translate"] == "commands.damage.success"
        assert _until_by(a, lambda: bool(_hears_of(a, "kEntityLlamaSpit")), 80, 2) == does, (lead, a.sounds)
        run_command(a, "kill @e[type=trader_llama]")
        step_game(a, 30)


def _trader_kept(world: str, now: dict | None = None) -> dict:
    """What world.json says of when a trader comes - and says from now on."""
    with open(os.path.join(world, "world.json")) as f:
        kept = json.load(f)
    was = kept["wandering_trader"]
    if now is not None:
        kept["wandering_trader"] = now
        with open(os.path.join(world, "world.json"), "w") as f:
            json.dump(kept, f)
    return was


def _trader_day(world: str, *lines: str) -> tuple:
    """A server on this world, with somebody in it for a minute (WanderingTraderSpawner.tickDelay: 1200 ticks of each run). It is the
    caller's to stop once this returns - and stopped here if it does not. (Mobs come by themselves, or no trader would: what a sheep
    does to the grass meanwhile is nothing to settle() - collect() takes it.)"""
    srv = Server(EXE, world=world, spawn_mobs="true")
    try:
        a = srv.client()
        join(a, "Alice")
        a.send("player_loaded")
        collect(a)
        make_op(srv, a, "Alice")
        for line in ("tick freeze", *lines):        # (what it ticks before and behind the minute is no second one)
            run_command(a, line)
        mark = len(srv.read_log())
        srv.console("tick sprint 1200")
        srv.wait_log("Sprint completed", timeout=60, since=mark, clients=(a,))
        a.mark_chat_read()
        collect(a)
        a.mark_chat_read()
    except BaseException:
        srv.stop()
        raise
    return srv, a


@test()
def trader_waits_its_day():
    """When a trader comes is the world's (WanderingTraderData: spawn_delay, spawn_chance, in world.json) and goes on where it was:
    a minute less each minute - but not while the rule spawn_wandering_traders is off -, and when it is over it begins anew, a quarter
    more likely if nobody came (Mth.clamp(chance + 25, 25, 75))."""
    world = tempfile.mkdtemp(prefix="world-trader-")
    srv = None
    try:
        srv, _ = _trader_day(world)
        assert srv.stop() == 0, srv.read_log()
        assert _trader_kept(world, {"spawn_delay": 1201, "spawn_chance": -200}) == {"spawn_delay": 22800, "spawn_chance": 25}
        srv, _ = _trader_day(world, "gamerule spawn_wandering_traders false")
        assert srv.stop() == 0, srv.read_log()
        assert _trader_kept(world) == {"spawn_delay": 1201, "spawn_chance": -200}
        srv, _ = _trader_day(world, "gamerule spawn_wandering_traders true")        # (what it was set to is the world's, too)
        assert srv.stop() == 0, srv.read_log()
        assert _trader_kept(world, {"spawn_delay": 1200, "spawn_chance": -200}) == {"spawn_delay": 1, "spawn_chance": -200}
        srv, a = _trader_day(world)
        # (nextInt(100) > -200, whatever it is)
        assert not _trader_is(a, TRADER_ONE, "DespawnDelay")
        assert srv.stop() == 0, srv.read_log()
        assert _trader_kept(world) == {"spawn_delay": 24000, "spawn_chance": 25}
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test(slow=True)
def trader_comes_to_a_bell():
    """One day in ten that a trader is due (nextInt(10)) it comes to somebody, and to the bell of the village they are at (a meeting
    point within 48 blocks), up to 48 blocks from it: with two llamas on its lead, for two days (48000 ticks), and with that bell to
    go to and to stay within sixteen blocks of. (A hundred days in vain are three in a hundred thousand: 0.9 ** 100.)"""
    world = tempfile.mkdtemp(prefix="world-trader-")
    srv = None
    try:
        x, y, z = (math.floor(v) for v in SPAWN)
        srv, _ = _trader_day(world, f"setblock {x + 4} {y} {z + 3} bell")
        for _ in range(100):
            assert srv.stop() == 0, srv.read_log()
            os.unlink(srv.log.name)
            assert _trader_kept(world, {"spawn_delay": 1200, "spawn_chance": 100})["spawn_delay"] > 0
            srv, a = _trader_day(world)
            if _trader_is(a, TRADER_ONE, "DespawnDelay"):
                break
        else:
            raise AssertionError("no trader came in a hundred days")
        bell = f"[I; {x + 4}, {y}, {z + 3}]"
        assert 46000 < int(_entity_tag(a, TRADER_ONE, "DespawnDelay")) < 48000
        assert (_entity_tag(a, TRADER_ONE, "home_pos"), _entity_tag(a, TRADER_ONE, "home_radius")) == (bell, "16")
        run_command(a, f"tp Alice {TRADER_ONE}")
        collect(a, 20)
        (trader,), llamas = of_type(a, "kWanderingTrader").values(), list(of_type(a, "kTraderLlama").values())
        # (A llama has ten tries at a place within four blocks. On open ground none is in vain.)
        assert len(llamas) == 2 and all(e.leash_holder == trader.id for e in llamas), [(e.pos, e.leash_holder) for e in llamas]
        assert srv.stop() == 0, srv.read_log()
        kept = _trader_kept(world)
        assert kept["spawn_chance"] == 25 and 22800 <= kept["spawn_delay"] <= 24000, kept
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def trader_menu_is_owed_to_who_chooses_too_fast(srv: Server):
    """To choose a trade has every offer asked whether it is paid for, and a tag may give any number of them: who chooses among a
    thousand fourteen hundred times at once is not answered every time. Its client has moved the stacks already
    (MerchantScreen.postButtonClick: menu.tryMoveItems), so what is refused is made up for by the menu as it is here - and the next is
    done again. What costs: each of the four times that a payment comes or goes, 32 bytes an offer (Menu::kOfferAsked) and
    an eighth of that (Game::kMadeShare) - 16 KB a choice, of the sixteen megabytes that may be used at once."""
    a = wet_start(srv)
    first = _trader_offer("stick*1", "bone*1", ",buyB:{id:egg,count:1}")
    trader = _trader(a, _trader_offers(first, *["{buy:{id:egg},sell:{id:egg}}"] * 1000))
    give(a, 37, I["kStick"], 3)
    give(a, 38, I["kEgg"], 3)
    settle(a)
    w = _trader_click(a, trader)
    assert len(w["trades"]["offers"]) == 1001
    a.send("select_trade", varint(0))
    settle(a)
    assert w["slots"][:3] == [plain("kStick", 3), plain("kEgg", 3), plain("kBone")], w["slots"][:3]
    wholes = lambda: sum(m[0] == "container_set_content" for m in a.menu_log[mark:])        # noqa: E731
    mark = len(a.menu_log)
    a.send_together(*[("select_trade", varint(0))] * 60)
    settle(a, ticks=10)
    assert not wholes(), "within what it may"
    # (What was used is given back by the tick: a server that is slow over them, with sanitizers in it, would be paid as fast as it works.)
    run_command(a, "tick rate 5")
    a.send_together(*[("select_trade", varint(0))] * 1400)
    for _ in range(20):
        settle(a, ticks=1)
        if wholes():
            break
    assert wholes(), "nobody told its client what was refused"
    run_command(a, "tick rate 100")
    settle(a, ticks=10)
    a.send("select_trade", varint(1))
    settle(a)
    assert w["slots"][:3] == [plain("kEgg", 3), None, plain("kEgg")], w["slots"][:3]


@test()
def trader_sells_no_more_than_a_stack(srv: Server):
    """What a tag has sold by more than a stack comes as one (MerchantContainer.setItem: limitSize), whatever the list says."""
    a = wet_start(srv)
    trader = _trader(a, _trader_offers(_trader_offer("stick*1", "diamond_sword*5")))
    give(a, 37, I["kStick"], 3)
    settle(a)
    w = _trader_click(a, trader)
    assert w["trades"]["offers"][0]["result"] == plain("kDiamondSword", 5), w["trades"]
    a.send("select_trade", varint(0))
    settle(a)
    assert w["slots"][:3] == [plain("kStick", 3), None, plain("kDiamondSword")], w["slots"][:3]
    menu_click(a, 2, 0, PICKUP)
    settle(a)
    assert a.cursor == plain("kDiamondSword") and _entity_tag(a, TRADER_ONE, "Offers.Recipes[0].sell.count") == "5", a.cursor


@test(heavy=True, level_type="minecraft:normal", level_seed=20261123)
def trader_has_its_maps_looked_for(srv: Server):
    """An offer that is a map has its place looked for by a worker (docs/conventions/trading.md), and the click that asked for it is
    done when that is known, if it is one still: with the same in the hand, and with no screen open by then, or not at all. Of two
    who clicked the first has the trade. (DueTrades is this server's own: the sets a merchant is still to draw. Of a cartographer's
    three of the third level two are drawn, and two of the three are maps.)"""
    srv.console("tick freeze")
    terrain = {"block_changed_ack", "block_update", "section_blocks_update", "light_update"}        # (its water runs, and says so)
    a = srv.client()
    ja = join(a, "Alice")
    a.ignore = terrain
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    b = srv.client()
    join(b, "Bob")
    b.ignore = terrain
    a.expect("player_info_update")
    b.send("player_loaded")
    settle(a, b)
    x, y, z = (math.floor(v) for v in ja["teleport"]["pos"])
    run_command(a, f"setblock {x} {y + 2} {z} barrel")

    def looked_for(name: str) -> None:
        for _ in range(2000):
            if _trader_is(a, f"@e[tag={name},limit=1]", "Offers.Recipes[0]"):
                return
        raise AssertionError("nothing was found")

    # Two click, a tick apart, and nothing was ever looked for in this world. (Should all be found by then Alice trades already, and
    # to Bob that is the same.)
    trader = _mob(a, "kWanderingTrader", 'summon wandering_trader ~1 ~ ~ {NoAI:1b,NoGravity:1b,Invulnerable:1b,Tags:["two"],'
                                         'DueTrades:["minecraft:trade_set/cartographer/level_3"]}')
    a.send("interact", mc.interact(trader.id, 0))
    settle(a, ticks=1)
    b.send("interact", mc.interact(trader.id, 0))
    settle(b, ticks=1)
    run_command(a, "tick rate 20")      # (a click stands for two hundred ticks - Merchant::kAsksFor -, and a worker has its own time)
    looked_for("two")
    settle(a, b)
    assert a.window and a.window["type"] == "kMerchant" and b.window is None, (a.window, b.window)
    close_window(a)
    settle(a)
    run_command(a, "kill @e[type=wandering_trader]")

    for name, meanwhile, opens in (("kept", None, "kMerchant"),
                                   ("other", ("set_creative_mode_slot", struct.pack(">h", 36) + mc.item_stack(I["kStick"])), None),
                                   ("barrel", clicking((x, y + 2, z), 0, 1), "kGeneric9x3")):
        due = f'summon wandering_trader ~1 ~ ~ {{NoAI:1b,NoGravity:1b,Invulnerable:1b,Tags:["{name}"],DueTrades:["minecraft:trade_set/cartographer/level_3"]}}'
        trader = _mob(a, "kWanderingTrader", due)
        # (Both are read in one loop, and no place is known in the loop it was asked for.)
        a.send_together(("interact", mc.interact(trader.id, 0)), *([meanwhile] if meanwhile else []))
        looked_for(name)
        settle(a)
        assert (a.window and a.window["type"]) == opens, (name, a.window)
        if opens == "kMerchant":
            sold = [o["result"] for o in a.window["trades"]["offers"]]
            assert len(sold) == 2 and any(len(s) > 2 and "kMapId" in s[2] for s in sold), sold
        if opens:
            close_window(a)
            settle(a)
        give(a, 36, 0, 0)
        run_command(a, "kill @e[type=wandering_trader]")


@test()
def trader_is_sent_away_and_its_trade_is_over(srv: Server):
    """Whoever trades with one that is teleported trades no more (AbstractVillager.teleport: stopTrading), however it is sent: on
    what it sits on, and into another dimension (by itself: trader_deals_with_one_at_a_time). There, and home again, it is as it was: where it is
    on its way to, how long it stays, what it sells and carries, its home."""
    a = wet_start(srv)
    x, y, z = SPAWN
    goods = _trader_offers(_trader_offer("emerald*1", "bone*1", ",uses:2"))
    run_command(a, f'summon oak_boat {TRADER_AT} {{Tags:["boat"],Passengers:[{{id:"minecraft:wandering_trader",NoAI:1b{goods}}}]}}')
    step_game(a, 2)
    settle(a)
    (sits,) = of_type(a, "kWanderingTrader").values()
    assert _trader_click(a, sits)["type"] == "kMerchant"
    step_game(a, 5)
    settle(a)
    assert a.window, "it sits there, and trades"
    run_command(a, f"tp @e[tag=boat] {x + 1} {y} {z}")
    step_game(a, 1)
    settle(a)
    assert a.window is None
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)

    # (From here on somebody is in the nether, and `@e` is asked there too: the answer comes some loops later.)
    b = srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    settle(a, b)
    b.order, mark = [], len(a.chat)
    a.send("chat_command", mc.mc_str("execute in minecraft:the_nether run tp Bob 8.5 100 8.5"))
    crossed(b, said=False)
    pass_ticks((a, b), lambda _: a.said(mark))
    one = _mob(a, "kWanderingTrader", f'summon wandering_trader {TRADER_AT} {{NoAI:1b,Tags:["goes"],DespawnDelay:4321,wander_target:[I;9,-60,3],'
                                      f'home_pos:[I;1,-60,3],home_radius:16,Inventory:[{{id:"minecraft:bread",count:3}}]{goods}}}')
    entries = lambda said: {key: value for key, value in _entries(shown(said["with"][-1])).items()         # noqa: E731
                            if key not in ("Pos", "Rotation", "Motion", "OnGround", "PortalCooldown", "attributes")}
    (said,) = reaches(a, "data get entity @e[tag=goes,limit=1]", (b,))
    before = entries(said)
    assert {"DespawnDelay", "wander_target", "home_pos", "home_radius", "Offers", "Inventory"} <= set(before), before
    assert _trader_click(a, one)["type"] == "kMerchant"
    reaches(a, "execute in minecraft:the_nether run tp @e[tag=goes] 10.5 100 8.5", (b,))
    pass_ticks((a, b), lambda _: of_type(b, "kWanderingTrader") and one.id not in a.entities)
    settle(a, b)
    assert a.window is None
    (said,) = reaches(a, "execute in minecraft:the_nether run data get entity @e[tag=goes,limit=1]", (b,))
    assert entries(said) == before, (entries(said), before)
    reaches(a, f"execute in minecraft:overworld run tp @e[tag=goes] {TRADER_AT}", (b,))
    pass_ticks((a, b), lambda _: of_type(a, "kWanderingTrader") and not of_type(b, "kWanderingTrader"))
    (said,) = reaches(a, "data get entity @e[tag=goes,limit=1]", (b,))
    assert entries(said) == before, (entries(said), before)
