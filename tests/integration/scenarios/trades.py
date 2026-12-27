# SPDX-License-Identifier: GPL-3.0-or-later
# What data packs say of trades (docs/conventions/trading.md, "Trades of packs"): read once, as the server starts, and drawn by whoever is asked
# for its offers. How a trade is read and drawn is the unit tests' (tests/unit/packs/trades_test.cpp); here is what a client sees of it.

TRADES_SET = "minecraft/trade_set"


def _trades_of(files: dict) -> dict:
    """Files of a pack: a trade "x:name", a set "farmer/level_1"."""
    return {f"x/villager_trade/{name[2:]}.json" if name.startswith("x:") else f"{TRADES_SET}/{name}.json": what for name, what in files.items()}


def _trades_sold(a: Client, more: str, kind: str = "villager") -> list | None:
    """What one sells that comes now, as its screen has it - (what it asks for, a second thing, what it gives, how often) -, or None: no screen
    opens. It is gone then."""
    make = _trader if kind == "wandering_trader" else lambda c, m: _villager(c, m, how="NoAI:1b")
    w = _trader_click(a, make(a, more))
    sold = w and sorted(((o["a"], o["b"], o["result"], o["max"]) for o in w["trades"]["offers"]), key=str)
    if w:
        close_window(a)
        settle(a)
    run_command(a, f"kill @e[type={kind}]")
    step_game(a, 22)
    return sold


@test()
def trades_are_what_a_pack_says():
    """A pack has trades of its own in the jar's sets: a villager of that profession and level sells them, with what they ask for and give to
    the component, a trade for its own kind of villager no other sells, and what an enchantment makes a book dearer by is on the price, twice
    for one that is named. Of a set that the pack's filter takes away nothing is sold: it shakes its head. A trade with a mistake is
    named and left out, a set that names it too, and what the jar has of that set is there. All else sells what it sold. The wandering
    trader's three sets likewise."""
    emerald = I["kEmerald"]
    files = _trades_of({
        "x:soil": {"wants": {"id": "dirt", "count": 200, "components": {"minecraft:repair_cost": 4}}, "additional_wants": {"id": "stick", "count": 2},
                   "gives": {"id": "bread", "count": 3, "components": {"minecraft:max_stack_size": 7}}, "max_uses": 2, "reputation_discount": 0.5, "xp": 9},
        "x:plains": {"wants": {"id": "emerald"}, "gives": "apple", "merchant_predicate": {
            "type": "entity_properties", "entity": "this", "predicate": {"minecraft:predicates": {"minecraft:villager/variant": "plains"}}}},
        "x:book": {"wants": {"id": "emerald", "count": 0}, "gives": "book", "double_trade_price_enchantments": "mending", "given_item_modifier": {
            "type": "enchant_with_levels", "levels": 30, "options": ["mending"], "include_additional_cost_component": True}},
        "x:wrong": {"wants": {"id": "emerald"}, "gives": "apple", "merchant_predicate": "x:of_a_file"},
        "farmer/level_1": {"trades": ["x:soil", "x:plains"], "amount": 5}, "librarian/level_1": {"trades": "x:book", "amount": 1},
        "butcher/level_1": {"trades": ["x:wrong"], "amount": 1},
        "wandering_trader/buying": {"trades": "x:book", "amount": 2, "allow_duplicates": True}, "wandering_trader/uncommon": {"trades": [], "amount": 1},
        "wandering_trader/common": {"trades": "x:soil", "amount": 1}})
    with _PacksWorld() as w:
        _ground_pack(w.path, "shop", files, [r"^trade_set/mason/level_1"])
        a = wet_start(w.start())
        soil = ((I["kDirt"], 64, {"kRepairCost": 4}), (I["kStick"], 2, {}), (I["kBread"], 3, {"kMaxStackSize": 7}), 2)
        apple = ((emerald, 1, {}), None, plain("kApple"), 4)
        book = ((emerald, 60, {}), None, (I["kEnchantedBook"], 1, {"kStoredEnchantments": {ENCHANTMENT["minecraft:mending"]: 1}}), 4)
        assert _trades_sold(a, _villager_data("farmer")) == sorted([soil, apple], key=str)
        assert _trades_sold(a, _villager_data("farmer", kind="snow")) == [soil]
        assert _trades_sold(a, _villager_data("librarian")) == [book]
        assert _trades_sold(a, _villager_data("mason")) is None, "the filter has taken it"
        assert len(_trades_sold(a, _villager_data("mason", 2) + ",Xp:10")) == 2, "...and that one only"
        raw = {I[name] for name in ("kChicken", "kPorkchop", "kRabbit", "kRabbitStew")}
        sold = _trades_sold(a, _villager_data("butcher"))
        assert len(sold) == 2 and all({asks[0], gives[0]} & raw for asks, _, gives, _ in sold), sold
        assert _trades_sold(a, "", "wandering_trader") == sorted([book, book, soil], key=str)

        # A purchase of a price that has components: dirt alone does not pay for it.
        v = _villager(a, _villager_data("farmer", kind="snow"), how="NoAI:1b")
        give(a, 36, I["kDirt"], 64)
        give(a, 37, I["kStick"], 4)
        run_command(a, "give @s dirt[repair_cost=4] 64")
        window = _trader_click(a, v)
        menu_click(a, inv(window, 36), 0, PICKUP)
        menu_click(a, 0, 0, PICKUP)
        menu_click(a, inv(window, 37), 0, PICKUP)
        menu_click(a, 1, 0, PICKUP)
        settle(a)
        assert window["slots"][2] is None, window["slots"][:3]
        a.send("select_trade", varint(0))
        settle(a)
        assert window["slots"][:3] == [(I["kDirt"], 64, {"kRepairCost": 4}), plain("kStick", 4), (I["kBread"], 3, {"kMaxStackSize": 7})], window["slots"][:3]
        menu_click(a, 2, 0, PICKUP)
        settle(a)
        assert a.cursor == (I["kBread"], 3, {"kMaxStackSize": 7}) and window["slots"][:2] == [None, plain("kStick", 2)], (a.cursor, window["slots"][:3])
        assert _entity_tag(a, VILLAGER_ONE, "Xp") == "9"
        log = w.stop()
    said = [line for line in log.splitlines() if "x/villager_trade/wrong.json" in line or f"{TRADES_SET}/butcher/level_1.json" in line]
    assert any("Registry does not exist: minecraft:predicate" in line for line in said) and any("is left out" in line for line in said), log
    assert "does not read yet" not in log, log


@test()
def trades_are_read_once_and_a_villager_keeps_its_own():
    """Which trades there are a `/reload` does not touch, as in vanilla (RegistryDataLoader.WORLD_REGISTRIES): a pack that says something else
    by then is heard as the server starts again. A villager that has its offers keeps them, whatever packs there are - and with
    none a new one sells what the jar has."""
    one = {"x:t": {"wants": {"id": "emerald"}, "gives": "apple"}, "farmer/level_1": {"trades": "x:t", "amount": 1}}
    other = {**one, "x:t": {"wants": {"id": "emerald"}, "gives": "bone"}}
    offer = lambda what: [((I["kEmerald"], 1, {}), None, plain(what), 4)]           # noqa: E731
    with _PacksWorld() as w:
        _ground_pack(w.path, "shop", _trades_of(one))
        a = wet_start(w.start())
        assert _trades_sold(a, _villager_data("farmer")) == offer("kApple")
        _ground_pack(w.path, "shop", _trades_of(other))
        _ground_read(a)
        assert _trades_sold(a, _villager_data("farmer")) == offer("kApple")
        _trader_click(a, _villager(a, _villager_data("farmer") + ',Tags:["kept"],PersistenceRequired:1b', how="NoAI:1b"))
        close_window(a)
        settle(a)
        w.stop()
        a = wet_start(w.start())
        path = "Offers.Recipes[0].sell.id"
        assert _entity_tag(a, "@e[tag=kept,limit=1]", path) == '"minecraft:apple"'
        run_command(a, "tp @e[tag=kept] 40 -60 40")
        x, y, z = SPAWN
        run_command(a, f"summon villager {x + 2} {y} {z} {{NoAI:1b,Tags:[\"new\"]{_villager_data('farmer')}}}")
        step_game(a, 2)
        (new,) = [e for e in of_type(a, "kVillager").values() if e.pos[0] < 30]
        assert [o["result"] for o in _trader_click(a, new)["trades"]["offers"]] == [plain("kBone")]
        close_window(a)
        settle(a)
        w.stop()
        shutil.rmtree(os.path.join(w.path, "datapacks", "shop"))
        a = wet_start(w.start())
        assert _entity_tag(a, "@e[tag=kept,limit=1]", path) == '"minecraft:apple"' and _entity_tag(a, "@e[tag=new,limit=1]", path) == '"minecraft:bone"'
        run_command(a, "kill @e[type=villager]")
        step_game(a, 22)
        jars = {I[name] for name in ("kWheat", "kPotato", "kCarrot", "kBeetroot", "kBread")}
        sold = _trades_sold(a, _villager_data("farmer"))
        assert len(sold) == 2 and all({asks[0], gives[0]} & jars for asks, _, gives, _ in sold), sold


@test(heavy=True)
def trades_of_a_pack_may_be_maps():
    """A map among a pack's trades is looked for by a worker, as the jar's are: the click that asks for it opens the screen when its place is
    known. A trade that asks for the same place twice has two places, for what a map leads to is a map's from then on (skip_existing_chunks);
    one that leads nowhere is not offered (its filter throws away what is no map), and no map is made for a place that is only looked for."""
    leads = lambda to, radius: [                                                                    # noqa: E731
        {"type": "exploration_map", "destination": to, "decoration": "red_x", "zoom": 1, "search_radius": radius},
        {"type": "filtered", "item_filter": {"predicates": {"minecraft:map_id": {}}}, "on_fail": {"type": "discard"}}]
    trade = lambda *of: {"wants": {"id": "emerald"}, "gives": "map", "given_item_modifier": leads(*of)}      # noqa: E731
    files = _trades_of({
        "x:village": trade("#village", 50), "x:village_too": trade("#village", 50), "x:nowhere": trade("mansion", 0),
        "cartographer/level_1": {"trades": ["x:village", "x:nowhere", "x:village_too"], "amount": 3}})
    with _PacksWorld() as w:
        _ground_pack(w.path, "shop", files)
        srv = w.start(level_type="minecraft:normal", level_seed=20261123)
        srv.console("tick freeze")
        a = srv.client()
        ja = join(a, "Alice")
        a.ignore = {"block_changed_ack", "block_update", "section_blocks_update", "light_update"}
        a.send("player_loaded")
        settle(a)
        make_op(srv, a, "Alice")
        x, y, z = (math.floor(v) for v in ja["teleport"]["pos"])
        y += 9
        run_command(a, f"fill {x - 3} {y - 1} {z - 3} {x + 4} {y - 1} {z + 3} stone")
        run_command(a, f"tp @s {x + 0.5} {y} {z + 0.5}")
        v = _villager(a, _villager_data("cartographer"), at=f"{x + 2.5} {y} {z + 0.5}", how="NoAI:1b")
        a.send("interact", mc.interact(v.id, 0))
        for _ in range(4000):
            settle(a)
            if a.window and "trades" in a.window:
                break
        offers = a.window["trades"]["offers"]
        ids = sorted(o["result"][2]["kMapId"] for o in offers)
        assert ids == [0, 1], offers
        close_window(a)
        settle(a)
        # (Where each leads: the mark of its MAP_DECORATIONS, which are no part of what a test client reads.)
        spots = {_entity_tag(a, VILLAGER_ONE, f'Offers.Recipes[{i}].sell.components."minecraft:map_decorations"."+".{axis}')
                 for i in range(2) for axis in "xz"}
        assert len(spots) > 2, spots
        assert not _trader_is(a, VILLAGER_ONE, "Offers.Recipes[2]") and not _trader_is(a, VILLAGER_ONE, "DueTrades")


# ---- what is read once beside trades: transformers, trial spawners, what a mob's equipment is enchanted by


def _trades_transform(provider, **more) -> dict:
    return {"block_state_provider": provider, **more}


@test()
def trades_an_axe_makes_what_a_pack_says():
    """What an axe makes of a block is a pack's to say (BlockTransformer): the first transform whose face it is and whose provider has a state for
    that block; who stands by hears its sound and sees its particles, it drops what its table says, and the axe wears by what it says - or
    not at all. What the jar's axe does is gone with its file; the hoe is the jar's still. A stick that names a transformer of the pack's own
    is one, and is used up by it, unless that says it is not. A tag that a rule asks for is the last reload's."""
    on = lambda predicate, then: {"type": "rule_based", "rules": [{"if_true": predicate, "then": then}]}       # noqa: E731
    is_block = lambda what: {"type": "matching_blocks", "blocks": what}                                        # noqa: E731
    lying = {"id": "oak_log", "properties": {"axis": "x"}}
    files = {
        "minecraft/block_transformer/axe.json": json.dumps([
            _trades_transform(on(is_block("dirt"), lying), sound="block.anvil.land", particle="wax_on", item_damage_per_use=3, loot="x:chips",
                              drop_strategy="clicked_face", disallowed_faces=["north"]),
            _trades_transform(on(is_block("dirt"), {"id": "clay"})),
            _trades_transform(on({"type": "matching_block_tag", "tag": "x:soft"}, {"id": "gold_block"}))]),
        "x/block_transformer/turns.json": json.dumps([
            _trades_transform(on(is_block("sand"), {"id": "glass"})),
            _trades_transform(on(is_block("glass"), {"id": "sand"}), consume_on_use=False)]),
        "x/tags/block/soft.json": {"values": ["sand"]},
        "x/loot_table/chips.json": {"pools": [{"rolls": 1, "entries": [{"type": "item", "name": "stick", "functions": [{"function": "set_count", "count": 2}]}]}]}}
    B, S = mc.BLOCK, mc.SOUND
    with _PacksWorld() as w:
        _ground_pack(w.path, "tools", files)
        a, put, hit, hold = block_start(srv := w.start())
        b = srv.client()
        join(b, "Bob")
        b.send("player_loaded")
        settle(b)
        collect(a)
        run_command(a, "tick freeze")
        run_command(a, 'give @s stick[block_transformer="x:turns"] 2')
        hold(1, "kIronAxe", 1)
        hold(2, "kIronHoe", 1)
        change_mode(a, "gamemode survival")
        hold(1)
        at = (8, -60, 10)

        def of(block: str, face: int = 1) -> int:
            put(at, block)
            return hit(at, face)[at]

        worn = lambda: _entity_tag(a, "@s", 'SelectedItem.components."minecraft:damage"')       # noqa: E731
        collect(b)
        sounds, events = len(b.sounds), len(b.level_events)
        assert of("dirt") == B["kOakLog"] - 1, "(it stands by itself, and here it lies)"
        collect(b)
        assert [s[0] for s in b.sounds[sounds:]] == [S["kBlockAnvilLand"]] and [e[:2] for e in b.level_events[events:]] == [(3003, at)], \
            (b.sounds[sounds:], b.level_events[events:])
        assert worn() == "3"
        step_game(a, 1)
        (chips,) = of_type(a, "kItem").values()
        assert chips.data[mc.ITEM_DATA["kItem"]][1] == plain("kStick", 2), chips.data
        # (Out of the face that was clicked: Block.popResourceFromFace.)
        assert chips.spawned[0][1] > at[1] + 0.9, chips.spawned
        run_command(a, "kill @e[type=item]")
        assert of("dirt", 2) == B["kClay"] and worn() == "3", "a face the first is not for"
        assert of("oak_log") == B["kOakLog"], "the jar's axe strips it"
        assert of("sand") == B["kGoldBlock"] and of("gravel") == B["kGravel"]
        hold(2)
        assert of("dirt") == B["kFarmland"] and worn() == "1"
        hold(0)
        assert of("sand") == B["kGlass"] and _entity_tag(a, "@s", "SelectedItem.count") == "1"
        assert hit(at)[at] == B["kSand"] and _entity_tag(a, "@s", "SelectedItem.count") == "1"
        # Another tag, and another transformer: the one is of this reload, the other of the next start.
        _ground_pack(w.path, "tools", {**files, "x/tags/block/soft.json": {"values": ["gravel"]}, "minecraft/block_transformer/axe.json": "[]"})
        _ground_read(a)
        hold(1)
        assert of("gravel") == B["kGoldBlock"] and of("sand") == B["kSand"] and of("dirt", 2) == B["kClay"]


@test()
def trades_a_trial_goes_by_a_packs_config():
    """A trial spawner that names a config of a pack's own makes what that says, as many, as fast, and is saved by the name; one of the jar's
    names stands for what the pack has under it. Without the pack its name is nobody's, and the spawner has nothing to make."""
    files = {"x/trial_spawner/one.json": {
        "total_mobs": 1, "simultaneous_mobs": 1, "ticks_between_spawn": 5,
        "spawn_potentials": [{"weight": 1, "data": {"entity": {"id": "pig", "NoAI": True, "Pos": [11.5, -60.0, 13.5], "CustomName": "of a pack"}}}],
        "loot_tables_to_eject": [{"weight": 1, "data": "x:prize"}]},
        "x/loot_table/prize.json": {"pools": [{"rolls": 1, "entries": [{"type": "item", "name": "clay_ball"}]}]}}
    files["minecraft/trial_spawner/trial_chamber/breeze/normal.json"] = files["x/trial_spawner/one.json"]
    at, other = (8, -60, 13), (5, -60, 13)
    with _PacksWorld() as w:
        _ground_pack(w.path, "trials", files)
        a, put, _, _ = trial_start(srv := w.start())
        put(at, 'trial_spawner{normal_config:"x:one",target_cooldown_length:200}')
        trial_until(a, at, TRIAL["active"], 22)
        step_game(a, 40)
        (pig,) = of_type(a, "kPig").values()
        assert tuple(pig.spawned[0]) == (11.5, -60.0, 13.5) and srv_entity(srv, "pig", "CustomName") == '"of a pack"', pig.spawned
        assert block_data(srv, at, "normal_config") == '"x:one"'
        step_game(a, 20)
        run_command(a, "kill @e[type=pig]")
        step_game(a, 1)
        run_command(a, "kill @e[type=item]")
        step_game(a, 65)
        prizes = [e.data[mc.ITEM_DATA["kItem"]][1] for e in of_type(a, "kItem").values()]
        assert prizes == [plain("kClayBall")], prizes
        put(at, 'trial_spawner{normal_config:"minecraft:trial_chamber/breeze/normal"}')
        trial_until(a, at, TRIAL["active"], 22)
        step_game(a, 40)
        assert len(of_type(a, "kPig")) == 1
        run_command(a, "kill @e[type=pig]")
        put(other, 'trial_spawner{normal_config:"x:one"}')
        w.stop()
        shutil.rmtree(os.path.join(w.path, "datapacks", "trials"))
        a, put, _, _ = trial_start(w.start())
        put(at, 'trial_spawner{normal_config:"x:one"}')
        step_game(a, 90)
        assert not of_type(a, "kPig")


@test()
def trades_what_enchants_a_mobs_things_is_a_packs_to_say():
    """What an enderman carries it drops as an axe with silk touch would have it, for the provider that enchants that axe says so
    (EnchantmentProvider): with a pack that says fortune, or with a filter that takes the provider away, grass is dirt."""
    provider = "enchantment_provider/enderman_loot_drop"

    def drops(world) -> str:
        a = wet_start(world.start())
        x, y, z = SPAWN
        run_command(a, f'summon enderman {x + 3} {y} {z} {{NoAI:1b,carriedBlockState:"minecraft:grass_block"}}')
        step_game(a, 1)
        run_command(a, "kill @e[type=enderman]")
        step_game(a, 2)
        found = [e.data[mc.ITEM_DATA["kItem"]][1][0] for e in of_type(a, "kItem").values()]
        world.stop()
        (block,) = [name for name in ("kGrassBlock", "kDirt") if I[name] in found]
        return block

    for files, taken, block in (
            ({}, None, "kGrassBlock"),
            ({f"minecraft/{provider}.json": {"type": "single", "enchantment": "fortune", "level": 1}}, None, "kDirt"),
            ({}, [f"^{provider}"], "kDirt")):
        with _PacksWorld() as w:
            _ground_pack(w.path, "mobs", files, taken)
            assert drops(w) == block, (files, taken)
