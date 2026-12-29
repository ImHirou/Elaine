# SPDX-License-Identifier: GPL-3.0-or-later
# Villages (docs/conventions/villages.md): who goes about in a village and who attacks one, the cats that come to one, `/locate poi`, what an
# import takes of vanilla's points of interest, how long players were near a chunk and what a mob costs. Run in the names of run.py.
#
# A place is a village by a bed that somebody *holds*, and only a villager's mind takes one. So these worlds are vanilla's, written out by
# hand (anvil_world), and beside them lies a `poi.bin` of ours, by hand as well, that says that somebody does.

import contextlib

VILLAGE_BED = {"id": "minecraft:red_bed", "properties": {"facing": "north", "occupied": "false"}}


def _poi_file(records: dict) -> bytes:
    """`poi.bin` (world/poi.cpp, Index::write): u8 1, VarInt chunks, of each i32 x, i32 z and u8 sections - one here, the lowest: u8 which,
    VarInt records, each in three bytes, the least first: its place (y << 8 | z << 4 | x), its type << 12, the tickets that are free << 17.
    `records`: {(chunk x, chunk z): [(x, z, free), ...]}, beds that stand on the ground, sorted by nothing: whoever reads it does."""
    home = int(re.search(r"kHome = (\d+);", (mc._gen_dir() / "poi.hpp").read_text()).group(1))
    out = b"\x01" + mc.varint(len(records))
    for (cx, cz), beds in records.items():
        out += struct.pack(">iiBB", cx, cz, 1, 0) + mc.varint(len(beds))
        for x, z, free in beds:
            out += struct.pack("<I", 4 << 8 | (z & 15) << 4 | x & 15 | home << 12 | free << 17)[:3]
    return out


def _village_world(path: str, held: list, free: list = (), nothing_spawns: bool = False, inhabited: int = 0, vanillas: bool = False) -> None:
    """A vanilla world of nine chunks from the origin on, flat, by night, with beds: each at (x, z) of its head, its foot south of it. Those
    of `held` have no ticket left, as our file says that is there already - which an import of a world without a `poi/` leaves
    alone. `vanillas`: as vanilla's own says ("free_tickets", which a bed has one of), and there is none of ours. `nothing_spawns`: of the
    biome in which no list has anything (minecraft:the_void). `inhabited`: how long players were near each chunk."""
    import gzip
    anvil_world(path)
    version = mc.META["world_version"]
    biome = "minecraft:the_void" if nothing_spawns else "minecraft:desert"
    blocks, records = {}, {}
    for beds, tickets in ((held, 0), (free, 1)):
        for x, z in beds:
            for south, part in ((0, "head"), (1, "foot")):
                state = {"id": VILLAGE_BED["id"], "properties": {**VILLAGE_BED["properties"], "part": part}}
                blocks.setdefault((x >> 4, (z + south) >> 4), {})[(x & 15, 4, (z + south) & 15)] = state
            records.setdefault((x >> 4, z >> 4), []).append((x, z, tickets))
    overworld = os.path.join(path, "dimensions", "minecraft", "overworld")
    shutil.rmtree(os.path.join(overworld, "entities"))
    os.unlink(os.path.join(overworld, "region", "r.-1.-1.mca"))
    anvil_region(os.path.join(overworld, "region", "r.0.0.mca"), {
        (x, z): {**anvil_chunk(x, z, blocks.get((x, z)), biomes={y: {"palette": [biome]} for y in range(-4, 20)}),
                 "InhabitedTime": mc.Long(inhabited)}
        for x in range(3) for z in range(3)})
    if vanillas:
        anvil_region(os.path.join(overworld, "poi", "r.0.0.mca"), {
            at: {"DataVersion": version, "Sections": {"-4": {"Valid": mc.Byte(1), "Records": [
                {"pos": mc.IntArray([x, -60, z]), "type": "minecraft:home", "free_tickets": tickets} for x, z, tickets in of]}}}
            for at, of in records.items()})
    else:
        os.makedirs(os.path.join(path, "chunks", "minecraft", "overworld"))
        with open(os.path.join(path, "chunks", "minecraft", "overworld", "poi.bin"), "wb") as f:
            f.write(_poi_file(records))
    data = os.path.join(path, "data", "minecraft")
    with open(os.path.join(data, "world_clocks.dat"), "wb") as f:
        f.write(gzip.compress(anvil_named({"DataVersion": version, "data": {"minecraft:overworld": {"total_ticks": mc.Long(17000)}}})))
    with open(os.path.join(data, "world_gen_settings.dat"), "wb") as f:
        f.write(gzip.compress(anvil_named({"DataVersion": version, "data": {"seed": mc.Long(42), "dimensions": {
            "minecraft:overworld": {"type": "minecraft:overworld", "generator": {"type": "minecraft:flat", "settings": {
                "biome": biome, "features": mc.Byte(0), "lakes": mc.Byte(0), "structure_overrides": [],
                "layers": [{"block": "minecraft:bedrock", "height": 1}, {"block": "minecraft:sandstone", "height": 3}]}}}, **ANVIL_BELOW}}})))


@contextlib.contextmanager
def _village(held: list, free: list = (), nothing_spawns: bool = False, inhabited: int = 0, vanillas: bool = False, **settings):
    """...and a server that runs it."""
    world = tempfile.mkdtemp(prefix="world-village-")
    srv = None
    try:
        _village_world(world, held, free, nothing_spawns, inhabited, vanillas)
        srv = Server(EXE, world=world, start_timeout=30, **settings)
        yield srv
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


def _village_aim(a: Client, e) -> tuple | None:
    """Where the way leads that a mob goes, as an operator is told it. (GroundPathNavigation.findSurfacePosition: a target that is solid, as a
    bed and a door are, is the first block over it that is not.)"""
    path = a.debug_values.get((e.id, mc.DEBUG_SUBSCRIPTION["kEntityPaths"]))
    return path["target"] if path else None


@test()
def test_village_a_zombie_goes_through_one_by_night():
    """MoveThroughVillageGoal: by night a zombie in a village goes to within four blocks of one place that is held, and from there to the
    next it has not been to - never to the bed nobody holds, which is no part of a village. Not by day; and not where the last bed that was
    held is gone. (Each look draws ten places within fifteen blocks and asks which has a held one within ten: from the first bed the second,
    sixteen blocks on, is found by one look in two or three.)"""
    with _village(held=[(12, 8), (28, 8)], free=[(20, 14)]) as srv:
        a = monster_start(srv)
        run_command(a, "tp @s 16.5 -60 26.5")
        zombie = _mob(a, "kZombie", "summon zombie 4.5 -60 8.5")
        aims = set()
        for _ in range(500):
            step_game(a, 2)
            if "MoveThroughVillageGoal" in _running(a, zombie):
                aims.add(_village_aim(a, zombie))
            if len(aims - {None}) == 2 and zombie.pos[0] > 22.0:
                break
        assert aims - {None} == {(12, -59, 8), (28, -59, 8)}, (aims, zombie.pos)
        assert math.hypot(zombie.pos[0] - 28.5, zombie.pos[2] - 8.5) < 8.0, zombie.pos

        def never_goes(ticks: int) -> None:
            run_command(a, "kill @e[type=zombie]")
            step_game(a, 21)
            other = _mob(a, "kZombie", "summon zombie 6.5 -60 8.5")
            run_command(a, "effect give @e[type=zombie] fire_resistance infinite")
            for _ in range(ticks // 2):
                step_game(a, 2)
                assert "MoveThroughVillageGoal" not in _running(a, other), (_running(a, other), other.pos)

        run_command(a, "time set 6000")
        never_goes(100)
        run_command(a, "time set 18000")
        run_command(a, "setblock 12 -60 8 air")
        run_command(a, "setblock 28 -60 8 air")
        never_goes(100)


@test()
def test_village_a_zombie_breaks_its_way_in():
    """...and through a door, where it may break one (Zombie.canBreakDoors): its way ends at the first wooden door on it - "createPath(doorPos,
    0)", of which the target is the first block over the wall that the door is in -, and there BreakDoorGoal has it. (The leaf is on the
    zombie's side of the doorway, where it runs against it with the end of its way still ahead: one that is on the far side
    is not touched before the way is over, and then nothing begins.)"""
    with _village(held=[(28, 8)]) as srv:
        a = monster_start(srv)
        run_command(a, "difficulty hard")
        run_command(a, "tp @s 16.5 -60 26.5")
        # A house about the bed, three blocks wide and high inside, whose one door lies nine blocks from it.
        for box in ("19 -60 6 31 -57 6", "19 -60 10 31 -57 10", "19 -60 6 19 -57 10", "31 -60 6 31 -57 10", "19 -57 6 31 -57 10"):
            run_command(a, f"fill {box} stone")
        run_command(a, "fill 19 -60 8 19 -59 8 air")
        for y, half in ((-60, "lower"), (-59, "upper")):
            run_command(a, f"setblock 19 {y} 8 oak_door[facing=east,half={half}]")
        zombie = _mob(a, "kZombie", "summon zombie 14.5 -60 8.5 {CanBreakDoors:1b}")
        aims = set()
        for _ in range(400):
            step_game(a, 2)
            if "MoveThroughVillageGoal" in _running(a, zombie):
                aims.add(_village_aim(a, zombie))
            if a.crack_log:
                break
        assert (19, -56, 8) in aims, (aims, zombie.pos)
        assert a.crack_log and a.crack_log[0][:2] == (zombie.id, (19, -59, 8)), (a.crack_log, zombie.pos)


@test()
def test_village_an_iron_golem_goes_back_to_it():
    """MoveBackToVillageGoal: an iron golem that is outside goes, in steps of ten blocks at most, towards the section within two about it that
    is nearest to a village, until it is in one - within a section of a bed that is held: here x < 32. One that is in it does not. (A step in ten or twenty ticks, each
    anywhere within a right angle of the way: eighteen blocks took it from three hundred ticks to over two thousand, so these are eight.)"""
    with _village(held=[(8, 8)]) as srv:
        a = monster_start(srv)
        run_command(a, "tp @s 36.5 -60 24.5")       # (within thirty-two blocks of both: farther off nobody is shown her)
        outside = _mob(a, "kIronGolem", "summon iron_golem 40.5 -60 8.5")
        inside = _mob(a, "kIronGolem", "summon iron_golem 14.5 -60 12.5")
        went = False
        for tick in range(0, 2000, 8):
            step_game(a, 8)
            went = went or "MoveBackToVillageGoal" in _running(a, outside)
            # (Two hundred ticks of its strolls do not take it the seventeen blocks out.)
            assert tick > 200 or "MoveBackToVillageGoal" not in _running(a, inside), inside.pos
            if outside.pos[0] < 32.0:
                break
        assert went and outside.pos[0] < 32.0, (went, outside.pos)


@test()
def test_village_stays_one():
    """Who holds a bed holds it while the bed is one: when it is slept in (another state of the same type: ServerLevel.
    updatePOIOnBlockStateChange asks whether the *type* differs), when its chunk has left the world and comes back, and when the server
    stops and starts - which `poi.bin` alone knows: without it every bed is free, and there is no village. (Asked is a zombie, five times:
    it goes about by night where a bed is held.)"""
    world = tempfile.mkdtemp(prefix="world-village-")
    srv = None

    def goes(a: Client) -> bool:
        zombie = _mob(a, "kZombie", "summon zombie 4.5 -60 8.5")
        went = False
        for _ in range(60):
            step_game(a, 2)
            if went := "MoveThroughVillageGoal" in _running(a, zombie):
                break
        run_command(a, "kill @e[type=zombie]")
        step_game(a, 21)
        return went

    def ends() -> None:
        nonlocal srv
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None

    kept = os.path.join(world, "chunks", "minecraft", "overworld", "poi.bin")
    try:
        _village_world(world, held=[(12, 8)])
        srv = Server(EXE, world=world, start_timeout=30, chunk_unload_seconds=1)
        a = monster_start(srv)
        assert goes(a), "nobody holds the bed"
        got = run_command(a, "setblock 12 -60 8 red_bed[facing=north,part=head,occupied=true]")["blocks"]
        assert (12, -60, 8) in got, got
        assert goes(a), "the bed is slept in, and is nobody's"

        run_command(a, "tp @s 1000.5 -60 8.5")
        a.sync_chunks(2, (62, 0))
        for _ in range(1000):
            if run_command(a, "data get block 12 -60 8")["said"] == [failure(tr("argument.pos.unloaded"))]:
                break
        else:
            raise AssertionError("the chunk is there still")
        run_command(a, "tp @s 8.5 -60 20.5")
        a.sync_chunks(2, (0, 1))
        assert goes(a), "the chunk came back, and nobody holds its bed"
        ends()

        srv = Server(EXE, world=world)
        assert goes(monster_start(srv)), "the server came back, and nobody holds the bed"
        ends()

        os.unlink(kept)
        srv = Server(EXE, world=world)
        assert not goes(monster_start(srv)), "who said so?"
        ends()
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def test_village_is_besieged():
    """VillageSiege: at midnight - the marker of its clock, 18000 - one night in ten is one of a siege: about a player who is in a village
    twenty zombies come, one in three ticks, each where of ten places within eight blocks of the same one a monster may stand in the
    village: by night one place in four (17 draws of 32 let one stand under the open sky, and 4 of 8 in the light the night leaves of it),
    so of twenty that are sent nineteen come. When they are through it is over. Where no bed is held none ever comes. (Thirty midnights
    without one, where there is a village: 0.9 ** 30 - a siege that asked for none would be seen here in twenty-three runs of
    twenty-four.)"""
    beds = [(8, 8), (40, 8), (8, 40), (40, 40)]         # (the village reaches from -16 to 64: whatever is within 40 blocks of her)
    with _village(held=beds, nothing_spawns=True, spawn_mobs="true") as srv:
        a = srv.client()
        join(a, "Alice", view=4)        # (they come thirty-two blocks from her, and at the smallest view nobody is shown farther off)
        a.send("player_loaded")
        settle(a)
        make_op(srv, a, "Alice")
        run_command(a, "tick freeze")
        run_command(a, "tp @s 24.5 -60 24.5")
        step_game(a, 5)

        def midnight() -> None:
            """...of another day: "isBrightOutside()" is what ends a siege, and lets the next be set up."""
            run_command(a, "time set 1000")
            step_game(a, 2)
            run_command(a, "time set 17998")
            step_game(a, 6)

        came = {}           # its id -> the tick it was there in, from the first on
        for _ in range(120):        # (0.9 ** 120: one run in three hundred thousand)
            midnight()
            if of_type(a, "kZombie"):
                break
        first = dict(of_type(a, "kZombie"))
        assert 1 <= len(first) <= 2, len(first)
        for tick in range(1, 81):
            step_game(a, 1)
            for eid, e in of_type(a, "kZombie").items():
                if eid not in first and eid not in came:
                    came[eid] = tick
                    assert -16.0 <= e.pos[0] < 64.0 and -16.0 <= e.pos[2] < 64.0, e.pos
        ticks = sorted(set(came.values()))
        assert len(ticks) == len(came) and all((t - ticks[0]) % 3 == 0 for t in ticks), came
        assert 12 <= len(came) + len(first) <= 20 and ticks[-1] <= 60, came
        run_command(a, "kill @e[type=!player]")
        step_game(a, 21)
        for x, z in beds:
            run_command(a, f"setblock {x} -60 {z} air")
        for _ in range(30):
            midnight()
            assert not of_type(a, "kZombie")


@test()
def test_village_has_its_cats():
    """CatSpawner: once in 1200 ticks, eight to thirty-one blocks from a player on either axis, a cat comes to a village with more than four
    beds held within forty-eight blocks and fewer than five cats - one like any other, which may be gone again. With four beds none does.
    In a witch's hut one comes where there is none within sixteen blocks, and it stays (setPersistenceRequired)."""
    beds = [(20, 20), (24, 20), (28, 20), (20, 25), (24, 25)]
    world = tempfile.mkdtemp(prefix="world-village-")
    srv = None

    def begins() -> Client:
        nonlocal srv
        srv = Server(EXE, world=world, start_timeout=30, spawn_mobs="true")
        a = srv.client()
        join(a, "Alice", view=5)
        a.send("player_loaded")
        settle(a)
        make_op(srv, a, "Alice")
        run_command(a, "tp @s 24.5 -60 24.5")
        return a

    def comes(a: Client, tries: int):
        for _ in range(tries):
            sprint(srv, a, 1200)
            if cats := of_type(a, "kCat"):
                return next(iter(cats.values()))
        return None

    try:
        _village_world(world, beds, nothing_spawns=True)
        a = begins()
        # (Only a place in the last corner, more than forty-eight blocks from a bed, has none come: of the 48 x 48 places not one in twenty.)
        assert comes(a, 6), "no cat came to five beds"
        assert _entity_tag(a, "@e[type=cat,limit=1]", "PersistenceRequired") == "0b"
        run_command(a, "kill @e[type=!player]")
        run_command(a, "setblock 24 -60 25 air")
        collect(a, ticks=30)
        assert not comes(a, 4), "a cat came to four beds"
        for x, z in beds[:4]:
            run_command(a, f"setblock {x} -60 {z} air")
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None

        def of_a_hut(raw: bytes) -> bytes:
            """(The import knew that these chunks have no boxes: that part, an empty one, is taken off.)"""
            if raw[1] & 16:
                assert raw[-4:] == bytes(4), raw[-4:]
                raw = raw[:1] + bytes([raw[1] & ~16]) + raw[2:-4]
            return with_structure_boxes(("swamp_hut", 0, (0, -60, 0), (15, -50, 15)))(raw)
        for x in range(3):
            for z in range(3):
                rewrite_chunk(world, x, z, of_a_hut)
        a = begins()
        # (Of the places about her four in nine lie outside the nine chunks. Cats come to a hut by its own list, too, as animals do -
        # NaturalSpawner -: they do not stay, and keep the other from coming within sixteen blocks of them. So each round begins with none.)
        for _ in range(24):
            if any(_entity_tag(a, _dashed(e), "PersistenceRequired") == "1b" for e in (comes(a, 1) and of_type(a, "kCat") or {}).values()):
                break
            run_command(a, "kill @e[type=cat]", ticks=30)
        else:
            raise AssertionError("no cat that stays came to a hut")
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def test_village_of_an_import_is_nobodys():
    """An import takes from vanilla's `poi/` what there is and where - also of a chunk that nobody has been to, which `/locate poi` finds -, and
    not who holds it: the villagers stay behind as tags, and a bed that is held for one who never comes is nobody else's either. So the
    bed that was slept in there makes no village: no zombie goes by it at night."""
    with _village(held=[(12, 8), (300, 8)], vanillas=True) as srv:      # (the second in a chunk that vanilla never saved the blocks of)
        a = monster_start(srv)
        run_command(a, "tp @s 540.5 -60 8.5")       # (fifteen chunks from it: near her a chunk is made, and that one has no bed then)
        (said,) = run_command(a, "locate poi home")["said"]
        assert said["translate"] == "commands.locate.poi.success" and said["with"][2] == 240, said
        run_command(a, "tp @s 12.5 -60 12.5")
        a.sync_chunks(2, (0, 0))
        (said,) = run_command(a, "locate poi home")["said"]
        assert said["translate"] == "commands.locate.poi.success" and said["with"][2] == 4, said
        zombie = _mob(a, "kZombie", "summon zombie 4.5 -60 8.5")
        for _ in range(60):
            step_game(a, 2)
            assert "MoveThroughVillageGoal" not in _running(a, zombie), zombie.pos


@test()
def test_village_long_lived_in_is_harder():
    """DifficultyInstance: a place where players have been for fifty hours (3 600 000 ticks) is harder - by three quarters, and on hard by one,
    of what the difficulty's number is multiplied with, which is three quarters in a young world. A husk's blow tells: with nothing
    in its hand it makes hungry for seven seconds a whole step of it (Husk.doHurtTarget: "140 * (int) effectiveDifficulty"). On normal
    2 x (0.75 + 0.75) = 3 and on hard 3 x (0.75 + 1) = 5.25 - where nobody has been, 1.5 and 2.25: 140 and 280."""
    for inhabited, normal, hard in ((3_600_000, 420, 700), (0, 140, 280)):
        with _village(held=[], inhabited=inhabited) as srv:
            a = monster_start(srv)
            run_command(a, "tp @s 24.5 -60 24.5")
            change_mode(a, "gamemode survival")
            for difficulty, ticks in (("normal", normal), ("hard", hard)):
                run_command(a, f"difficulty {difficulty}")
                run_command(a, "effect clear @s")
                mark, had = len(a.effect_log), a.health
                _mob(a, "kHusk", f"summon husk 29.5 -60 24.5 {{{_hurt_by('Alice')}}}")
                for _ in range(60):
                    step_game(a, 1)
                    if a.health < had:
                        break
                hungry = [e[3:5] for e in a.effect_log[mark:] if e[0] == "update" and e[1] == a.entity_id and e[2] == mc.EFFECT["kHunger"]]
                assert hungry == [(0, ticks)], (inhabited, difficulty, hungry, a.health)
                run_command(a, "kill @e[type=husk]")
                step_game(a, 22)


@test()
def test_village_endermen_cost_their_neighbours():
    """NaturalSpawner.SpawnState.canSpawn: in a warped forest an enderman has a charge of 1, and one more comes only where the others' - each
    over how far off it is - are 0.12 at the most together. So of a pack that comes at once no two are within eight blocks and a third, and
    of the nine chunks by nine that tick about her, where no two blocks are farther apart than 143 x 1.4143 = 202.3, there are never
    more than twenty-five: the next would find 25 / 202.3 = 0.1236. (Without that they are seventy, their category's cap. The
    forest is wider than what ticks, by two chunks on every side: at its edge a pack walks on into the biome next to it, where an
    enderman costs nothing - there as in vanilla.)"""
    world = tempfile.mkdtemp(prefix="world-village-")
    srv = None
    try:
        anvil_world(world, spawn=("minecraft:the_nether", (104, 4, 104)))
        forest = {y: {"palette": ["minecraft:warped_forest"]} for y in range(16)}
        anvil_region(os.path.join(world, "dimensions", "minecraft", "the_nether", "region", "r.0.0.mca"), {
            (x, z): anvil_chunk(x, z, ground="minecraft:netherrack", biomes=forest, bottom=0, count=16) for x in range(13) for z in range(13)})
        srv = Server(EXE, world=world, start_timeout=30)
        a = srv.client()
        join(a, "Alice", view=3)
        a.send("player_loaded")
        settle(a)
        make_op(srv, a, "Alice")
        run_command(a, "tick freeze")
        run_command(a, "gamerule minecraft:spawn_mobs true")
        run_command(a, "difficulty hard")
        for _ in range(400):
            step_game(a, 1)
            if of_type(a, "kEnderman"):
                break
            # (A dozen come at once, and in one run of a hundred every one of them out of her sight, which ends three chunks from her:
            # they are as many as there will be, then. So they are taken away, and others come.)
            run_command(a, "kill @e[type=enderman]")
        pack = [e.spawned[0] for e in of_type(a, "kEnderman").values()]
        assert pack, "no enderman came to a warped forest"
        for one, other in itertools.combinations(pack, 2):
            assert math.dist(one, other) >= 1 / 0.12 - 0.3, pack      # (a tick old, as they are shown)
        step_game(a, 600)
        (said,) = run_command(a, "kill @e[type=enderman]")["said"]     # (which says how many there were, near her or not)
        many = said["with"][0] if said["translate"] == "commands.kill.success.multiple" else 1
        assert 2 <= many <= 25, said
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def test_village_poi_is_located():
    """`/locate poi` (LocateCommand.locatePoi): the nearest of a type or a tag within 256 blocks, held or not, in the words of the other two -
    of a tag with what was found behind it -, and how far off over the ground. What is asked for need not be in a chunk that is there: the
    index knows the whole dimension, and still does when the server comes back."""
    world = tempfile.mkdtemp(prefix="world-village-")
    srv = None

    def answer(name: str, x: int, z: int, distance: int) -> list:
        place = {"translate": "chat.square_brackets", "with": [tr("chat.coordinates", x, "~", z)], "color": "green",
                 "click_event": {"action": "suggest_command", "command": f"/tp @s {x} ~ {z}"},
                 "hover_event": {"action": "show_text", "value": {"translate": "chat.coordinates.tooltip"}}}
        return [tr("commands.locate.poi.success", name, place, distance)]

    def none(name: str) -> list:
        return [failure(tr("commands.locate.poi.not_found", name))]

    def asks(a: Client, line: str) -> list:
        return run_command(a, line)["said"]

    try:
        srv = Server(EXE, world=world)
        a = wet_start(srv)
        assert asks(a, "locate poi home") == none("minecraft:home")
        run_command(a, "setblock 11 -60 12 red_bed[part=head]")         # (3, 4) from her block: five
        run_command(a, "setblock 11 -60 20 red_bed[part=foot]")         # (a foot is none)
        run_command(a, "setblock 8 -50 8 bell[attachment=ceiling]")     # over her: nothing, over the ground
        run_command(a, "setblock 28 -60 8 lodestone")
        assert asks(a, "locate poi home") == answer("minecraft:home", 11, 12, 5)
        assert asks(a, "locate poi minecraft:lodestone") == answer("minecraft:lodestone", 28, 8, 20)
        # The nearest of a tag is by all three axes - the bed, at 5, and not the bell, at 10 -, how far it is told to be by two.
        assert asks(a, "locate poi #village") == answer("#minecraft:village (minecraft:home)", 11, 12, 5)
        assert asks(a, "locate poi meeting") == answer("minecraft:meeting", 8, 8, 0)
        assert asks(a, "locate poi #bee_home") == none("#minecraft:bee_home")
        run_command(a, "setblock 11 -60 12 air")
        assert asks(a, "locate poi home") == none("minecraft:home")
        # 256 blocks and no more.
        run_command(a, "tp @s 284.5 -60 8.5")
        assert asks(a, "locate poi lodestone") == answer("minecraft:lodestone", 28, 8, 256)
        run_command(a, "tp @s 285.5 -60 8.5")
        assert asks(a, "locate poi lodestone") == none("minecraft:lodestone")
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)

        # The console asks from where the world begins, when nobody is there and no chunk: the file alone knows.
        srv = Server(EXE, world=world)
        since = len(srv.read_log())
        srv.console("locate poi lodestone")
        srv.wait_log("The nearest minecraft:lodestone is at [28, ~, 8] (", since=since)
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def test_village_time_players_were_near_a_chunk_is_kept():
    """ChunkAccess.inhabitedTime: a chunk that ticks with a player near it is a tick older with each - here sixty-four older with every
    sixty-fourth, whether mobs may spawn or not -, counted on from what the file says, and written with the chunk when that is. (What
    comes of it: test_village_long_lived_in_is_harder.)"""
    world = tempfile.mkdtemp(prefix="world-village-")
    srv = None

    def lives(ticks: int) -> int:
        """Alice is there for so many ticks and leaves a block behind; what the file has of her chunk then."""
        nonlocal srv
        srv = Server(EXE, world=world)
        a = wet_start(srv)
        step_game(a, ticks)
        run_command(a, f"setblock 3 -60 3 {'stone' if ticks == 640 else 'dirt'}")
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
        held = []
        rewrite_chunk(world, 0, 0, lambda raw: held.append(raw) or raw, whole=True)
        assert held[0][0] == CHUNK_VERSION and held[0][1] & 32, held[0][:2]
        return struct.unpack("<q", held[0][-8:])[0]

    try:
        first = lives(640)
        # Ten rounds, and those of the ticks before the game stood still - a second or two of a hundred.
        assert first % 64 == 0 and 640 <= first <= 640 + 64 * 40, first
        second = lives(128)
        assert second % 64 == 0 and first + 128 <= second <= first + 128 + 64 * 40, (first, second)
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)
