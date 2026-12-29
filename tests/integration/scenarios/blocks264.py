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
    """SpeleothemBlock.getStateForPlacement, spawnFallingStalactite: an icicle hangs from what is over it and thickens as more hang on, stands on the ground it
    is put on, and falls once what held it is gone: heard as it lands (level event 1055), and who is under it is hurt."""
    a, put, hit, hold = _frozen_blocks(srv)
    ceiling = (10, -52, 12)
    put(ceiling, "stone")
    hold(0, "kIcicle")
    settle(a)
    run_command(a, "tp @s 10.5 -56 9.5")
    one = hit(ceiling, face=0, cursor=(0.5, 0.0, 0.5)).get((10, -53, 12))
    got = hit((10, -53, 12), face=0, cursor=(0.5, 0.0, 0.5))
    assert one and got.get((10, -54, 12)) and got.get((10, -53, 12)) not in (None, one), (one, got)     # (a tip again, and what holds it is thicker)
    run_command(a, "tp @s 10.5 -60 9.5 0 60")       # (looking down: it points up)
    stands = hit((12, -61, 11)).get((12, -60, 11))
    assert stands and stands not in (one, got[(10, -54, 12)]), (stands, got)
    run_command(a, "summon pig 10.5 -60 12.5 {NoAI:1b,Silent:1b,Tags:[under]}")
    mark = len(a.level_events)
    run_command(a, "setblock 10 -52 12 air")
    step_game(a, 3)
    assert len(of_type(a, "kFallingBlock")) == 2 and not of_type(a, "kItem"), a.entities
    step_game(a, 40)
    assert not of_type(a, "kFallingBlock"), a.entities
    assert [e[0] for e in a.level_events[mark:]].count(1055) == 2, a.level_events[mark:]
    assert not of_type(a, "kPig") or float(_entity_tag(a, "@e[tag=under,limit=1]", "Health").rstrip("f")) < 10, "it fell on nobody"


@test(random_tick_speed=4096)
def icicle_melts_in_the_warm(srv: Server):
    """IcicleBlock.randomTick, wouldMelt: by a light of blocks over four, or over magma, one or two below, what is not the first of its column goes - what hangs
    free falls, what stands or hangs down to something breaks -, and the first stays. In the cold nothing does; and one that hangs under water fills no
    cauldron, which is dripstone's."""
    a, put, hit, hold = _frozen_blocks(srv)
    run_command(a, "gamerule minecraft:random_tick_speed 0")

    def hang(x: int, z: int, top: int, count: int) -> list:
        put((x, top, z), "stone")
        for n in range(count):
            assert put((x, top - 1 - n, z), "icicle[vertical_direction=down]")
        return [(x, top - 1 - n, z) for n in range(count)]
    cold, lit, over, onto = hang(24, 24, -50, 3), hang(4, 4, -50, 3), hang(24, -8, -55, 2), hang(-8, 4, -55, 2)
    put((6, -52, 4), "glowstone")
    put((24, -59, -8), "magma_block")
    put((-8, -58, 4), "stone")
    put((-8, -59, 4), "magma_block")
    stands = [(24, -60, 4), (24, -59, 4)]
    for at in stands:
        assert put(at, "icicle[vertical_direction=up]")
    put((26, -60, 4), "glowstone")
    # (Water over the stone the cold one hangs from, and a cauldron under it.)
    run_command(a, "fill 23 -49 23 25 -49 25 stone")
    put((24, -49, 24), "water")
    pot = (24, -60, 24)
    put(pot, "cauldron")
    settle(a)
    run_command(a, "gamerule minecraft:random_tick_speed 4096")
    mark = len(a.level_events)
    got = step_game(a, 60)
    run_command(a, "gamerule minecraft:random_tick_speed 0")
    for column in (lit, over, onto, stands):
        assert got.get(column[0]) != AIR and all(got.get(at) == AIR for at in column[1:]), (column, got)
    assert not [at for at in (*cold, pot) if at in got], got
    broke = {e[1] for e in a.level_events[mark:] if e[0] == DESTROY_BLOCK}
    assert broke == {onto[1], stands[1]}, a.level_events[mark:]
    step_game(a, 40)
    landed = [e[1] for e in a.level_events[mark:] if e[0] == 1055]
    assert sorted({(x, z) for x, _, z in landed}) == [(4, 4), (24, -8)] and len(landed) == 3, a.level_events[mark:]


@test(random_tick_speed=4096)
def icicle_grows_under_packed_ice(srv: Server):
    """SpeleothemBlock.randomTick, IcicleBlock.canGrow, getMaxGrowthLength: under the ice it is made for it grows down, by itself, as long as its tip is among the
    first four; under anything else, and in the warm, it does not."""
    a, put, hit, hold = _frozen_blocks(srv)
    grows, stone, warm = (24, -45, 24), (24, -45, 4), (4, -45, 24)
    for (x, y, z), over in ((grows, "packed_ice"), (stone, "stone"), (warm, "packed_ice")):
        put((x, y, z), over)
    put((6, -46, 24), "glowstone")
    for x, y, z in (grows, stone, warm):
        assert put((x, y - 1, z), "icicle[vertical_direction=down]")
    got: dict = {}
    for _ in range(5):
        got.update(step_game(a, 500))
    long = [y for y in range(-46, -60, -1) if got.get((24, y, 24), AIR) != AIR]
    # (findTip looks at the block itself and three more: the fourth grows once, and the fifth is found no more.)
    assert long == [-46, -47, -48, -49, -50], (long, got)
    assert not [at for at in got if (at[0], at[2]) in ((24, 4), (4, 24))], got


@test()
def speleothem_that_is_silent_lands_unheard(srv: Server):
    """SpeleothemBlock.onBrokenAfterFall: "if (!entity.isSilent()) level.levelEvent(getStalactiteLandingSound(), pos, 0)"."""
    a = wet_start(srv)
    for block, event in (("pointed_dripstone", 1045), ("icicle", 1055)):
        for more, heard in (("", [event]), (",Silent:1b", [])):
            setblock(a, (10, -60, 10), "torch")
            mark = len(a.level_events)
            run_command(a, f'summon falling_block 10.5 -57 10.5 {{Time:1,BlockState:{{id:"minecraft:{block}",properties:{{vertical_direction:"down"}}}}{more}}}')
            step_game(a, 30)
            assert not of_type(a, "kFallingBlock") and [e[0] for e in a.level_events[mark:]] == heard, (block, more, a.level_events[mark:])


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
    collect(b)
    assert [e[:3] for e in b.level_events[marks[1]:]] == [(DESTROY_BLOCK, (8, -60, 11), fire)], b.level_events[marks[1]:]
    assert not a.level_events[marks[0]:], a.level_events[marks[0]:]


@test()
def fire_that_loses_its_ground_is_seen_to_go(srv: Server):
    """BaseFireBlock has no spawnDestroyByEntityParticles of its own any more: a fire that goes with what held it breaks as a torch does (Level.destroyBlock)."""
    a = wet_start(srv)
    for what in ("fire", "torch"):
        setblock(a, (8, -59, 11), "stone")
        state = setblock(a, (8, -58, 11), what)[(8, -58, 11)]
        mark = len(a.level_events)
        got = setblock(a, (8, -59, 11), "air")
        got.update(step_game(a, 2))
        assert got.get((8, -58, 11)) == AIR and [e[:3] for e in a.level_events[mark:]] == [(DESTROY_BLOCK, (8, -58, 11), state)], (what, got, a.level_events[mark:])


@test()
def ice_that_is_mined_in_the_nether_leaves_no_water(srv: Server):
    """IceBlock.playerDestroy: where water evaporates there is none, whatever is under the ice. (That it leaves water elsewhere: what_a_mined_block_gives.)"""
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    cross_over(a, "execute in minecraft:the_nether run tp @s 8.5 70 4.5 0 0")
    a.send("player_loaded")
    settle(a)
    run_command(a, "fill 0 69 0 16 69 16 minecraft:obsidian")
    a.ignore = set(a.ignore) | {"player_abilities", "game_event", "update_mob_effect", "update_attributes", "set_health", "set_experience"}
    run_command(a, "gamemode survival")
    ice = (8, 70, 6)
    assert run_command(a, "setblock 8 70 6 ice")["blocks"].get(ice) == mc.BLOCK["kIce"]
    run_command(a, "effect give @s minecraft:haste infinite 100 true")
    run_command(a, "item replace entity @s weapon.mainhand with minecraft:diamond_pickaxe[minecraft:enchantments={efficiency:5}]")
    dig(a, ice, 1)
    got = collect(a)
    for _ in range(12):
        got.update(collect(a))
    dig(a, ice, 2, action=2)
    got.update(collect(a))
    assert got.get(ice) == AIR, got
    said = run_command(a, "execute if block 8 70 6 minecraft:air")["said"]
    assert said[0]["translate"] == "commands.execute.conditional.pass", said


@test()
def honey_is_heard_under_who_falls_on_it(srv: Server):
    """HoneyBlock.fallOn: the slide, then of a fall that hurts the block's own sound twice (LivingEntity.playBlockFallSound, and its own), half as loud and lower;
    of one that hurts nobody the slide alone; of who is silent nothing."""
    a = wet_start(srv)
    run_command(a, "fill 9 -61 9 15 -61 15 honey_block")
    for high, more, thuds in ((20, "", 2), (2, "", 0), (20, ",Silent:1b", None)):
        mark = len(a.sounds)
        run_command(a, f"summon pig 12.5 {-60 + high} 12.5 {{{NO_SPEED},Health:1000f{more}}}")
        step_game(a, 50)
        slides, falls = (sounded(a, sound, mark) for sound in ("kBlockHoneyBlockSlide", "kBlockHoneyBlockFall"))
        assert [(s[0], *s[2:]) for s in slides] == [(NEUTRAL_SOURCE, 1.0, 1.0)] * (thuds is not None), (high, more, a.sounds[mark:])
        assert [(s[0], *s[2:]) for s in falls] == [(NEUTRAL_SOURCE, 0.5, 0.75)] * (thuds or 0), (high, more, a.sounds[mark:])
        run_command(a, "kill @e[type=!player]")
        step_game(a, 22)
        run_command(a, "kill @e[type=item]")


@test()
def jukebox_that_is_given_another_disc_by_a_tag(srv: Server):
    """JukeboxBlockEntity.loadAdditional: the song of another disc stops, for which a list goes on - its disc goes back into the chest and the next one comes,
    whose place the tag's own takes then."""
    a, put, hit, hold = _frozen_blocks(srv)
    box, chest = (8, -60, 11), (8, -59, 11)
    put(box, "jukebox")
    put(chest, 'chest{Items:[{Slot:3b,id:"minecraft:music_disc_13",count:1},{Slot:9b,id:"minecraft:music_disc_11",count:1}]}')
    step_game(a, 1)
    assert _disc_in(srv, box) == "music_disc_13"
    mark = len(a.level_events)
    run_command(a, f'data merge block {box[0]} {box[1]} {box[2]} {{RecordItem:{{id:"minecraft:music_disc_cat",count:1}}}}')
    assert (1011, box) in [e[:2] for e in a.level_events[mark:]], a.level_events[mark:]
    assert _disc_in(srv, box) == "music_disc_cat" and "music_disc_13" in block_data(srv, chest), (block_data(srv, box), block_data(srv, chest))
    step_game(a, 3)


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
    # ---- nor where no chunk is: none is brought in for it, near or far
    for away in ("100000.0", "400.0"):
        off = shot.replace("[0.0,1.0,0.0]", f"[{away},0.0,0.0]")
        events, holds, _ = gun.fire("arrow", "air", f'components:{{"minecraft:dispense_behavior":[{off}]}}')
        assert events == STOPPED and "minecraft:arrow" in holds and not of_type(a, "kArrow"), (away, events, holds)
        said = run_command(a, f"execute if loaded {16 + int(float(away))} -60 12")["said"]
        assert said == [failure(tr("commands.execute.conditional.fail"))], said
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
def dispenser_makes_a_whole_slab_of_two(srv: Server):
    """DirectionalPlaceContext.canPlace asks SlabBlock.canBeReplaced a second time, when it says yes to any half of the same: the second slab makes one whole,
    whatever half the first is; and into that goes none."""
    a = wet_start(srv)
    gun = Gun(a, at=(16, -56, 12))      # (nothing under the block before it: it is clicked on its side)
    placed = 'components:{"minecraft:dispense_behavior":[{type:"minecraft:place_block"}]}'
    double = setblock(a, gun.front, "oak_slab[type=double]")[gun.front]
    for first in ("bottom", "top", None):
        setblock(a, gun.front, "air")
        if first:
            setblock(a, gun.front, f"oak_slab[type={first}]")
        else:
            events, holds, changed = gun.fire("oak_slab", None, placed)
            assert events == DID and changed.get(gun.front) not in (None, double), (events, changed)
        events, holds, changed = gun.fire("oak_slab", None, placed)
        assert events == DID and shows(changed, {gun.front: double}) and "oak_slab" not in holds, (first, events, holds)
        events, holds, changed = gun.fire("oak_slab", None, placed)
        assert events == FAILED and gun.front not in changed and "oak_slab" in holds, (first, events, holds)
    setblock(a, gun.front, "birch_slab")
    events, holds, changed = gun.fire("oak_slab", None, placed)
    assert events == FAILED and gun.front not in changed, (events, changed)


@test()
def dispenser_pays_for_what_it_does(srv: Server):
    """All dispensers of a dimension have one purse (docs/conventions/redstone.md). What is refused costs it nothing: dispensers full of boats that find no water,
    two hundred and fifty times a shot, keep nobody else's box in. Where it is empty the item stays - it is not the next behaviour's either."""
    a = wet_start(srv)
    many = ",".join(['{type:"minecraft:place_boat"}'] * 250)
    stick = f'{{Slot:0b,id:"minecraft:stick",count:1,components:{{"minecraft:entity_data":{{id:"minecraft:oak_boat"}},"minecraft:dispense_behavior":[{many}]}}}}'
    box = ('{Slot:0b,id:"minecraft:white_shulker_box",count:1,components:{"minecraft:custom_name":"Box",'
           '"minecraft:dispense_behavior":[{type:"minecraft:place_block"},{type:"minecraft:drop_item"}]}}')
    gun = Gun(a, at=(16, -50, 12))

    def box_behind(guns: list) -> list:
        """The box's dispenser, set off in the same tick behind those: its level events."""
        for pos in (gun.trigger, gun.at, gun.front):
            setblock(a, pos, "air")
        setblock(a, gun.at, f"dispenser[facing=east]{{Items:[{box}]}}")
        for line in guns:
            a.send("chat_command", mc.mc_str(line))
        a.send("chat_command", mc.mc_str("setblock %d %d %d redstone_block" % gun.trigger))
        mark = len(a.level_events)
        run_command(a, "tick step 6", ticks=12)
        settle(a, ticks=5)
        return [(e[0], e[2]) for e in a.level_events[mark:] if e[1] == gun.at]

    for i in range(12):
        setblock(a, (2 * i - 8, -60, 2), f"dispenser[facing=north]{{Items:[{stick}]}}")
    assert box_behind([f"setblock {2 * i - 8} -60 3 redstone_block" for i in range(12)]) == DID
    # ---- and where it has been spent: five hundred and seventy-six eggs of thirty kilobytes
    egg = 'id:"minecraft:pig_spawn_egg",count:1,components:{"minecraft:custom_data":{a:"' + "x" * 30_000 + '"}}'
    run_command(a, f"fill 0 -58 -30 23 -58 -7 dispenser[facing=down]{{Items:[{{Slot:0b,{egg}}}]}}")
    assert box_behind(["fill 0 -57 -30 23 -57 -7 redstone_block"]) == STOPPED
    assert "white_shulker_box" in tag_of(a, gun.at, "Items") and not items_of(a, "kWhiteShulkerBox")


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


# ----------------------------------------------------------------------------- who an ENTITY_DIE is of: what died, and not who broke it

def _broken_by(a: Client, what: str, who: str = "@s", kind: str = "player_attack") -> None:
    """One hit on whatever has the tag "it", put down to somebody, as a blow of theirs is."""
    said = run_command(a, f"damage @e[tag=it,limit=1] 10 minecraft:{kind} by {who}")["said"]
    assert said and said[0].get("translate") == "commands.damage.success", (what, said)


@test()
def catalyst_takes_nothing_of_who_breaks_a_frame_or_a_stand(srv: Server):
    """BlockAttachedEntity.kill, ArmorStand.kill(level, source): "gameEvent(ENTITY_DIE)", of itself. A catalyst that hears a frame, a painting or a knot go does
    nothing, for none of them lives; for an armor stand it blooms, and nothing spreads, for that is worth nothing. Who broke them has all their
    experience still: they leave it when they die."""
    a, b, _, _ = hurt_start(srv)
    B = mc.BLOCK
    catalyst = (8, -60, 14)
    assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
    setblock(a, catalyst, "sculk_catalyst")
    setblock(a, (10, -60, 17), "stone")
    setblock(a, (12, -60, 14), "oak_fence")
    run_command(a, "gamemode survival Bob")
    run_command(a, "experience set Bob 3 levels")
    b.send("move_player_pos", struct.pack(">dddB", 10.5, -60.0, 15.5, 1))
    collect(a, ticks=4)
    lit = B["kSculkCatalyst"] - 1
    for line, blooms in (('item_frame 10.5 -59.5 16.97 {Facing:2b,Tags:[it]}', False), ('painting 10.5 -59.5 16.97 {facing:0b,variant:"minecraft:kebab",Tags:[it]}', False),
                         ("leash_knot 12 -60 14 {Tags:[it]}", False), ("armor_stand 10.5 -60 15.5 {Tags:[it]}", True)):
        what = line.split()[0]
        run_command(a, f"summon {line}")
        step_game(a, 1)
        # (An arrow breaks a stand at once: ALWAYS_KILLS_ARMOR_STANDS.)
        _broken_by(a, what, "Bob", "arrow" if blooms else "player_attack")
        got = step_game(a, 2)
        assert (got.get(catalyst) == lit or a.block_at(catalyst) == lit) == blooms, (what, got)
        assert cursors_of(a, catalyst) == "[]" and B["kSculk"] not in got.values(), (what, got, cursors_of(a, catalyst))
        step_game(a, 12)
        run_command(a, "kill @e[tag=it]")
        run_command(a, "kill @e[type=item]")
    # ---- Bob dies there: his twenty-one points go into the ground
    run_command(a, "kill Bob", ticks=4)
    got = step_game(a, 3)
    assert [pos for pos, s in got.items() if s == B["kSculk"]], got


@test()
def shrieker_knows_who_broke_a_frame_or_a_stand(srv: Server):
    """SculkShriekerBlockEntity.tryGetPlayer, getLastDamagingEntity: a sensor clicks for what died, and the shrieker that hears it shrieks at the player who broke
    it, though it is gone by then. Broken by nobody, or by who is no player, it stays silent."""
    a, b, _, _ = hurt_start(srv)
    B = mc.BLOCK
    for line in ("tick freeze", "difficulty easy", "gamerule spawn_mobs false"):
        assert run_command(a, line)["said"], line
    sensor, shrieker = (8, -60, 20), (8, -60, 23)
    setblock(a, (10, -60, 21), "stone")
    run_command(a, f"summon zombie 40.5 -60 40.5 {{NoAI:1b,Silent:1b,PersistenceRequired:1b,Tags:[mob]}}")
    for line, kind in (('item_frame 10.5 -59.5 20.97 {Facing:2b,Tags:[it]}', "player_attack"), ("armor_stand 10.5 -60 19.5 {Tags:[it]}", "arrow")):
        for who, shrieks in (("Alice", True), ("@e[tag=mob,limit=1]", False), (None, False)):
            for at in (sensor, shrieker):
                setblock(a, at, "air")
            run_command(a, f"summon {line}")
            step_game(a, 45)
            setblock(a, shrieker, "sculk_shrieker")
            setblock(a, sensor, "sculk_sensor")
            step_game(a, 3)
            mark = len(a.level_events)
            if who:
                _broken_by(a, line, who, kind)
            else:
                run_command(a, "kill @e[tag=it]")
            got = step_game(a, 12)
            assert sensor in got, (line, who, "the sensor heard nothing", got)
            assert ((3007, shrieker) in [e[:2] for e in a.level_events[mark:]]) == shrieks, (line, who, a.level_events[mark:], got)
            run_command(a, "kill @e[type=item]")


@test(gamemode="survival")
def warden_is_angry_at_who_took_a_frame_down(srv: Server):
    """Warden.VibrationUser: a frame that goes is heard, for it is nobody that lives, and the warden is angrier at who broke it (getLastDamagingEntity) and goes to
    where it hung. An armor stand lives and is nobody a warden would hunt (canTargetEntity): it does not hear that one go, whoever broke it."""
    a = brain_start(srv)
    x, y, z = SPAWN[0], SPAWN[1], SPAWN[2] + 10
    setblock(a, (12, -60, 19), "stone")
    e = _warden(a, x, y, z, memories=W_NOT_YET + ',"minecraft:sniff_cooldown":{value:{},ttl:100000L}')
    hers = _warden_int(W_ALICE)
    step_game(a, 2)

    def broken(line: str, kind: str) -> tuple:
        """What it hears of that going, forty-five ticks after it was put there (VIBRATION_COOLDOWN is over): its clicks, and how angry it was and is."""
        run_command(a, f"summon {line}")
        step_game(a, 45)
        a.vibrations.clear()
        mark, was = len(a.sounds), _warden_anger(a)
        _broken_by(a, line, "@s", kind)
        step_game(a, 8)
        assert bool(a.vibrations) == ("TendrilClicks" in _warden_heard(a, mark)), (line, a.vibrations, a.sounds[mark:])
        return bool(a.vibrations), was, _warden_anger(a)
    # (The frame first: one that hears nothing for long enough digs itself in.)
    assert broken("item_frame 12.5 -59.5 18.97 {Facing:2b,Tags:[it]}", "player_attack") == (True, {}, {hers: 35})
    assert _place(a, e, "disturbance_location") == (12, -60, 18), _brain(a, e)
    heard, was, now = broken("armor_stand 12.5 -60 17.5 {Tags:[it]}", "arrow")
    assert not heard and now[hers] <= was[hers] <= 35 and _warden_pose(e) == "Standing", (heard, was, now, _warden_pose(e))


@test()
def sign_that_may_run_commands_has_no_filtered_lines():
    """SignBlockEntity.resolveLines, SignText.Mutable: one with `allow_op_features` goes through "asMutable()" as it is loaded, whose filtered lines are made of
    `messages` too - and two lists that are one are not kept. Any other keeps them. What an item's component lays over a sign afterwards is there until the
    sign is loaded again."""
    lines = 'messages:["a","b","",""],filtered_messages:["*","b","",""]'
    with _PacksWorld() as w:
        a, _ = _login_in(w)
        plain_, may, later = (8, -60, 11), (10, -60, 11), (12, -60, 11)
        setblock(a, plain_, f"oak_sign{{front_text:{{{lines}}},back_text:{{{lines}}}}}")
        setblock(a, may, f"oak_sign{{allow_op_features:1b,front_text:{{{lines}}},back_text:{{{lines}}}}}")
        setblock(a, later, f"oak_sign{{front_text:{{{lines}}}}}")
        said = {pos: block_data(w.srv, pos) for pos in (plain_, may, later)}
        assert said[plain_].count("filtered_messages") == 2 and said[later].count("filtered_messages") == 1, said
        assert "filtered_messages" not in said[may] and said[may].count('messages: ["a", "b", "", ""]') == 2, said[may]
        # ---- it is given the right by a tag: all of it is loaded anew
        run_command(a, "data merge block 12 -60 11 {allow_op_features:1b}")
        said = block_data(w.srv, later)
        assert "allow_op_features: 1b" in said and "filtered_messages" not in said and '"a"' in said, said
        # ---- and one an item has laid its lines over: they are there, and are gone with the next start
        placed = (8, -60, 12)
        run_command(a, "item replace entity @s weapon.mainhand with oak_sign[block_entity_data={id:\"minecraft:sign\",allow_op_features:1b},"
                       f"sign_text_front={{{lines}}}]")
        click(a, (8, -61, 12), 1, 700)
        collect(a)
        said = block_data(w.srv, placed)
        assert "allow_op_features: 1b" in said and said.count("filtered_messages") == 1, said
        w.stop()
        a, _ = _login_in(w)
        said = {pos: block_data(w.srv, pos) for pos in (plain_, may, later, placed)}
        assert said[plain_].count("filtered_messages") == 2, said
        assert not [pos for pos in (may, later, placed) if "filtered_messages" in said[pos]] and '"a"' in said[placed], said
        w.stop()
