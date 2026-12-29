# SPDX-License-Identifier: GPL-3.0-or-later
# What items and menus say of who uses them (docs/conventions/records.md, "What items and menus say"): the statistic that is counted and
# the advancement that hangs on it, each beside something that must not count. (What a statistic and a trigger are made of is asked
# elsewhere.) Everybody here stands in a game that stands still: a player's own ticks go on in it, and nothing else does.

_ITEMS_KINDS = ("used/", "crafted/", "broken/", "picked_up/", "dropped/")
_ITEMS_OWN = {"custom/minecraft:drop", "custom/minecraft:play_record", "custom/minecraft:enchant_item"}


def _items_counted(c: Client) -> dict:
    """What has been counted of items since the last time it was asked: {"used/stone": so many in all}."""
    collect(c)
    return {k.replace("minecraft:", ""): n for k, n in c.ask_stats().items() if k.startswith(_ITEMS_KINDS) or k in _ITEMS_OWN}


def _items_has(c: Client, name: str) -> bool:
    """Whether its client was told that it has made this advancement. (Of one it is not shown yet it was told nothing.)"""
    collect(c)
    return f"minecraft:{name}" in c.advancements and c.advancement_done(f"minecraft:{name}")


def _items_start(srv: Server) -> tuple:
    """Alice, an operator with no end of anything, and what she does: `point(item, pos)` clicks the top of a block with a stack of it,
    `raise_(item, yaw, pitch)` uses one on no block. Without an item she uses what she holds."""
    a = wet_start(srv)
    run_command(a, "gamerule minecraft:show_advancement_messages false")
    seq = [100]

    def takes(item: str | None) -> None:
        seq[0] += 1
        if item:
            give(a, 36, I[item])
        hold(a, 0)

    def point(item: str | None, pos: tuple, face: int = 1) -> None:
        takes(item)
        click(a, pos, face, seq[0])

    def raise_(item: str | None, yaw: float = 0.0, pitch: float = 0.0) -> None:
        takes(item)
        use(a, seq[0], yaw, pitch)
    assert _items_counted(a) == {}
    return a, point, raise_


@test()
def sites_items_what_is_used_is_counted_once(srv: Server):
    """ItemStack.useOn and Item.use count ITEM_USED where they come to something: a stone that is placed and not one that has no room, a
    bucket that is emptied and one that is filled, a rod that is cast and not one that is drawn in. A lily pad is counted
    (PlaceOnFluidBlockItem.use awards it: BlockItem.useOn is asked past the stack), a carrot on a stick where it did nothing. A
    disc is a record played (PLAY_RECORD); the one that is taken out is nothing."""
    a, point, raise_ = _items_start(srv)
    ground = (10, -61, 8)
    point("kStone", ground)
    assert _items_counted(a) == {"used/stone": 1}
    point(None, ground)
    assert _items_counted(a) == {}, "there stands one already"
    point("kStick", ground)
    assert _items_counted(a) == {}, "a stick does nothing"
    point("kFlintAndSteel", (6, -61, 8))
    assert _items_counted(a) == {"used/flint_and_steel": 1}
    point("kPigSpawnEgg", (10, -61, 11))
    assert _items_counted(a) == {"used/pig_spawn_egg": 1}

    raise_("kSnowball", 0.0, -60.0)
    assert _items_counted(a) == {"used/snowball": 1}
    raise_("kWritableBook")
    assert _items_counted(a) == {"used/writable_book": 1}
    raise_("kMap")
    assert _items_counted(a) == {"used/map": 1}
    raise_("kSpyglass")
    assert _items_counted(a) == {"used/spyglass": 1}, "once, however long it is held up"
    action(a, 6)                    # RELEASE_USE_ITEM
    assert _items_counted(a) == {}
    raise_("kFishingRod")
    assert _items_counted(a) == {"used/fishing_rod": 1}
    raise_(None)
    assert _items_counted(a) == {}, "it is drawn in again"
    raise_("kCarrotOnAStick")
    assert _items_counted(a) == {"used/carrot_on_a_stick": 1}, "with nobody to spur"
    raise_("kDiamondHelmet")
    assert _items_counted(a) == {"used/diamond_helmet": 1}
    raise_("kDiamondHelmet")
    assert _items_counted(a) == {}, "the same is on her head"

    raise_("kWaterBucket", 0.0, -90.0)
    assert _items_counted(a) == {}, "into the sky"
    raise_("kWaterBucket", 0.0, 90.0)
    assert _items_counted(a) == {"used/water_bucket": 1}
    raise_("kBucket", 0.0, 90.0)
    assert _items_counted(a) == {"used/bucket": 1}

    # Four blocks south and a little less than two down: the water in the ground there.
    run_command(a, "setblock 8 -61 12 water")
    raise_("kLilyPad", 0.0, 23.4)
    assert collect(a).get((8, -60, 12)) == mc.BLOCK["kLilyPad"]
    assert _items_counted(a) == {"used/lily_pad": 1}, "a lily pad is placed, and used (PlaceOnFluidBlockItem.use: 26.4)"

    run_command(a, "setblock 12 -60 8 jukebox")
    point("kMusicDisc13", (12, -60, 8))
    assert _items_counted(a) == {"custom/play_record": 1}
    point("kStick", (12, -60, 8))
    assert _items_counted(a) == {}, "it is out again"


@test()
def sites_items_a_tool_is_used_worn_and_broken(srv: Server):
    """ItemStack.mineBlock counts what has a TOOL, whether it wears or not, of who mines and not of who has no end of anything; hurtEnemy
    what has a WEAPON; and what breaks in the hand is ITEM_BROKEN (ServerPlayer.onEquippedItemBroken) by what it was."""
    a, point, _ = _items_start(srv)
    torch = (10, -60, 8)

    def digs(item: str, seq: int) -> dict:
        run_command(a, "setblock 10 -60 8 torch")
        if item:
            run_command(a, f"item replace entity @s weapon.mainhand with minecraft:{item}")
        dig(a, torch, seq)
        return _items_counted(a)
    hold(a, 0)
    assert digs("iron_pickaxe", 1) == {}, "a creative player's is not used"
    change_mode(a, "gamemode survival")
    assert digs("iron_pickaxe", 2) == {"used/iron_pickaxe": 1}, "a torch costs it nothing"
    assert digs("stick", 3) == {}

    run_command(a, "item replace entity @s weapon.mainhand with minecraft:flint_and_steel[damage=63]")
    point(None, (6, -61, 8))
    assert _items_counted(a) == {"used/flint_and_steel": 1, "broken/flint_and_steel": 1}
    assert server_menu(a)[36] is None

    run_command(a, "kill @e[type=item]")    # (the torches she dug: one may have been thrown to her feet)
    pig = _mob(a, "kPig", "summon pig 10.5 -60 8.5 {NoAI:1b,Health:10f}")
    for item, counted in (("stick", {}), ("iron_sword", {"used/iron_sword": 1})):
        run_command(a, f"item replace entity @s weapon.mainhand with minecraft:{item}")
        step_game(a, 21)            # (what was hit is not hurt again for half a second)
        a.send_together(("attack", varint(pig.id)), ("punch",))
        assert _items_counted(a) == counted, item


@test()
def sites_items_what_is_crafted_is_counted_by_what_was_asked_for(srv: Server):
    """ResultSlot: ITEM_CRAFTED by as many as were taken - or asked for: the right button on four planks takes all of them and counts
    two, the drop key throws all and counts one (removeCount) -; a shift-click by all it made. A smithing table's and a stonecutter's
    count what they hand over, of which a shift-click has left nothing: "crafted: air", by nought."""
    a, _, _ = _items_start(srv)
    give(a, 36, I["kOakLog"], 12)
    collect(a)
    menu_click(a, 36, 0, PICKUP)
    menu_click(a, 1, 0, PICKUP)
    assert _items_counted(a) == {}, "nothing is made of what only lies there"
    menu_click(a, 0, 0, PICKUP)
    assert _items_counted(a) == {"crafted/oak_planks": 4}
    menu_click(a, 9, 0, PICKUP)
    menu_click(a, 0, 1, PICKUP)
    assert _items_counted(a) == {"crafted/oak_planks": 6}
    menu_click(a, 10, 0, PICKUP)
    collect(a)                      # (that click is answered with its slot: broadcastChanges)
    assert server_menu(a)[10] == plain("kOakPlanks", 4)
    menu_click(a, 0, 0, THROW)
    assert _items_counted(a) == {"crafted/oak_planks": 7, "dropped/oak_planks": 4, "custom/drop": 1}
    menu_click(a, 0, 0, QUICK_MOVE)
    assert _items_counted(a) == {"crafted/oak_planks": 7 + 9 * 4}

    open_station(a, "kStonecutter")
    assert _items_counted(a) == {"used/stonecutter": 1}
    give(a, 37, I["kStone"], 3)
    collect(a)
    menu_click(a, 30, 0, QUICK_MOVE)
    menu_button(a, 0)
    collect(a)
    menu_click(a, 1, 0, QUICK_MOVE)
    assert _items_counted(a) == {"crafted/air": 0}


@test()
def sites_items_what_is_thrown_and_what_is_picked_up(srv: Server):
    """ServerPlayer.drop: what is thrown is counted by its stack and once by the throw - by the key, out of a menu, out of the creative
    screen. ItemEntity.playerTouch: what is picked up is counted once all of it has gone in. Of five two find room: they are taken and
    nothing is counted ("if (!player.getInventory().add(itemStack))": what goes in partly is none that was added); the three that are
    left are, when there is a slot for them."""
    a, _, _ = _items_start(srv)
    give(a, 36, I["kCobblestone"], 6)
    hold(a, 0)
    action(a, DROP_ONE)
    assert _items_counted(a) == {"dropped/cobblestone": 1, "custom/drop": 1}
    action(a, DROP_ALL)
    assert _items_counted(a) == {"dropped/cobblestone": 6, "custom/drop": 2}
    action(a, DROP_ALL)
    assert _items_counted(a) == {}, "an empty hand throws nothing"
    give(a, 36, I["kApple"], 5)
    collect(a)
    menu_click(a, 36, 0, PICKUP)
    menu_click(a, OUTSIDE, 1, PICKUP)
    assert _items_counted(a) == {"dropped/apple": 1, "custom/drop": 3}
    menu_click(a, OUTSIDE, 0, PICKUP)
    assert _items_counted(a) == {"dropped/apple": 5, "custom/drop": 4}
    give(a, -1, I["kEgg"], 3)
    assert _items_counted(a) == {"dropped/egg": 3, "custom/drop": 5}

    run_command(a, "kill @e[type=!player]")
    give(a, 36, I["kCobblestone"], 62)
    collect(a)
    run_command(a, "give @s diamond_sword 35")
    assert None not in server_menu(a)[9:45], "no room is left"
    assert _items_counted(a) == {}, "what is given is not picked up"
    change_mode(a, "gamemode survival")
    run_command(a, 'summon item ~ ~ ~ {Item:{id:"minecraft:cobblestone",count:5},PickupDelay:0s}')
    step_game(a, 3)
    assert server_menu(a)[36] == plain("kCobblestone", 64)
    assert _items_counted(a) == {}, "three of them lie there still"
    run_command(a, "clear @s diamond_sword 1")
    step_game(a, 3)
    assert plain("kCobblestone", 3) in server_menu(a)[9:45]
    assert _items_counted(a) == {"picked_up/cobblestone": 3}


@test()
def sites_items_what_is_eaten_planted_and_waxed(srv: Server):
    """The advancements that hang on an item: PLACED_BLOCK of a seed on farmland (plant_seed); CONSUME_ITEM of what was eaten up, not
    of a bite (balanced_diet); ITEM_USED_ON_BLOCK of honeycomb, which has to be told of the copper as it was before (wax_on), and of
    the axe that takes the wax off (wax_off)."""
    a, point, raise_ = _items_start(srv)
    PLANTED, DIET, ON, OFF = "husbandry/plant_seed", "minecraft:husbandry/balanced_diet", "husbandry/wax_on", "husbandry/wax_off"
    point("kWheatSeeds", (10, -61, 8))
    assert _items_counted(a) == {} and not _items_has(a, PLANTED), "grass takes no seeds"
    run_command(a, "setblock 10 -61 8 farmland[moisture=7]")
    point("kWheatSeeds", (10, -61, 8))
    assert _items_counted(a) == {"used/wheat_seeds": 1} and _items_has(a, PLANTED)

    ate = lambda: {what for what, met in a.advancements[DIET]["criteria"].items() if met}       # noqa: E731
    change_mode(a, "gamemode survival")
    run_command(a, "item replace entity @s weapon.mainhand with minecraft:golden_apple 2")
    raise_(None)
    collect(a, ticks=8)
    action(a, 6)                    # RELEASE_USE_ITEM
    collect(a, ticks=40)
    assert _items_counted(a) == {} and ate() == set(), "only bitten into"
    raise_(None)
    collect(a, ticks=45)
    assert server_menu(a)[36] == plain("kGoldenApple", 1)
    assert _items_counted(a) == {"used/golden_apple": 1} and ate() == {"golden_apple"}, ate()

    change_mode(a, "gamemode creative")
    copper = (6, -60, 8)
    run_command(a, "setblock 6 -60 8 copper_block")
    point("kIronAxe", copper)
    assert _items_counted(a) == {} and not _items_has(a, OFF), "there is nothing to take off"
    point("kHoneycomb", copper)
    assert _items_counted(a) == {"used/honeycomb": 1} and _items_has(a, ON) and not _items_has(a, OFF)
    point("kHoneycomb", copper)
    assert _items_counted(a) == {}, "it is waxed"
    point("kIronAxe", copper)
    assert _items_counted(a) == {"used/iron_axe": 1} and _items_has(a, OFF)


@test()
def sites_items_a_crossbow_is_used_as_it_shoots(srv: Server):
    """CrossbowItem.performShooting: SHOT_CROSSBOW (ol_betsy) and ITEM_USED of one that shoots, not of one that is drawn."""
    a, _, raise_ = _items_start(srv)
    raise_("kCrossbow", 0.0, -30.0)
    collect(a, ticks=5)
    action(a, 6)
    assert _items_counted(a) == {} and not _items_has(a, "adventure/ol_betsy")
    run_command(a, 'item replace entity @s weapon.mainhand with minecraft:crossbow[charged_projectiles=[{id:"minecraft:arrow"}]]')
    raise_(None, 0.0, -30.0)
    assert _items_counted(a) == {"used/crossbow": 1} and _items_has(a, "adventure/ol_betsy")


@test()
def sites_items_what_is_enchanted_and_what_is_brewed(srv: Server):
    """EnchantmentMenu.clickMenuButton: ENCHANT_ITEM and ENCHANTED_ITEM (enchant_item) of an offer that is taken, and nothing of a
    button over an empty table. PotionSlot.onTake: BREWED_POTION (brew_potion) of a potion taken out of a stand, not of its fuel."""
    a, _, _ = _items_start(srv)
    ENCHANTED, BREWED = "story/enchant_item", "nether/brew_potion"
    give(a, 36, I["kDiamondSword"])
    give(a, 37, I["kLapisLazuli"], 5)
    hold(a, 0)
    run_command(a, "setblock 8 -60 12 enchanting_table")
    click(a, (8, -60, 12), 1, seq=1)
    collect(a)
    assert a.window and a.window["type"] == "kEnchantment", a.window
    menu_button(a, 0)
    assert _items_counted(a) == {} and not _items_has(a, ENCHANTED)
    menu_click(a, 29, 0, QUICK_MOVE)
    menu_click(a, 30, 0, QUICK_MOVE)
    collect(a)
    menu_button(a, 0)
    assert _items_counted(a) == {"custom/enchant_item": 1} and _items_has(a, ENCHANTED)
    close_window(a)

    potion = 'id:"minecraft:potion",components:{"minecraft:potion_contents":{potion:"minecraft:swiftness"}}'
    run_command(a, "setblock 10 -60 12 brewing_stand{Items:[{Slot:0b,%s},{Slot:4b,id:\"minecraft:blaze_powder\",count:1}]}" % potion)
    click(a, (10, -60, 12), 1, seq=2)
    collect(a)
    assert a.window and a.window["type"] == "kBrewingStand", a.window
    menu_click(a, 4, 0, QUICK_MOVE)
    assert not _items_has(a, BREWED)
    menu_click(a, 0, 0, PICKUP)
    assert _items_has(a, BREWED)
    close_window(a)


@test()
def sites_items_who_opens_a_chest_has_found_what_is_in_it(srv: Server):
    """RandomizableContainer.unpackLootTable(player), ContainerEntity's: GENERATE_LOOT (loot_bastion) of who opens a chest nobody has
    opened - not of one that a hopper drew from first (it hands null), nor of who only watches, whom it is not filled for. Of a
    cart's chest as well."""
    a, point, _ = _items_start(srv)
    b = srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    b.ignore = {"player_info_update", "player_abilities", "game_event", "block_update", "section_blocks_update", "light_update"}
    settle(a, b)
    LOOTED, TABLE = "nether/loot_bastion", 'LootTable:"minecraft:chests/bastion_other"'
    run_command(a, "setblock 12 -61 8 hopper")
    run_command(a, f"setblock 12 -60 8 chest{{{TABLE}}}")
    step_game(a, 10)
    point("kStick", (12, -60, 8))
    collect(a)
    assert a.window and a.window["type"] == "kGeneric9x3", a.window
    close_window(a)
    assert not _items_has(a, LOOTED), "a hopper was there before her"

    run_command(a, f"setblock 10 -60 8 chest{{{TABLE}}}")
    change_mode(a, "gamemode spectator")
    point(None, (10, -60, 8))
    assert not _items_has(a, LOOTED)
    change_mode(a, "gamemode creative")
    point("kStick", (10, -60, 8))
    collect(a)
    close_window(a)
    assert _items_has(a, LOOTED)

    settle(b)
    cart = _mob(a, "kChestMinecart", f"summon chest_minecart 8.5 -60 11.5 {{{TABLE}}}")
    settle(a, b)
    assert not _items_has(b, LOOTED), "it was not he who opened hers"
    _use_on(b, b.entities[cart.id], I["kStick"])
    assert _items_has(b, LOOTED)


@test()
def sites_items_whose_hook_takes_a_click(srv: Server):
    """ServerPlayerGameMode.useItemOn: a click that a block's useItemOn takes is ITEM_USED_ON_BLOCK, one that its useWithoutItem takes
    DEFAULT_BLOCK_USE, whatever is in the hand. Glowstone into a respawn anchor is the first (charge_respawn_anchor, of the fourth), and a
    bottle at a hive over a fire (safely_harvest_honey), which has no other hook and takes nothing of one that is not full. A sign has both:
    ink that makes it glow is the first (make_a_sign_glow) - the same ink on one that glows does nothing to it, and opens its editor."""
    a, point, _ = _items_start(srv)
    CHARGED, HONEY, GLOWS = "nether/charge_respawn_anchor", "husbandry/safely_harvest_honey", "husbandry/make_a_sign_glow"
    anchor, hive = (10, -60, 8), (12, -60, 8)
    run_command(a, "setblock 10 -60 8 respawn_anchor[charges=2]")
    point("kGlowstone", anchor)
    assert not _items_has(a, CHARGED), "three of four"
    point("kGlowstone", anchor)
    assert _items_has(a, CHARGED)

    run_command(a, "setblock 12 -61 8 campfire")
    run_command(a, "setblock 12 -60 8 beehive[honey_level=4]")
    point("kGlassBottle", hive)
    assert not _items_has(a, HONEY)
    run_command(a, "setblock 12 -60 8 beehive[honey_level=5]")
    point("kGlassBottle", hive)
    assert _items_has(a, HONEY) and server_menu(a)[36] == plain("kHoneyBottle")

    # (Written on both sides, for whichever she is before.)
    written = lambda glows: '{messages:["a","","",""],has_glowing_text:%db}' % glows       # noqa: E731
    for z, glows in ((8, 1), (10, 0)):
        run_command(a, f"setblock 6 -60 {z} oak_sign[rotation=12]{{front_text:{written(glows)},back_text:{written(glows)}}}")
    point("kGlowInkSac", (6, -60, 8))
    assert not _items_has(a, GLOWS) and a.sign_editor is not None, "it glows: she may write on it"
    point("kGlowInkSac", (6, -60, 10))
    assert _items_has(a, GLOWS)


@test(gamemode="survival")
def sites_items_a_trident_breaks_in_no_hand(srv: Server):
    """Player.getWeaponItem: a riptide trident that carries its holder is what they hit with, whatever they have scrolled to since: the
    throw and the hit are uses of it, the hit wears it out, and it is broken as out of the main hand (ServerPlayer.onEquippedItemBroken:
    ITEM_BROKEN, and the event everybody sees)."""
    a, b, idb, (bx, by, bz), press, _, _ = _crossbow_range(srv)
    run_command(a, "gamerule minecraft:show_advancement_messages false")
    said_one(a, 'give Bob trident[enchantments={"minecraft:riptide":3},damage=248]')       # (of 250: one for the throw, one for the hit)
    run_command(a, f"setblock {int(bx)} {int(by)} {int(bz)} water")
    pig = _mob(a, "kPig", f'summon pig {bx + 1.5} {by + 1} {bz} {{NoAI:1b,NoGravity:1b,Health:100f,attributes:[{{id:"minecraft:max_health",base:100d}}]}}')
    settle(a, b, ticks=3)
    assert _items_counted(b) == {}
    hits, mark = len(a.damage_events), len(a.entity_log)
    press()
    settle(a, b, ticks=14)
    b.send_together(("player_action", varint(6) + mc.pack_block_pos(0, 0, 0) + b"\x00" + varint(0)),      # RELEASE_USE_ITEM
                    ("set_carried_item", struct.pack(">h", 1)))
    settle(a, b, ticks=4)
    assert [e[0] for e in a.damage_events[hits:]] == [pig.id], a.damage_events[hits:]
    assert _items_counted(b) == {"used/trident": 2, "broken/trident": 1}
    assert ("entity_event", idb, 47) in [e[:3] for e in a.entity_log[mark:]], a.entity_log[mark:]
    assert server_menu(b)[36] is None
