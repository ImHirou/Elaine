# SPDX-License-Identifier: GPL-3.0-or-later
# What is counted, and what an advancement is told, of what a player does to blocks: the awardStat and CriteriaTriggers calls of
# net.minecraft.world.level.block, their block entities, CauldronInteractions (docs/conventions/records.md, "What blocks say").

SB_AT = (8, -60, 11)        # three blocks south of Alice: what drops there is not picked up
SB_BY_ITSELF = {"play_time", "total_world_time", "time_since_death", "time_since_rest", "sneak_time", "jump", "leave_game"}


def _sb_done(c: Client, name: str) -> bool:
    """Has she this advancement? (One her client was never shown she has not.)"""
    full = "minecraft:" + name
    return full in c.advancements and c.advancement_done(full)


def _sb_counted(c: Client) -> dict:
    """What her statistics have more of than when she last asked - but for what a player's own ticks and ways count, and for what she
    picks up: a candle off a cake, a book out of a lectern roll as they like."""
    was = dict(c.stats)
    c.ask_stats()
    own = lambda k: k.startswith("picked_up/") or k.startswith("custom/") and (k.endswith("_one_cm") or k.split(":", 1)[1] in SB_BY_ITSELF)      # noqa: E731
    return {k: v - was.get(k, 0) for k, v in c.stats.items() if v != was.get(k, 0) and not own(k)}


def _sb_quiet(c: Client) -> None:
    """Nobody is told in the chat who has made what advancement; and what was counted so far is known."""
    run_command(c, "gamerule show_advancement_messages false")
    _sb_counted(c)


def _sb_seen(*clients: Client) -> None:
    """settle(), of a place where blocks may change meanwhile: what the server has said of them is taken."""
    for c in clients:
        collect(c, ticks=4)


def _sb_start(srv: Server) -> tuple:
    a, put, hit, hold = block_start(srv)
    _sb_quiet(a)
    return a, put, hit, hold


def _sb_custom(name: str) -> dict:
    return {"custom/minecraft:" + name: 1}


def _sb_used(item: str, *custom: str) -> dict:
    out = {"used/minecraft:" + item: 1}
    for name in custom:
        out |= _sb_custom(name)
    return out


@test()
def sites_blocks_a_menu_is_counted_as_it_is_opened(srv: Server):
    """Every block whose menu is counted (`player.openMenu(...); player.awardStat(...)`), by its own name: a trapped chest by another
    than a chest; a crafter and an enchanting table by none. One that is locked shows nothing and is counted all the same; a chest with
    a stone on it is not."""
    a, put, hit, hold = _sb_start(srv)
    hold(8)
    book = 'lectern[has_book=true]{Book:{id:"minecraft:writable_book",count:1}}'
    for block, stat in (("crafting_table", "interact_with_crafting_table"), ("furnace", "interact_with_furnace"),
                        ("smoker", "interact_with_smoker"), ("blast_furnace", "interact_with_blast_furnace"),
                        ("stonecutter", "interact_with_stonecutter"), ("loom", "interact_with_loom"), ("grindstone", "interact_with_grindstone"),
                        ("smithing_table", "interact_with_smithing_table"), ("cartography_table", "interact_with_cartography_table"),
                        ("anvil", "interact_with_anvil"), ("brewing_stand", "interact_with_brewingstand"), ("beacon", "interact_with_beacon"),
                        ("hopper", "inspect_hopper"), ("dropper", "inspect_dropper"), ("dispenser", "inspect_dispenser"), ("barrel", "open_barrel"),
                        ("chest", "open_chest"), ("copper_chest", "open_chest"), ("trapped_chest", "trigger_trapped_chest"),
                        ("ender_chest", "open_enderchest"), ("red_shulker_box", "open_shulker_box"), (book, "interact_with_lectern"),
                        ("crafter", None), ("enchanting_table", None)):
        put(SB_AT, block)
        hit(SB_AT)
        assert a.window, f"{block} opened nothing"
        got = _sb_counted(a)
        assert got == (_sb_custom(stat) if stat else {}), (block, got)
        close_window(a)
        put(SB_AT, "air")

    # Locked: the click rattles.
    for block, stat in (("chest", "open_chest"), ("barrel", "open_barrel"), ("furnace", "interact_with_furnace"), ("hopper", "inspect_hopper"),
                        ("brewing_stand", "interact_with_brewingstand"), ("beacon", "interact_with_beacon")):
        put(SB_AT, block + '{lock:{items:"minecraft:stick"}}')
        hit(SB_AT)
        assert a.window is None, block
        got = _sb_counted(a)
        assert got == _sb_custom(stat), (block, got)
        put(SB_AT, "air")

    # A chest that cannot open, and a lectern without a book.
    put(SB_AT, "chest")
    put((SB_AT[0], SB_AT[1] + 1, SB_AT[2]), "stone")
    hit(SB_AT, 2, cursor=(0.5, 0.5, 0.0))
    assert a.window is None and _sb_counted(a) == {}
    put((SB_AT[0], SB_AT[1] + 1, SB_AT[2]), "air")
    put(SB_AT, "lectern")
    hit(SB_AT)
    assert a.window is None and _sb_counted(a) == {}


@test()
def sites_blocks_who_watches_opens_a_menu_and_counts_nothing(srv: Server):
    """ServerPlayerGameMode.useItemOn, of a spectator: whatever block has a menu (getMenuProvider) shows it, whichever hand clicked and
    whether they sneak or not, and nothing is counted. A block that has none - an ender chest, a lectern without a book - is asked
    nothing more: the book in a spectator's hand is not put on it."""
    a, put, hit, hold = _sb_start(srv)
    hold(0, "kWritableBook", 1)
    change_mode(a, "gamemode spectator")
    for block in ("chest", "trapped_chest", "barrel", "red_shulker_box", "furnace", "smoker", "blast_furnace", "brewing_stand", "hopper",
                  "dropper", "dispenser", "crafter", "crafting_table", "anvil", "stonecutter", "loom", "grindstone", "smithing_table",
                  "cartography_table", "enchanting_table", "beacon", 'lectern[has_book=true]{Book:{id:"minecraft:writable_book",count:1}}'):
        put(SB_AT, "air")
        put(SB_AT, block)
        hit(SB_AT)
        assert a.window, f"{block} opened nothing to who watches"
        close_window(a)
    for block in ("ender_chest", "lectern"):
        was = put(SB_AT, block)[SB_AT]
        assert hit(SB_AT).get(SB_AT) == was and a.window is None, block        # (a click is answered with what is there)
    assert server_menu(a)[36] == plain("kWritableBook", 1), "the book is a spectator's still"
    put(SB_AT, "barrel")
    a.send("player_input", bytes([0x20]))
    for hand in (0, 1):
        hit(SB_AT, hand=hand)
        assert a.window, f"sneaking, with a book in the hand: hand {hand}"
        close_window(a)
    got = _sb_counted(a)
    assert got == {}, got


@test()
def sites_blocks_what_a_block_takes_is_counted(srv: Server):
    """What is put into a block, or used on it, by the block's own word: most count the item, a flower pot, a campfire, a cake, a note
    block and a bell what was done - and nothing is counted where the block did nothing with it, nor twice."""
    a, put, hit, hold = _sb_start(srv)
    south, north = dict(face=3, cursor=(0.5, 0.5, 1.0)), dict(face=2, cursor=(0.5, 0.5, 0.0))

    def on(block: str, item: str, expected: dict, **how) -> None:
        """A click with an item - "": an empty hand - on a block that is set for it - "": on what is there."""
        if block:
            put(SB_AT, "air")
            put(SB_AT, block)
        if item:
            hold(0, item, 1)
        else:
            hold(8)
        hit(SB_AT, **how)
        got = _sb_counted(a)
        assert got == expected, (block, item, got, expected)

    # A composter takes the first for certain; from a ready one the bone meal is taken, whatever is in the hand.
    on("composter", "kWheatSeeds", _sb_used("wheat_seeds"))
    on("composter[level=8]", "kWheatSeeds", {})
    on("flower_pot", "kPoppy", _sb_custom("pot_flower"))
    on("", "kPoppy", {})
    on("decorated_pot", "kStick", _sb_used("stick"))
    on("", "kStone", {})
    on("chiseled_bookshelf[facing=north]", "kBook", _sb_used("book"), face=2, cursor=(0.9, 0.9, 0.0))
    on("", "", {}, face=2, cursor=(0.9, 0.9, 0.0))
    on("campfire", "kBeef", _sb_custom("interact_with_campfire"))
    for _ in range(3):
        on("", "kBeef", _sb_custom("interact_with_campfire"))
    on("", "kBeef", {})
    # A candle on a whole cake; the cake under it is eaten, and the candle falls off; a bitten one takes no candle, and is eaten.
    on("cake", "kCandle", _sb_used("candle"))
    on("", "", _sb_custom("eat_cake_slice"), face=2, cursor=(0.5, 0.2, 0.0625))
    on("", "kCandle", _sb_custom("eat_cake_slice"))
    on("pumpkin", "kShears", _sb_used("shears"), **south)
    on("beehive[honey_level=5]", "kShears", _sb_used("shears"), **south)
    on("beehive[honey_level=5]", "kGlassBottle", _sb_used("glass_bottle"), **south)
    on("beehive[honey_level=4]", "kShears", {}, **south)
    on("note_block", "", _sb_custom("tune_noteblock"))
    on("bell[attachment=floor,facing=north]", "", _sb_custom("bell_ring"), **north)
    on("", "", {})                                      # (its top is no side)
    on("respawn_anchor", "kGlowstone", {})              # (RespawnAnchorBlock counts nothing)
    line = '["a","","",""]'
    sign = f"oak_sign{{front_text:{{messages:{line}}},back_text:{{messages:{line}}}}}"
    on(sign, "kRedDye", _sb_used("red_dye"))
    on("", "kHoneycomb", _sb_used("honeycomb"))
    on("", "kHoneycomb", {})                            # (it is waxed)
    # SignBlock.useItemOn, useWithoutItem: "player.mayBuild()". An adventurer dyes no sign, waxes none and writes on none.
    for item in ("kRedDye", "kHoneycomb"):
        put(SB_AT, "air")
        put(SB_AT, sign)
        hold(0, item, 1)
        was = block_data(srv, SB_AT)
        a.sign_editor = None
        change_mode(a, "gamemode adventure")
        hit(SB_AT)
        got = _sb_counted(a)
        assert got == {} and a.sign_editor is None and block_data(srv, SB_AT) == was, (item, got, a.sign_editor, was)
        change_mode(a, "gamemode creative")
        hit(SB_AT)
        assert _sb_counted(a) == _sb_used("red_dye" if item == "kRedDye" else "honeycomb") and block_data(srv, SB_AT) != was, item
    on("tnt", "kFlintAndSteel", _sb_used("flint_and_steel"))
    run_command(a, "kill @e[type=tnt]")

    # BlockBehaviour.attack: a note block that somebody begins to break is played - by who is not creative, who breaks it at once.
    put(SB_AT, "note_block")
    hold(8)
    change_mode(a, "gamemode survival")
    _sb_counted(a)
    dig(a, SB_AT, 900, START_DESTROY)
    dig(a, SB_AT, 901, ABORT_DESTROY)
    collect(a)
    got = _sb_counted(a)
    assert got == _sb_custom("play_noteblock"), got


@test()
def sites_blocks_a_vault_counts_its_key(srv: Server):
    """VaultBlockEntity.Server.tryInsertKey: the key it takes is counted as used; what is not its key is not, nor is a second one."""
    a, put, hit, hold = _sb_start(srv)
    assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
    front = dict(face=3, cursor=(0.5, 0.5, 1.0))
    put(SB_AT, "vault[facing=north]")
    step_game(a, 21)
    hold(0, "kStone", 1)
    hit(SB_AT, **front)
    assert _sb_counted(a) == {}
    hold(0, "kTrialKey", 1)
    hit(SB_AT, **front)
    got = _sb_counted(a)
    assert got == _sb_used("trial_key"), got
    hit(SB_AT, **front)         # (it is unlocking)
    assert _sb_counted(a) == {}


@test(gamemode="survival")
def sites_blocks_a_cauldron_counts_both_ways(srv: Server):
    """CauldronInteractions: what fills one is counted as that, what takes from it - or adds a bottle - as its use, and either with the
    item that was in the hand: of the last bottle of water that is poured onto water, air, for createFilledResult has emptied that stack
    before anybody asks what it was. Washing is counted by what was washed, and no item with it. What does nothing counts nothing."""
    a, put, take, hit = cauldron_start(srv)
    _sb_quiet(a)

    def does(expected: dict) -> None:
        hit(SB_AT)
        got = _sb_counted(a)
        assert got == expected, (got, expected)

    put(SB_AT, "cauldron")
    for bucket in ("water_bucket", "lava_bucket", "powder_snow_bucket"):
        take(bucket)
        assert _sb_counted(a) == {}
        does(_sb_used(bucket, "fill_cauldron"))
        does(_sb_used("bucket", "use_cauldron"))
    put(SB_AT, "water_cauldron[level=2]")
    take("bucket")
    does({})
    # A glass bottle takes a level, and what it is then - the one bottle in her hand - goes back onto the water...
    take("glass_bottle")
    does(_sb_used("glass_bottle", "use_cauldron"))
    does(_sb_used("air", "use_cauldron"))
    # ...and into an empty cauldron, where the item was asked for in time.
    put(SB_AT, "cauldron")
    take('potion[potion_contents={potion:"minecraft:water"}]')
    does(_sb_used("potion", "use_cauldron"))
    put(SB_AT, "water_cauldron[level=3]")
    take("leather_boots[dyed_color=255]")
    does(_sb_custom("clean_armor"))
    does({})                    # (they have no colour any more)
    take('white_banner[banner_patterns=[{pattern:"minecraft:creeper",color:"red"}]]')
    does(_sb_custom("clean_banner"))
    take("red_shulker_box")
    does(_sb_custom("clean_shulker_box"))
    # Lava goes into no cauldron under water.
    put(SB_AT, "cauldron")
    over = (SB_AT[0], SB_AT[1] + 1, SB_AT[2])
    for dx, dz in ((-1, 0), (1, 0), (0, -1), (0, 1)):
        put((over[0] + dx, over[1], over[2] + dz), "glass")
    put(over, "water")
    take("lava_bucket")
    does({})


@test()
def sites_blocks_who_breaks_a_block_has_mined_it(srv: Server):
    """Block.playerDestroy: a block is counted as mined by who gets something of it - with the tool it asks for, whether it drops or
    not -, a plant of two blocks once and by its own name (its drop is over by then, and is given for air); not by whose hand is no tool
    for it, and by no creative player, who counts nothing at all."""
    a, put, hit, hold = _sb_start(srv)
    seq = iter(range(100, 200))
    hold(0, "kWoodenPickaxe", 1)
    run_command(a, "gamerule block_drops false")
    run_command(a, "attribute @s minecraft:block_break_speed base set 1024")        # (whatever it begins to break is broken)

    def breaks(slot: int, expected: dict, *blocks: str) -> None:
        for dy, block in enumerate(blocks):
            put((SB_AT[0], SB_AT[1] + dy, SB_AT[2]), block)
        hold(slot)
        dig(a, SB_AT, next(seq))
        assert collect(a).get(SB_AT) == AIR, blocks
        got = _sb_counted(a)
        assert got == expected, (blocks, got, expected)

    breaks(0, {}, "stone")
    change_mode(a, "gamemode survival")
    breaks(0, {"mined/minecraft:stone": 1} | _sb_used("wooden_pickaxe"), "stone")
    breaks(8, {}, "stone")
    breaks(8, {"mined/minecraft:dirt": 1}, "dirt")
    breaks(8, {"mined/minecraft:sunflower": 1}, "sunflower[half=lower]", "sunflower[half=upper]")


@test()
def sites_blocks_a_nest_taken_with_its_bees(srv: Server):
    """BeehiveBlock.playerDestroy, "Total Beelocation": a nest with three bees in it, by a tool that keeps them in. With one that does
    not they are out before they are counted."""
    a, put, hit, hold = _sb_start(srv)
    TOTAL = "husbandry/silk_touch_nest"
    bee = '{entity_data:{id:"minecraft:bee"},min_ticks_in_hive:600,ticks_in_hive:0}'
    assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
    hold(0, "kIronAxe", 1)
    give_stack(a, 37, "kIronAxe", enchantments(silk_touch=1))
    run_command(a, "attribute @s minecraft:block_break_speed base set 1024")
    change_mode(a, "gamemode survival")
    for slot, bees, done in ((0, 3, False), (1, 2, False), (1, 3, True)):
        put(SB_AT, "bee_nest{bees:[" + ",".join([bee] * bees) + "]}")
        hold(slot)
        dig(a, SB_AT, 100 + slot + bees)
        assert collect(a).get(SB_AT) == AIR
        _sb_seen(a)
        assert _sb_done(a, TOTAL) == done, (slot, bees)
        got = _sb_counted(a)
        assert got == {"mined/minecraft:bee_nest": 1} | _sb_used("iron_axe"), got
        run_command(a, "kill @e[type=bee]")


@test()
def sites_blocks_a_shot_counts_for_who_shot_it(srv: Server):
    """TargetBlock.onProjectileHit, BellBlock.onProjectileHit: a target that is hit and a bell that is rung are their shooter's, a target
    that gives a signal already as well; nobody's arrow counts for nobody. From thirty blocks away and into the middle it is "Bullseye"."""
    a = srv.client()
    join(a, "Alice", view=4)
    a.send("player_loaded")
    _sb_seen(a)
    make_op(srv, a, "Alice")
    _sb_quiet(a)
    assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
    owner = ",Owner:[I;%d,%d,%d,%d]" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid("Alice")))

    def shot(at: tuple, whose: str, along: str = "x") -> dict:
        x, y, z = at[0] + (-0.5 if along == "x" else 0.5), at[1] + 0.5, at[2] + (0.5 if along == "x" else -0.5)
        run_command(a, f"summon arrow {x} {y} {z} {{Motion:[{'1.0d,0.0d,0.0d' if along == 'x' else '0.0d,0.0d,1.0d'}]{whose}}}")
        step_game(a, 1)
        return _sb_counted(a)

    near, far, bell = (12, -60, 11), (42, -60, 8), (5, -60, 12)
    setblock(a, near, "target")
    assert shot(near, "") == {}
    step_game(a, 25)
    assert shot(near, owner) == _sb_custom("target_hit")
    assert shot(near, owner) == _sb_custom("target_hit"), "one that is lit already"
    _sb_seen(a)
    assert not _sb_done(a, "adventure/bullseye")
    setblock(a, bell, "bell[attachment=floor,facing=north]")
    assert shot(bell, "", "z") == {}
    run_command(a, "kill @e[type=arrow]")
    assert shot(bell, owner, "z") == _sb_custom("bell_ring")
    # Thirty-three blocks away from her.
    setblock(a, far, "target")
    assert shot(far, owner) == _sb_custom("target_hit")
    _sb_seen(a)
    assert _sb_done(a, "adventure/bullseye")


@test()
def sites_blocks_who_is_near_has_summoned_it(srv: Server):
    """CarvedPumpkinBlock.spawnGolemInWorld, WitherSkullBlock.checkSpawn: everybody whose box is within five blocks of the golem's has
    built it, whoever set the last block, and nobody else; and a wither Bob as well, who stands twelve blocks from it (how
    far that goes - fifty blocks - is not asked here). One that a command summons is nobody's."""
    a, b, _, _ = hurt_start(srv)
    _sb_quiet(a)
    GOLEM, WITHER = "adventure/summon_iron_golem", "nether/summon_wither"
    assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
    b.go(8.5, -60.0, 1.5)
    _sb_seen(a, b)

    def put(pos: tuple, what: str) -> dict:
        return setblock(a, pos, what)

    run_command(a, "summon iron_golem 8.5 -60 11.5")
    _sb_seen(a, b)
    assert not _sb_done(a, GOLEM)
    run_command(a, "kill @e[type=iron_golem]")
    step_game(a, 22)
    for x, y in ((8, -60), (7, -59), (8, -59), (9, -59)):
        put((x, y, 13), "iron_block")
    put((8, -58, 13), "carved_pumpkin")
    _sb_seen(a, b)
    assert _sb_done(a, GOLEM) and not _sb_done(b, GOLEM), "Alice is four blocks off, Bob eleven"
    run_command(a, "kill @e[type=iron_golem]")
    step_game(a, 22)

    for x, y in ((8, -60), (7, -59), (8, -59), (9, -59)):
        put((x, y, 13), "soul_sand")
    for x in (7, 8):
        put((x, -58, 13), "wither_skeleton_skull")
    assert not of_type(a, "kWither")
    give(a, 36, I["kWitherSkeletonSkull"], 1)
    hold(a, 0)
    a.go(9.5, -60.0, 10.5)
    _sb_seen(a, b)
    click(a, (9, -59, 13), 1, 1)
    collect(a)
    _sb_seen(a, b)
    assert of_type(a, "kWither") and _sb_done(a, WITHER) and _sb_done(b, WITHER)


@test()
def sites_blocks_a_beacon_that_begins_to_shine(srv: Server):
    """BeaconBlockEntity.tick: whoever is about a beacon as it begins to have levels has built it - ten blocks to a side -, and one of four
    levels is the whole of it."""
    a, b, _, _ = hurt_start(srv)
    _sb_quiet(a)
    ONE, FOUR = "nether/create_beacon", "nether/create_full_beacon"
    assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
    b.go(8.5, -60.0, 1.5)
    run_command(a, "fill 7 -60 11 9 -60 13 iron_block")
    setblock(a, (8, -59, 12), "beacon")
    _sb_seen(a, b)
    assert not _sb_done(a, ONE)
    step_game(a, 81)
    _sb_seen(a, b)
    assert _sb_done(a, ONE) and not _sb_done(a, FOUR) and not _sb_done(b, ONE), "Alice is four blocks off, Bob ten and a half"
    run_command(a, "tp @s 3.5 -60 13.5")
    for level, y in ((4, -60), (3, -59), (2, -58), (1, -57)):
        run_command(a, f"fill {8 - level} {y} {20 - level} {8 + level} {y} {20 + level} iron_block")
    setblock(a, (8, -56, 20), "beacon")
    step_game(a, 81)
    _sb_seen(a, b)
    assert _sb_done(a, FOUR) and not _sb_done(b, FOUR)


@test()
def sites_blocks_who_lies_down_has_slept(srv: Server):
    """ServerPlayer.startSleepInBed: a night in a bed is counted, in one of straw by another name - and only where one may come back to it,
    which straw is not, is it "Sweet Dreams". By day, when nobody lies down, nothing is."""
    a, put, hit, hold = _sb_start(srv)
    DREAMS = "adventure/sleep_in_bed"
    foot, head = (8, -60, 10), (8, -60, 11)
    hold(8)

    def lies(seq: int) -> tuple:
        """What a click on the bed counts, and whether it put her into it."""
        moved: list = []
        click(a, foot, 1, seq, cursor=(0.5, 0.5, 0.5))
        collect(a, 4, teleports=moved)
        return _sb_counted(a), bool(moved)

    def rises() -> None:
        a.send("player_command", varint(a.entity_id) + varint(0) + varint(0))       # STOP_SLEEPING
        collect(a, 4, teleports=[])

    for n, (kind, stat, dreams) in enumerate((("straw_bed", "sleep_in_straw_bed", False), ("red_bed", "sleep_in_bed", True))):
        put(foot, f"{kind}[facing=south,part=foot]")
        put(head, f"{kind}[facing=south,part=head]")
        run_command(a, "time set noon")
        assert lies(10 * n + 1) == ({}, False), kind
        run_command(a, "time set midnight")
        got = lies(10 * n + 2)
        assert got == (_sb_custom(stat), True), (kind, got)
        rises()
        assert _sb_done(a, DREAMS) == dreams, kind


@test()
def sites_blocks_who_sneaks_by_a_sensor(srv: Server):
    """VibrationSystem.User.isValidVibration, "Sneak 100": who does something carefully within reach of a sensor that would have heard it.
    Not where there is none, nor by one to which something is on its way already ("getCurrentVibration() != null"), nor aloud."""
    a, put, hit, hold, told = ears_start(srv)
    _sb_quiet(a)
    SNEAK = "adventure/avoid_vibration"
    x, y, z = SPAWN

    def jumps(sneaks: bool) -> bool:
        a.send("player_input", bytes([0x20 if sneaks else 0]))
        for dy in (1.0, 0.0):
            a.send("move_player_pos", struct.pack(">dddB", x, y + dy, z, dy == 0.0))
        collect(a)
        assert [e[0] for e in told("HitGround")] == ["HitGround"]
        _sb_seen(a)
        return _sb_done(a, SNEAK)

    told()
    # (Nobody is told of an event where nobody could hear it: a shrieker at her other side does not mind who sneaks.)
    put((8, -60, 4), "sculk_shrieker")
    assert not jumps(True)
    put((8, -60, 4), "air")
    put((8, -60, 13), "sculk_sensor")
    assert not jumps(False)
    step_game(a, 1)             # (that is on its way to it now)
    assert not jumps(True)
    step_game(a, 50)
    assert jumps(True)


@test()
def sites_blocks_a_kill_beside_a_catalyst(srv: Server):
    """SculkCatalystBlockEntity.CatalystListener.tryAwardItSpreadsAdvancement, "It Spreads": who hurt it last, of what dies near a
    catalyst and would have left experience. What a command kills is nobody's, and so is what dies out of its reach."""
    a, put, hit, hold = _sb_start(srv)
    SPREADS = "adventure/kill_mob_near_sculk_catalyst"
    assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
    hold(8)

    def dies(by_hand: bool) -> bool:
        run_command(a, f"summon pig 8.5 -60 10.5 {{Health:1f,{NO_SPEED}}}")
        (pig,) = of_type(a, "kPig")
        if by_hand:
            a.send_together(("attack", varint(pig)), ("punch",))
            collect(a)
        else:
            run_command(a, "kill @e[type=pig]")
        _sb_seen(a)
        step_game(a, 22)
        assert not of_type(a, "kPig")
        return _sb_done(a, SPREADS)

    put((8, -60, 20), "sculk_catalyst")
    assert not dies(by_hand=True), "ten blocks away"
    put((8, -60, 14), "sculk_catalyst")
    assert not dies(by_hand=False)
    assert dies(by_hand=True)


@test()
def sites_blocks_what_a_player_is_in(srv: Server):
    """ServerPlayer.onInsideBlock: who has been in a gateway of the end - it leads nowhere here - has its advancement; who stands beside it
    has not, nor who watches from inside it. Who has been in water knows how to make boats (eleven recipes: ten boats and a raft)."""
    a, put, hit, hold = _sb_start(srv)
    GATEWAY = "end/enter_end_gateway"
    feet = (8, -60, 8)
    put((8, -60, 10), "end_gateway{Age:300L}")
    collect(a, ticks=5)
    assert not _sb_done(a, GATEWAY)
    change_mode(a, "gamemode spectator")
    put(feet, "end_gateway{Age:300L}")
    collect(a, ticks=5)
    assert not _sb_done(a, GATEWAY)
    change_mode(a, "gamemode creative")
    until(a, lambda _: _sb_done(a, GATEWAY), ticks=20)
    put(feet, "air")
    collect(a, ticks=5)
    knew = set(a.book)
    put(feet, "water")
    until(a, lambda _: len(set(a.book) - knew) >= 11, ticks=20)
    assert len(set(a.book) - knew) == 11, [a.book[i] for i in set(a.book) - knew]


@test()
def sites_blocks_who_slides_down_honey(srv: Server):
    """HoneyBlock.maybeDoSlideAchievement, "Sticky Situation": who falls along the side of a honey block, while the game's time is a
    multiple of twenty - it stands here, and players go on. Not who falls a hand's breadth away from it, nor at any other time. (She
    hangs where her client says; what falls is the server's body of her.)"""
    a, put, hit, hold = _sb_start(srv)
    STICKY = "adventure/honey_block_slide"
    run_command(a, "fill 8 -60 11 8 -50 11 honey_block")
    beside = 11.5 - (0.4375 + 0.3)

    def hangs(z: float) -> None:
        run_command(a, f"tp @s 8.5 -54 {z}")
        a.send("move_player_pos", struct.pack(">dddB", 8.5, -54.0, z, 0))      # (not on the ground)

    def past() -> int:
        """How far the game's time is past a multiple of twenty."""
        (said,) = run_command(a, "time query gametime")["said"]
        return int(said["with"][0]) % 20

    assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
    step_game(a, 20 - past())
    assert past() == 0
    hangs(beside - 0.25)
    collect(a, ticks=20)
    assert not _sb_done(a, STICKY), "beside it"
    step_game(a, 1)
    hangs(beside)
    collect(a, ticks=20)
    assert past() == 1 and not _sb_done(a, STICKY), "a tick later"
    step_game(a, 19)
    until(a, lambda _: _sb_done(a, STICKY), ticks=20)


@test()
def sites_blocks_who_is_dying_slides_down_nothing(srv: Server):
    """Entity.checkInsideBlocks: "if (!isAlive()) return false". Who has died falls on for the twenty ticks that takes, and honey that is
    beside it then is not slid down - the game stands at a multiple of twenty, where who lives has the advancement in a tick or two."""
    a, put, hit, hold = _sb_start(srv)
    assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
    (said,) = run_command(a, "time query gametime")["said"]
    step_game(a, 20 - int(said["with"][0]) % 20)
    beside = 11.5 - (0.4375 + 0.3)
    run_command(a, f"tp @s 8.5 -54 {beside}")
    a.send("move_player_pos", struct.pack(">dddB", 8.5, -54.0, beside, 0))      # (not on the ground)
    collect(a)
    run_command(a, "kill @s", ticks=2)
    assert a.health == 0.0, a.health
    srv.console("fill 8 -60 11 8 -50 11 honey_block")
    until(a, lambda blocks: (8, -54, 11) in blocks, ticks=10)
    collect(a, ticks=8)
    assert not _sb_done(a, "adventure/honey_block_slide")


@test()
def sites_blocks_who_brushes_a_table_out(srv: Server):
    """BrushableBlockEntity.unpackLootTable: the first stroke draws the stack, and says from which table (GENERATE_LOOT) - which is one
    half of "Respecting the Remnants". Sand that holds a stack and names none says nothing."""
    a, put, hit, hold = _sb_start(srv)
    remnants = lambda: a.advancements["minecraft:adventure/salvage_sherd"]["criteria"]     # noqa: E731
    # (A client is shown what is no further than two steps from one that is done.)
    run_command(a, "advancement grant @s only minecraft:adventure/root")
    give(a, 36, I["kBrush"], 1)
    hold(0)
    _sb_seen(a)

    def brushed(block: str) -> None:
        dusted = mc.BLOCK["kSuspiciousGravel" if block.startswith("suspicious_gravel") else "kSuspiciousSand"] + 1
        put(SB_AT, "air")
        put(SB_AT, block)
        look(a, 0.0, math.degrees(math.atan2(1.12, 2.5)))
        click(a, SB_AT, 2, brushed.seq, cursor=(0.5, 0.5, 0.0))
        brushed.seq += 1
        until(a, lambda blocks: blocks.get(SB_AT) == dusted, ticks=100)
        a.send("player_action", varint(6) + mc.pack_block_pos(0, 0, 0) + b"\x00" + varint(0))      # RELEASE_USE_ITEM
        _sb_seen(a)
    brushed.seq = 1

    brushed('suspicious_sand{item:{id:"minecraft:diamond",count:1}}')
    assert not any(remnants().values()), remnants()
    brushed('suspicious_gravel{LootTable:"minecraft:archaeology/trail_ruins_common",LootTableSeed:7L}')
    assert {k for k, met in remnants().items() if met} == {"trail_ruins_common"}, remnants()


@test()
def sites_blocks_a_crafter_that_makes_a_crafter(srv: Server):
    """CrafterBlock.dispenseItem, "Crafters Crafting Crafters": whoever is within eight blocks and a half of a crafter that throws out what
    it made, by the recipe it made it by - Alice, and not Bob, who stands ten blocks from it. Another recipe is not that, and what goes
    into a chest nobody is told of."""
    a, b, _, _ = hurt_start(srv)
    _sb_quiet(a)
    b.go(8.5, -60.0, 21.5)
    _sb_seen(a, b)

    def put(pos: tuple, what: str) -> dict:
        return setblock(a, pos, what)

    CRAFTERS = "adventure/crafters_crafting_crafters"
    assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
    slot = lambda i, item: f'{{Slot:{i}b,id:"minecraft:{item}",count:1}}'      # noqa: E731
    crafter = ["iron_ingot", "iron_ingot", "iron_ingot", "iron_ingot", "crafting_table", "iron_ingot", "redstone", "dropper", "redstone"]
    signal, front = (SB_AT[0], SB_AT[1] + 1, SB_AT[2]), (SB_AT[0] + 1, SB_AT[1], SB_AT[2])

    def makes(grid: list, thrown: bool = True) -> bool:
        for pos in (signal, SB_AT):
            put(pos, "air")
        put(SB_AT, "crafter[orientation=east_up]{Items:[" + ",".join(slot(i, item) for i, item in enumerate(grid)) + "]}")
        run_command(a, "kill @e[type=item]")
        put(signal, "redstone_block")
        step_game(a, 5)
        _sb_seen(a, b)
        assert bool(of_type(a, "kItem")) == thrown, grid
        return _sb_done(a, CRAFTERS)

    assert not makes(["oak_log"])
    put(front, "chest")
    assert not makes(crafter, thrown=False)
    put(front, "air")
    assert makes(crafter) and not _sb_done(b, CRAFTERS)


@test(heavy=True, **END)
def sites_blocks_who_calls_the_dragon_back(srv: Server):
    """EnderDragonFight.setRespawnStage, "The End... Again...": whoever sees the bar of the fight as the dragon that four crystals call is
    there again. The crystals alone are not it."""
    a = srv.client()
    join(a, "Alice", view=4)
    a.send("player_loaded")
    _sb_seen(a)
    make_op(srv, a, "Alice")
    _sb_quiet(a)
    AGAIN = "end/respawn_dragon"
    foot = a_dead_end(srv, a)
    calls(a, foot)
    run_command(a, "tp @s 8.5 90 8.5")
    _sb_seen(a)
    assert not _sb_done(a, AGAIN)
    let(a, lambda: _sb_done(a, AGAIN))
    let(a, lambda: bool(of_type(a, "kEnderDragon")), ticks=20)      # (what is new in the world is shown a loop later)
