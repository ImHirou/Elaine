# SPDX-License-Identifier: GPL-3.0-or-later
# What blocks are and do since 26.4: a jukebox under a chest plays a list, ice that cracks, icicles, ice crystals - and what is data now, how a block sounds
# (`block_sound_set`) and what a dispenser does (`dispense_behavior`), of a stack and of a data pack. What a dispenser does with each item of the game's is in
# run.py (a_dispenser_*).

def _frozen_blocks(srv: Server) -> tuple:
    """block_start, in a game that stands still."""
    a, put, hit, hold = block_start(srv)
    assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
    return a, put, hit, hold


def _disc_in(srv: Server, pos: tuple) -> str:
    said = block_data(srv, pos)
    found = re.search(r'RecordItem: \{[^}]*id: "minecraft:([a-z_0-9]+)"', said)
    return found.group(1) if found else ""


@test()
def jukebox_under_a_chest_plays_a_list(srv: Server):
    """JukeboxBlock.withUpdatedPlaylistMode, JukeboxBlockEntity.tickWithoutRecord, tryToAdvancePlaylist: under a chest by itself it says so, takes the first
    disc out of it, plays, and where the song is over puts that back and plays the next, and so round; one that is alone plays again and again. It pops
    nothing out by itself. A click takes the disc out over the chest. A pair of chests is no list, and a barrel none."""
    a, put, hit, hold = _frozen_blocks(srv)
    B = mc.BLOCK
    box, chest = (8, -60, 11), (8, -59, 11)
    silent = put(box, "jukebox")[box]
    assert silent == B["kJukebox"]
    listed = put(chest, "chest").get(box)
    assert listed is not None and listed != silent, "the jukebox did not hear of the chest"
    # ---- nothing in it: it waits. Two discs, and something that is none: the first, then the second, then round.
    assert step_game(a, 3).get(box) is None and _disc_in(srv, box) == ""
    run_command(a, "item replace block 8 -59 11 container.4 with music_disc_13")
    run_command(a, "item replace block 8 -59 11 container.2 with stone")
    run_command(a, "item replace block 8 -59 11 container.9 with music_disc_11")
    mark = len(a.level_events)
    playing = step_game(a, 1).get(box)
    assert playing == listed - 2, (playing, listed)       # has_record, of which true is the first
    assert _disc_in(srv, box) == "music_disc_13", block_data(srv, box)
    # (The song's id in minecraft:jukebox_song, sorted: "11", "13", ...)
    assert [e[:3] for e in a.level_events[mark:]] == [(1010, box, 1)], a.level_events[mark:]
    assert "music_disc_13" not in block_data(srv, chest) and "music_disc_11" in block_data(srv, chest)
    # The song goes to its end: 178 seconds, and one more. (Its ticks are set, not waited for.)
    run_command(a, f"data merge block {box[0]} {box[1]} {box[2]} {{ticks_since_song_started:3578L}}")
    assert _disc_in(srv, box) == "music_disc_13"
    mark = len(a.level_events)
    step_game(a, 5)
    told = [e[:3] for e in a.level_events[mark:]]
    assert told == [(1011, box, 0), (1010, box, 0)], told        # it stops, and the next plays
    assert _disc_in(srv, box) == "music_disc_11" and "music_disc_13" in block_data(srv, chest)
    run_command(a, f"data merge block {box[0]} {box[1]} {box[2]} {{ticks_since_song_started:1438L}}")
    step_game(a, 5)
    assert _disc_in(srv, box) == "music_disc_13" and "music_disc_11" in block_data(srv, chest), (block_data(srv, box), block_data(srv, chest))
    # ---- a click: the disc is over the chest, no other is pulled up for it at once; nor does it pop out by itself
    run_command(a, "kill @e[type=item]")
    mark = len(a.level_events)
    hit(box)
    (disc,) = items_of(a, "kMusicDisc13")
    assert disc.spawned[0] == (8.5, -60 + 2.200000047683716, 11.5), disc.spawned
    assert [e[:2] for e in a.level_events[mark:]] == [(1011, box)], a.level_events[mark:]
    # ---- half of a pair is no list
    run_command(a, "kill @e[type=item]")
    put(chest, "air")
    put(box, "jukebox")
    assert put(chest, "chest[type=left]").get(box) is None and put(chest, "barrel").get(box) is None
    assert put(chest, "chest").get(box) == listed


@test()
def jukebox_that_plays_one_disc_plays_it_again(srv: Server):
    """JukeboxBlockEntity.replayCurrentSong: with no other disc in the chest over it, it plays the one it has once more, and none is thrown out - not even
    while the chest is full. Where the chest goes the song goes on, and is over for good."""
    a, put, hit, hold = _frozen_blocks(srv)
    box, chest = (8, -60, 11), (8, -59, 11)
    put(box, "jukebox")
    put(chest, 'chest{Items:[' + ",".join(f'{{Slot:{i}b,id:"minecraft:stone",count:64}}' for i in range(26)) + ',{Slot:26b,id:"minecraft:music_disc_13",count:1}]}')
    step_game(a, 1)
    assert _disc_in(srv, box) == "music_disc_13"
    for _ in range(2):
        run_command(a, f"data merge block {box[0]} {box[1]} {box[2]} {{ticks_since_song_started:3578L}}")
        mark = len(a.level_events)
        step_game(a, 5)
        assert [e[:3] for e in a.level_events[mark:]] == [(1011, box, 0), (1010, box, 1)], a.level_events[mark:]
        assert _disc_in(srv, box) == "music_disc_13" and not of_type(a, "kItem")
    put(chest, "air")
    run_command(a, "kill @e[type=item]")
    run_command(a, f"data merge block {box[0]} {box[1]} {box[2]} {{ticks_since_song_started:3578L}}")
    mark = len(a.level_events)
    step_game(a, 5)
    assert [e[:3] for e in a.level_events[mark:]] == [(1011, box, 0)] and _disc_in(srv, box) == "music_disc_13", a.level_events[mark:]
    step_game(a, 25)
    assert [e[:3] for e in a.level_events[mark:]] == [(1011, box, 0)] and not of_type(a, "kItem"), a.level_events[mark:]


@test()
def jukebox_menu_shows_where_its_list_is(srv: Server):
    """ChestBlockEntity.createMenu: a chest by itself over a jukebox opens a screen of its own, 27 slots and one number - the slot the list came to last,
    -1 where it came to none. A pair over one opens as a pair."""
    a, put, hit, hold = _frozen_blocks(srv)
    box, chest = (8, -60, 11), (8, -59, 11)
    put(box, "jukebox")
    put(chest, "chest")
    hit(chest)
    assert a.window and a.window["type"] == "kJukebox" and a.window["base"] == 27, a.window
    assert a.window["data"].get(0, -1) == -1, a.window["data"]
    run_command(a, "item replace block 8 -59 11 container.7 with music_disc_13")
    step_game(a, 1)
    settle(a)
    assert a.window["data"] == {0: 7} and a.window["slots"][7] is None, (a.window["data"], a.window["slots"][:9])
    close_window(a)
    settle(a)
    put(chest, "chest[type=left,facing=north]")
    put((9, -59, 11), "chest[type=right,facing=north]")
    hit(chest)
    assert a.window and a.window["type"] == "kGeneric9x6", a.window
    close_window(a)
    put((9, -59, 11), "air")
    put(chest, "barrel")
    hit(chest)
    assert a.window and a.window["type"] == "kGeneric9x3", a.window


@test()
def brittle_ice_cracks_under_who_stands_on_it(srv: Server):
    """BrittleIceBlock.stepOn: an age older once in twenty-four ticks, heard, the first time with bits of it flying; at the last it breaks, gives nothing, and
    what is beside it is an age older. A stray does not crack it, an item not, and a mob not while mobs may do nothing to the world."""
    a, put, hit, hold = _frozen_blocks(srv)
    ice = mc.BLOCK["kBrittleIce"]
    under, beside = (12, -59, 12), (13, -59, 12)
    for pos in (under, beside):
        put((pos[0], -60, 12), "air")
        assert put(pos, "brittle_ice").get(pos) == ice
    # ---- who does not
    for who in ("stray", "item"):
        thing = f"summon {who} 12.5 -58 12.5 " + ('{Item:{id:"minecraft:stone",count:1}}' if who == "item" else f"{{{NO_SPEED},Silent:1b}}")
        run_command(a, thing)
        assert under not in step_game(a, 30), who
        run_command(a, "kill @e[type=!player]")
        step_game(a, 22)
        run_command(a, "kill @e[type=item]")
    run_command(a, "gamerule mob_griefing false")
    run_command(a, f"summon pig 12.5 -58 12.5 {{{NO_SPEED},Silent:1b}}")
    assert under not in step_game(a, 30)
    run_command(a, "gamerule mob_griefing true")
    # ---- who does: at once, and three times more
    sounds, mark = len(a.sounds), len(a.level_events)
    assert step_game(a, 1).get(under) == ice + 1
    assert [s[:3] for s in sounded(a, "kBlockBrittleIceCrack", sounds)] == [(BLOCKS_SOURCE, (12.5, -58.5, 12.5), 1.0)], a.sounds[sounds:]
    assert [e[:3] for e in a.level_events[mark:]] == [(2014, under, ice)], a.level_events[mark:]
    got: dict = {}
    for age in (2, 3):
        assert under not in step_game(a, 22), age
        got = step_game(a, 2)
        assert got.get(under) == ice + age, (age, got)
    mark = len(a.level_events)
    got = step_game(a, 26)
    assert got.get(under) == AIR and got.get(beside) == ice + 1, got
    assert [e[:3] for e in a.level_events[mark:] if e[1] == under] == [(DESTROY_BLOCK, under, ice + 3)], a.level_events[mark:]
    assert not items_of(a, "kBrittleIce")


@test()
def ice_crystal_stands_on_what_holds_it(srv: Server):
    """IceCrystalBlock: put on any face that is whole, it looks away from it, and goes with what it stands on."""
    a, put, hit, hold = _frozen_blocks(srv)
    put((8, -60, 11), "stone")
    hold(0, "kIceCrystal")
    settle(a)
    up = hit((8, -60, 11)).get((8, -59, 11))
    side = hit((8, -60, 11), face=5, cursor=(1.0, 0.5, 0.5)).get((9, -60, 11))
    assert up and side and up != side, (up, side)
    assert put((8, -57, 11), "ice_crystal[facing=up]").get((8, -57, 11)) == up       # (a command asks not whether it may stay)
    assert put((9, -57, 11), "ice_crystal[facing=east]").get((9, -57, 11)) == side
    got = run_command(a, "setblock 8 -60 11 air")["blocks"]
    got.update(step_game(a, 1))
    assert got.get((8, -59, 11)) == AIR and got.get((9, -60, 11)) == AIR, got


@test()
def icicle_hangs_and_falls(srv: Server):
    """IcicleBlock: it hangs from what is over it and thickens as more hang on, stands on nothing but the ground it is put on, and falls once what held it is
    gone - as a block that hurts. No lava under it and no cauldron makes it drip."""
    a, put, hit, hold = _frozen_blocks(srv)
    ceiling = (10, -52, 12)
    put(ceiling, "stone")
    hold(0, "kIcicle")
    settle(a)
    run_command(a, "tp @s 10.5 -56 9.5")
    one = hit(ceiling, face=0, cursor=(0.5, 0.0, 0.5)).get((10, -53, 12))
    assert one, "nothing hangs"
    got = hit((10, -53, 12), face=0, cursor=(0.5, 0.0, 0.5))
    assert got.get((10, -54, 12)) and got.get((10, -53, 12)) not in (None, one), got        # (a tip again, and what holds it is thicker)
    run_command(a, "setblock 10 -52 12 air")
    step_game(a, 3)
    assert len(of_type(a, "kFallingBlock")) + len(items_of(a, "kIcicle")) >= 1, a.entities
    step_game(a, 40)
    assert not of_type(a, "kFallingBlock"), a.entities


@test()
def fire_that_is_punched_out_is_a_block_that_breaks(srv: Server):
    """Level event 1009 is for what is doused: a fire that a hand puts out breaks as any block does, seen and heard by all but who did it."""
    a, put, hit, hold = _frozen_blocks(srv)
    b = srv.client()
    join(b, "Bob", view=2)
    b.send("player_loaded")
    settle(b)
    put((8, -61, 11), "netherrack")
    fire = put((8, -60, 11), "fire").get((8, -60, 11))
    collect(b)
    marks = len(a.level_events), len(b.level_events)
    dig(a, (8, -60, 11), 70)
    assert collect(a).get((8, -60, 11)) == AIR
    assert collect(b).get((8, -60, 11)) == AIR
    assert [e[:3] for e in b.level_events[marks[1]:]] == [(DESTROY_BLOCK, (8, -60, 11), fire)], b.level_events[marks[1]:]
    assert not a.level_events[marks[0]:], a.level_events[marks[0]:]


# ----------------------------------------------------------------------------- what a dispenser does is data


@test()
def dispenser_does_what_the_stack_says(srv: Server):
    """The component `dispense_behavior`: a stack of its own names another entry, or has a list written out, which is tried in order; one that has none
    is dropped not even - there is nothing to try, and it clicks. A dropper asks no stack."""
    a = wet_start(srv)
    gun = Gun(a)
    front = gun.front
    # ---- a stick that is shot is no projectile; one that is placed is no block; both named, then dropped
    for what in ('"minecraft:default_projectile"', '[{type:"minecraft:place_block"}]', '[{type:"minecraft:empty_bucket"},{type:"minecraft:spawn_mob"}]', "[]"):
        events, holds, changed = gun.fire("stick", "air", f'components:{{"minecraft:dispense_behavior":{what}}}')
        assert events == FAILED and "minecraft:stick" in holds and front not in changed and not of_type(a, "kItem"), (what, events, holds)
    events, holds, _ = gun.fire("arrow", "air", 'components:{"!minecraft:dispense_behavior":{}}')
    assert events == FAILED and "minecraft:arrow" in holds and not of_type(a, "kArrow"), (events, holds)
    # ---- an arrow that is dropped, as a stone is; a stone that is placed; a snowball that goes its own way, with its own sound
    events, holds, _ = gun.fire("arrow", "air", 'components:{"minecraft:dispense_behavior":"minecraft:default"}')
    assert events == DID and len(items_of(a, "kArrow")) == 1 and not of_type(a, "kArrow"), (events, holds)
    events, holds, changed = gun.fire("stone", "air", 'components:{"minecraft:dispense_behavior":[{type:"minecraft:place_block"}]}', count=2)
    assert events == DID and shows(changed, {front: mc.BLOCK["kStone"]}) and "count: 1" in holds, (events, holds, changed)
    events, holds, changed = gun.fire("stone", "stone", 'components:{"minecraft:dispense_behavior":[{type:"minecraft:place_block"},{type:"minecraft:drop_item"}]}')
    assert events == DID and front not in changed and len(items_of(a, "kStone")) == 1, (events, holds, changed)
    shot = ('{type:"minecraft:shoot_projectile",offset:[0.0,1.0,0.0],scale:1.0,uncertainty:0.0,power:0.5,'
            'sound:{sound:"minecraft:entity.cow.hurt",volume:0.5,pitch:2.0}}')
    events, holds, _ = gun.fire("snowball", "air", f'components:{{"minecraft:dispense_behavior":[{shot}]}}')
    (ball,) = of_type(a, "kSnowball").values()
    x, y, z = front
    assert events == [SMOKE] and "minecraft:" not in holds, (events, holds)
    assert ball.spawned[0] == (x + 0.5, y + 1.5, z + 0.5) and all(near_to(g, w, 1e-3) for g, w in zip(ball.spawned[1], (0.5, 0.0, 0.0))), ball.spawned
    assert sounded(a, "kEntityCowHurt", gun.sounds) == [(BLOCKS_SOURCE, (float(x), y + 0.5, z + 0.5), 0.5, 2.0)], a.sounds[gun.sounds:]
    # ---- what is not for a place it might make somebody at: far outside the world, it stays
    run_command(a, "kill @e[type=snowball]")
    far = shot.replace("[0.0,1.0,0.0]", "[1.0e12,0.0,0.0]")
    events, holds, _ = gun.fire("snowball", "air", f'components:{{"minecraft:dispense_behavior":[{far}]}}')
    assert events == STOPPED and "minecraft:snowball" in holds and not of_type(a, "kSnowball"), (events, holds)
    # ...nor a rocket so hard and so wide that its way would be millions of blocks
    wild = shot.replace("uncertainty:0.0,power:0.5", "uncertainty:128.0,power:128.0")
    events, holds, _ = gun.fire("firework_rocket", "air", f'components:{{"minecraft:dispense_behavior":[{wild}]}}')
    assert events == FAILED and "minecraft:firework_rocket" in holds and not of_type(a, "kFireworkRocket"), (events, holds)
    # ---- a dropper drops it
    setblock(a, gun.trigger, "air")
    setblock(a, gun.at, "air")
    run_command(a, "kill @e[type=item]")
    setblock(a, front, "air")
    setblock(a, gun.at, f'dropper[facing=east]{{Items:[{{Slot:0b,id:"minecraft:arrow",count:1,components:{{"minecraft:dispense_behavior":[]}}}}]}}')
    setblock(a, gun.trigger, "redstone_block")
    step_game(a, 5)
    assert len(items_of(a, "kArrow")) == 1 and not of_type(a, "kArrow"), a.entities


def near_to(got: float, want: float, by: float) -> bool:
    return abs(got - want) <= by


@test()
def dispenser_places_what_a_stack_lets_it(srv: Server):
    """PlaceBlockDispenseBehavior, DirectionalPlaceContext: a block goes the dispenser's way, whoever is not there - stairs, a log, a piston that looks down
    first, a chest that takes its name and what is in it; not into what does not give way, nor where it cannot stand, nor a wall where a torch would hang from
    nothing. A sign opens no editor."""
    a = wet_start(srv)
    gun = Gun(a)
    front = gun.front
    placed = 'components:{"minecraft:dispense_behavior":[{type:"minecraft:place_block"}]%s}'
    want = {what: setblock(a, front, what)[front] for what in ("oak_stairs[facing=east]", "oak_log[axis=y]", "furnace[facing=west]", "piston[facing=up]",
                                                                "oak_sign[rotation=4]")}
    # (Under it is the ground: clicked on its floor.)
    for item, state in (("oak_stairs", "oak_stairs[facing=east]"), ("oak_log", "oak_log[axis=y]"), ("furnace", "furnace[facing=west]"),
                        ("piston", "piston[facing=up]"), ("oak_sign", "oak_sign[rotation=4]")):
        events, holds, changed = gun.fire(item, "air", placed % "")
        assert events == DID and shows(changed, {front: want[state]}) and "minecraft:" not in holds, (item, events, changed, want[state])
    assert not a.window
    events, holds, changed = gun.fire("chest", "air", placed % ',"minecraft:custom_name":"Box","minecraft:container":[{slot:3,item:{id:"minecraft:apple",count:2}}]')
    assert events == DID and "minecraft:apple" in tag_of(a, front, "Items[0].id") and "Box" in tag_of(a, front, "CustomName"), (events, holds)
    for item, before in (("stone", "stone"), ("dandelion", "air"), ("oak_door", "air"), ("command_block", "air")):
        if item == "oak_door":
            setblock(a, (front[0], front[1] + 1, front[2]), "stone")
        if item == "dandelion":
            setblock(a, (front[0], front[1] - 1, front[2]), "stone")
        events, holds, changed = gun.fire(item, before, placed % "")
        if item == "command_block":     # (nobody is a game master, and nobody is let: "player != null && !player.canUseGameMasterBlocks()")
            assert events == DID and front in changed, (events, changed)
        else:
            assert events == FAILED and front not in changed and f"minecraft:{item}" in holds, (item, events, holds, changed)


@test()
def dispenser_does_what_a_pack_says():
    """`dispense_behavior` and `block_sound_set` of a data pack: read once, as the server starts. An entry of the game's is another now, a new one is named by a
    stack; a stone sounds like a cow, a block of a set that says nothing is not heard."""
    slow = {"type": "minecraft:shoot_projectile", "offset": [0, 0, 0], "scale": 1, "uncertainty": 0, "power": 0.25}
    with _PacksWorld() as w:
        _ground_pack(w.path, "p", {
            "minecraft/dispense_behavior/tnt.json": json.dumps([{"type": "minecraft:drop_item"}]),
            "x/dispense_behavior/slow.json": json.dumps([slow]),
            "minecraft/block_sound_set/stone.json": {"place_sound": "minecraft:entity.cow.hurt", "volume": 1.0, "pitch": 1.0},
            "minecraft/block_sound_set/wool.json": {},
        })
        a = wet_start(w.start())
        gun = Gun(a)
        events, holds, _ = gun.fire("tnt", "air")
        assert events == DID and len(items_of(a, "kTnt")) == 1 and not of_type(a, "kTnt"), (events, holds)
        events, holds, _ = gun.fire("snowball", "air", 'components:{"minecraft:dispense_behavior":"x:slow"}')
        (ball,) = of_type(a, "kSnowball").values()
        assert events == [SMOKE] and near_to(ball.spawned[1][0], 0.25, 1e-3), (events, ball.spawned)
        assert [s[:2] for s in sounded(a, "kBlockDispenserLaunch", gun.sounds)] == [(BLOCKS_SOURCE, (17.0, -59.5, 12.5))], a.sounds[gun.sounds:]
        placed = 'components:{"minecraft:dispense_behavior":[{type:"minecraft:place_block"}]}'
        gun.fire("stone", "air", placed)
        assert [s[0] for s in sounded(a, "kEntityCowHurt", gun.sounds)] == [BLOCKS_SOURCE] and not sounded(a, "kBlockStonePlace", gun.sounds), a.sounds[gun.sounds:]
        gun.fire("white_wool", "air", placed)
        assert not a.sounds[gun.sounds:], a.sounds[gun.sounds:]
