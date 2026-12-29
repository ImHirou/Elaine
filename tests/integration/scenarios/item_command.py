# SPDX-License-Identifier: GPL-3.0-or-later
# /item (ItemCommands), and with it the slots of everybody who has any: Entity.getSlot of each class that has one, a container's
# (src/server/items/slots.cpp). What its arguments are read as, and what a modifier makes of a stack, is
# tests/unit/item_command_test.cpp's; the same lines are compared with a vanilla server by tools/vanilla/command_probe.py (`item`).


def _item_words(m) -> str:
    """What a command answers, in words: its key without "commands.item.", and each argument - a stack as "stone*5", an entity by
    its type or its name -; a failure with a "!" in front."""
    if not isinstance(m, dict):
        return str(m)
    if m.get("color") == "red" and m.get("extra") and not m.get("text"):
        return "! " + _item_words(m["extra"][0])
    key = m.get("translate", "")
    if key == "chat.square_brackets":
        of = m.get("hover_event")
        return "nothing" if not of else of["id"].split(":")[1] + (f"*{of['count']}" if of.get("count", 1) != 1 else "")
    if key.startswith("entity.minecraft."):
        return key.split(".")[2]
    if key:
        return " ".join([key.removeprefix("commands.item.")] + [_item_words(w) for w in m.get("with", [])])
    return shown(m)


def _item(a: Client, line: str) -> str:
    """What `/item <line>` answers. (One that cannot be read has a second message, with the place of the mistake: left out.)"""
    said = run_command(a, "item " + line)["said"]
    assert len(said) in (1, 2), (line, said)
    return _item_words(said[0])


@test()
def item_puts_stacks_into_a_players_slots(srv: Server):
    """/item replace, fill and override ... with: every name of a player's slots, and what each of the three does with one stack and
    many slots; what is worn where it does not belong is refused, and what is no slot of a player's is none. Its client is told
    of each (containerMenu.broadcastChanges), its own crafting grid makes what it makes."""
    a = wet_start(srv)
    alice = player_name("Alice")
    assert run_command(a, "item replace entity @s weapon.mainhand with stone 5")["said"] == [
        tr("commands.item.entity.replace.success.single.known_item", 1, alice, item_name("stone", 5, block=True))]
    assert a.slots[36] == plain("kStone", 5) and server_menu(a)[36] == plain("kStone", 5), a.slots[36]
    ok = "entity.replace.success.single.known_item"
    # Once: the first of them. Over and over: all. And with nothing behind it: the others are emptied, and count.
    assert _item(a, "fill entity @s hotbar.* with apple 2") == f"{ok} 9 Alice apple*2"
    assert a.slots[36:45] == [plain("kApple", 2)] * 9, a.slots[36:45]
    assert _item(a, "replace entity @s hotbar.* with dirt") == f"{ok} 1 Alice dirt"
    assert a.slots[36:38] == [plain("kDirt"), plain("kApple", 2)]
    assert _item(a, "override entity @s hotbar.* with diamond") == f"{ok} 9 Alice diamond"
    assert a.slots[36:45] == [plain("kDiamond")] + [None] * 8, a.slots[36:45]
    # (The menu has the hotbar behind the rest: slot 9 of the inventory is its ninth, the first of the hotbar its thirty-sixth.)
    for name, at in (("container.0", 36), ("contents", 36), ("hotbar.8", 44), ("container.9", 9), ("inventory.0", 9),
                     ("container.35", 35), ("inventory.26", 35), ("weapon.offhand", 45), ("armor.head", 5)):
        assert _item(a, f"replace entity @s {name} with stone 3") == f"{ok} 1 Alice stone*3", name
        assert a.slots[at] == plain("kStone", 3), (name, a.slots[at])
        assert _item(a, f"replace entity @s {name} with air") == f"{ok} 1 Alice nothing", name
        assert a.slots[at] is None, (name, a.slots[at])
    # On the head anything; on the chest what is made for it.
    assert _item(a, "replace entity @s armor.chest with stone") == "! target.failed.known_item 1 minecraft:stone"
    assert _item(a, "replace entity @s armor.chest with iron_boots 1") == "! target.failed.known_item 1 minecraft:iron_boots"
    assert _item(a, "replace entity @s armor.chest with iron_chestplate") == f"{ok} 1 Alice iron_chestplate"
    assert _item(a, "replace entity @s armor.feet with iron_boots") == f"{ok} 1 Alice iron_boots"
    assert (a.slots[6], a.slots[8]) == (plain("kIronChestplate"), plain("kIronBoots")), a.slots[5:9]
    assert mc.SOUND["kItemArmorEquipIron"] in [name for name, *_ in a.sounds], a.sounds
    # The cursor, and the grid of its own menu: a log there makes four planks.
    assert _item(a, "replace entity @s player.cursor with bone 2") == f"{ok} 1 Alice bone*2"
    assert a.cursor == plain("kBone", 2)
    assert _item(a, "replace entity @s player.cursor with air") == f"{ok} 1 Alice nothing" and a.cursor is None
    assert _item(a, "replace entity @s player.crafting.0 with oak_log") == f"{ok} 1 Alice oak_log"
    assert a.slots[:2] == [plain("kOakPlanks", 4), plain("kOakLog")], a.slots[:5]
    assert _item(a, "replace entity @s player.crafting.0 with air") == f"{ok} 1 Alice nothing"
    assert a.slots[:2] == [None, None], a.slots[:5]
    # An ender chest's are the player's, seen or not - and seen, where one is open.
    assert _item(a, "replace entity @s enderchest.26 with stone 64") == f"{ok} 1 Alice stone*64"
    at = (int(SPAWN[0]) + 2, int(SPAWN[1]), int(SPAWN[2]))
    run_command(a, f"setblock {at[0]} {at[1]} {at[2]} ender_chest")
    click(a, at, 1, seq=1)
    collect(a)
    assert a.window and a.window["slots"][:27] == [None] * 26 + [plain("kStone", 64)], a.window
    assert _item(a, "replace entity @s enderchest.0 with dirt") == f"{ok} 1 Alice dirt"
    assert a.window["slots"][0] == plain("kDirt"), a.window["slots"][:27]
    close_window(a)
    settle(a)

    # ---- what is wrong, each as vanilla says it
    assert _item(a, "replace entity @s container.36 with stone") == "! target.no_such_slot container.36"
    assert _item(a, "replace entity @s horse.0 with stone") == f"{ok} 1 Alice stone"       # (500: its crafting grid's)
    assert _item(a, "replace entity @s horse.4 with stone") == "! target.no_such_slot horse.4"
    assert _item(a, "replace entity @s mob.inventory.0 with stone") == "! target.no_such_slot mob.inventory.0"
    assert _item(a, "replace entity @s {type:empty} with stone") == "! target.no_such_slot.unnamed"
    assert _item(a, "replace entity @s weapon with stone 65") == "! arguments.item.overstacked minecraft:stone 64"
    assert _item(a, "replace entity Nobody weapon with stone") == "! argument.entity.notfound.entity"
    line = "item replace entity @s container.54 with stone"
    assert run_command(a, line)["said"] == [
        failure(tr("argument.resource_or_id.no_such_element", "minecraft:container.54", "minecraft:slot_source")), here(line, 35)]
    line = "item replace entity @s weapon with stone 100"
    assert run_command(a, line)["said"] == [failure(tr("argument.integer.big", 99, 100)), here(line, 41)]
    # The console may, and is told in its log.
    srv.console("item replace entity Alice weapon with dirt 7")
    srv.wait_log("Replaced 1 slot(s) on Alice with [Dirt]")
    settle(a)
    assert a.slots[36] == plain("kDirt", 7), a.slots[36]


@test()
def item_changes_what_an_open_screen_shows(srv: Server):
    """A command behind a screen's back: what it puts into the chest that is open, and into who looks into it, is told as the
    screen's own slots, each with the next state id - so that a click with the last one is a click and no resync. A donkey whose
    chest is taken off has another inventory than its screen (AbstractMountInventoryMenu.stillValid): that shuts."""
    a = wet_start(srv)
    b = srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    settle(a, b)
    said = run_command(b, "item replace entity @s weapon with stone")["said"]
    assert said[0] == failure(tr("command.unknown.command")), said                      # not an operator's
    x, y, z = (int(v) for v in SPAWN)
    ok = "entity.replace.success.single.known_item"
    at = f"{x + 2} {y} {z}"
    run_command(a, f"setblock {at} chest")
    click(a, (x + 2, y, z), 1, seq=1)
    collect(a)
    window, state, mark = a.window["id"], a.state_id, len(a.menu_log)
    assert _item(a, f"replace block {at} container.5 with stone 3") == f"block.replace.success.known_item 1 {at} stone*3"
    assert _item(a, "replace entity @s hotbar.2 with apple") == f"{ok} 1 Alice apple"
    assert _item(a, "replace entity @s player.cursor with bone") == f"{ok} 1 Alice bone"
    assert a.menu_log[mark:mark + 2] == [("container_set_slot", 5, plain("kStone", 3)), ("container_set_slot", 27 + 27 + 2, plain("kApple"))], \
        a.menu_log[mark:]
    assert a.window["id"] == window and a.cursor == plain("kBone") and a.state_id == state + 2, (a.window["id"], a.cursor, state, a.state_id)
    mark = len(a.menu_log)
    menu_click(a, 6, 0, PICKUP, changed={6: plain("kBone")[:2]}, carried=None)
    settle(a)
    assert a.menu_log[mark:] == [], a.menu_log[mark:]           # (it was what the client thought it was)
    assert _entity_tag_of_block(a, at, "Items[1].Slot") == "6b"
    a.window["slots"][6], a.cursor = plain("kBone"), None
    close_window(a)
    settle(a)

    donkey = _mob(a, "kDonkey", f"summon donkey {x + 2} {y} {z + 2} {{{NO_SPEED},Tame:1b,ChestedHorse:1b}}")
    it = "@e[type=donkey,limit=1]"
    window = _look_into(a, donkey)
    assert window and window["columns"] == 5, window
    assert _item(a, f"replace entity {it} horse.3 with stone 9") == f"{ok} 1 donkey stone*9"
    assert _item(a, f"replace entity {it} saddle with saddle") == f"{ok} 1 donkey saddle"
    assert (a.window["slots"][2 + 3], a.window["slots"][0]) == (plain("kStone", 9), plain("kSaddle")), a.window["slots"][:17]
    mark = len(a.menu_log)
    assert _item(a, f"replace entity {it} horse.chest with air") == f"{ok} 1 donkey nothing"
    settle(a)
    assert a.window is None and "container_close" in [m[0] for m in a.menu_log[mark:]], a.menu_log[mark:]
    assert _item(a, f"replace entity {it} horse.0 with stone") == "! target.no_such_slot horse.0"


@test()
def item_gives_nobody_more_than_a_client_may_hold(srv: Server):
    """A stack may be a mebibyte: a player is given of such as many as /give would give it (Game::may_carry) - what goes into none of
    its slots is not told as if it did. Nor does a stack hold more than that: what did not go in is not counted."""
    a = wet_start(srv)
    run_command(a, "item replace entity @s weapon with shulker_box")
    within = '{type:contents,component:container,slot_source:{type:slot_range,slots:"weapon"}}'
    ok = "entity.replace.success.single"
    big = 'stone[custom_data={a:"' + "x" * 3900 + '"}]'          # 256 of them are a little less than a mebibyte
    assert _item(a, f"fill entity @s {within} with {big}") == f"{ok}.known_item 256 Alice stone"
    assert _item(a, f"fill entity @s container.* from entity @s weapon") == f"{ok} 8 Alice"
    assert _item(a, "replace entity @s enderchest.0 from entity @s weapon") == "! target.failed"
    # A stack within a stack: two of those do not go into one.
    run_command(a, "item replace entity @s hotbar.8 with crossbow")
    within = '{type:contents,component:charged_projectiles,slot_source:{type:slot_range,slots:"hotbar.8"}}'
    assert _item(a, f"fill entity @s {within} from entity @s weapon") == "! target.failed"
    assert a.slots[44] == plain("kCrossbow"), a.slots[44]


@test()
def item_copies_from_whom_it_names(srv: Server):
    """/item ... from: copies of what lies there - nothing is taken -, of all the slots it names and of everybody it names, in their
    order; an empty slot is a stack like any other. What a modifier makes of them is what comes. A place that holds nothing, slots
    that are not there and a chunk nobody has are told apart."""
    a = wet_start(srv)
    x, y, z = SPAWN
    x, z = int(x) + 2, int(z)
    chest = f"{x} {int(y)} {z}"
    run_command(a, f"setblock {chest} chest")
    ok = "entity.replace.success.single"
    assert _item(a, f"replace block {chest} container.0 with stone 5") == f"block.replace.success.known_item 1 {chest} stone*5"
    assert _item(a, f"replace block {chest} container.2 with apple") == f"block.replace.success.known_item 1 {chest} apple"
    assert _item(a, f"replace entity @s hotbar.* from block {chest} container.0") == f"{ok} 1 Alice"
    assert a.slots[36] == plain("kStone", 5)
    # All twenty-seven of the chest, the empty ones too: as many slots as the hotbar has take one.
    assert _item(a, "fill entity @s hotbar.* with bone") == "entity.replace.success.single.known_item 9 Alice bone"
    assert _item(a, f"replace entity @s hotbar.* from block {chest} container.*") == f"{ok} 9 Alice"
    assert a.slots[36:45] == [plain("kStone", 5), None, plain("kApple")] + [None] * 6, a.slots[36:45]
    # From somebody, back into the chest: with a modifier, and what is nothing after it is nothing.
    assert _item(a, f"replace block {chest} container.9 from entity @s weapon {{type:set_count,count:3,add:true}}") == f"block.replace.success 1 {chest}"
    assert _entity_tag_of_block(a, chest, "Items[{Slot:9b}].count") == "8"
    assert _item(a, f"replace block {chest} container.9 from entity @s weapon {{type:discard}}") == f"block.replace.success 1 {chest}"
    assert run_command(a, f"data get block {chest} Items[{{Slot:9b}}]")["said"][0]["extra"], "it is there still"
    # From several: two pigs' saddles, one behind the other; a slot source that filters.
    for i, worn in enumerate(("saddle", "")):
        run_command(a, f"summon pig {x + 2 + i} {y} {z + 2} {{{NO_SPEED}{',equipment:{saddle:{id:saddle}}' if worn else ''}}}")
    assert _item(a, "override entity @s hotbar.* from entity @e[type=pig] saddle") == f"{ok} 9 Alice"
    # From no slots at all: `override` puts nothing everywhere, the others have nothing to put.
    run_command(a, "item replace entity @s hotbar.3 with stone")
    assert _item(a, "fill entity @s hotbar.3 from entity @s {type:empty}") == "! source.no_such_slot.unnamed" and a.slots[39] == plain("kStone")
    assert _item(a, "override entity @s hotbar.3 from entity @s {type:empty}") == f"{ok} 1 Alice" and a.slots[39] is None, a.slots[39]
    assert sorted(a.slots[36:38], key=str) == sorted([plain("kSaddle"), None], key=str) and a.slots[38:45] == [None] * 7, a.slots[36:45]
    full = '{type:filtered,item_filter:{count:{min:1}},slot_source:{type:slot_range,slots:"container.*"}}'
    assert _item(a, f"fill entity @s hotbar.* from block {chest} {full}") == f"{ok} 9 Alice"
    assert a.slots[36:40] == [plain("kStone", 5), plain("kApple")] * 2, a.slots[36:45]

    # ---- what is wrong
    assert _item(a, f"replace entity @s weapon from block {x} {int(y)} {z + 1} contents") == f"! source.not_a_container {x} {int(y)} {z + 1}"
    assert _item(a, f"replace block {x} {int(y)} {z + 1} contents with stone") == f"! target.not_a_container {x} {int(y)} {z + 1}"
    assert _item(a, f"replace entity @s weapon from block {chest} container.27") == "! source.no_such_slot container.27"
    assert _item(a, f"replace block {chest} container.27 with stone") == "! target.no_such_slot container.27"
    assert _item(a, f"replace entity @s weapon from block {chest} {{type:empty}}") == "! source.no_such_slot.unnamed"
    assert _item(a, "replace entity @s weapon from entity Nobody weapon") == "! argument.entity.notfound.entity"
    assert _item(a, "replace entity @s weapon from block 100000 0 100000 contents") == "! argument.pos.unloaded"
    # (The target is looked for first, whether it holds anything last.)
    assert _item(a, f"replace block {x} {int(y)} {z + 1} contents from block {x} {int(y)} {z + 1} contents").startswith("! source.")
    assert _item(a, "replace entity Nobody weapon from block 100000 0 100000 contents") == "! argument.entity.notfound.entity"


def _entity_tag_of_block(a: Client, pos: str, path: str) -> str:
    got = run_command(a, f"data get block {pos} {path}")["said"]
    assert len(got) == 1 and got[0].get("translate") == "commands.data.block.query", got
    return shown(got[0]["with"][-1])


@test()
def item_reaches_every_block_that_holds_stacks(srv: Server):
    """Container.getSlot, of each kind of block entity that is a Container: as many slots as it has and none behind them, and what
    setting one does - a jukebox plays, a bookshelf shows its book and passes over what is none, a crafter's slot is open again.
    What holds stacks and is no Container - an ender chest, a campfire, a lectern - is none here."""
    a = wet_start(srv)
    x, y, z = (int(v) for v in SPAWN)
    at = f"{x + 2} {y} {z}"
    done = "block.replace.success.known_item"
    for block, size in (("chest", 27), ("barrel", 27), ("shulker_box", 27), ("hopper", 5), ("dropper", 9), ("dispenser", 9), ("crafter", 9),
                        ("furnace", 3), ("smoker", 3), ("brewing_stand", 5), ("decorated_pot", 1), ("oak_shelf", 3)):
        run_command(a, f"setblock {at} air")
        run_command(a, f"setblock {at} {block}")
        last = f"container.{size - 1}"
        assert _item(a, f"replace block {at} {last} with stone 9") == f"{done} 1 {at} stone*9", block
        assert _item(a, f"replace block {at} container.{size} with stone") == f"! target.no_such_slot container.{size}", block
        assert _item(a, f"replace entity @s weapon from block {at} {last}") == "entity.replace.success.single 1 Alice", block
        assert a.slots[36] == plain("kStone", 9), (block, a.slots[36])
        assert _item(a, f"fill block {at} container.* with dirt") == f"{done} {size} {at} dirt", block
        assert _item(a, f"override block {at} container.* with air") == f"{done} {size} {at} nothing", block
        run_command(a, f"item replace entity @s weapon from block {at} {last}")
        assert a.slots[36] is None, block
    for block in ("ender_chest", "campfire", "lectern", "stone", "oak_sign"):
        run_command(a, f"setblock {at} air")
        run_command(a, f"setblock {at} {block}")
        assert _item(a, f"replace block {at} contents with stone") == f"! target.not_a_container {at}", block
    # Half of a double chest is what stands there.
    run_command(a, f"setblock {at} chest[facing=north,type=left]")
    run_command(a, f"setblock {x + 3} {y} {z} chest[facing=north,type=right]")
    assert _item(a, f"fill block {at} container.* with stone") == f"{done} 27 {at} stone"
    assert _item(a, f"replace entity @s weapon from block {x + 3} {y} {z} contents") == "entity.replace.success.single 1 Alice"
    assert a.slots[36] is None

    run_command(a, f"setblock {at} air")
    run_command(a, f"setblock {at} jukebox")
    pos, playing = (x + 2, y, z), mc.BLOCK["kJukebox"]
    got = run_command(a, f"item replace block {at} contents with music_disc_13")
    assert _item_words(got["said"][0]) == f"{done} 1 {at} music_disc_13" and pos in got["blocks"], got
    got = run_command(a, f"item replace block {at} contents with air")
    assert got["blocks"] == {pos: playing}, got        # (its default state: with no record)

    run_command(a, f"setblock {at} chiseled_bookshelf")
    got = run_command(a, f"item replace block {at} container.5 with book")
    assert _item_words(got["said"][0]) == f"{done} 1 {at} book" and pos in got["blocks"], got
    got = run_command(a, f"item replace block {at} container.4 with stone")     # (it says it did, and nothing is there)
    assert _item_words(got["said"][0]) == f"{done} 1 {at} stone" and not got["blocks"], got
    assert _entity_tag_of_block(a, at, "Items[0].Slot") == "5b"
    got = run_command(a, f"item replace block {at} container.5 with air")
    assert pos in got["blocks"], got


@test()
def item_reaches_what_an_entity_carries(srv: Server):
    """Entity.getSlot of each class that has one: what is worn and held of whatever lives; a donkey's chest, put on and taken off by
    its own slot - everybody sees that -, and the places in it; what a piglin, a pillager and a villager carry; a cart's and a boat's
    stacks; the one stack that a thing on the ground is, that a frame shows, that an arrow is picked up as, that a fireball is seen
    as."""
    a = wet_start(srv)
    x, y, z = SPAWN
    ok = "entity.replace.success.single.known_item"

    def one(kind: str, more: str = "", up: float = 0):
        """The one of its kind there is, two ticks old: what it is called as a target."""
        for _ in range(2):                                  # (and once more: what fell of the last one)
            run_command(a, "kill @e[type=!player]")
            step_game(a, 21)
        key = "k" + "".join(w.capitalize() for w in kind.split("_"))
        e = _mob(a, key, f"summon {kind} {x + 2} {y + up} {z + 2} {{{more}}}")
        step_game(a, 1)
        return e, f"@e[type={kind},limit=1]"

    donkey, it = one("donkey", f"{NO_SPEED},Tame:1b")
    assert _item(a, f"replace entity {it} horse.0 with stone") == "! target.no_such_slot horse.0"        # no chest, no places
    assert _item(a, f"replace entity {it} horse.chest with stone 7") == "! target.failed.known_item 7 minecraft:stone"
    assert _item(a, f"replace entity {it} horse.chest with chest") == f"{ok} 1 donkey chest"
    step_game(a, 1)
    assert donkey.data[D_CHEST][1], donkey.data
    assert _item(a, f"fill entity {it} horse.* with stone 3") == f"{ok} 15 donkey stone*3"
    assert _entity_tag(a, it, "Items[14].Slot") == "14b" and _entity_tag(a, it, "Items[14].count") == "3"
    assert _item(a, f"replace entity {it} saddle with saddle") == f"{ok} 1 donkey saddle"
    assert _item(a, f"replace entity {it} saddle with stone") == "! target.failed.known_item 1 minecraft:stone"
    assert _item(a, f"replace entity {it} horse.chest with air") == f"{ok} 1 donkey nothing"
    step_game(a, 1)
    assert not donkey.data[D_CHEST][1], donkey.data
    assert _item(a, f"replace entity {it} horse.0 with stone") == "! target.no_such_slot horse.0"

    # (A llama has three places for each point of its strength, a camel none.)
    _, it = one("llama", f"{NO_SPEED},Tame:1b,Strength:2,ChestedHorse:1b")
    assert _item(a, f"fill entity {it} horse.* with stone") == f"{ok} 6 llama stone"
    _, it = one("camel", NO_SPEED)
    assert _item(a, f"replace entity {it} horse.0 with stone") == "! target.no_such_slot horse.0"
    assert _item(a, f"replace entity {it} horse.chest with chest") == "! target.no_such_slot horse.chest"

    for kind, size in (("piglin", 8), ("pillager", 5), ("villager", 8), ("wandering_trader", 8)):
        _, it = one(kind, NO_SPEED + (",IsImmuneToZombification:1b" if kind == "piglin" else ""))
        assert _item(a, f"fill entity {it} mob.inventory.* with stone 2") == f"{ok} {size} {kind} stone*2", kind
        assert _entity_tag(a, it, f"Inventory[{size - 1}].count") == "2", kind
        assert _item(a, f"replace entity @s weapon from entity {it} mob.inventory.{size - 1}") == "entity.replace.success.single 1 Alice"
        assert a.slots[36] == plain("kStone", 2), kind
    # Who carries nothing has hands and a body.
    _, it = one("cow", NO_SPEED)
    assert _item(a, f"replace entity {it} mob.inventory.0 with stone") == "! target.no_such_slot mob.inventory.0"
    assert _item(a, f"replace entity {it} container.0 with stone") == "! target.no_such_slot container.0"
    assert _item(a, f"fill entity {it} weapon.* with stone") == f"{ok} 2 cow stone"
    stand, it = one("armor_stand")
    assert _item(a, f"replace entity {it} armor.head with stone") == f"{ok} 1 armor_stand stone"
    assert _entity_tag(a, it, "equipment.head.id") == '"minecraft:stone"' or _entity_tag(a, it, "equipment.head.id") == "minecraft:stone"

    for kind, size in (("chest_minecart", 27), ("hopper_minecart", 5), ("oak_chest_boat", 27)):
        _, it = one(kind)
        assert _item(a, f"fill entity {it} container.* with stone") == f"{ok} {size} {kind} stone", kind
        assert _item(a, f"replace entity {it} weapon with stone") == "! target.no_such_slot weapon", kind

    # ---- the one stack that something is
    lies, it = one("item", 'Item:{id:"minecraft:dirt",count:4},PickupDelay:32767s')
    assert _item(a, f"replace entity {it} contents with stone 7").split()[:2] == [ok, "1"]
    step_game(a, 1)
    assert lies.data[mc.ITEM_DATA["kItem"]][1] == plain("kStone", 7), lies.data
    assert _item(a, f"replace entity {it} container.1 with stone") == "! target.no_such_slot container.1"
    _item(a, f"replace entity {it} contents with air")
    step_game(a, 2)
    assert not of_type(a, "kItem"), "nothing lies there"
    _, it = one("item_frame", "Facing:1b,Fixed:1b")
    assert _item(a, f"replace entity {it} contents with stone 7") == f"{ok} 1 item_frame stone*7"
    assert _entity_tag(a, it, "Item.count") == "1"          # (it shows one)
    _, it = one("arrow", "NoGravity:1b,pickup:1b", up=3)
    assert _item(a, f"replace entity {it} contents with spectral_arrow 2") == f"{ok} 1 arrow spectral_arrow*2"
    assert _entity_tag(a, it, "item.count") == "2"
    assert _item(a, f"replace entity {it} contents with air") == f"{ok} 1 arrow nothing"
    assert _item(a, f"replace entity @s weapon from entity {it} contents") == "entity.replace.success.single 1 Alice"
    assert a.slots[36] == plain("kArrow")                   # (of nothing it is what it always was)
    _, it = one("fireball", "", up=6)
    assert _item(a, f"replace entity {it} contents with stone 7") == f"{ok} 1 fireball stone*7"
    assert _entity_tag(a, it, "Item.count") == "1"


@test()
def item_says_how_many_it_did_it_to(srv: Server):
    """What is said of several (CommandResponseTracker): how many of them had a slot changed, the one by its name if it was one - and of
    none that nobody has such a slot, or that nobody took it, which are two things."""
    a = wet_start(srv)
    x, y, z = SPAWN
    for i, kind in enumerate(("cow", "cow", "chest_minecart")):
        run_command(a, f"summon {kind} {x + 2 + 2 * i} {y} {z + 3} {{{NO_SPEED if kind == 'cow' else ''}}}")
    step_game(a, 1)
    all_three = "@e[type=!player]"
    known = "entity.replace.success.{}.known_item"
    assert _item(a, f"replace entity {all_three} weapon.offhand with stone") == known.format("multiple") + " 2 stone"
    assert _item(a, f"replace entity {all_three} weapon.offhand from entity @s weapon") == "entity.replace.success.multiple 2"
    assert _item(a, f"replace entity {all_three} container.3 with stone") == known.format("single") + " 1 chest_minecart stone"
    assert _item(a, f"replace entity {all_three} armor.chest with stone") == "! target.failed.known_item 1 minecraft:stone"
    assert _item(a, f"replace entity {all_three} horse.chest with stone") == "! target.no_such_slot horse.chest"
    assert _item(a, f"replace entity {all_three} armor.chest from entity @s weapon") == "entity.replace.success.multiple 2"     # (nothing)
    assert _item(a, "replace entity @s weapon with stone") == known.format("single") + " 1 Alice stone"
    assert _item(a, f"replace entity {all_three} armor.chest from entity @s weapon") == "! target.failed"


@test()
def item_modifies_what_lies_there(srv: Server):
    """/item modify: what lies in the slots through a loot modifier, and back into its slot - an empty one is asked as well, and takes
    the nothing that is made of nothing. A name no data pack has a modifier of is refused, and so is one that asks what this server does not know."""
    a = wet_start(srv)
    x, y, z = (int(v) for v in SPAWN)
    ok = "entity.modify.success.single"
    run_command(a, "item replace entity @s hotbar.0 with stone 5")
    run_command(a, "item replace entity @s hotbar.4 with diamond_sword")
    assert _item(a, "modify entity @s hotbar.* {type:set_count,count:7}") == f"{ok} 9 Alice"
    assert a.slots[36] == plain("kStone", 7) and a.slots[40] == plain("kDiamondSword"), a.slots[36:45]
    assert _item(a, "modify entity @s hotbar.4 {type:set_enchantments,enchantments:{sharpness:4}}") == f"{ok} 1 Alice"
    assert set(a.slots[40][2]) == {"kEnchantments"}, a.slots[40]
    assert _item(a, "modify entity @s hotbar.0 [{type:furnace_smelt},{type:set_name,name:\"Smooth\"}]") == f"{ok} 1 Alice"
    assert a.slots[36][:2] == (I["kSmoothStone"], 7) and mc.nbt(a.slots[36][2]["kCustomName"]) == mc.nbt("Smooth"), a.slots[36]
    assert _item(a, "modify entity @s hotbar.0 {type:discard}") == f"{ok} 1 Alice" and a.slots[36] is None
    assert _item(a, "modify entity @s hotbar.0 {type:discard}") == f"{ok} 1 Alice" and a.slots[36] is None      # (nothing lies there)
    # (A horse's first place has the number of the first of her crafting grid, which is empty and is asked all the same; of a tenth
    # she has none.)
    assert _item(a, "modify entity @s horse.0 {type:discard}") == f"{ok} 1 Alice"
    assert _item(a, "modify entity @s horse.9 {type:discard}") == "! target.no_such_slot horse.9"
    # What does not go back into its slot: a helmet that is a stone may stay on, a chestplate may not.
    run_command(a, "item replace entity @s armor.chest with iron_chestplate")
    assert _item(a, "modify entity @s armor.chest {type:set_item,item:stone}") == "! target.failed"
    assert a.slots[6] == plain("kIronChestplate")
    chest = f"{x + 2} {y} {z}"
    run_command(a, f"setblock {chest} chest")
    run_command(a, f"item fill block {chest} container.* with stone")
    assert _item(a, f"modify block {chest} container.* {{type:set_count,count:2}}") == f"block.modify.success 27 {chest}"
    assert _entity_tag_of_block(a, chest, "Items[26].count") == "2"
    # Into a box that lies in the hand, without the hand being given another.
    run_command(a, "item replace entity @s weapon with shulker_box[container=[{slot:0,item:{id:dirt,count:3}}]]")
    within = '{type:contents,component:container,slot_source:{type:slot_range,slots:"weapon"}}'
    assert _item(a, f"replace entity @s hotbar.1 from entity @s {within}") == "entity.replace.success.single 1 Alice"
    assert a.slots[37] == plain("kDirt", 3), a.slots[37]
    assert _item(a, f"replace entity @s {within} with stone 9") == "entity.replace.success.single.known_item 1 Alice stone*9"
    run_command(a, f"item replace entity @s hotbar.1 from entity @s {within}")
    assert a.slots[37] == plain("kStone", 9) and a.slots[36][0] == I["kShulkerBox"], a.slots[36:38]

    line = "item modify entity @s weapon my:pack"
    assert run_command(a, line)["said"] == [
        failure(tr("argument.resource_or_id.no_such_element", "my:pack", "minecraft:item_modifier")), here(line, 36)]
    line = "item modify entity @s weapon {type:discard,condition:{type:nothing_of_the_kind}}"
    assert run_command(a, line)["said"] == [
        failure(tr("argument.resource_or_id.failed_to_parse",
                   "Unknown type of condition 'minecraft:nothing_of_the_kind'")), here(line, len(line))]
    # Whose head it is: whoever runs the line's.
    run_command(a, "item replace entity @s weapon with player_head")
    assert _item(a, "modify entity @s weapon {type:fill_player_head,entity:this}") == f"{ok} 1 Alice"
    assert set(a.slots[36][2]) == {"kProfile"}, a.slots[36]


@test()
def item_reaches_into_another_dimension(srv: Server):
    """A selector names whoever is meant wherever they are: the target in the nether, the source there, both and a block of here for
    somebody there; one sentence is said of them all, and what is not there is told once."""
    a, b = srv.client(), srv.client()
    join(a, "Alice")
    join(b, "Bob")
    a.expect("player_info_update")
    for cl in (a, b):
        cl.send("player_loaded")
    settle(a, b)
    make_op(srv, a, "Alice")
    x, y, z = (int(v) for v in SPAWN)
    run_command(a, f"setblock {x + 2} {y} {z} chest")
    run_command(a, f"item replace block {x + 2} {y} {z} contents with apple 6")
    b.order = []
    a.send("chat_command", mc.mc_str("execute in minecraft:the_nether run tp Bob 8.5 70 8.5"))
    crossed(b, said=False)
    settle(a)

    def across(line: str) -> str:
        mark = len(a.chat)
        a.send("chat_command", mc.mc_str("item " + line))
        pass_ticks((a, b), lambda got: len(a.chat) > mark)
        said = a.said(mark)
        assert len(said) == 1, said
        return _item_words(said[0])

    def has(who: Client, slot: int, what) -> None:
        pass_ticks((a, b), lambda got: who.slots[slot] == what)
        assert who.slots[slot] == what, who.slots[slot]

    ok = "entity.replace.success"
    assert across("replace entity Bob weapon.mainhand with stone 3") == f"{ok}.single.known_item 1 Bob stone*3"
    has(b, 36, plain("kStone", 3))
    assert across("replace entity Alice weapon.offhand from entity Bob weapon.mainhand") == f"{ok}.single 1 Alice"
    has(a, 45, plain("kStone", 3))
    assert across(f"replace entity Bob weapon.offhand from block {x + 2} {y} {z} contents {{type:set_count,count:1,add:true}}") == f"{ok}.single 1 Bob"
    has(b, 45, plain("kApple", 7))
    assert across("fill entity @a hotbar.8 with bone") == f"{ok}.multiple.known_item 2 bone"
    has(a, 44, plain("kBone"))
    has(b, 44, plain("kBone"))
    assert across("modify entity @a hotbar.8 {type:set_count,count:4}") == "entity.modify.success.multiple 2"
    has(b, 44, plain("kBone", 4))
    # Of none of them: that they have no such slot, and that they did not take it.
    assert across("replace entity @a mob.inventory.0 with bone") == "! target.no_such_slot mob.inventory.0"
    assert across("replace entity @a armor.chest with bone") == "! target.failed.known_item 1 minecraft:bone"
    assert across(f"replace entity Bob weapon from block {x + 3} {y} {z} contents") == f"! source.not_a_container {x + 3} {y} {z}"
    assert across("replace entity Bob weapon from entity Bob horse.chest").startswith(f"{ok}.single 1 Bob")      # (499: his cursor)
    assert across("replace entity Bob weapon from entity Bob container.40") == "! source.no_such_slot container.40"
    # The slots of who runs the line (a source's `this`): of all that are here, whoever is elsewhere; to there they do not reach.
    this = '{type:slot_range,source:this,slots:"container.17"}'
    run_command(a, f"summon cow {x + 4} {y} {z + 4} {{{NO_SPEED}}}")
    assert across(f"replace entity @e[type=cow] {this} with bone") == f"{ok}.single.known_item 1 cow bone"
    has(a, 17, plain("kBone"))
    assert across(f"replace entity @e[type=cow] weapon from entity @e[type=cow] {this}") == f"{ok}.single 1 cow"
    assert across(f"replace entity @a {this} with stone").startswith("! The slots of who runs this")
    assert across(f"replace entity @e[type=cow] weapon from entity Bob {this}").startswith("! The slots of who runs this")
