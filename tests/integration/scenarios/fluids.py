# SPDX-License-Identifier: GPL-3.0-or-later
# What a fluid is and does since 26.4, where its source and its flow are one fluid (docs/conventions/fluids.md). How it flows is in run.py (water_*, lava_*).


@test()
def fluids_lava_breaks_what_it_washes_away(srv: Server):
    """What gives way to lava hisses and then breaks as anything does that breaks by itself (LavaFluid.beforeDestroyingBlock, then FlowingFluid.spreadTo's
    Level.destroyBlock): it is seen to, and what it drops is there - and then in the lava, which is the end of it. A slab holds its ground, unheard."""
    a = wet_start(srv)
    lava, torch, pos = mc.BLOCK["kLava"], mc.BLOCK["kTorch"], (9, -60, 12)
    for line in ("setblock 9 -60 12 torch", "setblock 8 -60 13 oak_slab", "setblock 8 -60 12 lava"):
        run_command(a, line)
    assert not a.level_events
    got = step_game(a, 30)
    dropped = [e.data[D_ITEM][1][:2] for e in of_type(a, "kItem").values()]
    assert got == {p: lava + 2 for p in (pos, (7, -60, 12), (8, -60, 11))}, got
    assert a.level_events == [(LAVA_FIZZ, pos, 0, False), (DESTROY_BLOCK, pos, torch, False)], a.level_events
    assert dropped == [(I["kTorch"], 1)], dropped
    step_game(a, 10)
    assert not of_type(a, "kItem"), "it burns"


@test()
def fluids_water_beside_blue_ice_is_brittle_ice(srv: Server):
    """LiquidBlock.shouldSpreadLiquid, of water: with blue ice on one of its four sides it is brittle ice at once, still or flowing, whichever of the two came
    first; and nobody hears of it. Under blue ice, on it, and beside other ice it is water; and water in a block that holds it is not asked."""
    a = wet_start(srv)
    B = mc.BLOCK
    water, brittle = B["kWater"], B["kBrittleIce"]
    # The ice is there, the water comes; the water is there, the ice comes.
    for n, (dx, dz) in enumerate(((0, -1), (1, 0), (0, 1), (-1, 0))):
        x, z = 4 + 4 * n, 12
        run_command(a, f"setblock {x + dx} -60 {z + dz} blue_ice")
        assert run_command(a, f"setblock {x} -60 {z} water")["blocks"] == {(x, -60, z): brittle}, (dx, dz)
    run_command(a, "setblock 4 -61 4 water")            # (in the ground: it has nowhere to go)
    assert run_command(a, "setblock 5 -61 4 blue_ice")["blocks"] == {(5, -61, 4): B["kBlueIce"], (4, -61, 4): brittle}
    # Flowing water: it comes to the ice, and is ice where it arrives. From there nothing goes on; elsewhere it does.
    for line in ("fill 6 -60 -11 11 -60 -11 stone", "fill 6 -60 -9 11 -60 -9 stone", "setblock 5 -60 -10 stone", "setblock 9 -60 -11 blue_ice", "setblock 6 -60 -10 water"):
        run_command(a, line)
    assert step_game(a, 5) == {(7, -60, -10): water + 1}
    assert step_game(a, 5) == {(8, -60, -10): water + 2}
    assert step_game(a, 5) == {(9, -60, -10): brittle}
    assert not a.level_events, a.level_events
    # Refused: blue ice above and below, packed ice beside, water that is in a slab.
    for line, state in (("setblock -4 -61 4 blue_ice", None), ("setblock -4 -60 4 water", water), ("setblock -8 -61 4 water", water), ("setblock -8 -60 4 blue_ice", None),
                        ("setblock -12 -60 4 packed_ice", None), ("setblock -11 -60 4 water", water)):
        got = run_command(a, line)["blocks"]
        assert brittle not in got.values() and (state is None or state in got.values()), (line, got)
    run_command(a, "setblock -12 -60 10 blue_ice")
    assert run_command(a, "setblock -11 -60 10 oak_slab[waterlogged=true]")["blocks"] == {(-11, -60, 10): slab("kOakSlab", "bottom", True)}


@test()
def fluids_what_lies_on_water_asks_for_a_source(srv: Server):
    """FluidState.isSourceOfType: a lily pad and frogspawn stay on a source of water and not on water that flows, though that is of the same fluid and so of the
    same tag (LilyPadBlock.mayPlaceOn, FrogspawnBlock.supportsFrogSpawn)."""
    a = wet_start(srv)
    B = mc.BLOCK
    water = B["kWater"]
    for x, level in ((4, 0), (8, 1), (12, 8)):
        run_command(a, f"setblock {x} -61 4 water[level={level}]")
        run_command(a, f"setblock {x} -61 10 water[level={level}]")
        run_command(a, f"setblock {x} -60 4 lily_pad")
        run_command(a, f"setblock {x} -60 10 frogspawn")
        # Something changes beside them: they are asked whether they stay (updateShape).
        pad = run_command(a, f"setblock {x + 1} -60 4 stone")["blocks"]
        spawn = run_command(a, f"setblock {x + 1} -60 10 stone")["blocks"]
        gone = level != 0
        assert (pad.get((x, -60, 4)) == AIR) is gone, (level, pad)
        assert (spawn.get((x, -60, 10)) == AIR) is gone, (level, spawn)
