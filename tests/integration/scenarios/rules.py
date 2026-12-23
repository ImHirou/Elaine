# SPDX-License-Identifier: GPL-3.0-or-later
# The game rules mobs go by (src/server/game_rules.hpp).

RULE_MADE = {"mob_griefing": "true", "universal_anger": "false", "forgive_dead_players": "true", "max_entity_cramming": "24", "mob_drops": "true",
             "block_drops": "true", "entity_drops": "true", "block_explosion_drop_decay": "true", "mob_explosion_drop_decay": "true",
             "tnt_explosion_drop_decay": "false", "tnt_explodes": "true", "projectiles_can_break_blocks": "true", "show_death_messages": "true",
             "raids": "true", "spawn_patrols": "true", "spawn_phantoms": "true", "spawn_wandering_traders": "true", "pvp": "true"}


def _rule(a: Client, name: str, value: str) -> None:
    assert run_command(a, f"gamerule minecraft:{name} {value}")["said"] == [tr("commands.gamerule.set", name, value)]


def _rules_start(srv: Server) -> Client:
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    return a


@test()
def rules_mobs_go_by_are_kept_with_the_world():
    """The rules mobs ask are as vanilla makes them, are set and told (and not set to what they are, nor to what they may not be),
    and the nether's game hears of one; what somebody has set - and nothing else - is in world.json and holds when the server
    starts again, over what server.properties says (spawn-monsters)."""
    world = tempfile.mkdtemp(prefix="world-rules-")
    srv = None
    try:
        srv = Server(EXE, world=world)
        a = _rules_start(srv)
        for name, value in RULE_MADE.items():
            assert said_one(a, f"gamerule minecraft:{name}") == tr("commands.gamerule.query", name, value)
        assert said_one(a, "gamerule mob_griefing true") == failure(tr("commands.gamerule.not_set", "mob_griefing", "true"))
        assert said_one(a, "gamerule max_entity_cramming 24") == failure(tr("commands.gamerule.not_set", "max_entity_cramming", "24"))
        assert run_command(a, "gamerule max_entity_cramming -1")["said"][0] != tr("commands.gamerule.set", "max_entity_cramming", "-1")
        assert said_one(a, "gamerule max_entity_cramming") == tr("commands.gamerule.query", "max_entity_cramming", "24")
        _rule(a, "mob_griefing", "false")
        _rule(a, "max_entity_cramming", "7")
        _rule(a, "spawn_monsters", "false")
        there = run_command(a, "execute in minecraft:the_nether run gamerule mob_griefing", ticks=12)["said"]
        assert there == [tr("commands.gamerule.query", "mob_griefing", "false")], there
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        with open(os.path.join(world, "world.json")) as f:
            kept = json.load(f)["game_rules"]
        assert kept == {"minecraft:mob_griefing": False, "minecraft:max_entity_cramming": 7, "minecraft:spawn_monsters": False}, kept

        srv = Server(EXE, world=world, spawn_monsters="true")
        a = srv.client()
        join(a, "Alice")
        a.send("player_loaded")
        settle(a)
        for name, value in (("mob_griefing", "false"), ("max_entity_cramming", "7"), ("spawn_monsters", "false"), ("mob_drops", "true")):
            assert said_one(a, f"gamerule {name}") == tr("commands.gamerule.query", name, value)
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def rules_of_a_vanilla_world_are_imported():
    """data/minecraft/game_rules.dat (GameRuleMap: a value by rule): what is not as it is made is set here; what is as it is made, or
    is what it may not be, is not."""
    import gzip
    world = tempfile.mkdtemp(prefix="world-rules-old-")
    srv = None
    try:
        anvil_world(world)
        with open(os.path.join(world, "data", "minecraft", "game_rules.dat"), "wb") as f:
            f.write(gzip.compress(anvil_named({"DataVersion": mc.META["world_version"], "data": {
                "minecraft:mob_griefing": mc.Byte(0), "minecraft:universal_anger": mc.Byte(1), "minecraft:pvp": mc.Byte(1),
                "minecraft:max_entity_cramming": 5, "minecraft:max_snow_accumulation_height": 99}})))
        srv = Server(EXE, world=world, start_timeout=30)
        a = _rules_start(srv)
        for name, value in (("mob_griefing", "false"), ("universal_anger", "true"), ("pvp", "true"), ("max_entity_cramming", "5"),
                            ("max_snow_accumulation_height", "1")):
            assert said_one(a, f"gamerule {name}") == tr("commands.gamerule.query", name, value)
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
        with open(os.path.join(world, "world.json")) as f:
            kept = json.load(f)["game_rules"]
        assert kept == {"minecraft:mob_griefing": False, "minecraft:universal_anger": True, "minecraft:max_entity_cramming": 5}, kept
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def rules_a_creeper_goes_by(srv: Server):
    """mob_griefing off: a creeper's blast takes no block - it is told how many it would have, with the small explosion -, and leaves an
    armor stand, a boat and what lies there alone (shouldAffectBlocklikeEntities, VehicleEntity.ignoreExplosion); on again, the
    ground goes, and they do."""
    a = monster_start(srv)
    x, y, z = SPAWN

    def blast(dz: int) -> tuple:
        """A creeper that goes off `dz` south of her with the three about it: which of them are left, the blast, and the blocks."""
        cx, cz = x + 8, z + dz
        stand = _mob(a, "kArmorStand", f"summon armor_stand {cx + 2} {y} {cz}")
        boat = _mob(a, "kOakBoat", f"summon oak_boat {cx} {y} {cz + 2.5}")
        item = _mob(a, "kItem", f'summon item {cx - 2} {y} {cz} {{Item:{{id:"minecraft:stick"}},PickupDelay:32767s}}')
        booms = len(a.explosions)
        run_command(a, f"summon creeper {cx} {y} {cz} {{{NO_SPEED},ignited:1b,Fuse:1s}}")
        changed = step_game(a, 10)
        settle(a)
        (boom,) = a.explosions[booms:]
        return [e.id in a.entities for e in (stand, boat, item)], boom, [pos for pos, state in changed.items() if state == AIR]

    _rule(a, "mob_griefing", "false")
    left, boom, gone = blast(0)
    assert left == [True, True, True] and gone == [], (left, gone)
    assert boom["blocks"] > 0 and boom["particle"] == mc.PARTICLE["kExplosion"], boom
    _rule(a, "mob_griefing", "true")
    left, boom, gone = blast(12)
    assert left == [False, False, False] and gone, (left, gone)
    assert boom["particle"] == mc.PARTICLE["kExplosionEmitter"], boom


@test()
def rules_about_what_drops(srv: Server):
    """mob_drops: a cow that a player killed leaves neither beef nor experience without it. block_drops: nor does a block that is
    destroyed leave itself. entity_drops: nor sand that comes down on a torch."""
    a = wet_start(srv)
    x, y, z = math.floor(SPAWN[0]) + 5, math.floor(SPAWN[1]), math.floor(SPAWN[2])

    def lies() -> list:
        """What came to lie there since it was last asked - items by their names, and `xp` - and it is taken away."""
        settle(a)
        ids = [e.data[D_ITEM][1][0] for e in of_type(a, "kItem").values()] + ["xp"] * bool(of_type(a, "kExperienceOrb"))
        for kind in ("item", "experience_orb"):
            run_command(a, f"kill @e[type={kind}]")
        step_game(a, 1)
        return ids

    def cow() -> list:
        _mob(a, "kCow", f'summon cow {x} {y} {z} {{{NO_SPEED},Tags:["c"]}}')
        step_game(a, 1)
        run_command(a, "damage @e[tag=c,limit=1] 1000 minecraft:player_attack by Alice")
        step_game(a, 1)
        return lies()

    def stone() -> list:
        run_command(a, f"setblock {x} {y} {z} cobblestone")
        run_command(a, f"setblock {x} {y} {z} air destroy")
        step_game(a, 1)
        return lies()

    def sand() -> list:
        run_command(a, f"setblock {x} {y} {z} torch")
        run_command(a, f'summon falling_block {x + 0.5} {y + 2} {z + 0.5} {{BlockState:{{Name:"minecraft:sand"}},Time:1}}')
        step_game(a, 30)
        assert not of_type(a, "kFallingBlock")
        got = lies()
        run_command(a, f"setblock {x} {y} {z} air")
        return got

    for name, kills, want in (("mob_drops", cow, {I["kBeef"], "xp"}), ("block_drops", stone, {I["kCobblestone"]}),
                              ("entity_drops", sand, {I["kSand"]})):
        _rule(a, name, "false")
        assert kills() == [], name
        _rule(a, name, "true")
        assert want <= set(kills()), name


@test()
def rules_tnt_does_not_go_off(srv: Server):
    """tnt_explodes off: TNT that is lit stays a block, and whoever lit it is told why, over the bar; beside a block of redstone it
    stays as well. On again, it is lit."""
    a, put, hit, hold = block_start(srv)
    at = (8, -60, 12)
    hold(0, "kFlintAndSteel")
    _rule(a, "tnt_explodes", "false")
    put(at, "tnt")
    put((8, -59, 12), "glass")      # (or the click goes on to the flint and steel, which lights a fire on it)
    mark = len(a.chat)
    assert hit(at).get(at, mc.BLOCK["kTnt"]) == mc.BLOCK["kTnt"] and not of_type(a, "kTnt")
    assert [m[1] for m in a.chat[mark:] if m[0] == "system" and m[2]] == [tr("block.minecraft.tnt.disabled")], a.chat[mark:]
    put((9, -60, 12), "redstone_block")
    settle(a)
    assert not of_type(a, "kTnt")
    put((9, -60, 12), "air")
    _rule(a, "tnt_explodes", "true")
    assert hit(at).get(at) == AIR
    settle(a)
    assert len(of_type(a, "kTnt")) == 1


@test(gamemode="survival")
def rules_everybody_is_answerable(srv: Server):
    """universal_anger: a zombified piglin that a player hit is angry at every player there is (ResetUniversalAngerTargetGoal,
    NeutralMob.isAngryAtAllPlayers): Alice, who is given everything, hits it, and it goes for Bob. Without the rule it goes for
    nobody: her it may not, and he has done nothing."""
    a, b, *_ = hurt_start(srv)
    change_mode(a, "gamemode creative")
    x, y, z = SPAWN
    assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
    run_command(a, "difficulty normal")
    run_command(a, "time set 18000")
    bob = "[I; %d, %d, %d, %d]" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid("Bob")))

    def hit_by_alice(tag: str) -> dict:
        """What `angry_at` is of one that she has hit, a hundred ticks later (it looks for whom to go for with one of its every
        second tick in five: none of fifty looks is one in seventy thousand)."""
        _mob(a, "kZombifiedPiglin", f'summon zombified_piglin {x + 8} {y} {z} {{{NO_SPEED},Tags:["{tag}"]}}')
        step_game(a, 3)
        run_command(a, f"damage @e[tag={tag},limit=1] 1 minecraft:player_attack by Alice")
        step_game(a, 100)
        said = run_command(a, f"data get entity @e[tag={tag},limit=1] angry_at")["said"][0]
        found = said.get("translate") == "commands.data.entity.query"
        at = _entity_tag(a, f"@e[tag={tag},limit=1]", "angry_at") if found else None
        run_command(a, f"kill @e[tag={tag}]")
        step_game(a, 22)
        return at

    assert hit_by_alice("before") is None
    _rule(a, "universal_anger", "true")
    assert hit_by_alice("after") == bob


@test()
def rules_how_many_may_crowd(srv: Server):
    """max_entity_cramming: three cows in one place are two too many where it is two - each is hurt one tick in four that it has two
    others in it -, and as many as like where it is nought."""
    a = wet_start(srv)
    x, y, z = SPAWN[0] + 5, SPAWN[1], SPAWN[2]

    def crowd() -> int:
        """How many hits three cows in a hole one block wide take in forty ticks."""
        for i in range(3):
            _mob(a, "kCow", f"summon cow {x} {y} {z} {{{NO_SPEED},Health:10f}}")
        mark = len(a.damage_events)
        step_game(a, 40)
        hits = [e for e in a.damage_events[mark:] if e[1] == mc.DAMAGE_TYPE["minecraft:cramming"]]
        run_command(a, "kill @e[type=cow]")
        step_game(a, 22)
        return len(hits)

    bx, by, bz = math.floor(x), math.floor(y), math.floor(z)
    for dx, dz in ((1, 0), (-1, 0), (0, 1), (0, -1)):
        run_command(a, f"fill {bx + dx} {by} {bz + dz} {bx + dx} {by + 1} {bz + dz} glass")
    _rule(a, "max_entity_cramming", "0")
    assert crowd() == 0
    _rule(a, "max_entity_cramming", "2")
    assert crowd() > 0
