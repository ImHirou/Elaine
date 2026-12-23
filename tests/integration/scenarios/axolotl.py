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

    # The cod in the water: it is after it with its sensors' next turns - and here it may go there.
    run_command(a, "tp @e[tag=cod,limit=1] 16.5 -59.5 8.5")
    run_command(a, "attribute @e[tag=lotl,limit=1] movement_speed base set 1")
    del a.sounds[:]
    assert _until(a, lambda: _memories(a, lotl)["attack_target"] == "Cod", 45) is not None, _brain(a, lotl)
    assert _brain(a, lotl)["activities"] == ["core", "fight"], _brain(a, lotl)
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
    run_command(a, 'summon cod 16.5 -59.5 8.5 {NoAI:1b,CustomName:"Other"}')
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
    nobody, or on land, none does."""
    a = brain_start(srv)
    _axolotl_pool(a, 11, 5, 20, 12)
    places = [(x + 0.5, z + 0.5) for x in range(11, 21, 2) for z in range(5, 13, 2)]
    wet = [_axolotl(a, x, z, 'Health:6f,Silent:1b,Tags:["wet"],CustomName:"Lotl",' + NO_SPEED) for x, z in places]
    dry = [_axolotl(a, 24.5 + i % 5, 5.5 + i // 5, 'Health:6f,Silent:1b,Tags:["dry"],' + NO_SPEED) for i in range(20)]
    step_game(a, 2)
    # (That none of either twenty did in three hits, if one time in three they might, is one time in 37 billion.)
    for _ in range(3):
        run_command(a, "execute as @e[tag=wet] run damage @s 1 minecraft:generic")
        run_command(a, "execute as @e[tag=dry] run damage @s 1 minecraft:mob_attack by @a[limit=1]")
    # (...and a hit counts again: for ten ticks one that is worth no more hurts nobody, and nobody is remembered for it.)
    step_game(a, 12)
    assert not any(map(_axolotl_plays_dead, wet + dry))
    # Two hits each: that none does is one time in eleven million ((4/9)^20), that all do one in 127000 ((5/9)^20).
    for _ in range(2):
        run_command(a, "execute as @e[tag=wet] run damage @s 1 minecraft:mob_attack by @a[limit=1]")
    step_game(a, 1)
    lying = [e for e in wet if _axolotl_plays_dead(e)]
    assert 0 < len(lying) < len(wet), len(lying)
    lotl = lying[0]
    run_command(a, f"tag {_by_uuid(lotl)} add lotl")
    run_command(a, "kill @e[type=axolotl,tag=!lotl]")
    told = _brain(a, lotl)
    assert told["activities"] == ["core", "play_dead"] and _memories(a, lotl)["play_dead_ticks"] == "199", told
    # Whoever hurt it is remembered with its sensor's next turn, of twenty ticks, and then it mends (PlayDead asks for both). There
    # it lies.
    assert _until(a, lambda: _does(a, lotl, "PlayDead"), 20) is not None, _brain(a, lotl)
    memory = _memories(a, lotl)
    assert (memory["hurt_by_entity"], memory["walk_target"], memory["look_target"]) == ("Alice", "-", "-"), memory
    assert "regeneration" in _entity_tag(a, "@e[tag=lotl,limit=1]", "active_effects")
    left = int(memory["play_dead_ticks"])
    assert 178 <= left <= 198, memory
    # A zoglin, which is after anything alive, sees it and lets it be.
    zoglin = _mob(a, "kZoglin", f"summon zoglin {lotl.pos[0] + (5 if lotl.pos[0] < 15.5 else -5)} -60 {lotl.pos[2]} {{{NO_SPEED},Silent:1b}}")
    step_game(a, 45)
    lay = lotl.pos
    memory = _memories(a, zoglin)
    assert "Lotl" in memory["visible_mobs"] and memory["attack_target"] == "-", memory
    # It is over when the count is at nought - and a tick later what it was at, and who hurt it, are forgotten.
    assert _until(a, lambda: not _axolotl_plays_dead(lotl), 200) == left - 45, _brain(a, lotl)
    assert max(abs(p - q) for p, q in zip(lotl.pos, lay)) < 0.05, (lay, lotl.pos)
    step_game(a, 1)
    memory = _memories(a, lotl)
    assert _brain(a, lotl)["activities"] == ["core", "idle"] and (memory["play_dead_ticks"], memory["hurt_by_entity"]) == ("-", "-"), memory
    assert _until(a, lambda: _memories(a, zoglin)["attack_target"] == "Lotl", 45) is not None, _memories(a, zoglin)
    # (Six points, less two, and four more: at 200, 150, 100 and 50 ticks of the effect.)
    assert _entity_tag(a, "@e[tag=lotl,limit=1]", "Health") == "8.0f"


@test()
def test_axolotl_helps_who_kills_what_it_is_after(srv: Server):
    """Axolotl.onStopAttacking, applySupportingEffects: whom it is after dies, a player killed it and is within twenty blocks - that
    player has five seconds of regeneration, and mining fatigue no more; the next time so much longer. What dies by itself, or while
    the player is further away, brings nobody anything."""
    a = brain_start(srv)
    E = mc.EFFECT
    _axolotl_pool(a, 11, 5, 18, 11)
    lotl = _axolotl(a, 13.5, 8.5, NO_SPEED + ',Tags:["lotl"]')
    run_command(a, "effect give @s mining_fatigue infinite")

    def fought(how: str) -> None:
        """A drowned that it is after dies so."""
        run_command(a, 'summon drowned 16.5 -60 8.5 {NoAI:1b,Silent:1b,CustomName:"Prey",Tags:["prey"]}')
        assert _until(a, lambda: _memories(a, lotl)["attack_target"] == "Prey", 45) is not None, _brain(a, lotl)
        run_command(a, f"damage @e[tag=prey,limit=1] 100 {how}")
        step_game(a, 2)
        assert _memories(a, lotl)["attack_target"] == "-", _brain(a, lotl)
        settle(a)

    mine = a.effects[a.entity_id]
    fought("minecraft:generic")
    assert set(mine) == {E["kMiningFatigue"]}, mine
    step_game(a, 22)
    fought("minecraft:player_attack by @s")
    assert set(mine) == {E["kRegeneration"]}, mine
    amplifier, first, _ = mine[E["kRegeneration"]]
    assert amplifier == 0 and 98 <= first <= 100, mine
    step_game(a, 22)
    fought("minecraft:player_attack by @s")
    # (What is left of the first - 22 ticks and one to 45 more have gone by, and two or so in which the drowned was hit - and a
    # hundred.)
    amplifier, second, _ = mine[E["kRegeneration"]]
    assert amplifier == 0 and 125 <= second <= 180, mine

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
        run_command(a, "clear @s")
        run_command(a, f"give @s axolotl_bucket{holds}")
        hold(a, 0)
        del a.sounds[:]
        use(a, 1, -90.0, 60.0)
        settle(a)
        run_command(a, f"tag @e[type=axolotl,tag=!known,limit=1] add {tag}")
        run_command(a, f"tag @e[tag={tag}] add known")
        assert mc.SOUND["kEntityAxolotlIdleAir"] in [s[0] for s in a.sounds], a.sounds      # (it has not looked yet where it is)
        setblock(a, (9, -60, 8), "air")

    let_out("sated", "[bucket_entity_data={HuntingCooldown:700L}]")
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
    there = lambda: [tag for tag in ("plain", "caught", "named")     # noqa: E731
                     if run_command(a, f"tag @e[tag={tag}] list")["said"][0] != failure(tr("argument.entity.notfound.entity"))]
    assert there() == ["plain", "caught", "named"]
    run_command(a, f"tp @s {x + 135} {y} {z}")
    step_game(a, 5)
    assert there() == ["caught", "named"], there()


@test()
def test_axolotl_out_of_the_water_goes_back_to_it(srv: Server):
    """On land it looks for water within six blocks (TryFindLiquid, of #axolotl_tries_to_find) and is in it before long; where there
    is none it does not know where to. In the water it does not look."""
    a = brain_start(srv)
    run_command(a, "fill 14 -61 6 17 -61 10 water")
    lotl = _axolotl(a, 11.5, 8.5, 'Tags:["lotl"]')
    lost = _axolotl(a, 11.5, 30.5, 'Tags:["lost"],' + NO_SPEED)
    wet = lambda e: 14 <= e.pos[0] <= 18 and 6 <= e.pos[2] <= 11 and e.pos[1] < -60.2       # noqa: E731
    # (It looks in its first tick, and goes three blocks by 0.165 of one a tick: 0.15 of its speed, half of that on land, over what
    # the ground leaves of it, 1 - 0.546.)
    step_game(a, 1)
    assert re.search(r"x=14, y=-61, z=\d+", _memories(a, lotl)["walk_target"]), _memories(a, lotl)
    assert _until(a, lambda: wet(lotl), 200) is not None, (lotl.pos, _brain(a, lotl))
    assert not re.search(r"y=-61", _memories(a, lost)["walk_target"]), _memories(a, lost)
