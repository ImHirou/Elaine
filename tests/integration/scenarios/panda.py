# SPDX-License-Identifier: GPL-3.0-or-later
# The panda (src/server/mobs/mob_panda.cpp).

PANDA_DATA = mc._constants("entities.hpp", "panda")
PANDA_SNEEZES, PANDA_ROLLS, PANDA_SITS, PANDA_LIES = 2, 4, 8, 16     # Panda.FLAG_*
PANDA_GENES = ["normal", "lazy", "worried", "playful", "brown", "weak", "aggressive"]     # Panda.Gene, by id


def _panda(a: Client, e, what: str) -> int:
    return a.entities[e.id].data.get(PANDA_DATA[what], (None, 0))[1]


def _panda_until(a: Client, ticks: int, done) -> int:
    """Ticks go by, one at a time, until `done()` holds: how many. As many as `ticks`: a failure."""
    for tick in range(1, ticks + 1):
        step_game(a, 1)
        if done():
            return tick
    raise AssertionError(f"not in {ticks} ticks")


def _panda_genes(main: str, hidden: str | None = None) -> str:
    return f'MainGene:"{main}",HiddenGene:"{hidden or main}"'


def _panda_heard(a: Client, mark: int, name: str) -> int:
    return [s[0] for s in a.heard[mark:]].count(mc.SOUND[name])


@test()
def test_panda_is_what_its_genes_say(srv: Server):
    """Panda.readAdditionalSaveData and addAdditionalSaveData: both genes are shown by their ids and told by their names; a name that is
    none is the normal one. What a tag says changes neither its health nor its speed (setAttributes is finalizeSpawn's and a
    birth's), and one that a tag made picks nothing up; of those an egg makes the weak have ten points and the lazy are slow."""
    a = monster_start(srv)
    x, y, z = SPAWN
    BYTE = mc.SERIALIZER["kByte"]
    for i, gene in enumerate(PANDA_GENES):
        panda = _mob(a, "kPanda", f'summon panda {x + 3} {y} {z} {{NoAI:1b,Tags:["p"],{_panda_genes(gene, PANDA_GENES[i - 1])}}}')
        assert panda.data.get(PANDA_DATA["kMainGene"], (BYTE, 0)) == (BYTE, i), panda.data
        assert panda.data.get(PANDA_DATA["kHiddenGene"], (BYTE, 0)) == (BYTE, (i - 1) % 7), panda.data
        told = [_entity_tag(a, "@e[tag=p,limit=1]", key) for key in ("MainGene", "HiddenGene", "CanPickUpLoot", "Health")]
        assert told == [f'"{gene}"', f'"{PANDA_GENES[i - 1]}"', "0b", "20.0f"], told
        run_command(a, "kill @e[type=panda]")
        step_game(a, 22)
    _mob(a, "kPanda", f'summon panda {x + 3} {y} {z} {{NoAI:1b,Tags:["p"],{_panda_genes("loud", "WEAK")}}}')
    assert [_entity_tag(a, "@e[tag=p,limit=1]", key) for key in ("MainGene", "HiddenGene")] == ['"normal"'] * 2

    made = _brood(a, "panda", ",NoAI:1b", 20, 7100)
    most, speed = _attribute(a, made, "max_health base get"), _attribute(a, made, "movement_speed base get")
    for e, health, fast in zip(made, most, speed):
        main, hidden = PANDA_GENES[_panda(a, e, "kMainGene")], PANDA_GENES[_panda(a, e, "kHiddenGene")]
        assert health == (10.0 if (main, hidden) == ("weak", "weak") else 20.0), (main, hidden, health)
        assert abs(fast - (0.07 if main == "lazy" else 0.15)) < 1e-6, (main, hidden, fast)
        assert _entity_tag(a, _by_uuid(e), "CanPickUpLoot") == "1b"


@test()
def test_panda_sits_down_to_eat(srv: Server):
    """Panda.mobInteract: bamboo in a hand makes one fall in love, and the next it takes, sits down with and eats - its counter goes up
    by one a tick, and it is heard each fifth -, until, a hundred ticks on, the bamboo is gone and it gets up. One that picks up takes
    the whole stack of bamboo that lies there, not wheat, and sits down with it; whoever hits it has it stand."""
    a = monster_start(srv)
    x, y, z = SPAWN
    panda = _mob(a, "kPanda", f"summon panda {x + 3} {y} {z} {{{NO_SPEED},{_panda_genes('normal')}}}")
    step_game(a, 3)
    _use_on(a, panda, I["kBamboo"])
    assert not _panda(a, panda, "kIdFlags") & PANDA_SITS and _entity_tag(a, "@e[type=panda,limit=1]", "InLove") != "0"
    _use_on(a, panda, None)
    assert _panda(a, panda, "kIdFlags") == PANDA_SITS and _panda(a, panda, "kEatCounter") == 1, panda.data
    heard = len(a.heard)
    step_game(a, 60)
    assert _panda(a, panda, "kEatCounter") == 61 and _panda(a, panda, "kIdFlags") == PANDA_SITS, panda.data
    assert panda.equipment.get(MAINHAND) == (I["kBamboo"], 1, {}), panda.equipment     # (shown at the head of the first of them)
    assert _panda_heard(a, heard, "kEntityPandaEat") == 12, a.heard[heard:]        # (at 5, 10 ... 60)
    # "count > 80 && nextInt(20) == 1": over a hundred of them it has eaten it. Before that - two times in three - it only stops, and
    # begins again when "nextInt(80) == 1": 364 ticks on the average, and more than four thousand one time in 40000.
    _panda_until(a, 4000, lambda: panda.equipment.get(MAINHAND) is None)
    assert _panda(a, panda, "kIdFlags") == 0 and _panda(a, panda, "kEatCounter") == 0, panda.data
    run_command(a, "kill @e[type=panda]")
    step_game(a, 22)
    run_command(a, "kill @e[type=item]")
    step_game(a, 2)

    run_command(a, "clear @s")      # (who holds bamboo tempts it, and it does not sit down)
    picks = _mob(a, "kPanda", f"summon panda {x + 4} {y} {z} {{{NO_SPEED},CanPickUpLoot:1b,{_panda_genes('normal')}}}")
    wheat = _mob(a, "kItem", f'summon item {x + 4} {y} {z} {{Item:{{id:"minecraft:wheat"}}}}')
    step_game(a, 5)
    assert picks.equipment.get(MAINHAND) is None and wheat.id in a.entities
    bamboo = _mob(a, "kItem", f'summon item {x + 4} {y} {z} {{Item:{{id:"minecraft:bamboo",count:5}}}}')
    mark = len(a.entity_log)
    # (PandaSitGoal, on the next look at the goals: every second tick)
    _panda_until(a, 6, lambda: _panda(a, picks, "kIdFlags") & PANDA_SITS)
    assert picks.equipment.get(MAINHAND) == (I["kBamboo"], 5, {}), picks.equipment
    assert ("take_item_entity", bamboo.id, (picks.id, 5)) in a.entity_log[mark:] and bamboo.id not in a.entities
    run_command(a, "damage @e[type=panda,limit=1] 1")
    assert not _panda(a, picks, "kIdFlags") & PANDA_SITS, picks.data


@test()
def test_panda_is_bred_where_bamboo_grows(srv: Server):
    """Panda.PandaBreedGoal: with no bamboo within seven blocks two that are in love have no young: one of them is unhappy about it for
    thirty-two ticks and says so twice. With some about they have one, that has a gene of each - and what those do to its health and its
    speed (setAttributes). A golden dandelion keeps a young one as it is (super.mobInteract)."""
    a = monster_start(srv)
    x, y, z = SPAWN
    parents = [_mob(a, "kPanda", f"summon panda {x + 4} {y} {z + dz} {{{NO_SPEED},{_panda_genes('weak')}}}") for dz in (-1, 1)]
    step_game(a, 3)
    young = lambda: [e for e in of_type(a, "kPanda").values() if e.id not in [p.id for p in parents]]     # noqa: E731
    for panda in parents:
        _use_on(a, panda, I["kBamboo"])
    heard = len(a.heard)
    counts = []
    for _ in range(60):
        step_game(a, 1)
        counts.append(max(_panda(a, panda, "kUnhappyCounter") for panda in parents))
    assert max(counts) >= 30 and counts[-1] == 0 and young() == [], counts
    assert _panda_heard(a, heard, "kEntityPandaCantBreed") in (2, 4)        # (at 29 and at 14: of the one, or of both)
    step_game(a, 100)
    assert young() == []
    run_command(a, f"setblock {math.floor(x) + 7} {math.floor(y)} {math.floor(z)} bamboo")

    def cub_of(gene: str) -> tuple:
        """What two of a gene have, once they are together for sixty ticks: its genes, its most health and its speed."""
        _panda_until(a, 200, young)
        (cub,) = young()
        assert cub.data[mc.AGEABLE_DATA["kBaby"]] == (mc.SERIALIZER["kBoolean"], True)
        main, hidden = PANDA_GENES[_panda(a, cub, "kMainGene")], PANDA_GENES[_panda(a, cub, "kHiddenGene")]
        (most,), (speed,) = _attribute(a, [cub], "max_health base get"), _attribute(a, [cub], "movement_speed base get")
        assert most == (10.0 if (main, hidden) == ("weak", "weak") else 20.0), (main, hidden, most)
        assert abs(speed - (0.07 if main == "lazy" else 0.15)) < 1e-6, (main, hidden, speed)
        return cub, main == gene and hidden == gene

    # Of two weak ones and of two lazy ones: a gene of each - but one time in thirty-two each is drawn anew, so that of three young
    # ones of either kind none is as its parents are one time in 5000.
    cub, as_they = cub_of("weak")
    _use_on(a, cub, I["kGoldenDandelion"])
    assert cub.data[mc.AGEABLE_DATA["kAgeLocked"]] == (mc.SERIALIZER["kBoolean"], True), cub.data
    for gene, had in (("weak", as_they), ("lazy", False)):
        for _ in range(3):
            if had:
                break
            run_command(a, "kill @e[type=!player]")
            step_game(a, 22)
            parents = [_mob(a, "kPanda", f"summon panda {x + 4} {y} {z + dz} {{{NO_SPEED},{_panda_genes(gene)}}}") for dz in (-1, 1)]
            step_game(a, 3)
            for panda in parents:
                if _panda(a, panda, "kIdFlags") & PANDA_LIES:       # (a hand has it get up, and no more)
                    _use_on(a, panda, None)
                _use_on(a, panda, I["kBamboo"])
            had = cub_of(gene)[1]
        assert had, gene


@test()
def test_panda_bites_once(srv: Server):
    """Panda.PandaHurtByTargetGoal: whoever hurt one it bites once and lets be (didBite); an aggressive one goes on biting - until it is
    given bamboo (gotBamboo) - and is after whoever hurt another, as no other is (alertOther)."""
    a = monster_start(srv)
    x, y, z = SPAWN
    change_mode(a, "gamemode survival")

    def bites(gene: str, ticks: int) -> list:
        run_command(a, "effect give Alice minecraft:instant_health 1 20 true")
        step_game(a, 2)
        heard, had, lost = len(a.heard), a.health, []
        _mob(a, "kPanda", f"summon panda {x + 1.6} {y} {z} {{{NO_SPEED},{_panda_genes(gene)},{_hurt_by('Alice')}}}")
        for _ in range(ticks):
            step_game(a, 1)
            if a.health < had:
                lost.append(had - a.health)
            had = a.health
        assert _panda_heard(a, heard, "kEntityPandaBite") == len(lost), (_panda_heard(a, heard, "kEntityPandaBite"), lost, a.damage_events[-4:])
        run_command(a, "kill @e[type=panda]")
        step_game(a, 22)
        return lost

    # (Six points where the game is normal; the first within some ticks, the next twenty behind it: three of them she lives through.)
    assert bites("normal", 80) == [6.0]
    more = bites("aggressive", 45)
    assert len(more) in (2, 3) and set(more) == {6.0}, more

    run_command(a, "give Alice minecraft:bamboo 4")
    hold(a, 0)
    run_command(a, "effect give Alice minecraft:instant_health 1 20 true")
    step_game(a, 2)
    heard = len(a.heard)
    panda = _mob(a, "kPanda", f"summon panda {x + 1.6} {y} {z} {{{NO_SPEED},{_panda_genes('aggressive')},{_hurt_by('Alice')}}}")
    _panda_until(a, 30, lambda: _panda_heard(a, heard, "kEntityPandaBite"))
    _use_on(a, panda, None)
    step_game(a, 60)
    assert _panda_heard(a, heard, "kEntityPandaBite") == 1 and "PandaAttackGoal" not in _running(a, panda)
    run_command(a, "kill @e[type=panda]")
    run_command(a, "clear Alice")
    step_game(a, 22)

    run_command(a, "effect give Alice minecraft:instant_health 1 20 true")
    called = {gene: _mob(a, "kPanda", f"summon panda {x + 6} {y} {z + dz} {{{NO_SPEED},{_panda_genes(gene)}}}")
              for gene, dz in (("aggressive", -3), ("playful", 3))}
    step_game(a, 3)
    _mob(a, "kPanda", f"summon panda {x + 5} {y} {z} {{{NO_SPEED},{_panda_genes('normal')},{_hurt_by('Alice')}}}")
    after = set()
    for _ in range(60):     # (MeleeAttackGoal.canUse looks once in twenty ticks)
        step_game(a, 1)
        after |= {gene for gene, e in called.items() if "PandaAttackGoal" in _running(a, e)}
    assert after == {"aggressive"}, after


@test()
def test_panda_rolls_lies_and_sneezes(srv: Server):
    """What a gene has one do (PandaRollGoal, PandaLieOnBackGoal, PandaSneezeGoal): a playful one rolls - thirty-two ticks, some blocks
    ahead, whatever its speed -, a lazy one lies on its back until a hand has it get up, and a weak young one sneezes: a counter of
    twenty ticks, heard as it begins and as it sneezes, at which a grown one near by jumps. A normal one does none of it."""
    a = monster_start(srv)
    x, y, z = SPAWN
    normal = _mob(a, "kPanda", f"summon panda {x - 5} {y} {z} {{{NO_SPEED},{_panda_genes('normal')}}}")
    seen = set()

    def quiet() -> None:
        seen.add(_panda(a, normal, "kIdFlags"))

    # "nextInt(reducedTickDelay(60)) == 1" on every second tick: 900 of them are missed one time in four million.
    playful = _mob(a, "kPanda", f"summon panda {x + 4} {y} {z - 4} {{{NO_SPEED},{_panda_genes('playful')},Rotation:[0f,0f]}}")
    _panda_until(a, 900, lambda: (quiet(), _panda(a, playful, "kIdFlags") & PANDA_ROLLS)[1])
    was = playful.pos
    ticks = _panda_until(a, 40, lambda: not _panda(a, playful, "kIdFlags") & PANDA_ROLLS)
    assert 30 <= ticks <= 34 and _flat_distance(playful, was[0], was[2]) > 1.0, (ticks, was, playful.pos)
    run_command(a, "kill @e[type=panda,nbt={MainGene:\"playful\"}]")

    # "nextInt(reducedTickDelay(400)) == 1": of eight, a draw each on every second tick, for six hundred: one time in 100000 none.
    # (Each within reach of her hand: five blocks from her eyes and three more.)
    lazy = [_mob(a, "kPanda", f"summon panda {x + 3 + 2 * (i % 2)} {y} {z - 3 + 2 * (i // 2)} {{{NO_SPEED},{_panda_genes('lazy')}}}") for i in range(8)]
    lies = lambda: [e for e in lazy if _panda(a, e, "kIdFlags") & PANDA_LIES]     # noqa: E731
    _panda_until(a, 600, lambda: (quiet(), lies())[1])
    down = lies()[0]
    _use_on(a, down, None)
    assert not _panda(a, down, "kIdFlags") & PANDA_LIES
    run_command(a, "kill @e[type=panda,nbt={MainGene:\"lazy\"}]")

    # "isWeak() && nextInt(reducedTickDelay(500)) == 1", of twelve cubs: eight hundred ticks without are one time in 10^8.
    grown = _mob(a, "kPanda", f"summon panda {x + 4} {y} {z + 7} {{{NO_SPEED},{_panda_genes('brown')}}}")
    heard = len(a.heard)
    cubs = [_mob(a, "kPanda", f"summon panda {x + 3 + i % 4} {y} {z + 3 + i // 4} {{{NO_SPEED},Age:-24000,{_panda_genes('weak')}}}") for i in range(12)]
    sneezes = lambda: [e for e in cubs if _panda(a, e, "kIdFlags") & PANDA_SNEEZES]     # noqa: E731
    _panda_until(a, 800, lambda: (quiet(), sneezes())[1])
    cub = sneezes()[0]
    told = [_panda_heard(a, heard, name) for name in ("kEntityPandaPreSneeze", "kEntityPandaSneeze")]
    assert told[0] >= 1 and told[1] == 0 and _panda(a, cub, "kSneezeCounter") == 1, (told, cub.data)
    ticks = _panda_until(a, 25, lambda: not _panda(a, cub, "kIdFlags") & PANDA_SNEEZES)
    assert ticks == 20 and _panda_heard(a, heard, "kEntityPandaSneeze") >= 1 and _panda(a, cub, "kSneezeCounter") == 0, ticks
    _panda_until(a, 4, lambda: grown.pos[1] > y + 0.2)
    assert seen <= {0}, seen


@test()
def test_panda_that_is_worried(srv: Server):
    """A worried panda runs from a survivor (PandaAvoidGoal), as no other does, and sits out a thunderstorm: down as it begins, and it
    takes nothing from a hand; another lets it thunder."""
    a = monster_start(srv)
    x, y, z = SPAWN
    worried = _mob(a, "kPanda", f"summon panda {x + 4} {y} {z} {{{NO_SPEED},{_panda_genes('worried')}}}")
    normal = _mob(a, "kPanda", f"summon panda {x - 4} {y} {z} {{{NO_SPEED},{_panda_genes('normal')}}}")
    change_mode(a, "gamemode survival")
    ran = set()
    for _ in range(60):
        step_game(a, 1)
        ran |= {e.id for e in (worried, normal) if "PandaAvoidGoal" in _running(a, e)}
    assert ran == {worried.id}, ran
    change_mode(a, "gamemode creative")
    step_game(a, 4)
    run_command(a, "weather thunder 1000000")
    # (The storm and its rain come up by a hundredth a tick each, and it thunders where the one times the other is over nine tenths.)
    _panda_until(a, 130, lambda: _panda(a, worried, "kIdFlags") & PANDA_SITS)
    assert not _panda(a, normal, "kIdFlags") & PANDA_SITS
    _use_on(a, worried, I["kBamboo"])
    step_game(a, 1)         # (what it was given would be shown now)
    assert worried.equipment.get(MAINHAND) is None and _entity_tag(a, _by_uuid(worried), "InLove") == "0"
    run_command(a, "weather clear 1000000")
    _panda_until(a, 130, lambda: not _panda(a, worried, "kIdFlags") & PANDA_SITS)
