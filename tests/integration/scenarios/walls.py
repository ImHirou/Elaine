# SPDX-License-Identifier: GPL-3.0-or-later
# Who is a wall to whatever moves (Entity.canBeCollidedWith: docs/conventions/physics.md, "Who is a wall"), and what becomes of what stands on
# one that goes.

# What stands on a wall as on a block: how a client knows it, its name for /summon, what its tag says. On a block each of them comes to rest and has
# no more ticks of its own (Game::sleep) - by a rule of its own, but for the first two.
STAND_ON_WALLS = (("kPig", "pig", NO_SPEED), ("kArmorStand", "armor_stand", ""), ("kOakBoat", "oak_boat", ""), ("kMinecart", "minecart", ""),
                  ("kItem", "item", 'Item:{id:"minecraft:stick",count:1},PickupDelay:32767s'))


@test()
def walls_that_go_let_fall_what_stood_on_them(srv: Server):
    """A pig, an armor stand, a boat, a cart and an item, on a shulker each, and on another boat. For two seconds they stand there, long enough to be at rest
    on a block; then the shulker is killed - and no wall while it is dying - or is elsewhere, the boat breaks, is elsewhere, or is rowed from under them, and
    nobody tells them. Each falls to the ground: on a wall nothing is at rest (phys::World::walled). And a cart that a shulker holds up on a slope rolls down
    it."""
    a = wet_start(srv)
    y = SPAWN[1]
    SHUT = "NoAI:1b,AttachFace:0b"
    WALLS = (("shulker that dies", "shulker", SHUT, 1.0), ("shulker that is elsewhere", "shulker", SHUT, 1.0),
             ("boat that breaks", "oak_boat", "", RIM), ("boat that is elsewhere", "oak_boat", "", RIM), ("boat that is rowed away", "oak_boat", "", RIM))
    place = lambda row, i: (SPAWN[0] + 4 + 3 * i, SPAWN[2] - 6 + 3 * row)          # noqa: E731

    def does(line: str, says: str) -> None:
        said = run_command(a, line, ticks=1)["said"]
        assert len(said) == 1 and said[0].get("translate") == says, (line, said)

    put, tops = {}, {}
    for row, (wall, kind, more, top) in enumerate(WALLS):
        for i, (shown_as, name, tag) in enumerate(STAND_ON_WALLS):
            x, z = place(row, i)
            does(f'summon {kind} {x} {y} {z} {{Tags:["w{row}","w{row}_{i}"]{"," + more if more else ""}}}', "commands.summon.success")
            does(f"summon {name} {x} {y + 2.25} {z} {{{tag}}}", "commands.summon.success")
            put[f"{name} on a {wall}"], tops[f"{name} on a {wall}"] = (shown_as, (x, y + 2.25, z)), top
    # ...and a cart on a slope, which leans on a shulker: one a block up, for that is how high a cart goes on a slope before it is put on the rail
    # (OldMinecartBehavior.moveAlongTrack). On a level rail it leans on nobody, and may rest beside a wall (Game::tick_minecart).
    for at, what in (((3, -60, 17), "stone"), ((3, -59, 17), "rail[shape=east_west]"), ((2, -60, 17), "rail[shape=ascending_east]")):
        assert at in setblock(a, at, what), what
    does(f'summon shulker 1.5 {y + 1} 17.5 {{Tags:["w0"],{SHUT}}}', "commands.summon.success")
    does(f"summon minecart 2.5 {y + 0.5} 17.5", "commands.summon.success")
    settle(a)
    (leans,) = (e for e in of_type(a, "kMinecart").values() if e.spawned[0][2] == 17.5)
    stand = {what: e for what, (shown_as, at) in put.items() for e in of_type(a, shown_as).values() if math.dist(e.spawned[0], at) < 1e-6}
    assert stand.keys() == put.keys(), put.keys() - stand.keys()
    # (As its client knows it, which is told where an item is every twenty ticks.)
    off = lambda at: {what: e.pos for what, e in stand.items() if abs(e.pos[1] - y - at[what]) > 1e-3}         # noqa: E731
    step_game(a, 60)
    assert not off(tops), off(tops)
    assert abs(leans.pos[0] - (2.0 + 0.98 / 2)) < 1e-3, leans.pos

    does("kill @e[tag=w0]", "commands.kill.success.multiple")
    does(f"tp @e[tag=w1] {SPAWN[0] + 30} {y} {SPAWN[2]}", "commands.teleport.success.location.multiple")
    does("kill @e[tag=w2]", "commands.kill.success.multiple")
    does(f"tp @e[tag=w3] {SPAWN[0] + 30} {y} {SPAWN[2] + 6}", "commands.teleport.success.location.multiple")
    for i in range(len(STAND_ON_WALLS)):
        x, z = place(4, i)
        does(f"ride @s mount @e[tag=w4_{i},limit=1]", "commands.ride.mount.success")
        a.send("move_vehicle", mc.move_vehicle(x, y, z + 4.0, 0.0, 0.0, False))
        does("ride @s dismount", "commands.ride.dismount.success")
        assert _entity_tag(a, f"@e[tag=w4_{i},limit=1]", "Pos[2]") == f"{z + 4.0}d"
    step_game(a, 45)
    assert not off(dict.fromkeys(tops, 0.0)), off(dict.fromkeys(tops, 0.0))
    assert leans.pos[0] < 2.1 and leans.pos[1] == y, leans.pos


@test()
def walls_at_times_let_go_of_all_but_a_boat_and_a_cart(srv: Server):
    """A happy ghast is a wall while it holds still (HappyGhast.canBeCollidedWith). As it does so no more, a pig, an armor stand and an item that stood on it
    fall through it. A boat and a cart do not: they are stopped by whoever can be pushed as well (AbstractBoat.canVehicleCollide: "entity.canBeCollidedWith(
    vehicle) || entity.isPushable()"), and stand on it as long as it lives; then they fall too."""
    a = wet_start(srv)
    x, y, z = SPAWN[0] + 6, SPAWN[1], SPAWN[2]
    # (Its first sixty ticks count nothing down: HappyGhast.tick.)
    ghast = _mob(a, "kHappyGhast", f'summon happy_ghast {x} {y + 3} {z} {{{GHAST_HANGS},still_timeout:20,Rotation:[0f,0f],Tags:["g"]}}')
    top = y + 7.0
    # (The pig over its very middle: from anywhere else it would push the ghast out from under the others as it falls through it - Entity.push.
    # The boat as far from it as there is room: it takes in who is within a fifth of a block of it.)
    corners = ((0.0, 0.0), (-1.6, 1.6), (-1.6, -1.6), (1.6, -1.6), (1.6, 1.6))
    stand = {name: _mob(a, shown_as, f"summon {name} {x + dx} {top + 0.5} {z + dz} {{{tag}}}")
             for (shown_as, name, tag), (dx, dz) in zip(STAND_ON_WALLS, corners)}
    high = lambda: {name: round(e.pos[1] - y, 3) for name, e in stand.items()}         # noqa: E731
    step_game(a, 60)
    assert _ghast_shows(ghast, "kStaysStill") and high() == dict.fromkeys(stand, 7.0), high()

    assert _until(a, lambda: not _ghast_shows(ghast, "kStaysStill"), 40) is not None
    step_game(a, 45)
    assert high() == dict(pig=0.0, armor_stand=0.0, item=0.0, oak_boat=7.0, minecart=7.0), high()
    run_command(a, "kill @e[tag=g]")
    step_game(a, 45)
    assert high() == dict.fromkeys(stand, 0.0), high()
