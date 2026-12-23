# SPDX-License-Identifier: GPL-3.0-or-later
# A tadpole (server/mobs/mob_tadpole.cpp): that it grows and is a frog then, what it eats, what keeps it young, whom it follows and
# whom it flees from, that it stays. The numbers are Tadpole's and TadpoleAi's of the 26.3 jar; what a vanilla server shows of the same
# is tools/vanilla/mob_steps/tadpole.py.

def _tadpole(a: Client, x: float, y: float, z: float, more: str = "") -> object:
    return _mob(a, "kTadpole", f"summon tadpole {x} {y} {z} {{{more}}}")


def _tadpole_pool(a: Client, x1: int, z1: int, x2: int, z2: int) -> None:
    """Water two blocks deep on the grass, in a box of glass with a lid."""
    run_command(a, f"fill {x1 - 1} -60 {z1 - 1} {x2 + 1} -58 {z2 + 1} glass")
    run_command(a, f"fill {x1} -60 {z1} {x2} -59 {z2} water")


@test()
def test_tadpole_grows_into_a_frog(srv: Server):
    """A tadpole is a tick older with every tick (Tadpole.aiStep) and a frog when it is 24000 of them old (setAge, ageUp): of its biome's
    kind, where it was, with its name, one that stays (setPersistenceRequired) and that leaps no sooner than any frog that is made; it
    is heard. One with NoAI grows as well, and one that a tag says is older than any at once; one that is kept young does not."""
    a = brain_start(srv)
    _tadpole_pool(a, 11, 6, 16, 11)
    one = _tadpole(a, 12.5, -59.5, 8.5, 'Age:23990,Tags:["one"],CustomName:"Tad"')
    _tadpole(a, 14.5, -59.5, 10.5, 'NoAI:1b,Age:23999,Tags:["still"]')
    _tadpole(a, 14.5, -59.5, 6.5, 'NoAI:1b,Age:23990,AgeLocked:1b,Tags:["locked"]')
    young = _tadpole(a, 24.5, -60, 8.5, 'NoAI:1b,Tags:["young"]')
    _tadpole(a, 28.5, -60, 8.5, 'NoAI:1b,Age:2147483647,Tags:["oldest"]')
    del a.sounds[:]
    step_game(a, 1)
    assert not _no_tag(a, "@e[type=frog,tag=oldest,limit=1]", "UUID")
    run_command(a, "tp @e[tag=oldest] 28.5 -300 8.5")
    settle(a)
    (still,) = [e for e in of_type(a, "kFrog").values() if e.pos[0] < 20]
    # (Its middle is where a tadpole's was - fudgePositionAfterSizeChange -, and it is 0.5 high, not 0.3.)
    assert still.pos[0::2] == (14.5, 10.5) and abs(still.pos[1] + 59.6) < 1e-6, still.pos
    assert _entity_tag(a, "@e[tag=still,limit=1]", "NoAI") == "1b"
    assert _entity_tag(a, "@e[tag=young,limit=1]", "Age") == "1"
    step_game(a, 8)
    assert one.id in a.entities and _entity_tag(a, "@e[tag=one,limit=1]", "Age") == "23999" and len(of_type(a, "kFrog")) == 1
    was = one.pos
    step_game(a, 1)
    assert one.id not in a.entities and len(of_type(a, "kFrog")) == 2, a.entities
    (frog,) = [e for i, e in of_type(a, "kFrog").items() if i != still.id]
    assert max(abs(p - q) for p, q in zip(frog.spawned[0], was)) < 0.6, (frog.spawned, was)
    who = "@e[tag=one,limit=1]"
    assert _entity_tag(a, who, "variant") == '"minecraft:temperate"' and _entity_tag(a, who, "PersistenceRequired") == "1b"
    assert _entity_tag(a, who, "CustomName") == '"Tad"', _entity_tag(a, who, "CustomName")
    cooldown = re.search(r'long_jump_cooling_down"?: \{value: (\d+)\}', _entity_tag(a, who, "Brain"))
    assert cooldown and 100 <= int(cooldown.group(1)) <= 140, _entity_tag(a, who, "Brain")
    assert len([s for s in a.sounds if s[0] == mc.SOUND["kEntityTadpoleGrowUp"]]) == 3, a.sounds
    step_game(a, 20)
    assert _entity_tag(a, "@e[tag=locked,limit=1]", "Age") == "23990" and young.id in a.entities
    assert not of_type(a, "kExperienceOrb") and not of_type(a, "kItem")


@test()
def test_tadpole_eats_slime_balls_and_may_be_kept_young(srv: Server):
    """A slime ball makes it a tenth of what it lacks older, in whole seconds (Tadpole.feed: here 114 of 1149); a golden dandelion sets it
    back to nought and keeps it there, which is seen every other tick of forty (setAgeLockedData, makeAgeLockedParticle), and one that is
    kept young eats nothing. What it does not eat it leaves in the hand."""
    a = brain_start(srv)
    change_mode(a, "gamemode survival")
    hold(a, 0)
    tad = _tadpole(a, 10.5, -60, 8.5, 'NoAI:1b,Age:1010,Tags:["tad"]')
    age = lambda: int(_entity_tag(a, "@e[tag=tad,limit=1]", "Age"))      # noqa: E731

    def with_a(item: str, count: int = 1) -> tuple | None:
        """That in her hand, on it; what is in her hand then."""
        run_command(a, "clear @s")
        run_command(a, f"give @s minecraft:{item} {count}")
        _use_on(a, tad, None)
        return server_menu(a)[36]

    assert with_a("cod") == plain("kCod") and age() == 1010
    assert with_a("slime_ball", 2) == plain("kSlimeBall") and age() == 1010 + 114 * 20, age()
    del a.particles[:]
    assert with_a("golden_dandelion") is None and age() == 0
    step_game(a, 45)
    settle(a)
    assert sum(1 for p in a.particles if p[0] == mc.PARTICLE["kPauseMobGrowth"]) == 20, a.particles
    assert age() == 0 and _entity_tag(a, "@e[tag=tad,limit=1]", "AgeLocked") == "1b"
    assert with_a("slime_ball") == plain("kSlimeBall") and age() == 0


@test()
def test_tadpole_has_a_brain_and_the_goals_of_a_fish(srv: Server):
    """It is a fish whose class adds no goals and takes none away, so it has those of AbstractFish beside its Brain, and both move it. It
    follows who holds a slime ball (FollowTemptation) - and, that being a fish's goal, it flees from a survivor who comes within eight
    blocks (AvoidEntityGoal). An axolotl hunts it. And it is there still when everybody is far away (fromBucket: always)."""
    a = brain_start(srv)
    x, y, z = SPAWN
    # (A pond, two blocks deep: through glass it would not see whom it flees from.)
    run_command(a, "fill 11 -62 6 18 -61 10 water")
    tad = _tadpole(a, 16.5, -61.5, 8.5, 'Tags:["tad"],CustomName:"Tad"')
    step_game(a, 25)
    told = _brain(a, tad)
    assert told["activities"] == ["core", "idle"] and (told["health"], told["max_health"]) == (6.0, 6.0), told
    assert [line.partition(": ")[0] for line in told["memories"]] == [
        "breed_target", "cant_reach_walk_target_since", "hurt_by", "hurt_by_entity", "is_panicking", "look_target", "mobs", "nearest_players",
        "nearest_visible_player", "nearest_visible_targetable_player", "nearest_visible_targetable_players", "path",
        "temptation_cooldown_ticks", "tempting_player", "visible_mobs", "walk_target"], told["memories"]
    assert sorted(_goals_told(a, tad)) == [(0, "PanicGoal"), (2, "AvoidEntityGoal"), (4, "FishSwimGoal")], _goals_told(a, tad)
    # A slime ball in a creative player's hand, less than ten blocks off from anywhere in there (TEMPT_RANGE).
    run_command(a, f"tp @s 9.5 {y} 8.5")
    give(a, 36, I["kSlimeBall"])
    hold(a, 0)
    settle(a)
    assert _until(a, lambda: _does(a, tad, "FollowTemptation"), 60) is not None, (tad.pos, _brain(a, tad))
    assert _memories(a, tad)["tempting_player"] == "Alice", _memories(a, tad)
    # (To two and a half blocks of her, and the bank is one and a half from her: 0.1 of a block a tick at the most, and a fish's own
    # strolls are in the way of that, one in forty ticks: half are there in some sixty ticks, one in a thousand not in six hundred.)
    assert _until(a, lambda: tad.pos[0] < 12.8, 1000) is not None, (tad.pos, _brain(a, tad))
    # A survivor: every fish minds her.
    give(a, 36, 0)
    change_mode(a, "gamemode survival")
    assert _until(a, lambda: "AvoidEntityGoal" in _running(a, tad), 100) is not None, (tad.pos, _running(a, tad))
    change_mode(a, "gamemode creative")

    # Away and back: none is ever removed for being far from everybody.
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)
    _tadpole(a, x, y, z, 'NoAI:1b,Tags:["far"]')
    run_command(a, f"tp @s {x + 135} {y} {z}")
    step_game(a, 5)
    assert not _no_tag(a, "@e[tag=far,limit=1]", "UUID")
    run_command(a, f"tp @s {x} {y} {z}")
    settle(a)

    # It is of #axolotl_hunt_targets.
    _tadpole(a, 14.5, -61.5, 8.5, 'NoAI:1b,CustomName:"Prey"')
    lotl = _mob(a, "kAxolotl", f"summon axolotl 12.5 -61.5 8.5 {{{NO_SPEED}}}")
    assert _until(a, lambda: _memories(a, lotl)["attack_target"] == "Prey", 45) is not None, _brain(a, lotl)


@test()
def test_tadpole_flops_on_land(srv: Server):
    """AbstractFish.aiStep: out of the water it jumps where it lies, which is heard (Tadpole.getFlopSound); in the water it does not."""
    a = brain_start(srv)
    _tadpole_pool(a, 11, 5, 14, 8)
    _tadpole(a, 12.5, -59.5, 6.5)
    flops = lambda: len([s for s in a.sounds if s[0] == mc.SOUND["kEntityTadpoleFlop"]])        # noqa: E731
    del a.sounds[:]
    step_game(a, 30)
    settle(a)
    assert flops() == 0, a.sounds
    run_command(a, "kill @e[type=tadpole]")
    _tadpole(a, 11.5, -60, 12.5)
    del a.sounds[:]
    # (It lands in its second tick and jumps in its third, its twelfth, its twenty-first and its thirtieth: test_fish_flops_on_land.)
    step_game(a, 30)
    settle(a)
    assert flops() == 4, a.sounds
