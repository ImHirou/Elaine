# SPDX-License-Identifier: GPL-3.0-or-later
# The recipes of a world's data packs (docs/conventions/data-packs.md, "Recipes"): what a grid, a furnace and a stonecutter make of them, what a
# client is told when they come and go, and what a player's book has of them on disk. What each serializer makes is tests/unit/packs/recipes_test.cpp's,
# what a vanilla server makes of the same pack tools/vanilla/record_steps/pack_recipes.py's.

PR_TOLD = ("update_recipes", "recipe_book_settings", "recipe_book_add", "recipe_book_remove", "update_tags", "update_advancements")


def _pr_shapeless(result, *ingredients, **more) -> dict:
    return {"type": "crafting_shapeless", "ingredients": list(ingredients), "result": result, **more}


def _pr_cooked(kind: str, ingredient, result, ticks: int, **more) -> dict:
    return {"type": kind, "ingredient": ingredient, "result": result, "cookingtime": ticks, **more}


def _pr_pack(world: str, name: str, recipes: dict) -> None:
    """A pack of these recipes and nothing else, by their names."""
    root = os.path.join(world, "datapacks", name)
    shutil.rmtree(root, ignore_errors=True)
    _packs_write(world, name, {f"{of.split(':')[0]}/recipe/{of.split(':')[1]}.json": json.dumps(what) for of, what in recipes.items()})


def _pr_read(c: Client, *others: Client, line: str = "reload") -> None:
    """A line about packs, and they are read; and who is here has been told what there is to tell (two players a loop)."""
    _packs_ask(c, line, "datapack list available", answers=2)
    settle(c, *others, ticks=4 + len(others))


def _pr_makes(c: Client, item: str, count: int = 1, components: dict | None = None) -> list:
    """The displays in its book that make this."""
    want = (I[item], count, components or {})
    return [n for n, e in c.book.items() if e["recipe"]["result"].get("item") == want]


def _pr_give(c: Client, name: str, recipe: str) -> dict:
    return said_one(c, f"recipe give {name} {recipe}")


@test()
def packs_recipes_come_and_go_with_a_reload(srv: Server):
    """A pack's recipes are there when it has been read, one of the jar's may be another, and every client is told: what its screens ask
    (update_recipes), and its book in the place of the one it has - a recipe it knew by its new look, no toast. With the pack off all is as it was."""
    a = _packs_op(srv)
    b = srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    settle(a, b)
    _pr_give(a, "Bob", "stick")
    settle(a, b)
    (before,) = _pr_makes(b, "kStick", 4)
    b.saw_recipe(before)
    furnace, cuts = b.recipe_sets["minecraft:furnace_input"], len(b.stonecutter_list)
    assert I["kDirt"] not in furnace
    toasts = len(b.toasts)
    _pr_pack(srv.world, "p", {
        "x:aaa": _pr_shapeless({"id": "diamond", "count": 2, "components": {"minecraft:repair_cost": 7}}, "dirt", group="boat"),
        "minecraft:stick": _pr_shapeless({"id": "stick", "count": 9}, "bone"),
        "x:melt": _pr_cooked("smelting", "dirt", "brick", 20),
        "x:cut": {"type": "stonecutting", "ingredient": "dirt", "result": {"id": "clay_ball", "count": 3}}})
    a.order, b.order = [], []
    _pr_read(a, b)
    for c in (a, b):
        told = [name for name in c.order if name in PR_TOLD]
        assert told == ["update_recipes", "recipe_book_settings", "recipe_book_add"], told
        assert c.recipe_sets["minecraft:furnace_input"] == furnace | {I["kDirt"]}
        assert len(c.stonecutter_list) == cuts + 1 and ([I["kDirt"]], (I["kClayBall"], 3, {})) in c.stonecutter_list
    # Bob knows the stick still, which is made of a bone now; it is no news, for it has looked at it, and nothing slides in.
    assert b.book_packets[-1]["replace"] and not _pr_makes(b, "kStick", 4)
    (stick,) = _pr_makes(b, "kStick", 9)
    assert b.book[stick]["ingredients"] == [[I["kBone"]]] and not b.book[stick]["highlight"] and len(b.toasts) == toasts, b.book[stick]

    # What the grid makes, and who takes it knows it by its number among all there are.
    give(a, 1, I["kDirt"], 3)
    settle(a)
    gem = (I["kDiamond"], 2, {"kRepairCost": 7})
    assert a.slots[0] == gem and not _pr_makes(a, "kDiamond", 2, gem[2]), a.slots[0]
    menu_click(a, 0, 0, PICKUP)
    settle(a)
    (mine,) = _pr_makes(a, "kDiamond", 2, gem[2])
    assert a.cursor == gem and a.toasts[-1] == ("recipe", mine) and a.book[mine]["group"] == 0, (a.cursor, a.book[mine])
    menu_click(a, 9, 0, PICKUP)
    give(a, 1, I["kDirt"], 0)
    give(a, 2, I["kOakPlanks"])
    give(a, 4, I["kOakPlanks"])
    settle(a)
    assert a.slots[0] is None, "planks make a stick still"

    # Off: what it brought is gone from the book, and is no recipe any more.
    _pr_read(a, b, line='datapack disable "file/p"')
    assert b.recipe_sets["minecraft:furnace_input"] == furnace and len(b.stonecutter_list) == cuts
    assert _pr_makes(b, "kStick", 4) == [before] and not b.book[before]["highlight"]
    assert not _pr_makes(a, "kDiamond", 2, gem[2])
    assert not_there(a, "recipe give Alice x:aaa", "x:aaa", "minecraft:recipe")
    give(a, 2, I["kOakPlanks"], 2)
    settle(a)
    assert a.slots[0] == plain("kStick", 4)
    # On again: who had learnt it knows it (ServerRecipeBook has names, which a reload leaves alone).
    toasts = len(a.toasts)
    _pr_read(a, b, line='datapack enable "file/p"')
    assert len(_pr_makes(a, "kDiamond", 2, gem[2])) == 1 and len(a.toasts) == toasts


def _pr_cut(ingredient, result) -> dict:
    return {"type": "stonecutting", "ingredient": ingredient, "result": result}


@test()
def packs_recipes_an_open_stonecutter_keeps_its_list(srv: Server):
    """StonecutterMenu.recipesForInput is set as another item comes to lie in it, on both sides: a reload while it is open changes neither what
    is cut nor what a button means, until the input is another."""
    a = _packs_op(srv)
    _pr_pack(srv.world, "p", {"x:b": _pr_cut("dirt", "brick"), "x:c": _pr_cut("dirt", {"id": "clay_ball", "count": 2})})
    _pr_read(a)
    give(a, 37, I["kDirt"], 7)
    settle(a)
    open_station(a, "kStonecutter")
    w = a.window
    menu_click(a, inv(w, 37), 0, PICKUP)
    menu_click(a, 0, 0, PICKUP)
    menu_button(a, 1)
    settle(a)
    assert w["slots"][:2] == [plain("kDirt", 7), plain("kClayBall", 2)], w["slots"][:2]
    _pr_pack(srv.world, "p", {"x:a": _pr_cut("dirt", "diamond"), "x:b": _pr_cut("dirt", "brick"), "x:c": _pr_cut("dirt", {"id": "clay_ball", "count": 2})})
    _pr_read(a)
    assert [made for of, made in a.stonecutter_list if of == [I["kDirt"]]] == [plain("kDiamond"), plain("kBrick"), plain("kClayBall", 2)]
    assert a.window is w and w["slots"][:2] == [plain("kDirt", 7), plain("kClayBall", 2)], w["slots"][:2]
    for left in (6, 5):
        menu_click(a, 1, 0, PICKUP)
        settle(a)
        assert w["slots"][:2] == [plain("kDirt", left), plain("kClayBall", 2)], w["slots"][:2]
    assert a.cursor == plain("kClayBall", 4)
    menu_click(a, inv(w, 20), 0, PICKUP)
    menu_button(a, 0)
    settle(a)
    assert w["slots"][1] == plain("kBrick"), w["slots"][:2]
    menu_button(a, 2)          # there is none such on its screen
    settle(a)
    assert w["slots"][1] == plain("kBrick") and w["data"][0] == 0, (w["slots"][:2], w["data"])
    # Taken out and laid in again it is listed anew.
    menu_click(a, 0, 0, PICKUP)
    menu_click(a, 0, 0, PICKUP)
    menu_button(a, 0)
    settle(a)
    assert w["slots"][:2] == [plain("kDirt", 5), plain("kDiamond")], w["slots"][:2]


@test()
def packs_recipes_that_are_learnt_as_they_are_loaded(srv: Server):
    """A pack that teaches everybody its recipes as it is loaded (`minecraft:load`) tells nobody out of turn: whoever waits to be told of them hears
    what vanilla's hear, in that order - the recipes, the book as it was, and then what is new, with its toast."""
    a = _packs_op(srv)
    everybody = [a]
    for name in ("Bob", "Carol", "Dave", "Erin", "Frank"):
        c = srv.client()
        join(c, name)
        for there in everybody:
            there.expect("player_info_update")
        everybody.append(c)
    settle(*everybody)
    _pr_give(a, "@a", "stick")
    settle(*everybody)
    _pr_pack(srv.world, "p", {"x:one": _pr_shapeless("diamond", "dirt"), "x:two": _pr_shapeless("emerald", "dirt", "dirt"),
                              "x:three": _pr_shapeless("coal", "dirt", "dirt", "dirt")})
    _packs_write(srv.world, "p", {"x/function/load.mcfunction": ["recipe give @a x:two", "recipe give @a x:one", "recipe give @a x:three",
                                                                 "recipe take @a x:three", "recipe take @a stick"],
                                  "minecraft/tags/function/load.json": ["x:load"]})
    for c in everybody:
        c.order, c.book_packets, c.toasts = [], [], []
    _pr_read(*everybody)
    for c in everybody:
        told = [name for name in c.order if name in PR_TOLD]
        assert told[:3] == ["update_recipes", "recipe_book_settings", "recipe_book_add"], told
        (two,), (one,) = _pr_makes(c, "kEmerald"), _pr_makes(c, "kDiamond")
        assert c.book_packets[0]["replace"] and not {one, two} & set(c.book_packets[0]["added"]), c.book_packets[0]
        assert not any(of["replace"] for of in c.book_packets[1:]), c.book_packets
        assert not _pr_makes(c, "kCoal") and not _pr_makes(c, "kStick", 4), c.book
        assert [n for kind, n in c.toasts if kind == "recipe" and n in (one, two)] == [two, one], c.toasts
        assert c.book[one]["highlight"] and c.book[two]["highlight"]
        # (The function runs ahead of the first telling, so all of them wait: what the five lines come to is one packet behind the book.)
        assert len(c.book_packets) == 2, c.book_packets


@test()
def packs_recipes_nobody_is_told_of_what_is_the_same(srv: Server):
    """A reload after which every recipe is what it was - whatever else the packs hold - tells no client of recipes."""
    a = _packs_op(srv)
    _pr_pack(srv.world, "p", {"x:a": _pr_shapeless("diamond", "dirt")})
    a.order = []
    _pr_read(a)
    assert "update_recipes" in a.order
    a.order = []
    _packs_write(srv.world, "p", {"x/function/f.mcfunction": ["say one"]})
    _pr_read(a)
    assert said_one(a, "schedule function x:f 1000s")["translate"] == "commands.schedule.created.function"
    assert not [name for name in a.order if name in PR_TOLD], a.order


@test()
def packs_recipes_are_known_by_name_on_disk():
    """A player's file has recipes by their names: what somebody knows is the same whatever packs come and go between - but for a recipe
    that is gone when its player comes back, which it has forgotten when the pack is back."""
    with _PacksWorld() as w:
        _pr_pack(w.path, "p", {"x:mine": _pr_shapeless("diamond", "dirt")})
        a = _packs_op(w.start())
        for recipe in ("x:mine", "stick", "torch"):
            _pr_give(a, "Alice", recipe)
        settle(a)

        def knows() -> tuple:
            assert a.book_packets[0]["replace"]
            return tuple(len(_pr_makes(a, item, count)) for item, count in (("kDiamond", 1), ("kStick", 4), ("kTorch", 4)))

        assert knows() == (1, 1, 1)
        w.stop()
        # Another pack ahead of it in the order of the names: every number is another.
        _pr_pack(w.path, "q", {f"x:a{i}": _pr_shapeless("emerald", "dirt", "dirt") for i in range(70)})
        a = _packs_op(w.start())
        assert knows() == (1, 1, 1) and not _pr_makes(a, "kEmerald")
        w.stop()
        shutil.rmtree(os.path.join(w.path, "datapacks", "p"))
        a = _packs_op(w.start())
        assert knows() == (0, 1, 1)
        assert "1 recipes that a player knew are no longer any" in w.srv.read_log()
        w.stop()
        _pr_pack(w.path, "p", {"x:mine": _pr_shapeless("diamond", "dirt")})
        a = _packs_op(w.start())
        assert knows() == (0, 1, 1)


@test()
def packs_recipes_that_an_advancement_gives_are_the_jars(srv: Server):
    """The jar's advancements know a recipe by its place among the jar's own: with a pack's recipes among them what they teach, and what they
    listen for, is the same recipe as ever."""
    _pr_pack(srv.world, "p", {f"x:a{i}": _pr_shapeless("emerald", "dirt", "dirt") for i in range(9)})
    a = _packs_op(srv)
    _pr_read(a)
    run_command(a, "advancement revoke @s everything")
    run_command(a, "recipe take @s *")
    settle(a)

    def torch() -> bool:
        said = said_one(a, "execute if entity @s[advancements={minecraft:recipes/decorations/torch=true}]")
        return said.get("translate", "").startswith("commands.execute.conditional.pass")

    # (The crafting table's comes by itself, with the next tick.)
    had = set(a.book)
    assert not _pr_makes(a, "kStick", 4) and not _pr_makes(a, "kTorch", 4) and not torch()
    run_command(a, "advancement grant @s only minecraft:recipes/misc/stick")
    settle(a)
    assert [e["recipe"]["result"]["item"] for n, e in a.book.items() if n not in had] == [plain("kStick", 4)], a.book
    # recipe_unlocked: who knows the recipe has the advancement that would have taught it.
    _pr_give(a, "Alice", "torch")
    settle(a)
    assert torch()


def _pr_lies(srv: Server, pos: tuple) -> dict:
    """What lies in the block at `pos`: {slot: (item, how many)}."""
    of = {}
    for one in re.findall(r"\{([^{}]*)\}", block_data(srv, pos, "Items")):
        slot, item, count = (re.search(what, one)[1] for what in (r"Slot: (\d+)b", r'id: "minecraft:(\w+)"', r"count: (\d+)"))
        of[int(slot)] = (item, int(count))
    return of


@test()
def packs_recipes_that_go_leave_a_furnace_burning(srv: Server):
    """A furnace asks for its recipe with every tick: one that goes while it cooks leaves the fire burning and what lies in it as it is - and
    what it made by that recipe is worth nothing to who breaks it. A crafter whose recipe goes clicks, and keeps what lies in it."""
    a = wet_start(srv)
    fire, crafter, signal = (12, -60, 10), (8, -60, 12), (8, -59, 12)
    _pr_pack(srv.world, "p", {"x:melt": _pr_cooked("smelting", "dirt", {"id": "brick", "count": 2}, 10, experience=5.0),
                              "x:mix": _pr_shapeless({"id": "diamond", "count": 2}, "dirt", "bone")})
    _pr_read(a)
    setblock(a, fire, "furnace{Items:[{Slot:0b,id:dirt,count:9},{Slot:1b,id:coal,count:1}]}")
    setblock(a, crafter, "crafter[orientation=east_up]{Items:[{Slot:0b,id:dirt,count:3},{Slot:1b,id:bone,count:3}]}")
    setblock(a, signal, "redstone_block")
    # (A furnace that a tag made has no time that it takes: the first is done at once, and each behind it takes ten ticks.)
    step_game(a, 25)
    assert _pr_lies(srv, fire) == {0: ("dirt", 6), 2: ("brick", 6)}, _pr_lies(srv, fire)
    assert block_data(srv, fire, "RecipesUsed") == '{"x:melt": 3}'
    assert _pr_lies(srv, crafter) == {0: ("dirt", 2), 1: ("bone", 2)}, _pr_lies(srv, crafter)
    gems = items_of(a, "kDiamond")
    assert len(gems) == 1 and gems[0].data[D_ITEM][1] == plain("kDiamond", 2), gems

    lit = int(block_data(srv, fire, "lit_time_remaining"))
    _pr_read(a, line='datapack disable "file/p"')
    setblock(a, signal, "air")
    step_game(a, 1)
    setblock(a, signal, "redstone_block")
    step_game(a, 29)
    assert _pr_lies(srv, fire) == {0: ("dirt", 6), 2: ("brick", 6)}, _pr_lies(srv, fire)
    assert int(block_data(srv, fire, "lit_time_remaining")) == lit - 30
    assert _pr_lies(srv, crafter) == {0: ("dirt", 2), 1: ("bone", 2)}, "it crafted by a recipe that there is not"
    setblock(a, fire, "air destroy")    # (without the word nothing of what it holds or owes comes out of it)
    step_game(a, 2)
    assert not of_type(a, "kExperienceOrb"), "it is worth something by a recipe that there is not"
    # With the pack back both go on. What the furnace has made by then pays: ten points and more.
    _pr_read(a, line='datapack enable "file/p"')
    setblock(a, signal, "air")
    step_game(a, 1)
    setblock(a, signal, "redstone_block")
    step_game(a, 5)
    assert _pr_lies(srv, crafter) == {0: ("dirt", 1), 1: ("bone", 1)}, _pr_lies(srv, crafter)
    setblock(a, fire, 'furnace{RecipesUsed:{"x:melt":2}}')
    setblock(a, fire, "air destroy")
    step_game(a, 2)
    assert of_type(a, "kExperienceOrb"), "ten points were owed"


@test()
def packs_recipes_that_go_end_a_brew(srv: Server):
    """A brewing stand asks with every tick whether it can go on (isBrewable): a recipe that goes while it brews ends it, and what stands in it is
    what it was; with the recipe back it begins anew."""
    a = wet_start(srv)
    stand = (12, -60, 10)
    _pr_pack(srv.world, "p", {"x:brew": {"type": "brewing", "input": {"item": "honey_bottle"}, "reagent": {"item": "sand"}, "output": "brick"}})
    _pr_read(a)
    setblock(a, stand, "brewing_stand{Fuel:5,Items:[{Slot:0b,id:honey_bottle,count:1},{Slot:2b,id:honey_bottle,count:1},{Slot:3b,id:sand,count:2}]}")
    step_game(a, 11)
    assert (block_data(srv, stand, "BrewTime"), block_data(srv, stand, "Fuel")) == ("390", "4")
    _pr_read(a, line='datapack disable "file/p"')
    step_game(a, 1)
    assert (block_data(srv, stand, "BrewTime"), block_data(srv, stand, "Fuel")) == ("0", "4")
    step_game(a, 3)
    assert (block_data(srv, stand, "BrewTime"), block_data(srv, stand, "Fuel")) == ("0", "4")
    assert _pr_lies(srv, stand) == {0: ("honey_bottle", 1), 2: ("honey_bottle", 1), 3: ("sand", 2)}, _pr_lies(srv, stand)
    _pr_read(a, line='datapack enable "file/p"')
    step_game(a, 401)
    assert _pr_lies(srv, stand) == {0: ("brick", 1), 2: ("brick", 1), 3: ("sand", 1)}, _pr_lies(srv, stand)
    assert (block_data(srv, stand, "BrewTime"), block_data(srv, stand, "Fuel")) == ("0", "3")


@test()
def packs_recipes_are_what_a_loot_function_smelts_by(srv: Server):
    """SmeltItemFunction, of a line and of a table: as many as go in times as many as the recipe makes, a stack at the most, with the components
    that the recipe says."""
    a = _packs_op(srv)
    _pr_pack(srv.world, "p", {"x:melt": _pr_cooked("smelting", "dirt", {"id": "brick", "count": 3, "components": {"minecraft:repair_cost": 4}}, 10),
                              "x:never": _pr_cooked("smelting", "stick", {"id": "diamond_sword", "count": 2}, 10)})
    _packs_write(srv.world, "p", {"x/loot_table/t.json": json.dumps({"pools": [{"rolls": 1, "entries": [
        {"type": "item", "name": "dirt", "modifier": [{"type": "set_count", "count": 5}, {"type": "furnace_smelt"}]}]}]})})
    _pr_read(a)
    for slot, item, count in ((36, "kDirt", 2), (37, "kDirt", 64), (38, "kStick", 2)):
        give(a, slot, I[item], count)
    settle(a)
    run_command(a, "item modify entity @s hotbar.* {type:furnace_smelt}")
    settle(a)
    brick = lambda n: (I["kBrick"], n, {"kRepairCost": 4})     # noqa: E731
    had = server_menu(a)[36:39]         # (what it laid there itself and nobody changed its client is not told)
    assert had == [brick(6), brick(64), plain("kStick", 2)], had
    said = run_command(a, "loot replace entity @s hotbar.4 loot x:t")["said"]
    had = server_menu(a)[40]
    assert had == brick(15), (had, said)


@test()
def packs_recipes_that_an_advancement_would_have_taught():
    """One of the jar's that a filter takes away while an advancement of the jar's asks for it: a reload fails of it, and what there was stays;
    with the advancement taken away as well it is gone. As the server starts it is a mistake that the log names, the recipe is gone all the same,
    and the advancement is awarded and teaches nothing."""
    def takes(*paths: str) -> None:
        with open(os.path.join(w.path, "datapacks", "p", "pack.mcmeta"), "w") as f:
            json.dump({"pack": {"description": "p", **PACKS_META}, "filter": {"block": [{"path": path} for path in paths]}}, f)
    stick, its = "^recipe/stick\\.json$", "^advancement/recipes/misc/stick\\.json$"
    gone = lambda a: failure(tr("argument.resource.not_found", "minecraft:stick", "minecraft:recipe")) in \
        run_command(a, "recipe give Alice stick")["said"]
    unbound = "Unbound values in registry ResourceKey[minecraft:root / minecraft:recipe]: [minecraft:stick]"
    with _PacksWorld() as w:
        a = _packs_op(w.start())
        _pr_pack(w.path, "p", {})
        takes(stick)
        answers = _packs_ask(a, "reload", "datapack list available", answers=3)
        assert failure(tr("commands.reload.failure")) in answers and unbound in w.srv.read_log(), answers
        assert not gone(a)
        takes(stick, its)
        _pr_read(a)
        assert gone(a)
        assert not_there(a, "advancement grant @s only minecraft:recipes/misc/stick", "minecraft:recipes/misc/stick", "minecraft:advancement")
        w.stop()

        takes(stick)
        a = _packs_op(w.start())
        assert unbound in w.srv.read_log() and gone(a)
        run_command(a, "advancement revoke @s everything")
        run_command(a, "recipe take @s *")
        settle(a)
        had = set(a.book)
        assert said_one(a, "advancement grant @s only minecraft:recipes/misc/stick")["translate"] == "commands.advancement.grant.one.to.one.success"
        settle(a)
        assert set(a.book) == had and not _pr_makes(a, "kStick", 4), a.book


@test()
def packs_recipes_with_a_mistake_are_not_taken():
    """A recipe that is none fails a reload, and what there was stays; as the server starts it is left out and named, and the rest is there."""
    with _PacksWorld() as w:
        a = _packs_op(w.start())
        _pr_pack(w.path, "p", {"x:good": _pr_shapeless("diamond", "dirt"), "x:bad": _pr_shapeless("no_such_thing", "dirt")})
        since = len(w.srv.read_log())
        answers = _packs_ask(a, "reload", "datapack list available", answers=3)
        assert failure(tr("commands.reload.failure")) in answers, answers
        log = w.srv.read_log()[since:]
        assert "x:bad" in log and "minecraft:no_such_thing" in log, log
        assert not_there(a, "recipe give Alice x:good", "x:good", "minecraft:recipe")
        w.stop()
        a = _packs_op(w.start())
        assert "x:bad" in w.srv.read_log()
        assert _pr_give(a, "Alice", "x:good")["translate"] == "commands.recipe.give.success.single"
        assert not_there(a, "recipe give Alice x:bad", "x:bad", "minecraft:recipe")


@test()
def packs_recipes_go_with_who_changes_dimension(srv: Server):
    """Who is between two dimensions as the packs change comes with a book by the numbers there were, and has it there by those there are, and
    knows what it knew. (Which of the two is first, the switch or the crossing, is the machine's to say.)"""
    # (Those that go stand ahead of a stick in the order of the names: every number behind them is another.)
    gone = {f"x:a{i}": _pr_shapeless("emerald", "dirt", "dirt") for i in range(5)}
    _pr_pack(srv.world, "p", gone | {"x:mine": _pr_shapeless("diamond", "dirt")})
    b = _packs_op(srv, "Bob")
    a = _recipes_join(srv, "Alice")
    b.expect("player_info_update")
    settle(a, b)
    _pr_read(b, a)
    for recipe in ("stick", "x:mine"):
        _pr_give(b, "Alice", recipe)
    settle(a, b)

    def knows() -> tuple:
        return len(_pr_makes(a, "kStick", 4)), len(_pr_makes(a, "kDiamond")), len(_pr_makes(a, "kEmerald"))

    assert knows() == (1, 1, 0)
    a.order = []
    b.send("chat_command", mc.mc_str('datapack disable "file/p"'))
    srv.console("execute in minecraft:the_nether run tp Alice 8.5 70 8.5")
    crossed(a, said=False)
    _packs_until(lambda: knows() == (1, 0, 0), "her book is as it is without the pack", a)
    srv.console("recipe take Alice stick")
    srv.typed()
    settle(a)
    assert knows() == (0, 0, 0)
