# SPDX-License-Identifier: GPL-3.0-or-later
# An axolotl (server/mobs/mob_axolotl.cpp): whom it hunts and what comes of that, how it plays dead, whom it helps, its young, its
# bucket. The numbers are Axolotl's, AxolotlAi's, PlayDead's and AxolotlAttackablesSensor's of the 26.3 jar; what a vanilla server
# shows of the same is tools/vanilla/mob_steps/axolotl.py.

def _axolotl_pool(a: Client, x1: int, z1: int, x2: int, z2: int, air: int = 0) -> None:
    """Water two blocks deep on the grass, in a box of glass, with so many blocks of air under its lid."""
    run_command(a, f"fill {x1 - 1} -60 {z1 - 1} {x2 + 1} {-58 + air} {z2 + 1} glass")
    if air:
        run_command(a, f"fill {x1} -58 {z1} {x2} {-59 + air} {z2} air")
    run_command(a, f"fill {x1} -60 {z1} {x2} -59 {z2} water")


def _axolotl(a: Client, x: float, z: float, more: str = "", y: float = -60) -> object:
    return _mob(a, "kAxolotl", f"summon axolotl {x} {y} {z} {{{more}}}")


def _axolotl_plays_dead(e) -> bool:
    return bool(e.data.get(mc.AXOLOTL_DATA["kPlayingDead"], (0, False))[1])


def _axolotl_cooldown(a: Client, tag: str) -> int:
    """For how long it hunts nobody yet: what is saved of that memory (Brain.Packed: value, ttl); 0: it has none."""
    kept = re.search(r'has_hunting_cooldown"?: \{([^}]*)\}', _entity_tag(a, f"@e[tag={tag},limit=1]", "Brain"))
    return int(re.search(r"ttl: (\d+)", kept.group(1)).group(1)) if kept else 0


@test()
def test_axolotl_hunts_what_swims_and_then_nobody_for_two_minutes(srv: Server):
    """It is after the nearest it sees within eight blocks, in water, that is of #axolotl_hunt_targets or of #axolotl_always_hostiles
    (AxolotlAttackablesSensor); goes there and bites for two points, twenty ticks apart (MeleeAttack), which is heard. When that is
    over it hunts nobody for 2400 ticks (AxolotlAi.updateActivity) - but a drowned it is after all the same. A cod that is not in the
    water, and a pig in it, it lets be."""
    a = brain_start(srv)
    S = mc.SOUND
    _axolotl_pool(a, 11, 5, 18, 11, air=2)
    # (In the air over the water, and in sight; and a pig, which nobody hunts.)
    cod = _mob(a, "kCod", 'summon cod 16.5 -57.5 8.5 {NoAI:1b,CustomName:"Cod",Tags:["cod"]}')
    _mob(a, "kPig", 'summon pig 13.5 -60 6 {NoAI:1b,Silent:1b,CustomName:"Pig"}')
    lotl = _axolotl(a, 13.5, 8.5, NO_SPEED + ',Tags:["lotl"]')
    step_game(a, 45)                            # (both of its sensors look every twenty ticks)
    told = _brain(a, lotl)
    assert told["activities"] == ["core", "idle"] and (told["health"], told["max_health"]) == (14.0, 14.0), told
    assert [line.partition(": ")[0] for line in told["memories"]] == [
        "attack_cooling_down", "attack_target", "breed_target", "cant_reach_walk_target_since", "has_hunting_cooldown", "hurt_by",
        "hurt_by_entity", "is_panicking", "look_target", "mobs", "nearest_attackable", "nearest_visible_adult", "path",
        "play_dead_ticks", "temptation_cooldown_ticks", "tempting_player", "visible_mobs", "walk_target"], told["memories"]
    assert a.debug_values.get((lotl.id, mc.DEBUG_SUBSCRIPTION["kGoalSelectors"])) == [], "an axolotl has no goals"
    memory = _memories(a, lotl)
    assert "Cod" in memory["visible_mobs"] and "Pig" in memory["visible_mobs"], memory
    assert (memory["nearest_attackable"], memory["attack_target"], memory["has_hunting_cooldown"]) == ("-", "-", "-"), memory

    # The cod in the water: it is after it with its sensors' next turns. (On the bottom, as it is itself: it reaches 0.83 of a block
    # to every side, and neither up nor down.)
    run_command(a, "tp @e[tag=cod,limit=1] 15.5 -60 5.5")
    del a.sounds[:]
    assert _until(a, lambda: _memories(a, lotl)["attack_target"] == "Cod", 45) is not None, _brain(a, lotl)
    assert _brain(a, lotl)["activities"] == ["core", "fight"], _brain(a, lotl)
    # Where it was off to as it idled is drawn, and it goes on to there until it is after somebody - one time in four to the upper of the
    # two blocks of water. From up there no path goes down to the cod: a cell that touches the ground is a WATER_BORDER, and straight
    # down only WATER is gone into (AmphibiousNodeEvaluator.isVerticalNeighborValid). It ends over the cod, and there the axolotl swims
    # rounds, too high to bite. So it stays on the bottom until its walk is to the cod: that is planned anew for a target more than
    # two blocks from the last (MoveToTargetSink), so the cod is put elsewhere twice, each further off than that from where it was
    # before. Then it is given its speed: three blocks, 0.32 a tick at the most.
    for at in ("15.5 -60 11.5", "16.5 -60 8.5"):
        run_command(a, f"tp @e[tag=cod,limit=1] {at}")
        step_game(a, 3)
    step_game(a, 20)
    assert S["kEntityAxolotlAttack"] not in [sound[0] for sound in a.sounds], a.sounds
    run_command(a, "attribute @e[tag=lotl,limit=1] movement_speed base set 1")
    bites = lambda: [sound for sound in a.sounds if sound[0] == S["kEntityAxolotlAttack"]]      # noqa: E731
    first = _until(a, lambda: bool(bites()), 120)
    assert first is not None and _entity_tag(a, "@e[tag=cod,limit=1]", "Health") == "1.0f", (lotl.pos, _brain(a, lotl))
    # "MeleeAttack.create(20)": ATTACK_COOLING_DOWN for twenty ticks, and the cod has not gone anywhere.
    second = _until(a, lambda: len(bites()) == 2, 60)
    assert second is not None and second >= 20, (second, lotl.pos, _brain(a, lotl))
    assert _until(a, lambda: _brain(a, lotl)["activities"] == ["core", "idle"], 3) is not None, _brain(a, lotl)
    assert _memories(a, lotl)["attack_target"] == "-" and 2395 <= _axolotl_cooldown(a, "lotl") <= 2400, _brain(a, lotl)
    step_game(a, 20)
    assert cod.id not in a.entities

    # Another beside it: not for a while. And a drowned, which it is after whatever it has eaten.
    run_command(a, 'summon cod 16.5 -60 8.5 {NoAI:1b,CustomName:"Other"}')
    run_command(a, "attribute @e[tag=lotl,limit=1] movement_speed base set 0")
    step_game(a, 45)
    memory = _memories(a, lotl)
    assert "Other" in memory["visible_mobs"] and (memory["nearest_attackable"], memory["attack_target"]) == ("-", "-"), memory
    run_command(a, 'summon drowned 12 -60 10.5 {NoAI:1b,Silent:1b,CustomName:"Dave"}')
    assert _until(a, lambda: _memories(a, lotl)["attack_target"] == "Dave", 45) is not None, _brain(a, lotl)


@test()
def test_axolotl_plays_dead_when_it_is_hurt_in_water(srv: Server):
    """Hurt by somebody in the water, one time in three it plays dead (Axolotl.hurtServer: here with less than half its health, so
    that the draw of the damage does not matter) - for two hundred ticks, which its viewers are told. It lies where it is, mends by a
    regeneration of its own (PlayDead: a point every fifty ticks), and whoever would be after it is not (canBeSeenAsEnemy). Hurt by
    nobody, or on land, none does; nor does one with NoAI, whose tag would say so."""
    a = brain_start(srv)
    _axolotl_pool(a, 11, 5, 20, 12)
    places = [(x + 0.5, z + 0.5) for x in range(11, 21, 2) for z in range(5, 13, 2)]
    wet = [_axolotl(a, x, z, 'Health:6f,Silent:1b,Tags:["wet"],CustomName:"Lotl",' + NO_SPEED) for x, z in places]
    still = _axolotl(a, 12.5, 6.5, "Health:6f,Silent:1b,NoAI:1b")
    dry = [_axolotl(a, 24.5 + i % 5, 5.5 + i // 5, 'Health:6f,Silent:1b,Tags:["dry"],' + NO_SPEED) for i in range(20)]
    step_game(a, 2)
    # (That none of either twenty did in three hits, if one time in three they might, is one time in 37 billion.)
    hits = lambda whom, how: _ask_all(a, [f"damage {_dashed(e)} 1 minecraft:{how}" for e in whom])      # noqa: E731
    for _ in range(3):
        hits(wet, "generic")
        hits(dry, "mob_attack by @s")
    # (...and a hit counts again: for ten ticks one that is worth no more hurts nobody, and nobody is remembered for it.)
    step_game(a, 12)
    assert not any(map(_axolotl_plays_dead, wet + dry))
    # Two hits each: that none does is one time in eleven million ((4/9)^20), that all do one in 127000 ((5/9)^20).
    for _ in range(2):
        hits(wet + 10 * [still], "mob_attack by @s")
    step_game(a, 1)
    lying = [e for e in wet if _axolotl_plays_dead(e)]
    assert 0 < len(lying) < len(wet), len(lying)
    assert "play_dead_ticks" not in _entity_tag(a, _dashed(still), "Brain")       # (twenty hits: one time in 3300 it would have none)
    lotl = lying[0]
    _ask_all(a, [f"kill {_dashed(e)}" for e in wet + dry + [still] if e is not lotl])
    told = _brain(a, lotl)
    assert told["activities"] == ["core", "play_dead"] and _memories(a, lotl)["play_dead_ticks"] == "199", told
    # Whoever hurt it is remembered with its sensor's next turn, of twenty ticks, and then it mends (PlayDead asks for both). There
    # it lies.
    assert _until(a, lambda: _does(a, lotl, "PlayDead"), 20) is not None, _brain(a, lotl)
    memory = _memories(a, lotl)
    assert (memory["hurt_by_entity"], memory["walk_target"], memory["look_target"]) == ("Alice", "-", "-"), memory
    assert "regeneration" in _entity_tag(a, _dashed(lotl), "active_effects")
    left = int(memory["play_dead_ticks"])
    assert 178 <= left <= 198, memory
    # A zoglin, which is after anything alive, looks at it and lets it be. (It is put clear of the glass, a box 1.4 wide: what is in a wall
    # already goes on into it when it is pushed, and out of there it sees nobody. The dying push as well, for a second, and until then the
    # last blow still carries this one along. And that it looks is what says that it sees: `visible_mobs` are all who are near.)
    step_game(a, 25)
    x, z = lotl.pos[0] + (4 if lotl.pos[0] < 16 else -4), min(max(lotl.pos[2], 5.75), 12.25)
    zoglin = _mob(a, "kZoglin", f"summon zoglin {x} -60 {z} {{{NO_SPEED},Silent:1b}}")
    looks = _until(a, lambda: _memories(a, zoglin)["look_target"] == "Lotl", 90)        # (twenty ticks at the most, and sixty)
    lay = lotl.pos
    memory = _memories(a, zoglin)
    assert looks is not None and memory["attack_target"] == "-", (memory, zoglin.pos, lay)
    # It is over when the count is at nought - and a tick later what it was at, and who hurt it, are forgotten.
    assert _until(a, lambda: not _axolotl_plays_dead(lotl), 200) == left - 25 - looks, _brain(a, lotl)
    assert max(abs(p - q) for p, q in zip(lotl.pos, lay)) < 0.05, (lay, lotl.pos)
    step_game(a, 1)
    memory = _memories(a, lotl)
    assert _brain(a, lotl)["activities"] == ["core", "idle"] and (memory["play_dead_ticks"], memory["hurt_by_entity"]) == ("-", "-"), memory
    assert _until(a, lambda: _memories(a, zoglin)["attack_target"] == "Lotl", 45) is not None, (_memories(a, zoglin), zoglin.pos, lotl.pos)
    # (Six points, less two, and four more: at 200, 150, 100 and 50 ticks of the effect.)
    assert _entity_tag(a, _dashed(lotl), "Health") == "8.0f"


@test()
def test_axolotl_helps_who_kills_what_it_is_after(srv: Server):
    """Axolotl.onStopAttacking, applySupportingEffects: whom it is after dies, a player killed it and is within twenty blocks - that
    player has five seconds of regeneration, and mining fatigue no more; who has some has so much more of it, unless that is two
    minutes or longer. What dies by itself, or while the player is further away, brings nobody anything."""
    a = brain_start(srv)
    E = mc.EFFECT
    _axolotl_pool(a, 11, 5, 18, 11)
    lotl = _axolotl(a, 13.5, 8.5, NO_SPEED + ',Tags:["lotl"]')
    run_command(a, "effect give @s mining_fatigue infinite")

    def fought(how: str) -> int:
        """A drowned that it is after dies so: how much of her first effect she had left just before."""
        run_command(a, 'summon drowned 16.5 -60 8.5 {NoAI:1b,Silent:1b,CustomName:"Prey",Tags:["prey"]}')
        assert _until(a, lambda: _memories(a, lotl)["attack_target"] == "Prey", 45) is not None, _brain(a, lotl)
        had = int(_entity_tag(a, "@s", "active_effects[0].duration"))
        run_command(a, f"damage @e[tag=prey,limit=1] 100 {how}")
        step_game(a, 2)
        assert _memories(a, lotl)["attack_target"] == "-", _brain(a, lotl)
        settle(a)
        return had

    mine = a.effects[a.entity_id]
    fought("minecraft:generic")
    assert set(mine) == {E["kMiningFatigue"]}, mine
    step_game(a, 22)
    # (An advancement hangs on who gave it: EFFECTS_CHANGED, with the axolotl for its source.)
    assert not _sites_body_done(a, "husbandry/kill_axolotl_target")
    fought("minecraft:player_attack by @s")
    assert _sites_body_done(a, "husbandry/kill_axolotl_target")
    assert set(mine) == {E["kRegeneration"]}, mine
    assert mine[E["kRegeneration"]][:2] == (0, 100), mine
    # (A player's effects run on while the game stands still, some loops to a command.)
    step_game(a, 22)
    run_command(a, "effect give @s regeneration 100")
    had = fought("minecraft:player_attack by @s")
    amplifier, more, _ = mine[E["kRegeneration"]]
    assert amplifier == 0 and had < 2000 and had + 60 <= more <= had + 100, (had, mine)
    step_game(a, 22)
    run_command(a, "effect give @s regeneration 600")
    assert fought("minecraft:player_attack by @s") > 2399 and mine[E["kRegeneration"]][:2] == (0, 12000), mine

    # Twenty-five blocks from it: nothing.
    run_command(a, "effect clear @s")
    run_command(a, "effect give @s mining_fatigue infinite")
    run_command(a, "tp @s 38.5 -60 8.5")
    step_game(a, 22)
    fought("minecraft:player_attack by @s")
    assert set(mine) == {E["kMiningFatigue"]}, mine


@test()
def test_axolotl_is_fed_out_of_a_bucket_and_has_young(srv: Server):
    """Two that eat a tropical fish out of its bucket - which is one of water then (Axolotl.usePlayerItem) - fall in love, and have a
    young one: of one of their two variants, or once in twelve hundred the blue one (getBreedOffspring), and it stays. A cod in a bucket
    is no food."""
    a = brain_start(srv)
    _axolotl_pool(a, 10, 7, 12, 9)
    change_mode(a, "gamemode survival")
    hold(a, 0)
    one, two = _axolotl(a, 10.5, 8.5, 'Variant:1,Tags:["one"]'), _axolotl(a, 12.5, 8.5, 'Variant:3,Tags:["two"]')

    def with_a(item: str) -> None:
        run_command(a, "clear @s")
        run_command(a, f"give @s minecraft:{item}")

    with_a("cod_bucket")
    _use_on(a, one, None)
    assert server_menu(a)[36][0] == I["kCodBucket"] and _entity_tag(a, "@e[tag=one,limit=1]", "InLove") == "0"
    mark = len(a.entity_log)
    for who in (one, two):
        with_a("tropical_fish_bucket")
        _use_on(a, who, None)
        assert server_menu(a)[36] == plain("kWaterBucket"), server_menu(a)[36]
    run_command(a, "clear @s")
    assert sorted(eid for name, eid, what in a.entity_log[mark:] if name == "entity_event" and what == 18) == sorted([one.id, two.id])
    # (They see each other within twenty ticks, and are together for 60 to 109: AnimalMakeLove.)
    assert _until(a, lambda: len(of_type(a, "kAxolotl")) == 3, 200) is not None, (_brain(a, one), _brain(a, two))
    (young,) = [e for i, e in of_type(a, "kAxolotl").items() if i not in (one.id, two.id)]
    assert young.data[mc.AGEABLE_DATA["kBaby"]] == (mc.SERIALIZER["kBoolean"], True), young.data
    born = "@e[type=axolotl,tag=!one,tag=!two,limit=1]"
    assert _entity_tag(a, born, "Variant") in ("1", "3", "4") and _entity_tag(a, born, "PersistenceRequired") == "1b"
    # It is fed so too, and is a tenth nearer to grown: a hundred and twenty seconds.
    age = int(_entity_tag(a, born, "Age"))
    with_a("tropical_fish_bucket")
    _use_on(a, young, None)
    assert server_menu(a)[36] == plain("kWaterBucket") and int(_entity_tag(a, born, "Age")) == age + int(-age // 20 * 0.1) * 20, age


@test()
def test_axolotl_stays_if_it_was_in_a_bucket_and_hunts_no_sooner_for_it(srv: Server):
    """What a bucket keeps of it besides its age: for how long it hunts nobody (Axolotl.saveToBucketTag, "HuntingCooldown"), and out of
    one that does not say it hunts. Let out it is heard. And unlike other animals an axolotl goes when it is more than 128 blocks from
    everybody - unless it was in a bucket, or has a name (removeWhenFarAway)."""
    a = brain_start(srv)
    x, y, z = SPAWN
    hunted = 'Brain:{memories:{"minecraft:has_hunting_cooldown":{value:1b,ttl:1000L}}}'
    one = _axolotl(a, x + 2, z, hunted, y)
    _use_on(a, one, I["kWaterBucket"])
    step_game(a, 1)
    settle(a)
    assert one.id not in a.entities
    (full,) = [s for i, s in enumerate(server_menu(a)) if s and i != 36]
    assert full[0] == I["kAxolotlBucket"] and full[2]["kBucketEntityData"]["HuntingCooldown"] == 1000, full

    def let_out(tag: str, holds: str) -> None:
        """Out of a bucket with this tag, and heard."""
        run_command(a, "clear @s")
        run_command(a, f'give @s axolotl_bucket[entity_data={{id:"minecraft:axolotl",Tags:["{tag}"]}}{holds}]')
        hold(a, 0)
        del a.sounds[:]
        use(a, 1, -90.0, 60.0)
        collect(a)
        assert mc.SOUND["kEntityAxolotlIdleAir"] in [s[0] for s in a.sounds], a.sounds      # (it has not looked yet where it is)
        setblock(a, (9, -60, 8), "air")

    let_out("sated", ",bucket_entity_data={HuntingCooldown:700L}")
    assert _axolotl_cooldown(a, "sated") == 700
    step_game(a, 10)
    assert _axolotl_cooldown(a, "sated") == 690
    let_out("hungry", "")
    assert _axolotl_cooldown(a, "hungry") == 0

    # A hundred and thirty-five blocks away: near enough for them to be ticked.
    run_command(a, "kill @e[type=axolotl]")
    step_game(a, 22)
    for tag, more in (("plain", ""), ("caught", ",FromBucket:1b"), ("named", ',CustomName:"Lotl"')):
        run_command(a, f'summon axolotl {x} {y} {z} {{NoAI:1b,Tags:["{tag}"]{more}}}')
    step_game(a, 5)
    there = lambda: [tag for tag in ("plain", "caught", "named") if not _no_tag(a, f"@e[tag={tag},limit=1]", "UUID")]    # noqa: E731
    assert there() == ["plain", "caught", "named"]
    run_command(a, f"tp @s {x + 135} {y} {z}")
    step_game(a, 5)
    assert there() == ["caught", "named"], there()


@test()
def test_axolotl_out_of_the_water_goes_back_to_it(srv: Server):
    """On land it looks for water within six blocks (TryFindLiquid, of #axolotl_tries_to_find) and is in it before long; where there
    is none it does not know where to."""
    a = brain_start(srv)
    run_command(a, "fill 14 -61 6 17 -61 10 water")
    lotl = _axolotl(a, 13.2, 8.5, 'Tags:["lotl"],Rotation:[-90.0f,0.0f]')
    # (Six blocks from the pond, and seven.)
    near, lost = (_axolotl(a, x, 9.5, "Rotation:[-90.0f,0.0f]," + NO_SPEED) for x in (8.5, 7.5))
    wet = lambda e: 14 <= e.pos[0] <= 18 and 6 <= e.pos[2] <= 11 and e.pos[1] < -60.2       # noqa: E731
    # They look in their first tick.
    step_game(a, 1)
    assert [_memories(a, e)["walk_target"] for e in (lotl, near)] == ["BlockPos{x=14, y=-61, z=8}", "BlockPos{x=14, y=-61, z=9}"]
    assert "y=-61" not in _memories(a, lost)["walk_target"], _memories(a, lost)
    # It goes 0.0124 of a block a tick: a speed of 0.15, half of that on land - which is its input as well as what that is multiplied
    # by, 0.0056 - over what the ground takes of it, 1 - 0.546. So its whole width is over the pond, 0.375 behind the edge, in some
    # 95 ticks: before its walk may be given up, which is after 150 to 250 (MoveToTargetSink, drawn). One that gives it up with its middle
    # over the water and its side still on the edge looks for another column than its own (TryFindLiquid: "differsHorizontally"), and
    # its way there begins at the corner it stands on (WalkNodeEvaluator.getStart): it goes back, and may be hundreds of ticks about it.
    assert _until(a, lambda: wet(lotl), 140) is not None, (lotl.pos, _brain(a, lotl))


@test()
def test_axolotl_comes_in_groups_of_two_kinds_and_their_young():
    """Axolotl.finalizeSpawn of those that come by themselves (NaturalSpawner, in the lush caves, in water over clay): the first of a group
    draws two of the four common kinds, and each of the group is one of the two; the first two are grown, and whoever comes behind them
    is young. In a flat world of that biome, of clay and three blocks of water over it, twenty times."""
    world = tempfile.mkdtemp(prefix="world-axolotls-")
    srv = None
    try:
        # (What kind of world it is, the world says: one is made for its file, and begun anew with another biome and other layers.)
        srv = Server(EXE, world=world)
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        with open(os.path.join(world, "world.json")) as f:
            meta = json.load(f)
        meta["generator"].update(biome="minecraft:lush_caves", layers=[{"block": "minecraft:bedrock", "height": 1}] + 20 * [
            {"block": "minecraft:clay", "height": 1}, {"block": "minecraft:water", "height": 3}])
        for key in ("spawn", "spawn_angle", "spawn_dimension"):
            meta.pop(key, None)
        shutil.rmtree(world)
        os.mkdir(world)
        with open(os.path.join(world, "world.json"), "w") as f:
            json.dump(meta, f)
        srv = Server(EXE, world=world)
        a = srv.client()
        join(a, "Alice", view=10)
        a.send("player_loaded")
        settle(a)
        make_op(srv, a, "Alice")
        assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
        run_command(a, "gamerule spawn_mobs true")
        young = lambda e: e.data.get(mc.AGEABLE_DATA["kBaby"], (0, False))[1]       # noqa: E731
        kind = lambda e: e.data.get(mc.AXOLOTL_DATA["kVariant"], (0, 0))[1]         # noqa: E731
        came = lambda: [e for _, e in sorted(of_type(a, "kAxolotl").items())]       # noqa: E731   (a new entity's id is the next one)
        assert _until_by(a, lambda: any(map(young, came())), 200, 1), came()
        # Whose group is whose nobody says; but behind two grown ones each time, and no fewer, are the young of theirs.
        order = "".join("y" if young(e) else "g" for e in came())
        assert re.fullmatch(r"(ggy*|g)*", order), order
        for group in re.finditer(r"ggy+", order):
            kinds = {kind(e) for e in came()[group.start():group.end()]}
            assert len(kinds) <= 2 and kinds <= {0, 1, 2, 3}, (order, kinds)
        assert all(-24000 <= int(_entity_tag(a, _by_uuid(e), "Age")) < -23000 for e in came() if young(e))
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
    finally:
        if srv is not None:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)
