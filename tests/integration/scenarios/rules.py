# SPDX-License-Identifier: GPL-3.0-or-later
# The game rules mobs go by (src/server/game_rules.hpp).

RULE_MADE = {"mob_griefing": "true", "universal_anger": "false", "forgive_dead_players": "true", "max_entity_cramming": "24", "mob_drops": "true",
             "block_drops": "true", "entity_drops": "true", "block_explosion_drop_decay": "true", "mob_explosion_drop_decay": "true",
             "tnt_explosion_drop_decay": "false", "tnt_explodes": "true", "projectiles_can_break_blocks": "true", "show_death_messages": "true",
             "raids": "true", "spawn_patrols": "true", "spawn_phantoms": "true", "spawn_wandering_traders": "true", "pvp": "true",
             "show_advancement_messages": "true"}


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
        a = _rules_start(srv)       # (who is an operator is no part of the world: ops.json)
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
    is what it may not be, is not. Of the one that is none here (an experiment's) one line of the log names what the world had set."""
    import gzip
    world = tempfile.mkdtemp(prefix="world-rules-old-")
    srv = None
    try:
        anvil_world(world)
        with open(os.path.join(world, "data", "minecraft", "game_rules.dat"), "wb") as f:
            f.write(gzip.compress(anvil_named({"DataVersion": mc.META["world_version"], "data": {
                "minecraft:mob_griefing": mc.Byte(0), "minecraft:universal_anger": mc.Byte(1), "minecraft:pvp": mc.Byte(1),
                "minecraft:max_entity_cramming": 5, "minecraft:max_snow_accumulation_height": 99,
                "minecraft:keep_inventory": mc.Byte(1), "minecraft:fall_damage": mc.Byte(1), "minecraft:respawn_radius": 3,
                "minecraft:max_minecart_speed": 30}})))
        srv = Server(EXE, world=world, start_timeout=30)
        a = _rules_start(srv)
        for name, value in (("mob_griefing", "false"), ("universal_anger", "true"), ("pvp", "true"), ("max_entity_cramming", "5"),
                            ("max_snow_accumulation_height", "1"), ("keep_inventory", "true"), ("fall_damage", "true"), ("respawn_radius", "3")):
            assert said_one(a, f"gamerule {name}") == tr("commands.gamerule.query", name, value)
        warned = [line for line in srv.read_log().splitlines() if "game rules of the world" in line]
        assert len(warned) == 1 and warned[0].endswith(": max_minecart_speed = 30"), warned
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
        with open(os.path.join(world, "world.json")) as f:
            kept = json.load(f)["game_rules"]
        assert kept == {"minecraft:mob_griefing": False, "minecraft:universal_anger": True, "minecraft:max_entity_cramming": 5,
                        "minecraft:keep_inventory": True, "minecraft:respawn_radius": 3}, kept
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
    hold(0, "kFlintAndSteel", 1)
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
    others in it -, and as many as like where it is nought. And it is asked with every tick: of those too who stood there long before
    somebody changed it."""
    a = wet_start(srv)
    x, y, z = SPAWN[0] + 5, SPAWN[1], SPAWN[2]

    def crowd(*rules: str) -> list:
        """How many hits three cows in a hole one block wide take in forty ticks by each of these."""
        for i in range(3):
            _mob(a, "kCow", f"summon cow {x} {y} {z} {{{NO_SPEED},Health:10f}}")
        hits = []
        for rule in rules:
            _rule(a, "max_entity_cramming", rule)
            mark = len(a.damage_events)
            step_game(a, 40)
            hits.append([e[1] for e in a.damage_events[mark:]].count(mc.DAMAGE_TYPE["minecraft:cramming"]))
        run_command(a, "kill @e[type=cow]")
        step_game(a, 22)
        return hits

    bx, by, bz = math.floor(x), math.floor(y), math.floor(z)
    for dx, dz in ((1, 0), (-1, 0), (0, 1), (0, -1)):
        run_command(a, f"fill {bx + dx} {by} {bz + dz} {bx + dx} {by + 1} {bz + dz} glass")
    assert crowd("0") == [0]
    assert crowd("2")[0] > 0
    none, some = crowd("24", "2")
    assert none == 0 and some > 0, (none, some)


@test()
def rules_which_blast_loses_what_it_breaks(srv: Server):
    """Each blast's drops decay by a rule of its own kind (Level.ExplosionInteraction): a creeper's by mob_explosion_drop_decay, a
    TNT's by tnt_explosion_drop_decay - which is off as it is made -, an end crystal's by block_explosion_drop_decay. Without its
    rule all it broke lies there, with it a part - whatever the other two say."""
    a = wet_start(srv)
    change_mode(a, "gamemode spectator")        # (nothing throws her)
    y, spot = int(SPAWN[1]), 0
    RULES = ("mob_explosion_drop_decay", "tnt_explosion_drop_decay", "block_explosion_drop_decay")

    def broken(what: str) -> tuple:
        """How many blocks it took, and how many items lie there then: of dirt and grass each leaves one."""
        nonlocal spot
        x, z = 8 + 14 * (spot % 3 - 1), 8 + 14 * (spot // 3 - 1)
        spot = (spot + 1) % 9
        run_command(a, f"fill {x - 6} {y - 3} {z - 6} {x + 6} {y - 1} {z + 6} dirt")
        run_command(a, "summon " + what.format(x=x, y=y, z=z))
        changed = {}
        if "crystal" in what:
            changed = run_command(a, "damage @e[type=end_crystal,limit=1] 1 minecraft:generic")["blocks"]
        changed = {**changed, **step_game(a, 3)}
        settle(a)
        lying = sum(e.data[D_ITEM][1][1] for e in items_of(a, "kDirt"))
        run_command(a, "kill @e[type=item]")
        step_game(a, 1)
        return list(changed.values()).count(AIR), lying

    for rule, what in ((RULES[0], "creeper {x} {y} {z} {{ignited:1b,Fuse:1s}}"), (RULES[1], "tnt {x} {y} {z} {{fuse:1s}}"),
                       (RULES[2], "end_crystal {x} {y} {z} {{ShowBottom:0b}}")):
        for decays in ("false", "true"):
            for other in RULES:
                value = decays if other == rule else "true" if decays == "false" else "false"
                run_command(a, f"gamerule {other} {value}")
            gone, lying = broken(what)
            assert gone > 10 and ((lying == gone) if decays == "false" else (0 < lying < gone)), (rule, decays, gone, lying)


@test(gamemode="survival")
def rules_about_who_dies(srv: Server):
    """show_death_messages: nobody is told of a death without it, and who died sees an empty line. forgive_dead_players: a zombified
    piglin that is angry at somebody forgets them as they die - and does not without it."""
    a, b, *_ = hurt_start(srv)
    change_mode(a, "gamemode creative")
    b.expect("player_info_update")
    assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
    run_command(a, "difficulty normal")
    x, y, z = SPAWN
    bob = "[I; %d, %d, %d, %d]" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid("Bob")))

    def dies(tag: str) -> tuple:
        """Bob does: what is said of it to Alice, what he is shown, and at whom the piglin is angry then."""
        _mob(a, "kZombifiedPiglin", f'summon zombified_piglin {x + 8} {y} {z} {{{NO_SPEED},Tags:["{tag}"],anger_end_time:100000000L,angry_at:{bob}}}')
        mark = len(a.chat)
        run_command(a, "kill Bob")
        settle(a, b)
        told = [m[1] for m in a.chat[mark:] if isinstance(m[1], dict) and str(m[1].get("translate", "")).startswith("death.")]
        shown = b.death_message
        said = run_command(a, f"data get entity @e[tag={tag},limit=1] angry_at")["said"][0]
        come_back(b)
        b.send("player_loaded")         # (nothing hurts who has not said so)
        settle(a, b)
        return len(told), shown, said.get("translate") == "commands.data.entity.query"

    told, shown, angry = dies("one")
    assert told == 1 and shown["translate"].startswith("death.") and not angry, (told, shown, angry)
    _rule(a, "show_death_messages", "false")
    _rule(a, "forgive_dead_players", "false")
    told, shown, angry = dies("two")
    assert told == 0 and shown in ("", {"text": ""}) and angry, (told, shown, angry)


@test()
def rules_what_mobs_and_shots_leave_alone(srv: Server):
    """mob_griefing off: a snow golem leaves no snow, and a boat is not spared by a blast that a mob only set off - of an end crystal
    nobody is behind (Explosion.getIndirectSourceEntity). projectiles_can_break_blocks off: an arrow leaves a pot whole.
    tnt_explodes off: a cart of TNT whose fuse is over goes without a blast. entity_drops off: a frame that is knocked down, as well."""
    a = wet_start(srv)
    x, y, z = math.floor(SPAWN[0]), int(SPAWN[1]), math.floor(SPAWN[2])

    def golem() -> bool:
        run_command(a, f"setblock {x + 5} {y} {z} air")
        run_command(a, f"summon snow_golem {x + 5}.5 {y} {z}.5 {{{NO_SPEED}}}")
        snowed = step_game(a, 2).get((x + 5, y, z)) == mc.BLOCK["kSnow"]
        run_command(a, "kill @e[type=snow_golem]")
        step_game(a, 21)
        run_command(a, f"setblock {x + 5} {y} {z} air")
        return snowed

    def pot() -> bool:
        at = (x + 5, y, z + 4)
        run_command(a, f"setblock {x + 5} {y} {z + 4} decorated_pot")
        run_command(a, f"summon arrow {x + 3}.5 {y + 0.5} {z + 4}.5 {{Motion:[1.5d,0.0d,0.0d]}}")
        broke = step_game(a, 3).get(at) == AIR
        run_command(a, "kill @e[type=arrow]")
        run_command(a, f"setblock {x + 5} {y} {z + 4} air")
        return broke

    def frame() -> bool:
        run_command(a, "kill @e[type=item]")
        run_command(a, f"setblock {x + 5} {y} {z - 4} stone")
        run_command(a, f"summon item_frame {x + 4} {y} {z - 4} {{Facing:4b}}")
        settle(a)
        run_command(a, "damage @e[type=item_frame,limit=1] 1 minecraft:generic")
        settle(a)
        assert not of_type(a, "kItemFrame")
        return bool(items_of(a, "kItemFrame"))

    def cart() -> bool:
        booms = len(a.explosions)
        run_command(a, f"summon tnt_minecart {x + 30} {y} {z} {{fuse:1}}")
        step_game(a, 4)
        settle(a)
        assert not of_type(a, "kTntMinecart")
        return len(a.explosions) > booms

    for rule, happens in (("mob_griefing", golem), ("projectiles_can_break_blocks", pot), ("entity_drops", frame), ("tnt_explodes", cart)):
        _rule(a, rule, "false")
        assert not happens(), rule
        _rule(a, rule, "true")
        assert happens(), rule

    _rule(a, "mob_griefing", "false")
    boat = _mob(a, "kOakBoat", f"summon oak_boat {x + 12} {y} {z + 14}")
    _mob(a, "kEndCrystal", f"summon end_crystal {x + 9} {y} {z + 14} {{ShowBottom:0b}}")
    _mob(a, "kSkeleton", f"summon skeleton {x} {y} {z + 14} {{NoAI:1b}}")
    run_command(a, "damage @e[type=end_crystal,limit=1] 1 minecraft:mob_attack by @e[type=skeleton,limit=1]")
    step_game(a, 1)
    settle(a)
    assert boat.id not in a.entities, "the crystal blew up, not the skeleton"


@test()
def rules_feedback_is_asked_before_a_player_is_told_of_its_mode(srv: Server):
    """GameModeCommand.logGamemodeChange: whom somebody else puts into another game mode is told so while send_command_feedback holds; without it
    neither the player nor who asked hears of it, and the mode changes all the same."""
    a, b = _rules_start(srv), srv.client()
    join(b, "Bob")
    b.send("player_loaded")
    collect(a)
    collect(b)

    def put(mode: str) -> tuple:
        """What she is answered, and what he is told."""
        mark = len(b.chat)
        said = run_command(a, f"gamemode {mode} Bob")["said"]
        camera_packets(b, 4)
        return said, b.said(mark)

    bob = player_name("Bob")
    assert put("survival") == ([tr("commands.gamemode.success.other", bob, tr("gameMode.survival"))], [tr("gameMode.changed", tr("gameMode.survival"))])
    run_command(a, "gamerule minecraft:send_command_feedback false")
    assert put("adventure") == ([], [])
    run_command(a, "gamerule minecraft:send_command_feedback true")
    # (He was put into it: the same once more says nothing to anybody - "if (player.setGameMode(type))".)
    assert put("adventure") == ([], [])
    assert put("creative")[1] == [tr("gameMode.changed", tr("gameMode.creative"))]


@test()
def rules_a_named_mobs_death_is_in_the_log(srv: Server):
    """LivingEntity.die: of a mob that has a name of its own the log says what it died of - "Named entity {} died: {}" -, by whoever dealt it
    the last of its hits; of one that has none it says nothing."""
    a = _rules_start(srv)
    for tag, x, name in (("plain", 6.5, ""), ("bob", 8.5, ',CustomName:"Bob"'), ("tom", 10.5, ',CustomName:"Tom"')):
        run_command(a, f'summon pig {x} -60 12.5 {{NoAI:1b,Tags:["{tag}"]{name}}}')
    run_command(a, "damage @e[tag=plain,limit=1] 100 minecraft:player_attack by Alice")
    run_command(a, "damage @e[tag=bob,limit=1] 100 minecraft:player_attack by Alice")
    run_command(a, "kill @e[tag=tom]")
    log = srv.wait_log("Tom was killed")
    lines = [line[line.index("Named entity"):].rstrip() for line in log.splitlines() if "Named entity" in line]
    assert [re.sub(r"'/\d+,", "'/N,", line) for line in lines] == [
        f"Named entity minecraft:pig['{name}'/N, l='minecraft:overworld', x={x}, y=-60.00, z=12.50] died: {what}"
        for name, x, what in (("Bob", "8.50", "Bob was slain by Alice"), ("Tom", "10.50", "Tom was killed"))], lines


@test()
def rules_a_villagers_death_is_in_the_log(srv: Server):
    """Villager.die: of every villager the log says what killed it (DamageSource.getLocalizedDeathMessage), and of one that has a name
    LivingEntity.die says it behind that once more."""
    a = _rules_start(srv)
    for tag, x, name in (("plain", 6.5, ""), ("bob", 8.5, ',CustomName:"Bob"')):
        run_command(a, f'summon villager {x} -60 12.5 {{NoAI:1b,Tags:["{tag}"]{name}}}')
    run_command(a, "kill @e[tag=plain]")
    run_command(a, "damage @e[tag=bob,limit=1] 100 minecraft:player_attack by Alice")
    log = srv.wait_log("died: Bob was slain by Alice")
    lines = [re.sub(r"'/\d+,", "'/N,", line[line.index("minecraft:villager['"):].rstrip()) for line in log.splitlines() if "minecraft:villager['" in line]
    at = "l='minecraft:overworld', x={}, y=-60.00, z=12.50]"
    assert [line.split("minecraft:", 1)[1] for line in lines] == [
        f"villager['Villager'/N, {at.format('6.50')} died, message: 'Villager was killed'",
        f"villager['Bob'/N, {at.format('8.50')} died, message: 'Bob was slain by Alice'",
        f"villager['Bob'/N, {at.format('8.50')} died: Bob was slain by Alice"], lines
