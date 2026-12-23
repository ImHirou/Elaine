# SPDX-License-Identifier: GPL-3.0-or-later
# What the triggers of advancements ask (docs/conventions/records.md, "Triggers"), of those the server says by itself: of a stack that a
# menu finds in its player's inventory, of where a player is, of a recipe it comes to know, of its first tick. And of the others
# those whose answer hangs on what is about: what one looks at, what stands beside a block, how old an animal is. (Where the
# others are said has scenarios of its own, and what each criterion asks is held to the pack's words by the unit tests.)

MINE_STONE = "story/mine_stone"
# What a recipe makes, of all that an advancement gives for a stick and for cobblestone (data/minecraft/advancement/recipes).
OF_STICKS = {"kWoodenSpear", "kWoodenSword", "kCampfire", "kLadder", "kWoodenAxe", "kWoodenHoe", "kWoodenPickaxe", "kWoodenShovel"}
OF_COBBLESTONE = {"kCobblestoneSlab", "kCobblestoneStairs", "kCobblestoneWall", "kStone", "kFurnace", "kLever", "kStoneSpear", "kStoneSword",
                  "kStoneAxe", "kStoneHoe", "kStonePickaxe", "kStoneShovel"}


def _asks_start(srv: Server) -> Client:
    """Alice, an operator with no end of anything, in a game that stands still (a player's own ticks go on in it), where nobody is
    told in the chat what somebody else has made."""
    a = wet_start(srv)
    run_command(a, "gamerule minecraft:show_advancement_messages false")
    return a


def _asks_has(c: Client, name: str) -> bool:
    """Whether its client was told that it has made this one. (Of one it is not shown yet it was told nothing.)"""
    collect(c)
    return f"minecraft:{name}" in c.advancements and c.advancement_done(f"minecraft:{name}")


def _asks_met(c: Client, name: str) -> set:
    """Which criteria are met of one that it is shown."""
    collect(c)
    return {what.removeprefix("minecraft:") for what, met in c.advancements[f"minecraft:{name}"]["criteria"].items() if met}


def _asks_makes(c: Client) -> set:
    """What the recipes make that it knows."""
    collect(c)
    of = [entry["recipe"]["result"]["item"] for entry in c.book.values()]       # (an item, or a stack of it)
    names = {number: name for name, number in I.items()}
    return {names[it[0] if isinstance(it, tuple) else it] for it in of}


def _asks_flies(c: Client, flies: bool) -> None:
    """...or not. (Whom nothing holds up falls by the server's own reckoning, tick after tick a little faster, and is put back where its
    client has it: what asks where it is in between - LOCATION - finds it up to four blocks further down. Who flies stays.)"""
    c.send("player_abilities", b"\x02" if flies else b"\x00")


def _asks_forget(c: Client, *names: str) -> None:
    """It has made none of these - without a name: nothing at all."""
    for name in names or ("",):
        run_command(c, f"advancement revoke @s only minecraft:{name}" if name else "advancement revoke @s everything")


@test()
def criteria_a_stack_that_is_picked_up(srv: Server):
    """Who has come knows how to make a crafting table (`tick`: unlock_right_away). Sticks that it picks up are what their recipes ask
    for, and no "Stone Age"; cobblestone is, with a toast and all that is made of it. More of it is nothing new, and neither is the
    stick that comes back: whoever has met what an item is asked for is told nothing at all."""
    a = _asks_start(srv)
    assert _asks_makes(a) == {"kCraftingTable"}
    run_command(a, 'summon item 8.5 -60 8.5 {Item:{id:"minecraft:stick",count:3}}')
    assert _asks_makes(a) == {"kCraftingTable"} | OF_STICKS
    assert not _asks_has(a, MINE_STONE)
    mark = len(a.toasts)
    run_command(a, 'summon item 8.5 -60 8.5 {Item:{id:"minecraft:cobblestone",count:2}}')
    assert _asks_has(a, MINE_STONE) and ("advancement", "minecraft:" + MINE_STONE) in a.toasts[mark:], a.toasts[mark:]
    assert _asks_makes(a) == {"kCraftingTable"} | OF_STICKS | OF_COBBLESTONE
    told = len(a.advancement_packets), len(a.book_packets)
    for what in ("cobblestone", "stick"):
        run_command(a, f'summon item 8.5 -60 8.5 {{Item:{{id:"minecraft:{what}",count:1}}}}')
    collect(a)
    assert (len(a.advancement_packets), len(a.book_packets)) == told
    assert sorted(s[:2] for s in a.slots if s) == sorted([(I["kStick"], 4), (I["kCobblestone"], 3)]), a.slots


@test()
def criteria_whatever_brings_a_stack(srv: Server):
    """It is the menu that finds it, so it does not matter how it came: by a command, out of the creative screen, by a click that takes
    it out of a chest - in the tick of that click, not when the chest is closed -, or out of a flower pot into an empty hand."""
    a = _asks_start(srv)
    run_command(a, "give @s minecraft:cobblestone")
    assert _asks_has(a, MINE_STONE)
    assert not _asks_has(a, "story/mine_diamond")
    give(a, 40, I["kDiamond"])
    assert _asks_has(a, "story/mine_diamond")

    run_command(a, 'setblock 10 -60 8 chest{Items:[{Slot:4b,id:"minecraft:iron_ingot",count:5},{Slot:5b,id:"minecraft:lava_bucket",count:1}]}')
    hold(a, 8)
    click(a, (10, -60, 8), 1, seq=1)
    assert not _asks_has(a, "story/smelt_iron") and a.window, "it lies in the chest"
    menu_click(a, 4, 0, PICKUP, {4: None}, (I["kIronIngot"], 5))
    assert not _asks_has(a, "story/smelt_iron"), "it is on the cursor"
    menu_click(a, 30, 0, PICKUP, {30: (I["kIronIngot"], 5)}, None)
    assert _asks_has(a, "story/smelt_iron") and a.window
    menu_click(a, 5, 0, QUICK_MOVE)
    assert _asks_has(a, "story/lava_bucket")
    close_window(a)

    run_command(a, "setblock 10 -60 10 potted_poppy")
    assert not {"kRedDye", "kSuspiciousStew"} & _asks_makes(a)
    click(a, (10, -60, 10), 1, seq=2)
    assert {"kRedDye", "kSuspiciousStew"} <= _asks_makes(a)
    assert plain("kPoppy") in a.slots, "and its client is told where it lies"


@test()
def criteria_several_stacks_at_once(srv: Server):
    """"With Our Powers Combined!" asks for three stacks, "Cover Me in Debris" for four, wherever each of them is - in the off hand, on
    the body: InventoryChangeTrigger looks through all of the inventory for them, whichever it is that comes last. But a chest's menu has no
    place for what is worn: what comes there while one is open is found when that is shut, and the player's own menu is looked at."""
    a = _asks_start(srv)
    lights = "husbandry/froglights"
    run_command(a, "item replace entity @s inventory.3 with minecraft:ochre_froglight 3")
    run_command(a, "item replace entity @s hotbar.8 with minecraft:verdant_froglight 64")
    assert not _asks_has(a, lights)
    run_command(a, "item replace entity @s weapon.offhand with minecraft:pearlescent_froglight")
    assert _asks_has(a, lights)

    debris = "nether/netherite_armor"
    for slot, piece in (("armor.head", "helmet"), ("inventory.20", "chestplate"), ("hotbar.0", "leggings")):
        run_command(a, f"item replace entity @s {slot} with minecraft:netherite_{piece}")
    assert not _asks_has(a, debris)
    run_command(a, "item replace entity @s armor.feet with minecraft:diamond_boots")
    assert not _asks_has(a, debris)
    run_command(a, "setblock 10 -60 8 chest")
    hold(a, 5)
    click(a, (10, -60, 8), 1, seq=1)
    collect(a)
    run_command(a, "item replace entity @s armor.feet with minecraft:netherite_boots")
    collect(a, 10)
    assert a.window and not _asks_has(a, debris)
    close_window(a)
    assert _asks_has(a, debris)


@test()
def criteria_ten_slots_and_a_recipe_that_is_known(srv: Server):
    """Who has something in ten slots learns to make a chest ("slots": {"occupied": {"min": 10}}), whatever it is: no recipe asks for
    dirt. Bob was given the recipe before: that is what the same advancement asks for as well (RECIPE_UNLOCKED), so it is made; and when
    the recipe is taken from him, ten slots do not bring it back."""
    a = _asks_start(srv)
    b = srv.client()
    join(b, "Bob")
    b.send("player_loaded")
    a.expect("player_info_update")
    settle(a, b)
    run_command(a, "recipe give Bob minecraft:chest")
    assert "kChest" in _asks_makes(b)
    run_command(a, "recipe take Bob minecraft:chest")
    assert _asks_makes(b) == {"kCraftingTable"}

    for who, c in (("Alice", a), ("Bob", b)):
        for i in range(9):
            run_command(a, f"item replace entity {who} inventory.{3 * i} with minecraft:dirt {i + 1}")
        assert _asks_makes(c) == {"kCraftingTable"}, who
    for who in ("Alice", "Bob"):
        run_command(a, f"item replace entity {who} weapon.offhand with minecraft:dirt")
    assert _asks_makes(a) == {"kCraftingTable", "kChest"}
    assert _asks_makes(b) == {"kCraftingTable"}


@test()
def criteria_a_menu_that_opens_finds_everything(srv: Server):
    """What was found in a slot is not found again while it stays (AbstractContainerMenu.lastSlots) - but a menu that opens has looked at
    nothing yet, and finds all of it (addSlotListener); the player's own, when that is closed, has seen what it saw. And half a stack
    that was thrown away leaves another in its place, though its client knows of that by itself."""
    a = _asks_start(srv)
    run_command(a, "setblock 10 -60 8 crafting_table")
    give(a, 36, I["kCobblestone"], 3)
    hold(a, 0)
    assert _asks_has(a, MINE_STONE)
    _asks_forget(a, MINE_STONE)
    collect(a, 10)
    assert not _asks_has(a, MINE_STONE), "nothing has changed"
    hold(a, 8)
    click(a, (10, -60, 8), 1, seq=1)
    assert _asks_has(a, MINE_STONE) and a.window
    _asks_forget(a, MINE_STONE)
    close_window(a)
    collect(a, 10)
    assert not _asks_has(a, MINE_STONE), "closing one finds nothing"
    hold(a, 0)
    action(a, 5)                    # DROP_ITEM: one of the three
    assert _asks_has(a, MINE_STONE)
    # (Whoever has nothing of an inventory to show finds nothing: a lectern.)
    _asks_forget(a, MINE_STONE)
    run_command(a, 'setblock 10 -60 8 lectern[has_book=true]{Book:{id:"minecraft:writable_book",count:1}}')
    hold(a, 8)
    click(a, (10, -60, 8), 1, seq=2)
    assert not _asks_has(a, MINE_STONE) and a.window
    close_window(a)
    collect(a, 10)
    assert not _asks_has(a, MINE_STONE)


@test()
def criteria_awards_leave_a_menu_right(srv: Server):
    """A chest opens to who has made nothing yet and has thirty-six stacks that are all asked for: in the middle of the first look at them
    everything is awarded, told of, given its recipes - and the menu is what it was, the client's as the server's: the content comes once,
    and a click that both foresee is answered by nothing."""
    a = _asks_start(srv)
    kinds = ("cobblestone iron_ingot gold_ingot diamond lava_bucket obsidian stick oak_log oak_planks sand gravel clay_ball leather string feather "
             "bone wheat sugar_cane egg slime_ball redstone lapis_lazuli emerald coal quartz glowstone_dust blaze_rod ender_eye nautilus_shell "
             "prismarine_shard copper_ingot amethyst_shard netherite_ingot white_wool kelp potato").split()
    assert len(kinds) == 36
    for i, kind in enumerate(kinds):
        run_command(a, f"item replace entity @s container.{i} with minecraft:{kind} 1")
    held = [s[:2] for s in a.slots[9:45]]
    assert len({item for item, _ in held}) == 36 and _asks_has(a, MINE_STONE) and _asks_has(a, "story/mine_diamond"), held
    run_command(a, "setblock 10 -60 8 chest")
    _asks_forget(a)
    run_command(a, "recipe take @s *")
    # (Nothing is left of all this, and nothing comes by itself.)
    collect(a, 10)
    assert not _asks_has(a, MINE_STONE) and _asks_makes(a) <= {"kCraftingTable"}, _asks_makes(a)
    mark, menus = len(a.toasts), len(a.menu_log)
    hold(a, 8)
    click(a, (10, -60, 8), 1, seq=1)
    collect(a)
    for name in (MINE_STONE, "story/smelt_iron", "story/mine_diamond", "story/lava_bucket", "story/form_obsidian", "nether/obtain_blaze_rod"):
        assert _asks_has(a, name), name
        assert ("advancement", "minecraft:" + name) in a.toasts[mark:], (name, a.toasts[mark:])
    assert len([t for t in a.toasts[mark:] if t[0] == "recipe"]) > 100, "and what is made of them"
    assert [m[0] for m in a.menu_log[menus:]].count("container_set_content") == 1 and "container_set_slot" not in [m[0] for m in a.menu_log[menus:]], \
        a.menu_log[menus:]
    assert a.window and [s[:2] for s in a.window["slots"][27:63]] == held and not any(a.window["slots"][:27]), a.window
    menus = len(a.menu_log)
    first = held[0]
    menu_click(a, 27, 0, PICKUP, {27: None}, first)
    menu_click(a, 0, 0, PICKUP, {0: first}, None)
    collect(a)
    assert a.menu_log[menus:] == [], a.menu_log[menus:]
    server_menu(a)
    assert [s and s[:2] for s in a.window["slots"]] == [first] + [None] * 27 + held[1:], a.window
    close_window(a)


@test()
def criteria_where_a_player_is(srv: Server):
    """LOCATION, once in twenty of a player's ticks: the world is a plain, and "Adventuring Time" has it - of who is in it. Over the
    height that is built in there is no biome (LocationPredicate: "level.isLoaded(pos)"). Who falls there is asked where the server's own
    travel has just taken it (ServerPlayer.doTick, ahead of tickPlayer's absSnapTo): in the world already, whatever its client says."""
    a = _asks_start(srv)
    run_command(a, "advancement grant @s only minecraft:adventure/root")
    time_, plains = "adventure/adventuring_time", "minecraft:adventure/adventuring_time minecraft:plains"
    collect(a, 25)
    assert _asks_met(a, time_) == {"plains"}
    _asks_flies(a, True)
    for y, found in ((400, set()), (320, set()), (319.9, {"plains"})):      # (320: the first block that nobody can build in)
        run_command(a, f"tp @s 8.5 {y} 8.5")
        run_command(a, f"advancement revoke @s only {plains}")
        collect(a, 45)
        assert _asks_met(a, time_) == found, y
    run_command(a, "tp @s 8.5 320 8.5")
    run_command(a, f"advancement revoke @s only {plains}")
    collect(a, 25)
    assert _asks_met(a, time_) == set()
    _asks_flies(a, False)
    collect(a, 45)
    assert _asks_met(a, time_) == {"plains"}, "she falls"
    run_command(a, "tp @s 8.5 -60 8.5")


@test()
def criteria_in_a_piece_of_a_structure():
    """LocationPredicate.structures: StructureManager.getStructureWithPieceAt - in the box of one of its pieces, and not where only the box
    around them all is. A chunk knows for good where these are; this one is told so by its bytes, as one that was generated has it."""
    world = tempfile.mkdtemp(prefix="world-pieces-")
    srv = None

    def begins() -> tuple:
        on = Server(EXE, world=world)
        c = on.client()
        join(c, "Alice")
        c.send("player_loaded")
        settle(c, ticks=6)
        return on, c
    try:
        srv, a = begins()
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
        # (Alice stands at (8.5, -60, 8.5). In the order of the structures, as a chunk has them.)
        rewrite_chunk(world, 0, 0, with_structure_boxes(("end_city", 0, (0, -60, 0), (3, -50, 15)), ("stronghold", 0, (6, -61, 6), (10, -55, 10)),
                                                        ("trial_chambers", 1, (0, -64, 0), (15, 0, 15))))
        srv, a = begins()
        collect(a, 25)
        assert _asks_has(a, "story/follow_ender_eye")
        assert not _asks_has(a, "end/find_end_city"), "that is beside her"
        a.go(3.5, -60.0, 8.5)
        collect(a, 25)
        assert _asks_has(a, "end/find_end_city")
        assert not _asks_has(a, "adventure/minecraft_trials_edition"), "that is around her, and none of its pieces is"
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def criteria_on_powder_snow_in_leather_boots(srv: Server):
    """"Light as a Rabbit": in leather boots, and with powder snow under them (SteppingOnPredicate: the block that holds one up, of who
    is on the ground)."""
    a = _asks_start(srv)
    light = "adventure/walk_on_powder_snow_with_leather_boots"
    run_command(a, "setblock 10 -60 8 powder_snow")
    run_command(a, "item replace entity @s armor.feet with minecraft:leather_boots")
    collect(a, 25)
    assert not _asks_has(a, light), "on grass"
    _asks_flies(a, True)
    a.go(10.5, -59.0, 8.5, ground=False)
    collect(a, 25)
    assert not _asks_has(a, light), "right over it, but in flight"
    run_command(a, "item replace entity @s armor.feet with minecraft:iron_boots")
    _asks_flies(a, False)
    a.go(10.5, -59.0, 8.5)
    collect(a, 25)
    assert not _asks_has(a, light), "in boots of iron"
    run_command(a, "item replace entity @s armor.feet with minecraft:leather_boots")
    a.go(10.6, -59.0, 8.5)
    collect(a, 25)
    assert _asks_has(a, light)


@test()
def criteria_who_is_seen_through_a_spyglass(srv: Server):
    """"Is It a Bird?": who looks through a spyglass at a parrot (PlayerPredicate.lookingAt, every tick of the use) - at it, with nobody
    nearer on the way and no block between their eyes."""
    a = _asks_start(srv)
    bird = "adventure/spyglass_at_parrot"
    run_command(a, "summon minecraft:parrot 8.5 -60 20.5 {NoAI:1b}")
    run_command(a, 'summon minecraft:cow 8.5 -60 14.5 {NoAI:1b,Tags:["before"]}')
    run_command(a, "setblock 8 -59 17 stone")
    run_command(a, "setblock 8 -60 17 stone")
    give(a, 36, I["kSpyglass"])
    hold(a, 0)
    at_it = (0.0, 5.0)              # south, and a little down: a metre at twelve
    use(a, 1, 90.0, 5.0)
    assert not _asks_has(a, bird), "she looks west"
    look(a, *at_it)
    assert not _asks_has(a, bird), "there is a wall before it, and a cow before that"
    run_command(a, "setblock 8 -59 17 air")
    run_command(a, "setblock 8 -60 17 air")
    assert not _asks_has(a, bird), "...and the cow"
    run_command(a, "tp @e[tag=before] 16.5 -60 2.5")
    assert _asks_has(a, bird)
    run_command(a, "setblock 8 -60 17 stone")
    _asks_forget(a, bird)
    collect(a, 5)
    assert not _asks_has(a, bird), "the wall is back, and hides its eyes"
    run_command(a, "setblock 8 -60 17 air")
    assert _asks_has(a, bird)
    # Who looks at it without one has seen no bird.
    action(a, 6)                    # RELEASE_USE_ITEM
    _asks_forget(a, bird)
    collect(a, 5)
    assert not _asks_has(a, bird)
    use(a, 2, *at_it)
    assert _asks_has(a, bird)


@test()
def criteria_of_a_click_and_a_blow(srv: Server):
    """"The Power of Books" asks what stands beside the block that is placed, and how it is turned; "Little Sniffs" that a sniffer that is
    fed is young; "Uneasy Alliance" that a ghast dies in the overworld."""
    a = _asks_start(srv)
    books = "adventure/read_power_of_chiseled_bookshelf"
    # A comparator is turned to whoever places it, and reads what is there: the shelf that lies between her and it.
    run_command(a, "setblock 8 -60 11 chiseled_bookshelf")
    give(a, 36, I["kComparator"], 3)
    hold(a, 0)
    look(a, 180.0, 45.0)
    click(a, (9, -61, 11), 1, seq=1)
    assert not _asks_has(a, books), "beside it, and turned elsewhere"
    look(a, 0.0, 45.0)
    click(a, (8, -61, 12), 1, seq=2)
    assert _asks_has(a, books)

    sniffs = "husbandry/feed_snifflet"
    grown = _mob(a, "kSniffer", "summon minecraft:sniffer 12.5 -60 8.5 {NoAI:1b}")
    _use_on(a, grown, I["kTorchflowerSeeds"])
    assert not _asks_has(a, sniffs)
    run_command(a, "kill @e[type=sniffer]")
    young = _mob(a, "kSniffer", "summon minecraft:sniffer 10.5 -60 6.5 {NoAI:1b,Age:-24000}")
    _use_on(a, young, I["kTorchflowerSeeds"])
    assert _asks_has(a, sniffs)

    alliance = "nether/uneasy_alliance"
    ghast = _mob(a, "kGhast", "summon minecraft:ghast 12.5 -60 8.5 {NoAI:1b,Health:0.1f}")
    a.send_together(("attack", varint(ghast.id)), ("punch",))
    assert _asks_has(a, alliance)


@test()
def criteria_of_what_is_made(srv: Server):
    """RECIPE_CRAFTED asks which recipe it was, and of what: "Careful Restoration" names four sherds, and each of them takes one of the
    stacks that went into the pot for itself - so three and a brick are not enough. "Crafting a New Look" is for any trim: not for an axe
    that is made of netherite at the same table, and a trim that is easier to come by is none of "Smithing with Style"."""
    a = _asks_start(srv)
    restored, looks, style = ("adventure/" + name for name in ("craft_decorated_pot_using_only_sherds", "trim_with_any_armor_pattern",
                                                               "trim_with_all_exclusive_armor_patterns"))
    run_command(a, "setblock 10 -60 8 crafting_table")
    run_command(a, "setblock 10 -60 10 smithing_table")
    for i, kind in enumerate(("kAnglerPotterySherd", "kArmsUpPotterySherd", "kBladePotterySherd", "kBrick", "kFlowPotterySherd")):
        give(a, 36 + i, I[kind], 2)
    hold(a, 8)
    click(a, (10, -60, 8), 1, seq=1)
    collect(a)
    assert a.window and a.window["type"] == "kCrafting", a.window
    for fourth, enough in ((3, False), (4, True)):
        for cell, which in ((2, 0), (4, 1), (6, 2), (8, fourth)):       # one of each onto its side of the pot, the other back
            menu_click(a, inv(a.window, 36 + which), 0, PICKUP)
            menu_click(a, cell, 1, PICKUP)
            menu_click(a, inv(a.window, 36 + which), 0, PICKUP)
        settle(a)
        assert a.window["slots"][0] and a.window["slots"][0][0] == I["kDecoratedPot"], a.window["slots"][:10]
        assert not _asks_has(a, restored), "it is not made yet"
        menu_click(a, 0, 0, QUICK_MOVE)
        assert _asks_has(a, restored) == enough, a.window["slots"]
        assert not any(a.window["slots"][:10]), a.window["slots"][:10]
    close_window(a)

    for i, kind in enumerate(("kNetheriteUpgradeSmithingTemplate", "kDiamondAxe", "kNetheriteIngot",
                              "kCoastArmorTrimSmithingTemplate", "kIronChestplate", "kNetheriteIngot")):
        give(a, 36 + i, I[kind])
    settle(a)
    click(a, (10, -60, 10), 1, seq=2)
    collect(a)
    assert a.window and a.window["type"] == "kSmithing", a.window
    for first, made in ((0, "kNetheriteAxe"), (3, "kIronChestplate")):
        for k in range(3):
            menu_click(a, inv(a.window, 36 + first + k), 0, QUICK_MOVE)
        settle(a)
        assert a.window["slots"][3] and a.window["slots"][3][0] == I[made], a.window["slots"][:4]
        assert not _asks_has(a, looks), made
        menu_click(a, 3, 0, QUICK_MOVE)
        settle(a)
    assert _asks_has(a, looks)
    assert _asks_met(a, style) == set()
    close_window(a)


@test()
def criteria_of_who_comes_back(srv: Server):
    """What a player has is found as its own menu is made (ServerPlayer.initInventoryMenu): when it joins, and when it comes back from
    death with what it kept - as a spectator does (restoreFrom). Who only goes to another dimension has the one it had, which is told anew
    and finds nothing. And whose death is over is out of the level, which gives it no tick: neither TICK nor its menu finds anything then."""
    a = _asks_start(srv)
    b = srv.client()
    join(b, "Bob")
    b.send("player_loaded")
    b.ignore = {"player_info_update"}
    settle(b)
    run_command(a, "give Bob minecraft:cobblestone")
    assert _asks_has(b, MINE_STONE)

    def forgets() -> None:
        run_command(a, "advancement revoke Bob only minecraft:" + MINE_STONE)
        collect(b, 5)
        assert not _asks_has(b, MINE_STONE)
    forgets()
    goes_over(srv, b, "Bob", "the_end")
    b.send("player_loaded")
    collect(b, 25)
    assert not _asks_has(b, MINE_STONE) and plain("kCobblestone") in b.slots
    goes_over(srv, b, "Bob", "overworld")
    b.send("player_loaded")
    collect(b, 25)
    assert not _asks_has(b, MINE_STONE)
    run_command(a, "give Bob minecraft:diamond")          # (and what comes there is found there)
    assert _asks_has(b, "story/mine_diamond") and not _asks_has(b, MINE_STONE)

    def unlearns() -> None:
        """...what every tick would give it again."""
        run_command(a, "recipe take Bob minecraft:crafting_table")
        run_command(a, "advancement revoke Bob only minecraft:recipes/decorations/crafting_table")
        collect(b, 5)
    unlearns()
    assert "kCraftingTable" in _asks_makes(b)
    b.ignore |= {"player_abilities", "game_event"}
    run_command(a, "gamemode spectator Bob")
    collect(b)
    b.ignore = {"player_info_update"}
    srv.console("kill Bob")
    pass_ticks((b,), lambda got: b.death_message is not None)
    b.mark_chat_read()
    collect(b, 30)                                          # (a death takes twenty)
    unlearns()
    run_command(a, "item replace entity Bob hotbar.5 with minecraft:obsidian")
    collect(b, 10)
    assert "kCraftingTable" not in _asks_makes(b) and not _asks_has(b, "story/form_obsidian"), "it is out of the level"
    come_back(b)
    b.send("player_loaded")
    collect(b)
    assert _asks_has(b, MINE_STONE) and plain("kCobblestone") in b.slots, b.slots
    assert _asks_has(b, "story/form_obsidian") and "kCraftingTable" in _asks_makes(b)
    forgets()
    b.close()
    srv.wait_log("Bob left the game")
    b = srv.client()
    join(b, "Bob")
    b.send("player_loaded")
    collect(b)
    assert _asks_has(b, MINE_STONE), "it has brought it along"
