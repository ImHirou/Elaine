# SPDX-License-Identifier: GPL-3.0-or-later
# The recipe book, what is laid into a grid from it, the knowledge book, /recipe, limited crafting (docs/conventions/records.md,
# "The recipe book").
#
# What somebody holds teaches it recipes of its own (the advancements of recipes/...: planks, a stick), and a newcomer has the
# crafting table's at once: so a scenario looks at the recipes it is about, and never at how many packets or recipes there are.

SURVIVES = {"player_abilities", "game_event", "player_info_update"}     # what a client is told when its game mode changes


def _recipes_join(srv: Server, name: str) -> Client:
    c = srv.client()
    join(c, name)
    c.send("player_loaded")
    settle(c)
    return c


def _recipes_survive(srv: Server, c: Client, name: str) -> None:
    c.ignore = c.ignore | SURVIVES
    srv.console(f"gamemode survival {name}")
    srv.wait_log(f"Set {name}'s game mode to Survival Mode")
    settle(c)


def _recipes_of(c: Client, item: str, kind: str = "crafting_shaped", count: int = 1) -> int:
    """The one display in its book that makes so many of it, in a grid or in a furnace."""
    found = [n for n, e in c.book.items() if e["recipe"]["type"] == "minecraft:" + kind and e["recipe"]["result"].get("item") == plain(item, count)]
    assert len(found) == 1, (item, found)
    return found[0]


def _recipes_know(c: Client, item: str, kind: str = "crafting_shaped", count: int = 1) -> bool:
    return any(e["recipe"]["type"] == "minecraft:" + kind and e["recipe"]["result"].get("item") == plain(item, count) for e in c.book.values())


def _recipes_give(srv: Server, c: Client, name: str, recipe: str) -> None:
    """The console teaches it that; its book has more when this returns - or had it."""
    srv.console(f"recipe give {name} {recipe}")
    srv.typed()
    settle(c)


@test()
def recipes_are_learnt_as_they_are_crafted(srv: Server):
    """Who joins is told how its books were left - shut - and that it knows nothing (sendInitialRecipeBook). What it takes out of the
    grid it knows from then on (ResultSlot: awardUsedRecipes): told once, as something new, with a toast - but for a recipe that asks for
    none (show_notification)."""
    c = _recipes_join(srv, "Alice")
    assert c.book_packets[0] == {"replace": True, "added": {}, "removed": []}, c.book_packets
    assert c.book_settings == {kind: (False, False) for kind in mc.RECIPE_BOOKS}, c.book_settings
    for slot in (1, 3):
        give(c, slot, I["kOakPlanks"], 3)
    settle(c)
    assert c.slots[0] == plain("kStick", 4) and not _recipes_know(c, "kStick", count=4)
    menu_click(c, 0, 0, PICKUP)
    settle(c)
    assert c.cursor == plain("kStick", 4)
    n = _recipes_of(c, "kStick", count=4)
    planks = {"type": "minecraft:tag", "tag": "#minecraft:planks"}
    entry = c.book[n]
    assert entry["recipe"] == {"type": "minecraft:crafting_shaped", "width": 1, "height": 2, "ingredients": [planks] * 2,
                               "result": {"type": "minecraft:item_stack", "item": plain("kStick", 4)},
                               "crafting_station": {"type": "minecraft:item", "item": I["kCraftingTable"]}}, entry
    assert (entry["category"], entry["ingredients"], entry["notify"], entry["highlight"]) == (
        "minecraft:crafting_misc", ["#minecraft:planks"] * 2, True, True), entry
    assert c.toasts.count(("recipe", n)) == 1
    menu_click(c, 0, 0, PICKUP)
    settle(c)
    assert c.cursor == plain("kStick", 8) and sum(n in p["added"] for p in c.book_packets) == 1, c.book_packets

    # The crafting table's asks for no toast. (It may be known already: a newcomer's first tick teaches it.)
    menu_click(c, 9, 0, PICKUP)
    for slot in (1, 2, 3, 4):
        give(c, slot, I["kOakPlanks"], 1)
    menu_click(c, 0, 0, PICKUP)
    settle(c)
    assert c.cursor == plain("kCraftingTable")
    table = _recipes_of(c, "kCraftingTable")
    assert not c.book[table]["notify"] and c.book[table]["highlight"] and ("recipe", table) not in c.toasts, c.book[table]


@test()
def recipes_are_laid_into_the_grid(srv: Server):
    """ServerPlaceRecipe: a click in the book lays one of the recipe into the crafting table's grid, the next one more, one with shift
    as many as there are - out of the inventory, what lay there back into it first -, and shows the ghost of what there is not enough for.
    Of a recipe it does not know, and for another menu than the one that is open, nothing comes."""
    c = _recipes_join(srv, "Alice")
    for recipe in ("stick", "torch"):
        _recipes_give(srv, c, "Alice", recipe)
    give(c, 9, I["kOakPlanks"], 7)
    give(c, 10, I["kDirt"], 2)
    open_station(c, "kCraftingTable")
    _recipes_survive(srv, c, "Alice")
    w = c.window
    stick, torch = _recipes_of(c, "kStick", count=4), _recipes_of(c, "kTorch", count=4)

    def lies() -> dict:
        settle(c)
        return {slot: w["slots"][slot][:2] for slot in range(12) if w["slots"][slot] is not None}

    planks = lambda n: (I["kOakPlanks"], n)     # noqa: E731
    sticks, dirt = (I["kStick"], 4), (I["kDirt"], 2)
    assert lies() == {10: planks(7), 11: dirt}
    c.place_recipe(stick)                       # one wide: the middle column
    assert lies() == {0: sticks, 2: planks(1), 5: planks(1), 10: planks(5), 11: dirt}
    c.place_recipe(stick)
    assert lies() == {0: sticks, 2: planks(2), 5: planks(2), 10: planks(3), 11: dirt}
    c.place_recipe(stick, all=True)
    assert lies() == {0: sticks, 2: planks(3), 5: planks(3), 10: planks(1), 11: dirt}
    c.place_recipe(stick)                       # one is left, and two are wanted
    assert lies() == {0: sticks, 2: planks(3), 5: planks(3), 10: planks(1), 11: dirt}
    assert c.ghosts == []
    c.place_recipe(torch)
    assert lies() == {10: planks(7), 11: dirt}
    assert c.ghosts == [(w["id"], c.book[torch]["recipe"])], c.ghosts
    c.place_recipe(stick, container=w["id"] + 1)
    c.place_recipe(2_000_000)
    assert lies() == {10: planks(7), 11: dirt}
    srv.console("recipe take Alice stick")
    srv.typed()
    assert lies() and stick not in c.book
    c.place_recipe(stick)
    assert lies() == {10: planks(7), 11: dirt} and len(c.ghosts) == 1


def _recipes_place(display: int) -> tuple:
    """A click in the book, for the player's own menu, as one of several packets that go out together."""
    return "place_recipe", varint(0) + varint(display) + b"\x00"


@test()
def recipes_are_laid_as_fast_as_they_are_paid_for(srv: Server):
    """A click on the result right behind one in the book takes what that has laid. What a client may have laid at once is bounded
    (Menu::kPlacing): of three thousand clicks in one write it gets the ghosts of a thousand or so and then its menu, and a little later
    the next click does what it says again. A spectator's does nothing."""
    c = _recipes_join(srv, "Alice")
    for recipe in ("stick", "torch"):
        _recipes_give(srv, c, "Alice", recipe)
    stick, torch = _recipes_of(c, "kStick", count=4), _recipes_of(c, "kTorch", count=4)
    give(c, 9, I["kOakPlanks"], 64)
    settle(c)
    c.send_together(_recipes_place(stick), ("container_click", clicked(c, 0, 0, PICKUP)))
    settle(c)
    assert c.cursor == plain("kStick", 4) and c.slots[9] == plain("kOakPlanks", 62) and c.slots[:5] == [None] * 5, c.slots[:10]
    menu_click(c, 10, 0, PICKUP)
    give(c, 10, I["kStick"], 0)                 # (no stick is no torch, whatever else there is)
    settle(c)

    mark = len(c.menu_log)
    c.send_together(*[_recipes_place(torch)] * 3000)
    settle(c)
    assert 900 < len(c.ghosts) < 2000, len(c.ghosts)
    assert c.ghosts[0] == (0, c.book[torch]["recipe"])
    assert "container_set_content" in [m[0] for m in c.menu_log[mark:]], "it is shown its menu for what was not done"
    settle(c, ticks=20)
    c.send(*_recipes_place(stick))
    settle(c)
    assert c.slots[0] == plain("kStick", 4) and c.slots[1] == c.slots[3] == plain("kOakPlanks"), c.slots[:5]

    c.ignore = c.ignore | SURVIVES
    srv.console("gamemode spectator Alice")
    srv.wait_log("Set Alice's game mode to Spectator Mode")
    settle(c)
    ghosts = len(c.ghosts)
    c.send_together(_recipes_place(stick), _recipes_place(torch))
    settle(c)
    assert len(c.ghosts) == ghosts and c.slots[1] == c.slots[3] == plain("kOakPlanks"), c.slots[:5]


@test()
def recipes_put_nothing_away_for_the_dead(srv: Server):
    """What somebody carries falls where it dies, and what lies in its grid twenty ticks later. A click in the book puts that into its
    inventory meanwhile: who comes back is a new player, and has nothing (ServerPlayer.restoreFrom)."""
    c = _recipes_join(srv, "Alice")
    _recipes_give(srv, c, "Alice", "torch")
    torch = _recipes_of(c, "kTorch", count=4)
    for slot in (1, 2, 3, 4):
        give(c, slot, I["kDiamond"], 2)
    settle(c)
    srv.console("kill Alice")
    pass_ticks((c,), lambda _: c.death_message is not None)
    c.send(*_recipes_place(torch))
    pass_ticks((c,), lambda _: c.ghosts)
    settle(c, ticks=25)                         # (she is gone by now: ServerPlayer.tickDeath)
    come_back(c)
    c.send("player_loaded")
    settle(c)
    assert server_menu(c) == [None] * 46, c.slots


@test()
def recipes_of_a_furnace_are_learnt_and_laid(srv: Server):
    """What a furnace has made teaches who takes it out the recipes it used (awardUsedRecipesAndPopExperience); one of them is laid into
    it as into a grid, what was in it - and what it had cooked - given back."""
    c = _recipes_join(srv, "Alice")
    make_op(srv, c, "Alice")
    pos = (8, -60, 10)
    setblock(c, pos, 'furnace{RecipesUsed:{"minecraft:stone":2},Items:[{Slot:0b,id:"minecraft:cobblestone",count:3},{Slot:2b,id:"minecraft:stone",count:2}]}')
    give(c, 9, I["kIronOre"], 4)
    settle(c)
    hold(c, 8)
    click(c, pos, 1, seq=1)
    collect(c)
    w = c.window
    assert w["type"] == "kFurnace" and w["slots"][2] == plain("kStone", 2), w
    assert not _recipes_know(c, "kStone", "furnace")
    menu_click(c, 2, 1, PICKUP)                 # half of it
    settle(c)
    assert c.cursor == plain("kStone") and c.book[_recipes_of(c, "kStone", "furnace")]["category"] == "minecraft:furnace_blocks"
    menu_click(c, 38, 0, PICKUP)
    _recipes_give(srv, c, "Alice", "iron_ingot_from_smelting_iron_ore")
    ore = next(n for n, e in c.book.items() if e["ingredients"] == [[I["kIronOre"]]] and e["category"] == "minecraft:furnace_misc")
    c.place_recipe(ore)
    settle(c)
    assert w["slots"][0] == plain("kIronOre") and w["slots"][2] is None and w["slots"][3] == plain("kIronOre", 3), w["slots"][:4]
    back = [stack[:2] for stack in w["slots"][4:] if stack is not None]
    assert sorted(back) == sorted([(I["kCobblestone"], 3), (I["kStone"], 2)]), back
    c.place_recipe(_recipes_of(c, "kStone", "furnace"), all=True)
    settle(c)
    assert w["slots"][0] == plain("kCobblestone", 3) and c.ghosts == [], w["slots"][:4]


@test()
def recipes_are_known_when_who_knows_them_is_back():
    """Which recipes somebody knows, which of them it has looked at and how it left its books is in its file: when it is back, on another
    run of the server, it is sent all of it - and no toast."""
    world = tempfile.mkdtemp(prefix="world-recipes-")
    srv = None
    try:
        srv = Server(EXE, world=world)
        c = _recipes_join(srv, "Alice")
        for recipe in ("stick", "torch"):
            _recipes_give(srv, c, "Alice", recipe)
        stick, torch = _recipes_of(c, "kStick", count=4), _recipes_of(c, "kTorch", count=4)
        c.saw_recipe(stick)
        c.saw_recipe(2_000_000)
        c.set_book("crafting", True, False)
        c.set_book("smoker", True, True)
        c.set_book("smoker", False, True)
        settle(c)
        c.close()
        srv.wait_log("Alice left the game")
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)

        srv = Server(EXE, world=world)
        c = _recipes_join(srv, "Alice")
        first = c.book_packets[0]
        assert first["replace"] and {stick, torch} <= set(first["added"]), sorted(first["added"])
        assert not any(e["notify"] for e in first["added"].values())
        assert not first["added"][stick]["highlight"] and first["added"][torch]["highlight"], first["added"]
        assert c.book_settings == {"crafting": (True, False), "furnace": (False, False), "blast_furnace": (False, False), "smoker": (False, True)}, c.book_settings
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def recipes_are_given_and_taken_by_command(srv: Server):
    """RecipeCommand: one recipe or all of them, to players in whichever dimension; what is said counts the displays that came into the
    books, or went. A special recipe is none, as one that there is not; the server suggests those there are."""
    a, b = _recipes_join(srv, "Alice"), _recipes_join(srv, "Bob")
    a.ignore = b.ignore = {"player_info_update"}
    make_op(srv, a, "Alice")
    cross_over(a, "execute in minecraft:the_nether run tp Alice 8.5 70 8.5")
    says = lambda line: reaches(a, line, (b,))  # noqa: E731
    says("recipe take @a *")                    # (whatever they have come to know by now)
    pass_ticks((a, b), lambda _: not a.book and not b.book)
    assert says("recipe take @a *") == [failure(tr("commands.recipe.take.failed"))]
    assert says("recipe give @a stick") == [tr("commands.recipe.give.success.multiple", 2, 2)]
    pass_ticks((a, b), lambda _: _recipes_know(a, "kStick", count=4) and _recipes_know(b, "kStick", count=4))
    assert says("recipe give Bob minecraft:stick") == [failure(tr("commands.recipe.give.failed"))]
    assert says("recipe take Bob stick") == [tr("commands.recipe.take.success.single", 1, player_name("Bob"))]
    assert says("recipe give @a stick") == [tr("commands.recipe.give.success.single", 1, player_name("Bob"))]
    # A recipe that is shown in eight ways counts for eight.
    assert says("recipe give Alice map_cloning") == [tr("commands.recipe.give.success.single", 8, player_name("Alice"))]
    # One there is not is none as the line is read; one that nobody can learn is found to be none when it runs, and no place is shown.
    assert not_there(a, "recipe give Alice no_such_thing", "no_such_thing", "minecraft:recipe")
    assert says("recipe give Alice repair_item") == [failure(tr("argument.resource.not_found", "minecraft:repair_item", "minecraft:recipe"))]
    says("recipe take @a *")
    (all_of_them,) = says("recipe give @a *")
    pass_ticks((a, b), lambda _: len(a.book) == len(b.book) > 1700)
    assert all_of_them == tr("commands.recipe.give.success.multiple", 2 * len(a.book), 2), (all_of_them, len(a.book))
    assert suggestions(a, "/recipe give Alice minecraft:firework_rocket")[2] == ["minecraft:firework_rocket_simple"]
    assert suggestions(a, "/recipe take Alice map_")[2] == ["minecraft:map_cloning"]


@test()
def recipes_that_are_not_known_make_nothing_where_crafting_is_limited(srv: Server):
    """The game rule limited_crafting (RecipeCraftingHolder.setRecipeUsed): its clients are told of it, when it changes and when they
    join; a grid makes what its player knows, and what is special."""
    a, b = _recipes_join(srv, "Alice"), _recipes_join(srv, "Bob")

    def told(value: str, *clients: Client) -> None:
        srv.console(f"gamerule limited_crafting {value}")
        got = pass_ticks(clients, lambda got: sum(name == "game_event" for _, name, _ in got) >= len(clients))
        events = [(r.u8(), r.f32()) for _, name, r in got if name == "game_event"]
        assert events == [(12, 1.0 if value == "true" else 0.0)] * len(clients), events

    told("true", a, b)
    for slot in (1, 3):
        give(a, slot, I["kOakPlanks"], 1)
    settle(a)
    assert a.slots[0] is None                   # (a creative client is told nothing of what it lays down: it is asked what lies there)
    assert server_menu(a)[:5] == [None, plain("kOakPlanks"), None, plain("kOakPlanks"), None], a.slots[:5]
    _recipes_give(srv, a, "Alice", "stick")
    give(a, 3, I["kOakPlanks"], 2)
    settle(a)
    assert a.slots[0] == plain("kStick", 4), a.slots[:5]
    give(a, 3, I["kStick"], 0)
    for slot in (1, 2):                         # (repair_item: nobody can know it)
        give_stack(a, slot, "kIronPickaxe", {"kDamage": varint(100)})
    settle(a)
    assert a.slots[0] is not None and a.slots[0][0] == I["kIronPickaxe"], a.slots[:5]
    c = srv.client()
    assert join(c, "Carol")["login"]["limited_crafting"] is True
    for cl in (a, b):
        cl.ignore = {"player_info_update"}
    told("false", a, b, c)
    for slot in (1, 3):
        give(b, slot, I["kOakPlanks"], 1)
    settle(b)
    assert b.slots[0] == plain("kStick", 4)


@test()
def recipes_are_in_a_knowledge_book(srv: Server):
    """KnowledgeBookItem.use: the book is used up - but not of who has infinite materials - and its recipes are known, all of them in one
    packet; of one that names a recipe there is not, and of one that names none, nothing is learnt, and it is used up as well."""
    c = _recipes_join(srv, "Alice")
    c.ignore = {"block_changed_ack"}            # (what answers a use_item)
    names = lambda *ids: {"kRecipes": mc.nbt(["minecraft:" + i for i in ids])}      # noqa: E731
    for slot, ids in ((36, ("torch", "ladder")), (37, ("bucket", "no_such_thing")), (38, ())):
        give_stack(c, slot, "kKnowledgeBook", names(*ids))
    give_stack(c, 39, "kKnowledgeBook", names("cake"))
    hold(c, 3)
    use(c, 1, 0.0, 0.0)
    settle(c)
    assert _recipes_know(c, "kCake"), c.book_packets
    kept = server_menu(c)[39]                   # (she is told nothing of a stack that is as she laid it down)
    assert kept is not None and kept[:2] == (I["kKnowledgeBook"], 1), kept
    _recipes_survive(srv, c, "Alice")
    assert not _recipes_know(c, "kTorch", count=4)
    hold(c, 0)
    use(c, 2, 0.0, 0.0)
    settle(c)
    torch, ladder = _recipes_of(c, "kTorch", count=4), _recipes_of(c, "kLadder", count=3)
    assert any({torch, ladder} <= set(p["added"]) for p in c.book_packets), c.book_packets[-2:]
    for slot in (1, 2):
        hold(c, slot)
        use(c, 2 + slot, 0.0, 0.0)
    settle(c)
    assert c.slots[36] is c.slots[37] is c.slots[38] is None, c.slots[36:40]
    assert not _recipes_know(c, "kBucket")
