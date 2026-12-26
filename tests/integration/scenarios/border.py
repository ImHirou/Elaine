# SPDX-License-Identifier: GPL-3.0-or-later
# The world border (docs/conventions/world-border.md). What a vanilla server makes of the same, and of much more, is compared by
# tools/vanilla/record_steps/border.py.

BORDER_NEW = {"x": 0.0, "z": 0.0, "size": 5.9999968e7, "target": 5.9999968e7, "ticks": 0, "most": 29999984, "warning_distance": 5, "warning_time": 300}


def _border_start(srv: Server) -> tuple:
    a, b = srv.client(), srv.client()
    for c, name in ((a, "Alice"), (b, "Bob")):
        c.order = []
        join(c, name)
    a.expect("player_info_update")
    for c in (a, b):
        c.send("player_loaded")
    settle(a, b)
    make_op(srv, a, "Alice")
    return a, b


def _border_is(a: Client, size: float, x: float = SPAWN[0], z: float = SPAWN[2]) -> None:
    """There at once, about the place the scenarios begin at."""
    run_command(a, f"worldborder center {x} {z}", ticks=1)
    run_command(a, f"worldborder set {size}", ticks=1)
    assert (a.border["x"], a.border["z"], a.border["target"]) == (x, z, size), a.border


def _border_pass(*clients: Client, ticks: int = 4) -> None:
    """settle(), where blocks change and somebody is taken elsewhere meanwhile."""
    for _ in range(ticks):
        for c in clients:
            collect(c, ticks=1, teleports=[])


def _border_numbers(tag: str) -> list:
    return [float(v.strip().rstrip("dfbsL")) for v in tag.strip("[]").split(",")]


@test()
def border_is_told_to_who_is_in_its_dimension(srv: Server):
    """initialize_border begins what a level tells who comes into it (sendLevelInfo: before the spawn); each change of it goes to
    everyone in that dimension and to nobody else, the changes no client asks for (damage) to nobody; one that joins while it moves
    is told how far it has come and what it still has to go; and the nether has one of its own."""
    a, b = _border_start(srv)
    for c in (a, b):
        assert c.border_log == [("initialize_border", BORDER_NEW)], c.border_log
        assert c.order.index("initialize_border") < c.order.index("set_default_spawn_position"), c.order
    assert said_one(a, "worldborder center 100.5 -3") == tr("commands.worldborder.center.success", "100.50", "-2.50")     # (the middle of that block)
    assert said_one(a, "worldborder set 300") == tr("commands.worldborder.set.immediate", "300.0")
    assert said_one(a, "worldborder set 300") == failure(tr("commands.worldborder.set.failed.nochange"))
    assert said_one(a, "worldborder damage amount 1") == tr("commands.worldborder.damage.amount.success", "1.00")
    assert said_one(a, "worldborder damage buffer 1.5") == tr("commands.worldborder.damage.buffer.success", "1.50")
    assert said_one(a, "worldborder warning distance 9") == tr("commands.worldborder.warning.distance.success", 9)
    assert said_one(a, "worldborder warning time 2s") == tr("commands.worldborder.warning.time.success", "2.00")
    settle(a, b)
    told = [("set_border_center", {"x": 100.5, "z": -2.5}), ("set_border_size", {"size": 300.0, "target": 300.0, "ticks": 0}),
            ("set_border_warning_distance", {"warning_distance": 9}), ("set_border_warning_delay", {"warning_time": 40})]
    assert a.border_log[1:] == b.border_log[1:] == told, (a.border_log, b.border_log)

    # ---- one that moves: by commands that count its ticks while the game stands.
    run_command(a, "tick freeze")
    mark = len(b.border_log)
    assert said_one(a, "worldborder set 100 10s") == tr("commands.worldborder.set.shrink", "100.0", "10.00")
    settle(a, b)
    assert b.border_log[mark:] == [("set_border_lerp_size", {"size": 300.0, "target": 100.0, "ticks": 200})], b.border_log[mark:]
    assert said_one(a, "worldborder get") == tr("commands.worldborder.get", "300"), "it stands while the game does"
    step_game(a, 50)
    assert said_one(a, "worldborder get") == tr("commands.worldborder.get", "250")
    c = srv.client()
    join(c, "Carol")
    assert c.border == {"x": 100.5, "z": -2.5, "size": 250.0, "target": 100.0, "ticks": 150, "most": 29999984, "warning_distance": 9, "warning_time": 40}, c.border
    c.close()
    for one in (a, b):
        one.expect("player_info_update")
        one.expect("player_info_remove")
    run_command(a, "tick unfreeze")

    # ---- the nether's is another.
    mark = len(b.border_log)
    got = cross_over(a, "execute in minecraft:the_nether run tp @s 0.5 80 0.5")
    assert got["order"].index("initialize_border") == got["order"].index("player_abilities") + 1, got["order"]
    assert a.border == BORDER_NEW, a.border
    assert said_one(a, "worldborder set 50") == tr("commands.worldborder.set.immediate", "50.0")
    settle(a, b)
    assert a.border["target"] == 50.0 and len(b.border_log) == mark, b.border_log[mark:]


@test(gamemode="survival", difficulty="normal")
def border_hurts_a_player_that_is_beyond_its_buffer(srv: Server):
    """LivingEntity.baseTick: nothing within it nor within its buffer, one point at the least beyond, more the further out - and nobody
    but a player."""
    a, b, _, idb = hurt_start(srv)
    run_command(a, "worldborder damage buffer 2")
    _border_is(a, 20.0)
    srv.console(f"summon pig {SPAWN[0] + 14} {SPAWN[1]} {SPAWN[2] + 2} {{Tags:[p],{NO_SPEED}}}")

    def loses(dx: float) -> list:
        """What each blow took of it in some twenty ticks so far east of the border's middle."""
        run_command(a, f"tp Bob {SPAWN[0]} {SPAWN[1]} {SPAWN[2]}")
        run_command(a, "effect give Bob minecraft:instant_health 1 5")
        _border_pass(a, b, ticks=15)
        mark, full = len(b.health_log), b.health
        assert full == 20.0, full
        run_command(a, f"tp Bob {SPAWN[0] + dx} {SPAWN[1]} {SPAWN[2]}")
        collect(b, ticks=16, teleports=[])
        seen = [full] + [h for h, _, _ in b.health_log[mark:]]
        return [round(x - y, 4) for x, y in zip(seen, seen[1:]) if x > y]
    assert loses(9.5) == [] and loses(11.5) == [], "within it, and within its buffer"
    lost = loses(12.5)      # (it stands still there: nothing else has anything to say about its health)
    assert lost and set(lost) == {1.0}, lost
    lost = loses(30.0)      # (20 blocks out, less two: floor(18 * 0.2) = 3)
    assert lost and set(lost) == {3.0}, lost
    assert _entity_tag(a, "@e[tag=p,limit=1]", "Health") == "10.0f"
    mark = len(a.chat)
    run_command(a, "worldborder damage amount 100")
    pass_ticks((a, b), lambda got: b.death_message is not None)
    settle(a, b)
    assert "death.attack.outsideBorder" in json.dumps(b.death_message), b.death_message


@test()
def border_stops_what_moves_and_wakes_what_rests(srv: Server):
    """A wall to an item that is thrown at it; an arrow comes back from it (deflect: a fifth of its way) where a snowball bursts;
    and what lies at rest is in its way when it comes: an item is pushed about, once it is over it - while one that is further in
    lies where it lay."""
    a, b = _border_start(srv)
    _border_is(a, 20.0)
    x, y, z = SPAWN
    line = x + 10.0         # (8.5: the line is at 18.5, the wall at 19)
    run_command(a, f'summon item {x + 8} {y + 1} {z} {{Tags:[i],Motion:[1.5d,0.2d,0d],PickupDelay:32767s,Item:{{id:"minecraft:stone",count:1}}}}')
    settle(a, b, ticks=60)
    at = _border_numbers(_entity_tag(a, "@e[tag=i,limit=1]", "Pos"))
    assert abs(at[0] - (19.0 - 0.125)) < 1e-6 and at[1] == y, at
    run_command(a, f"summon arrow {x + 8} {y + 1} {z} {{Tags:[r],Motion:[1.2d,0d,0d]}}")
    settle(a, b, ticks=30)
    at = _border_numbers(_entity_tag(a, "@e[tag=r,limit=1]", "Pos"))
    assert at[0] < line, at
    run_command(a, "kill @e[type=arrow]")
    run_command(a, f"summon snowball {x + 8} {y + 1} {z} {{Motion:[1.2d,0d,0d]}}")
    settle(a, b, ticks=10)
    assert not of_type(a, "kSnowball")

    # ---- it comes in over what lies there.
    run_command(a, f'summon item {x + 2} {y} {z} {{Tags:[k],PickupDelay:32767s,Item:{{id:"minecraft:stone",count:1}}}}')
    settle(a, b, ticks=60)
    lay = _entity_tag(a, "@e[tag=k,limit=1]", "Pos")
    was = _entity_tag(a, "@e[tag=i,limit=1]", "Pos")
    run_command(a, "worldborder set 19")        # (its wall is at 18 now, and the item within a block of the line: at 18.875)
    settle(a, b, ticks=10)
    assert _entity_tag(a, "@e[tag=i,limit=1]", "Pos") != was       # (where to is a draw: to the nearest room there is, either way)
    assert _entity_tag(a, "@e[tag=k,limit=1]", "Pos") == lay


@test()
def border_keeps_hands_and_blocks_from_what_is_outside(srv: Server):
    """Level.mayInteract, of a block and of who stands in one; ServerboundInteract and attack; a hopper beyond the line does not
    work (LevelChunk.isTicking), one within it does; a piston pushes nothing over it."""
    a, b = _border_start(srv)
    x, y, z = int(SPAWN[0]), int(SPAWN[1]), int(SPAWN[2])
    _border_is(a, 20.0, x - 9.0 + 1, SPAWN[2])      # (the line: x + 2)
    within, outside = (x + 1, y - 1, z), (x + 2, y - 1, z)
    stone, air, grass = mc.BLOCK["kStone"], 0, mc.BLOCK["kGrassBlock"]
    give(a, 36, mc.ITEM["kStone"], 64)
    a.send(*clicking(within, 1, 901))
    _border_pass(a, b)
    assert a.block_at((x + 1, y, z)) == stone
    a.send(*clicking(outside, 1, 902))
    _border_pass(a, b)
    assert a.block_at((x + 2, y, z)) == air
    # (...nor is anything broken there.)
    for at, left in (((x + 1, y, z), air), (outside, grass)):
        a.send("player_action", varint(0) + mc.pack_block_pos(*at) + b"\x01" + varint(900))
        _border_pass(a, b)
        assert a.block_at(at) == left, at
    for tag, dx in (("w", 1), ("o", 2)):
        run_command(a, f"summon armor_stand {x + dx + 0.5} {y} {z + 0.5} {{Tags:[{tag}]}}")
    _border_pass(a, b)
    stands = {e.spawned[0][0]: i for i, e in of_type(a, "kArmorStand").items()}
    for _ in range(2):
        for i in stands.values():
            a.send("attack", varint(i))
        _border_pass(a, b, ticks=6)
    assert [e.spawned[0][0] for e in of_type(a, "kArmorStand").values()] == [x + 2.5], stands

    for dx in (1, 2):
        setblock(a, (x + dx, y, z + 3), "chest")
        setblock(a, (x + dx, y + 1, z + 3), 'hopper[facing=down]{Items:[{Slot:0b,id:"minecraft:stone",count:1}]}')
    _border_pass(a, b, ticks=20)
    holds = [shown(said_one(a, f"data get block {x + dx} {y} {z + 3} Items")["with"][-1]) for dx in (1, 2)]
    assert "minecraft:stone" in holds[0] and holds[1] == "[]", holds

    for front, moved in ((x + 1, False), (x, True)):
        setblock(a, (front - 1, y, z - 3), "piston[facing=east]")
        setblock(a, (front, y, z - 3), "stone")
        setblock(a, (front - 1, y, z - 4), "redstone_block")
        _border_pass(a, b, ticks=8)
        assert (a.block_at((front + 1, y, z - 3)) == stone) == moved, front
        run_command(a, f"fill {front - 1} {y} {z - 4} {front + 1} {y} {z - 3} air")
        _border_pass(a, b, ticks=8)


@test()
def border_is_kept_with_the_world():
    """world.json has a border by its dimension, whose numbers are WorldBorder.Settings' - one that moves goes on where it was -, and
    none of one that is as it is made; what is no number of a border's is not believed."""
    world = tempfile.mkdtemp(prefix="world-border-")
    srv = None
    try:
        srv = Server(EXE, world=world)
        a, b = _border_start(srv)
        run_command(a, "tick freeze")
        for line in ("center 10.5 -20.0", "set 400", "set 200 100s", "damage amount 2.5", "damage buffer 0", "warning distance 11", "warning time 13"):
            run_command(a, f"worldborder {line}")
        step_game(a, 20)
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        path = os.path.join(world, "world.json")
        with open(path) as f:
            kept = json.load(f)
        assert kept["world_border"] == {"minecraft:overworld": {
            "center_x": 10.5, "center_z": -20.0, "damage_per_block": 2.5, "safe_zone": 0.0, "warning_blocks": 11, "warning_time": 13,
            "size": 398.0, "lerp_time": 1980, "lerp_target": 200.0}}, kept["world_border"]

        srv = Server(EXE, world=world)
        a, b = _border_start(srv)
        first = a.border_log[0][1]
        assert (first["x"], first["z"], first["target"], first["warning_distance"], first["warning_time"]) == (10.5, -20.0, 200.0, 11, 13), first
        assert 200.0 < first["size"] <= 398.0 and first["ticks"] == round((first["size"] - 200.0) * 10), first
        assert said_one(a, "worldborder damage amount 2.5") == failure(tr("commands.worldborder.damage.amount.failed"))
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)

        kept["world_border"] = {"minecraft:overworld": {"center_x": 1e300, "size": -4, "lerp_time": -3, "warning_blocks": "many", "warning_time": -1},
                                "minecraft:the_nether": [], "minecraft:nowhere": {"size": 3}}
        with open(path, "w") as f:
            json.dump(kept, f)
        srv = Server(EXE, world=world)
        a, b = _border_start(srv)
        assert a.border == BORDER_NEW, a.border
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def border_of_a_vanilla_world_is_imported():
    """data/minecraft/world_border.dat, in the directory of each dimension (WorldBorder.Settings' codec); of a file that lacks one of
    its fields there is a new border, as on a vanilla server."""
    import gzip
    world = tempfile.mkdtemp(prefix="world-border-old-")
    srv = None
    try:
        anvil_world(world)
        whole = {"center_x": mc.Double(12.0), "center_z": mc.Double(-7.5), "damage_per_block": mc.Double(0.5), "safe_zone": mc.Double(1.0),
                 "warning_blocks": 3, "warning_time": 77, "size": mc.Double(900.0), "lerp_time": mc.Long(0), "lerp_target": mc.Double(900.0)}
        for where, border in (("overworld", whole), ("the_nether", {k: v for k, v in whole.items() if k != "safe_zone"})):
            at = os.path.join(world, "dimensions", "minecraft", where, "data", "minecraft")
            os.makedirs(at, exist_ok=True)
            with open(os.path.join(at, "world_border.dat"), "wb") as f:
                f.write(gzip.compress(anvil_named({"DataVersion": mc.META["world_version"], "data": border})))
        srv = Server(EXE, world=world)
        a, b = _border_start(srv)
        assert a.border == {"x": 12.0, "z": -7.5, "size": 900.0, "target": 900.0, "ticks": 0, "most": 29999984, "warning_distance": 3, "warning_time": 77}, a.border
        cross_over(a, "execute in minecraft:the_nether run tp @s 0.5 80 0.5")
        assert a.border == BORDER_NEW, a.border
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def border_that_leaves_the_spawn_out_has_the_dead_come_back_in_its_middle(srv: Server):
    """Level.getWorldBorderAdjustedRespawnData: on top of the ground there, for as long as the world's spawn is not within it - also of
    one who comes back from another dimension, whose game is told of it; and a newcomer appears where the spawn was set."""
    a, b = _border_start(srv)
    run_command(a, f"setworldspawn {int(SPAWN[0])} {int(SPAWN[1])} {int(SPAWN[2])}")
    setblock(a, (40, -57, 24), "stone")
    _border_is(a, 10.0, 40.5, 24.5)
    _border_pass(a, b)

    def dies(c: Client) -> tuple:
        c.send("chat_command", mc.mc_str("kill @s")) if c is a else srv.console("kill Bob")
        pass_ticks((a, b), lambda got: c.death_message is not None)
        at = come_back(c)["teleport"]["pos"]
        c.send("player_loaded")         # (until it has said so nothing kills it)
        return at
    assert dies(b) == (40.5, -56.0, 24.5)
    # (PlayerSpawnFinder.findSpawn: "if (distToBorder <= 1) radius = 1", whatever the rule respawn_radius says: one of nine places.)
    c = srv.client()
    at = join(c, "Carol")["teleport"]["pos"]
    assert max(abs(at[0] - SPAWN[0]), abs(at[2] - SPAWN[2])) <= 1.0 and at[1] == SPAWN[1], at
    c.close()
    for one in (a, b):
        one.expect("player_info_update")
        one.expect("player_info_remove")
    run_command(a, "worldborder set 1000")
    _border_pass(a, b)
    assert dies(b) == SPAWN
