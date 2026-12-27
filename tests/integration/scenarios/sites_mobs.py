# SPDX-License-Identifier: GPL-3.0-or-later
# What mobs, their keepers and their traders say of who had to do with them (docs/conventions/records.md): the statistic that is counted
# and the advancement that hangs on it, each with what must not count. (What the statistics and the triggers are made of is not asked
# here: tests of their own have that.)

BRED, TALKED = "custom/minecraft:animals_bred", "custom/minecraft:talked_to_villager"


def _keeper_counted(c: Client, stat: str) -> int:
    """How often the statistics screen of this one says it happened."""
    c.ask_stats()
    return c.stats.get(stat, 0)


def _keeper_has(c: Client, name: str) -> bool:
    """Whether its client was told that it has made this one. (Of one it is not shown yet it was told nothing.)"""
    settle(c)
    return f"minecraft:{name}" in c.advancements and c.advancement_done(f"minecraft:{name}")


def _keeper_met(c: Client, name: str) -> set:
    """The criteria that are met of one that asks for many."""
    settle(c)
    return {what for what, met in c.advancements[f"minecraft:{name}"]["criteria"].items() if met}


def _keeper_quiet(a: Client) -> None:
    """Nobody is told in chat what others make: what a command is answered stands alone."""
    run_command(a, "gamerule minecraft:show_advancement_messages false")


def _keepers(srv: Server, start=monster_start) -> tuple:
    """Alice, an operator in a game that stands still, and Bob two blocks east of her."""
    a = start(srv)
    _keeper_quiet(a)
    b = srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    b.send("move_player_pos", struct.pack(">dddB", SPAWN[0] + 2, SPAWN[1], SPAWN[2], 1))
    b.ignore = {"player_info_update", "player_abilities", "game_event"}     # (of the game mode of either, whenever it changes)
    settle(a, b)
    return a, b


def _keepers_mobs_go(a: Client) -> None:
    """Whoever is no player is gone, and what they left."""
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)
    run_command(a, "kill @e[type=!player]")
    step_game(a, 1)


def _named(key: str, who: str) -> str:
    """The UUID of a player under this key of a tag."""
    return key + _wolf_owner(who).removeprefix("Owner")


@test()
def sites_mobs_who_feeds_two_has_bred_them(srv: Server):
    """Animal.finalizeSpawnChildFromBreeding: whoever fed the one whose goal it is, else whoever fed the other, has bred two animals and is
    told so (breed_an_animal), with the young one there is (bred_all_animals) - of two foxes too (FoxBreedGoal) - or the two alone, of
    turtles, which have an egg (TurtleBreedGoal). Of two that nobody fed nobody has."""
    a, b = _keepers(srv)
    x, y, z = SPAWN
    FIRST, ALL = "husbandry/breed_an_animal", "husbandry/bred_all_animals"

    def bred(kind: str, one: str, other: str) -> None:
        """Two that are in love for what these tags say, side by side, until there is the experience that comes with it."""
        for dz, more in ((-0.75, one), (0.75, other)):
            _mob(a, kind, f"summon {_item_id(kind)} {x + 5} {y} {z + dz} {{{NO_SPEED},OnGround:1b{more}}}")
        if not one:
            for e in list(of_type(a, kind).values()):
                _use_on(a, e, I["kWheat"])
        assert _until(a, lambda: of_type(a, "kExperienceOrb"), 120) is not None, f"no two {kind} came together"
        settle(a, b)
        _keepers_mobs_go(a)

    fed = lambda who: f",InLove:600,{_named('LoveCause', who)}"        # noqa: E731
    bred("kCow", ",InLove:600", ",InLove:600")
    assert (_keeper_counted(a, BRED), _keeper_counted(b, BRED)) == (0, 0) and not _keeper_has(a, FIRST) and not _keeper_has(b, FIRST)

    bred("kCow", "", "")            # by Alice's hand
    assert (_keeper_counted(a, BRED), _keeper_counted(b, BRED)) == (1, 0), (a.stats, b.stats)
    assert _keeper_has(a, FIRST) and not _keeper_has(b, FIRST) and _keeper_met(a, ALL) == {"minecraft:cow"}, a.advancements

    bred("kCow", ",InLove:600", fed("Bob"))         # (whichever of the two it is that goes to the other)
    assert (_keeper_counted(a, BRED), _keeper_counted(b, BRED)) == (1, 1) and _keeper_has(b, FIRST), (a.stats, b.stats)

    bred("kTurtle", fed("Alice"), fed("Alice"))
    bred("kFox", fed("Alice"), fed("Alice"))
    assert (_keeper_counted(a, BRED), _keeper_counted(b, BRED)) == (3, 1), (a.stats, b.stats)
    assert _keeper_met(a, ALL) == {"minecraft:cow", "minecraft:turtle", "minecraft:fox"}, _keeper_met(a, ALL)


@test()
def sites_mobs_who_tames_one_is_told(srv: Server):
    """TamableAnimal.tame: the bone that a wolf takes to somebody for makes tame_an_animal, and whole_pack knows which wolf it was; the bones
    before it do not, nor does a wolf that is hers by its tag."""
    a, b = _keepers(srv)
    TAMED = "husbandry/tame_an_animal"
    _wolf(a, 1, 1.5, WOLF_HERS + ',variant:"minecraft:snowy"')
    wolf = _wolf(a, 1, -1.5, f'{NO_SPEED},OnGround:1b,variant:"minecraft:ashen"')
    step_game(a, 3)
    assert not _keeper_has(a, TAMED)
    for _ in range(60):             # (sixty that it does not take to her for: one run in 10^10)
        mark = len(a.entity_log)
        _use_on(a, wolf, I["kBone"])
        settled = _events_of(a, wolf, mark)
        assert _keeper_has(a, TAMED) == (settled == [7]), settled
        if settled == [7]:
            break
    assert _keeper_has(a, TAMED) and not _keeper_has(b, TAMED)
    assert _keeper_met(a, "husbandry/whole_pack") == {"minecraft:ashen"}, _keeper_met(a, "husbandry/whole_pack")


@test()
def sites_mobs_who_sits_on_a_horse_has_tamed_it(srv: Server):
    """AbstractHorse.tameWithName: a horse of the best temper takes to who sits on it, which is that one's taming and nobody else's."""
    a, b = _keepers(srv, camel_start)
    x, y, z = SPAWN
    horse = _mob(a, "kHorse", f"summon horse {x + 3.5} {y} {z} {{OnGround:1b,Temper:100,{NO_SPEED}}}")
    hold(b, 8)
    settle(b)
    _sit_on(b, b.entities[horse.id])
    # (It may take to him in any tick, the very first as well: one in fifty.)
    had = _keeper_has(b, "husbandry/tame_an_animal")
    settle(a, b)  # (she hears of the horse in packets of her own)
    assert not had or _horse_flags(horse) & HORSE_TAME
    assert _until_by(a, lambda: _horse_flags(horse) & HORSE_TAME, 1000, 10), horse.data
    assert _keeper_has(b, "husbandry/tame_an_animal") and not _keeper_has(a, "husbandry/tame_an_animal")


@test()
def sites_mobs_a_click_is_told_with_what_was_in_the_hand(srv: Server):
    """handleInteract: a click that did something is told of with the stack as it was before (PLAYER_INTERACTED_WITH_ENTITY): a brush on an
    armadillo, a scute on the damaged armor of a wolf. The same scute in the hand of who only has the wolf get up - its armor is
    whole - had no part in it ("SUCCESS.withoutItem()"), and a stick does nothing to an armadillo. What its owner's shears take off a
    wolf is told of too (PLAYER_SHEARED_EQUIPMENT); anybody else's take nothing."""
    a, b = _keepers(srv)
    BRUSHED, MENDED, SHORN = "adventure/brush_armadillo", "husbandry/repair_wolf_armor", "husbandry/remove_wolf_armor"
    armadillo = _mob(a, "kArmadillo", f"summon armadillo {SPAWN[0] + 2} {SPAWN[1]} {SPAWN[2] - 2} {{{NO_SPEED},OnGround:1b}}")
    step_game(a, 3)
    _use_on(a, armadillo, I["kStick"])
    assert not _keeper_has(a, BRUSHED)
    _use_on(a, armadillo, I["kBrush"])
    assert _keeper_has(a, BRUSHED) and not _keeper_has(b, BRUSHED)

    def armored(tag: str, dz: float, damage: str):
        worn = f'equipment:{{body:{{id:"minecraft:wolf_armor",count:1{damage}}}}}'
        return _wolf(a, 1, dz, f'{WOLF_HERS},Health:40f,Sitting:1b,{worn},Tags:["{tag}"]')

    whole = armored("whole", 1.5, "")
    damaged = armored("damaged", 2.5, ',components:{"minecraft:damage":8}')
    step_game(a, 2)
    _use_on(a, whole, I["kArmadilloScute"])
    assert _wolf_tag(a, "whole", "Sitting") == "0b" and not _keeper_has(a, MENDED), whole.data
    _use_on(a, damaged, I["kArmadilloScute"])
    assert _wolf_tag(a, "damaged", "Sitting") == "1b" and _keeper_has(a, MENDED), damaged.data

    body = mc.EQUIPMENT_SLOT["kBody"]
    _use_on(b, damaged, I["kShears"])
    step_game(a, 1)
    assert damaged.equipment.get(body, (0,))[0] == I["kWolfArmor"] and not _keeper_has(b, SHORN), damaged.equipment
    _use_on(a, damaged, I["kShears"])
    step_game(a, 1)
    assert not damaged.equipment.get(body, (0,))[0] and _keeper_has(a, SHORN), damaged.equipment


@test()
def sites_mobs_a_lead_that_had_no_part_in_it(srv: Server):
    """Entity.interact answers "withoutItem()" where it ties to one whom the player leads, and where it lets go of one: a frog that this is
    done to with another lead in the hand is not leashed for that (leash_all_frog_variants asks for the lead), and it is with the next
    click, which puts it on that lead."""
    a = monster_start(srv)
    _keeper_quiet(a)
    x, y, z = SPAWN
    ALL = "husbandry/leash_all_frog_variants"

    def frog(kind: str, dx: float, dz: float, more: str = ""):
        return _mob(a, "kFrog", f'summon frog {x + dx} {y} {z + dz} {{{NO_SPEED},OnGround:1b,variant:"minecraft:{kind}"{more}}}')

    cold, temperate, warm = frog("cold", 2, 1.5), frog("temperate", 2, -1.5), frog("warm", 3, 0)
    for one in (cold, temperate):
        _use_on(a, one, I["kLead"])
        assert one.leash_holder == a.entity_id, one.data
    assert not _keeper_has(a, ALL)

    give(a, 36, I["kLead"])
    hold(a, 0)
    a.send("interact", mc.interact(warm.id, 0, True))       # (she sneaks: those she leads are tied to it)
    settle(a)
    assert (cold.leash_holder, temperate.leash_holder, warm.leash_holder) == (warm.id, warm.id, 0)
    assert not _keeper_has(a, ALL), a.advancements.get(f"minecraft:{ALL}")

    led = frog("warm", 1, 2.5, f",leash:{{UUID:{_uuid_shown(mc.offline_uuid('Alice'))}}}")
    step_game(a, 2)
    settle(a)
    assert led.leash_holder == a.entity_id and not _keeper_has(a, ALL), led.data
    _use_on(a, led, I["kLead"])
    assert led.leash_holder == 0 and not _keeper_has(a, ALL), a.advancements.get(f"minecraft:{ALL}")
    _use_on(a, led, I["kLead"])
    assert led.leash_holder == a.entity_id and _keeper_has(a, ALL), led.data


@test()
def sites_mobs_what_one_takes_up_was_thrown_by_somebody(srv: Server):
    """LivingEntity.onItemPickup: whoever threw what a mob takes up is told of it (THROWN_ITEM_PICKED_UP_BY_ENTITY) - Bob of the gold a piglin
    takes, not Alice, who wears gold herself, and nobody of gold that nobody threw; Bob again of the TNT a sulfur cube swallows, and
    Alice of the TNT she gave one by hand."""
    a, b = _keepers(srv, brain_start)
    give(a, 8, I["kGoldenBoots"])
    settle(a)
    x, y, z = SPAWN[0] + 5, SPAWN[1], SPAWN[2]
    DISTRACTED, UH_OH = "nether/distract_piglin", "husbandry/uh_oh"

    def lies(item: str, who: str | None) -> None:
        thrown = f",{_named('Thrower', who)}" if who else ""
        _mob(a, "kItem", f'summon item {x + 0.8} {y} {z} {{Item:{{id:"minecraft:{item}",count:1}}{thrown}}}')

    for who, told in ((None, False), ("Alice", False), ("Bob", True)):
        piglin = _piglin(a, x, z)
        step_game(a, 2)
        lies("gold_ingot", who)
        assert _until(a, lambda: piglin.equipment.get(OFFHAND) == plain("kGoldIngot"), 5) is not None, (who, piglin.equipment)
        assert (_keeper_has(a, DISTRACTED), _keeper_has(b, DISTRACTED)) == (False, told), who
        _keepers_mobs_go(a)

    for who, told in ((None, False), ("Bob", True)):
        cube = _sulfur(a, (x, y, z), None, f"Size:1,{NO_SPEED}")
        lies("tnt", who)
        assert _until(a, lambda: _sulfur_block(cube) == plain("kTnt"), 40) is not None, (who, cube.equipment)
        assert (_keeper_has(a, UH_OH), _keeper_has(b, UH_OH)) == (False, told), who
        _keepers_mobs_go(a)
    cube = _sulfur(a, (x - 2, y, z), None, "Size:1,NoAI:1b")
    _use_on(a, cube, I["kTnt"])
    assert _keeper_has(a, UH_OH)


@test()
def sites_mobs_what_lights_a_sulfur_cube_was_used(srv: Server):
    """SulfurCube.mobInteract counts what lights it (ITEM_USED) of the stack as that leaves it: of the last fire charge it is air that was used.
    A cube that holds a stone is lit by nothing, and while the rule tnt_explodes is off none is: neither counts."""
    a = _sulfur_start(srv)
    _keeper_quiet(a)
    x, y, z = SPAWN
    used = lambda: tuple(_keeper_counted(a, f"used/minecraft:{item}") for item in ("fire_charge", "flint_and_steel", "air"))      # noqa: E731

    def lights(block: str) -> None:
        cube = _sulfur(a, (x + 2.5, y, z), block, "NoAI:1b,Size:1")
        _use_on(a, cube, None)
        assert (_sulfur_fuse(cube) >= 0) == (block == "tnt" and lit), (block, cube.data)
        _sulfur_gone(a)

    change_mode(a, "gamemode survival")
    run_command(a, "give @s fire_charge 2")
    run_command(a, "give @s flint_and_steel")
    hold(a, 1)
    lit = True
    lights("stone")
    assert used() == (0, 0, 0), a.stats
    lights("tnt")
    assert used() == (0, 1, 0), a.stats
    hold(a, 0)
    lights("tnt")
    assert used() == (1, 1, 0), a.stats
    lit = False
    run_command(a, "gamerule tnt_explodes false")
    lights("tnt")
    assert used() == (1, 1, 0), a.stats
    lit = True
    run_command(a, "gamerule tnt_explodes true")
    lights("tnt")
    assert used() == (1, 1, 1) and server_menu(a)[36] is None, (a.stats, server_menu(a)[36])


@test()
def sites_mobs_a_fish_in_a_bucket_is_told_of(srv: Server):
    """Bucketable.bucketMobPickup: a survivor who takes up a cod has caught a fish without a rod (FILLED_BUCKET), and one who takes up an
    axolotl has the cutest predator. A creative player has neither: the bucket went into the inventory, and vanilla then asks the stack it
    came from, in which nothing is left (Inventory.add)."""
    a = monster_start(srv)
    _keeper_quiet(a)
    x, y, z = SPAWN

    def takes_up(kind: str) -> None:
        one = _mob(a, kind, f"summon {_item_id(kind)} {x + 2} {y} {z} {{NoAI:1b}}")
        _use_on(a, one, None)
        step_game(a, 1)
        assert one.id not in a.entities, kind

    hold(a, 0)
    give(a, 36, I["kWaterBucket"])
    takes_up("kCod")
    assert I["kCodBucket"] in [s[0] for s in server_menu(a) if s] and not _keeper_has(a, "husbandry/tactical_fishing"), a.slots
    change_mode(a, "gamemode survival")
    for kind, name in (("kCod", "husbandry/tactical_fishing"), ("kAxolotl", "husbandry/axolotl_in_a_bucket")):
        run_command(a, "clear @s")
        run_command(a, "give @s water_bucket")
        assert not _keeper_has(a, name), name
        takes_up(kind)
        assert _keeper_has(a, name), name


@test()
def sites_mobs_who_talks_and_who_trades(srv: Server):
    """Villager.mobInteract counts who talks to one, with the main hand, whether it sells anything or not (TALKED_TO_VILLAGER); not the other
    hand's click, nor one on a child or on one that trades with somebody else. A wandering trader opens to either hand and counts the one
    (WanderingTrader.mobInteract). What is bought makes adventure/trade (AbstractVillager.notifyTrade), and looking at it does not."""
    a, b = _keepers(srv, wet_start)
    goods = _trader_offers(_trader_offer("stick*1", "bone*1"))
    talked = lambda: (_keeper_counted(a, TALKED), _keeper_counted(b, TALKED))      # noqa: E731

    def gone() -> None:
        if a.window:
            close_window(a)
        _keepers_mobs_go(a)

    nitwit = _villager(a, _villager_data("nitwit", 2), how="NoAI:1b")
    a.send("interact", mc.interact(nitwit.id, 1))
    settle(a)
    assert talked() == (0, 0), a.stats
    assert _trader_click(a, nitwit) is None and talked() == (1, 0), a.stats
    gone()
    child = _villager(a, ",Age:-20000" + goods, how="NoAI:1b")
    assert _trader_click(a, child) is None and talked() == (1, 0), a.stats
    gone()

    seller = _villager(a, goods, how="NoAI:1b")
    give(a, 37, I["kStick"], 2)
    settle(a, b)
    w = _trader_click(a, seller)
    assert w and talked() == (2, 0), a.stats
    assert _trader_click(b, seller) is None and talked() == (2, 0), b.stats
    menu_click(a, inv(w, 37), 0, PICKUP)
    menu_click(a, 0, 0, PICKUP)
    settle(a)
    assert w["slots"][2] == plain("kBone") and not _keeper_has(a, "adventure/trade"), w["slots"][:3]
    menu_click(a, 2, 0, PICKUP)
    settle(a)
    assert a.cursor == plain("kBone") and _keeper_has(a, "adventure/trade") and not _keeper_has(b, "adventure/trade"), a.cursor
    gone()

    trader = _trader(a, goods)
    a.send("interact", mc.interact(trader.id, 1))
    settle(a)
    assert a.window and talked() == (2, 0), a.stats
    close_window(a)
    settle(a)
    assert _trader_click(a, trader) and talked() == (3, 0), a.stats


@test(heavy=True, level_type="minecraft:normal", level_seed=13)
def sites_mobs_who_waits_for_a_map_has_talked(srv: Server):
    """Villager.mobInteract counts who talks to one in the click itself. Where a cartographer's maps lead has to be looked for first, and its
    screen opens when that is known (docs/conventions/trading.md): it is counted by then, once, and so is a click after which the hand
    is another, for which none opens. (A cartographer of the plains draws two of three: a map to a village of the savanna, one to a village
    of the taiga, and glass. A click stands for two hundred ticks - Merchant::kAsksFor -, two seconds, and a worker has its own time: this
    is a world where both villages are found in a tenth of a second. In others it takes two, and nobody's click was left by then.)"""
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
    give(a, 37, I["kStick"])
    hold(a, 0)
    settle(a)
    sells = lambda: _villager(a, _villager_data("cartographer", 2), at=f"{x + 2.5} {y} {z + 0.5}", how="NoAI:1b")        # noqa: E731

    one = sells()
    a.window = None
    a.send("interact", mc.interact(one.id, 0))
    assert _keeper_counted(a, TALKED) == 1, a.stats
    for _ in range(2000):
        if a.window:
            break
        settle(a)
    assert a.window and _keeper_counted(a, TALKED) == 1, a.stats
    close_window(a)
    _keepers_mobs_go(a)

    two = sells()
    a.send("interact", mc.interact(two.id, 0))
    hold(a, 1)
    assert _keeper_counted(a, TALKED) == 2, a.stats


@test()
def sites_mobs_who_cures_a_zombie_villager(srv: Server):
    """ZombieVillager.finishConversion: whoever gave it the apple - its tag names them - has cured it, if they are here (CURED_ZOMBIE_VILLAGER);
    of one that nobody is known to have fed nobody has."""
    a, b = _keepers(srv, wet_start)
    CURED = "story/cure_zombie_villager"
    for who, told in (("", False), (f",{_named('ConversionPlayer', 'Carol')}", False), (f",{_named('ConversionPlayer', 'Bob')}", True)):
        _mob(a, "kZombieVillager", f"summon zombie_villager {VILLAGER_AT} {{NoAI:1b,ConversionTime:2{who}}}")
        step_game(a, 3)
        assert of_type(a, "kVillager"), who
        assert (_keeper_has(a, CURED), _keeper_has(b, CURED)) == (False, told), who
        _keepers_mobs_go(a)


@test()
def sites_mobs_a_cake_is_brought_to_a_note_block(srv: Server):
    """AllayAi.throwItem: whom an allay likes is told what it brought and onto which block (ALLAY_DROP_ITEM_ON_BLOCK): a cake on a note block is
    the birthday song, a cake at her own feet is not."""
    a = brain_start(srv)
    _keeper_quiet(a)
    x, y, z = SPAWN
    SONG = "husbandry/allay_deliver_cake_to_note_block"

    def bringer(at: float):
        return _mob(a, "kAllay", f'summon allay {at} {y + 1} {z} {{{ALLAY_STILL},{_allay_holds("cake")},'
                                 f'Inventory:[{{id:"minecraft:cake",count:1}}],Brain:{{memories:{{{_allay_likes("Alice")}}}}}}}')

    one = bringer(x + 2)
    assert _until(a, lambda: _brain(a, one).get("inventory") == "", 40) is not None, _brain(a, one)
    assert not _keeper_has(a, SONG)
    _keepers_mobs_go(a)

    note = (math.floor(x) + 8, math.floor(y), math.floor(z))
    setblock(a, note, "note_block")
    two = bringer(note[0] + 2)
    step_game(a, 2)
    assert _brain(a, two)["inventory"] == "[1 minecraft:cake]" and not _keeper_has(a, SONG), _brain(a, two)
    setblock(a, (note[0], note[1] - 1, note[2]), "redstone_block")          # (it plays)
    assert _until(a, lambda: _brain(a, two).get("inventory") == "", 60) is not None, _brain(a, two)
    assert _keeper_has(a, SONG)


@test(gamemode="survival")
def sites_mobs_who_fishes(srv: Server):
    """FishingHook.retrieve: what a hook is in is told of (FISHING_ROD_HOOKED) - a cod that lay there is a fish as well as one that bit, a stone is
    none -, and counts as no fish caught; of what comes out of the water every stack that is a fish counts (FISH_CAUGHT), and nothing
    else does."""
    a, b, _, _, (bx, by, bz), press, hook, _ = _angler(srv)
    _keeper_quiet(a)
    settle(a, b)
    CAUGHT, FISHY = "custom/minecraft:fish_caught", "husbandry/fishy_business"
    for item, told in (("stone", False), ("cod", True)):
        lies = _mob(a, "kItem", f'summon item {bx + 1} {by + 1.495} {bz} {{Item:{{id:"minecraft:{item}",count:1}},PickupDelay:32767s,NoGravity:1b}}')
        press()
        step_game(a, 1)
        assert hook().data.get(mc.HOOK_DATA["kHookedEntity"], (0, 0))[1] == lies.id + 1, (item, hook().data)
        step_game(a, 2)
        press()
        assert hook() is None and _keeper_has(b, FISHY) == told and _keeper_counted(b, CAUGHT) == 0, (item, b.stats)
        run_command(a, "kill @e[type=item]")

    x, y, z = int(bx), int(by), int(bz)
    said_one(a, f"fill {x + 1} {y - 4} {z - 4} {x + 9} {y - 1} {z + 4} water")
    FISH = {I[k] for k in ("kCod", "kSalmon", "kTropicalFish", "kPufferfish")}

    def rod(more: str) -> None:
        run_command(a, "clear Bob")
        said_one(a, f"give Bob fishing_rod[enchantments={{{more}}}]")
        settle(a, b)

    def caught() -> list:
        """What the next thing that bites is."""
        press(pitch=40.0)
        assert _until_by(a, lambda: hook().data.get(mc.HOOK_DATA["kBiting"], (0, False))[1], 320, 5), "nothing bites"
        before = set(of_type(a, "kItem"))
        press()
        got = [e.data[D_ITEM][1][0] for i, e in of_type(a, "kItem").items() if i not in before]
        run_command(a, "kill @e[type=item]")
        assert got, "nothing came out of the water"
        return got

    rod("lure:5")
    fish = 0
    for _ in range(12):             # (15 of 100 that bite are no fish: twelve such in a row are one run in 10^10)
        fish += sum(what in FISH for what in caught())
        assert _keeper_counted(b, CAUGHT) == fish, (fish, b.stats)
        if fish:
            break
    assert fish >= 1, "no fish bites"
    rod("lure:5,luck_of_the_sea:255")       # (junk and fish weigh nothing then: what_bites_is_drawn_out_of_the_water)
    got = caught()
    assert not FISH & set(got) and _keeper_counted(b, CAUGHT) == fish, (got, fish, b.stats)


@test()
def sites_mobs_who_brings_a_raid():
    """Raid.absorbRaidOmen: whoever's omen brings a raid, or adds to one of which no wave has come, is counted (RAID_TRIGGER); not who comes with
    an omen to one that is under way, though it is the stronger for it, nor for an omen that came of no village. (The trigger that is told of
    the same, RAID_OMEN, has the name voluntary_exile, and no advancement asks for it: the one of that name is a captain's death.)"""
    COUNTED = "custom/minecraft:raid_trigger"

    def there(v) -> tuple:
        a = monster_start(v.srv)
        _keeper_quiet(a)
        _raid_come(a)

        def omen(of_a_village: bool) -> None:
            """An omen that is over: of a bad one that she has where a village is, or of a command."""
            if of_a_village:
                run_command(a, "effect give @s bad_omen 1000 0", ticks=6)
                run_command(a, "effect clear @s raid_omen")
            run_command(a, "effect give @s raid_omen 1 0", ticks=26)
        return a, omen

    with _raid_village() as v:
        a, omen = there(v)
        omen(False)
        assert _keeper_counted(a, COUNTED) == 0, a.stats
        run_command(a, "effect give @s bad_omen 1000 0", ticks=6)
        assert _keeper_counted(a, COUNTED) == 0, "that is no raid yet"
        omen(True)
        assert _keeper_counted(a, COUNTED) == 1, a.stats
        omen(True)
        assert _keeper_counted(a, COUNTED) == 2 and not _keeper_has(a, "adventure/voluntary_exile"), a.stats
    with _raid_village([_raid()]) as v:
        a, omen = there(v)
        step_game(a, 1)
        omen(True)
        assert _keeper_counted(a, COUNTED) == 0, a.stats
        v.stop()
        (kept,) = v.kept()[1]
        assert kept["omen"] == 2, kept


@test()
def sites_mobs_who_slays_a_captain(srv: Server):
    """adventure/voluntary_exile: whoever kills a raider that has the ominous banner on its head - it has it still when that is asked -, not one
    without, nor somebody else who wears it."""
    a = monster_start(srv)
    _keeper_quiet(a)
    x, y, z = SPAWN
    for kind, worn, told in (("kPillager", "", False), ("kZombie", OMINOUS_BANNER, False), ("kPillager", OMINOUS_BANNER, True)):
        head = f",equipment:{{head:{worn}}}" if worn else ""
        one = _mob(a, kind, f"summon {_item_id(kind)} {x + 3} {y} {z} {{{NO_SPEED},OnGround:1b{head}}}")
        _raid_hit(a, one, 1000)
        assert _keeper_has(a, "adventure/voluntary_exile") == told, (kind, worn)
        _keepers_mobs_go(a)


@test()
def sites_mobs_who_wins_a_raid():
    """Raid.tick: when it is won each of its heroes who is there and no spectator has won a raid (RAID_WIN, the statistic and the trigger); who
    only watched has not."""
    COUNTED, HERO = "custom/minecraft:raid_win", "adventure/hero_of_the_village"
    heroes = [mc.offline_uuid(name) for name in ("Alice", "Bob", "Dora")]       # (Dora is not here)
    with _raid_village([_raid(groups=1, post=39, heroes=heroes)]) as v:
        a = monster_start(v.srv)
        _keeper_quiet(a)
        b, c = _joined_by(v.srv, a, "Bob", "Carol")
        b.ignore = c.ignore = {"player_info_update", "player_abilities", "game_event"}      # (of Bob's game mode)
        run_command(a, "gamemode spectator Bob")
        _raid_come(a)
        assert not _keeper_has(a, HERO)
        assert _until(a, lambda: mc.EFFECT["kHeroOfTheVillage"] in a.effects.get(a.entity_id, {}), 20) is not None, a.effects
        _sees(b, c)
        assert _keeper_counted(a, COUNTED) == 1 and _keeper_has(a, HERO), a.stats
        for other in (b, c):
            assert _keeper_counted(other, COUNTED) == 0 and not _keeper_has(other, HERO), other.stats
