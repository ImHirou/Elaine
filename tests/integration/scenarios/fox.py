# SPDX-License-Identifier: GPL-3.0-or-later
# The fox (src/server/mobs/mob_fox.cpp).

FOX_DATA = mc._constants("entities.hpp", "fox")
FOX_SITS, FOX_CROUCHES, FOX_INTERESTED, FOX_POUNCES, FOX_SLEEPS, FOX_FACEPLANTED, FOX_DEFENDS = 1, 4, 8, 16, 32, 64, 128     # Fox.FLAG_*


def _fox_flags(a: Client, e) -> int:
    return a.entities[e.id].data.get(FOX_DATA["kFlags"], (None, 0))[1]


def _fox_mouth(a: Client, e) -> tuple | None:
    return a.entities[e.id].equipment.get(MAINHAND)


def _fox_until(a: Client, ticks: int, done) -> int:
    """Ticks go by, one at a time, until `done()` holds: how many. As many as `ticks`: a failure."""
    for tick in range(1, ticks + 1):
        step_game(a, 1)
        if done():
            return tick
    raise AssertionError(f"not in {ticks} ticks")


def _fox_lying(a: Client) -> list:
    """What lies about: (item, count)."""
    return sorted(e.data[D_ITEM][1][:2] for e in of_type(a, "kItem").values())


@test()
def test_fox_is_what_its_tag_says(srv: Server):
    """Fox.readAdditionalSaveData and addAdditionalSaveData: its colour, that it sleeps, sits and creeps are shown and told as the
    tag has them; of a list of those it trusts it has what of it is a UUID, the first and the last. A tag that says nothing makes a
    red one that trusts nobody - and picks nothing up, as one that an egg makes does."""
    a = monster_start(srv)
    x, y, z = SPAWN
    fox = _mob(a, "kFox", f'summon fox {x + 3} {y} {z} {{NoAI:1b,Type:"snow",Sleeping:1b,Sitting:1b,Crouching:1b,CanPickUpLoot:1b,'
                          'Trusted:[[I;1,2,3,4],"nobody",[I;5,6,7,8],[I;9,10,11,12]],Tags:["f"]}')
    INT, WHOM = mc.SERIALIZER["kInt"], mc.SERIALIZER["kOptionalLivingEntityReference"]
    step_game(a, 3)
    assert fox.data[FOX_DATA["kType"]] == (INT, 1), fox.data
    assert _fox_flags(a, fox) == FOX_SITS | FOX_CROUCHES | FOX_SLEEPS, fox.data
    assert fox.data[FOX_DATA["kTrustedId0"]] == (WHOM, "00000001000000020000000300000004"), fox.data
    assert fox.data[FOX_DATA["kTrustedId1"]] == (WHOM, "000000090000000a0000000b0000000c"), fox.data

    def told(tag: str) -> dict:
        return {key: _entity_tag(a, f"@e[tag={tag},limit=1]", key)
                for key in ("Trusted", "Sleeping", "Type", "Sitting", "Crouching", "CanPickUpLoot")}
    assert told("f") == {"Trusted": "[[I; 1, 2, 3, 4], [I; 9, 10, 11, 12]]", "Sleeping": "1b", "Type": '"snow"', "Sitting": "1b",
                         "Crouching": "1b", "CanPickUpLoot": "1b"}, told("f")
    _mob(a, "kFox", f'summon fox {x + 3} {y} {z + 3} {{NoAI:1b,Tags:["plain"]}}')
    assert told("plain") == {"Trusted": "[]", "Sleeping": "0b", "Type": '"red"', "Sitting": "0b", "Crouching": "0b", "CanPickUpLoot": "0b"}
    for made in _brood(a, "fox", ",NoAI:1b", 4, 7000):
        assert _entity_tag(a, _by_uuid(made), "CanPickUpLoot") == "1b" and _entity_tag(a, _by_uuid(made), "Type") == '"red"'


@test()
def test_fox_eats_what_is_in_its_mouth(srv: Server):
    """Fox.aiStep: what can be eaten it has in its mouth for six hundred ticks, chews on in the last forty of them (entity event 45),
    and eats in the next - what is left of a bottle of honey is the bottle. A stick it keeps. A totem in its mouth works, and what is
    in the mouth of one that dies falls, young as it is and whoever killed it (dropAllDeathLoot)."""
    a = monster_start(srv)
    x, y, z = SPAWN
    holds = lambda item: f'{NO_SPEED},equipment:{{mainhand:{{id:"minecraft:{item}"}}}}'     # noqa: E731
    keeps = _mob(a, "kFox", f"summon fox {x + 3} {y} {z + 3} {{{holds('stick')}}}")
    eat = [_mob(a, "kFox", f"summon fox {x + 3 + 1.5 * (i % 4)} {y} {z - 3 - 1.5 * (i // 4)} {{{holds('honey_bottle')}}}") for i in range(8)]
    mark = len(a.entity_log)
    crumbs = lambda e: sum(1 for name, eid, what in a.entity_log[mark:] if (name, eid, what) == ("entity_event", e.id, 45))     # noqa: E731
    mouths = lambda: [_fox_mouth(a, e) for e in eat]     # noqa: E731
    step_game(a, 560)       # ("ticksSinceEaten > 560", which counts from its first tick on)
    assert sum(map(crumbs, eat)) == 0 and mouths() == [(I["kHoneyBottle"], 1, {})] * 8, mouths()
    step_game(a, 40)        # (one tick in ten each: that none of eight chews in forty is one time in 10^14)
    assert sum(map(crumbs, eat)) > 0 and mouths() == [(I["kHoneyBottle"], 1, {})] * 8, mouths()
    # ("ticksSinceEaten > 600": in the next - and what it has on is shown at the head of a tick, so in the one behind that.)
    step_game(a, 1)
    assert mouths() == [(I["kHoneyBottle"], 1, {})] * 8, mouths()
    step_game(a, 1)
    assert mouths() == [(I["kGlassBottle"], 1, {})] * 8, mouths()
    assert crumbs(keeps) == 0 and _fox_mouth(a, keeps) == (I["kStick"], 1, {}), _fox_mouth(a, keeps)

    totem = _mob(a, "kFox", f'summon fox {x - 3} {y} {z} {{{NO_SPEED},Tags:["t"],equipment:{{mainhand:{{id:"minecraft:totem_of_undying"}}}}}}')
    step_game(a, 2)
    run_command(a, "damage @e[tag=t,limit=1] 100")
    assert _entity_tag(a, "@e[tag=t,limit=1]", "Health") == "1.0f"
    step_game(a, 1)
    assert ("entity_event", totem.id, 35) in a.entity_log and _fox_mouth(a, totem) is None
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)
    run_command(a, "kill @e[type=item]")
    step_game(a, 2)
    _mob(a, "kFox", f'summon fox {x + 3} {y} {z} {{{NO_SPEED},Age:-24000,equipment:{{mainhand:{{id:"minecraft:emerald"}}}}}}')
    step_game(a, 2)
    assert _fox_lying(a) == []
    run_command(a, "kill @e[type=fox]")
    step_game(a, 2)
    assert _fox_lying(a) == [(I["kEmerald"], 1)], _fox_lying(a)


@test()
def test_fox_takes_one_and_spits_out_what_it_had(srv: Server):
    """Fox.canHoldItem and pickUpItem: a stick in its mouth it gives for bread - one of the three that lie there, the other two lie
    beside it; the stick is spat out a block ahead of it, by it, and nobody has it for two seconds. Bread it keeps for an apple, and one
    that picks nothing up leaves all of it. With nothing in its mouth it goes for what it sees (FoxSearchForItemsGoal)."""
    a = monster_start(srv)
    x, y, z = SPAWN
    fox = _mob(a, "kFox", f'summon fox {x + 4} {y} {z} {{{NO_SPEED},CanPickUpLoot:1b,Rotation:[0f,0f],equipment:{{mainhand:{{id:"minecraft:stick"}}}}}}')
    step_game(a, 3)
    mark, heard = len(a.entity_log), len(a.heard)
    bread = _mob(a, "kItem", f'summon item {x + 4} {y} {z} {{Item:{{id:"minecraft:bread",count:3}}}}')
    step_game(a, 2)
    assert _fox_mouth(a, fox) == (I["kBread"], 1, {}), _fox_mouth(a, fox)
    assert _fox_lying(a) == sorted([(I["kBread"], 2), (I["kStick"], 1)]) and bread.id not in a.entities, _fox_lying(a)
    assert ("take_item_entity", bread.id, (fox.id, 0)) in a.entity_log[mark:], a.entity_log[mark:]
    assert [s[0] for s in a.heard[heard:]].count(mc.SOUND["kEntityFoxSpit"]) == 1
    stick = '@e[type=item,nbt={Item:{id:"minecraft:stick"}},limit=1]'
    assert _entity_tag(a, stick, "Thrower") == _uuid_shown(fox.uuid)
    assert 36 <= int(_entity_tag(a, stick, "PickupDelay").rstrip("s")) <= 40
    # What it has can be eaten: an apple is let lie, and so is the bread.
    _mob(a, "kItem", f'summon item {x + 4} {y} {z} {{Item:{{id:"minecraft:apple"}}}}')
    step_game(a, 5)
    assert _fox_mouth(a, fox) == (I["kBread"], 1, {}) and (I["kApple"], 1) in _fox_lying(a) and (I["kBread"], 2) in _fox_lying(a)
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)
    run_command(a, "kill @e[type=item]")
    step_game(a, 2)
    # Six blocks off, and both see it: one goes there, the other does not pick anything up. (The goal looks on every second tick, and
    # passes one look in five: four hundred ticks. It walks at a fifth more than its speed. And it sees eight blocks far: a wall about
    # them, or one that strolls first may be too far off to find it again.)
    bx, by, bz = math.floor(x) + 4, math.floor(y), math.floor(z)
    run_command(a, f"fill {bx - 3} {by} {bz - 2} {bx + 3} {by + 1} {bz + 8} barrier")
    run_command(a, f"fill {bx - 2} {by} {bz - 1} {bx + 2} {by + 1} {bz + 7} air")
    _mob(a, "kItem", f'summon item {x + 4} {y} {z} {{Item:{{id:"minecraft:stick"}},Age:-32768}}')
    picks = _mob(a, "kFox", f"summon fox {x + 4} {y} {z + 6} {{CanPickUpLoot:1b}}")
    leaves = _mob(a, "kFox", f"summon fox {x + 4} {y} {z + 1} {{{NO_SPEED}}}")
    _fox_until(a, 400, lambda: _fox_mouth(a, picks) == (I["kStick"], 1, {}))
    assert _fox_lying(a) == [] and _fox_mouth(a, leaves) is None


@test()
def test_fox_sleeps_by_day_under_a_roof(srv: Server):
    """Fox.SleepGoal: by day, under a roof and with nobody about, it lies down once seventy looks of its goals at the most are over -
    every other tick is one -, and is heard asleep; one in the open does not. A hen within twelve blocks wakes it, and the night."""
    a = monster_start(srv, night=False)
    x, y, z = SPAWN
    fx, fy, fz = math.floor(x), math.floor(y), math.floor(z)
    run_command(a, f"fill {fx + 2} {fy + 2} {fz - 2} {fx + 6} {fy + 2} {fz + 2} stone")
    inside = _mob(a, "kFox", f"summon fox {x + 4} {y} {z} {{{NO_SPEED}}}")
    outside = _mob(a, "kFox", f"summon fox {x + 4} {y} {z + 6} {{{NO_SPEED}}}")
    asleep = lambda e: bool(_fox_flags(a, e) & FOX_SLEEPS)     # noqa: E731
    _fox_until(a, 150, lambda: asleep(inside))
    assert _fox_flags(a, inside) == FOX_SLEEPS, _fox_flags(a, inside)
    # (Mob.baseTick: a sound of its own comes once in a hundred and twenty ticks and some)
    heard = len(a.heard)
    step_game(a, 400)
    assert asleep(inside) and not asleep(outside)
    assert mc.SOUND["kEntityFoxSleep"] in [s[0] for s in a.heard[heard:]]
    _mob(a, "kChicken", f"summon chicken {x + 4} {y} {z - 8} {{NoAI:1b}}")
    step_game(a, 3)
    assert not asleep(inside)
    step_game(a, 150)
    assert not asleep(inside)
    run_command(a, "kill @e[type=chicken]")
    _fox_until(a, 170, lambda: asleep(inside))
    run_command(a, f"setblock {fx + 4} {fy} {fz} water")       # Fox.tick: "if (inWater || ..) wakeUp()"
    step_game(a, 3)
    assert not asleep(inside)
    run_command(a, f"fill {fx + 1} {fy} {fz - 3} {fx + 7} {fy} {fz + 3} air")
    _fox_until(a, 170, lambda: asleep(inside))
    run_command(a, "time set 18000")
    step_game(a, 4)
    assert not asleep(inside)


@test()
def test_fox_creeps_up_and_pounces(srv: Server):
    """Fox.StalkPreyGoal and FoxPounceGoal: it goes for a hen, and six blocks from her crouches, its head on one side; twenty-five ticks
    of that - a fifth lower with each, up to five - and it jumps, and what it lands on it bites. A cow it lets be. With a mace in its
    mouth it comes down on her as whoever holds one does (MaceItem.canSmashAttack: it has fallen more than a block and a half)."""
    a = monster_start(srv)
    x, y, z = SPAWN
    cow = _mob(a, "kCow", f"summon cow {x + 8} {y} {z - 3} {{NoAI:1b}}")
    assert _fox_hunts(a, "")[0] == "minecraft:mob_attack"
    assert cow.id in a.entities
    # StalkPreyGoal is over when it crouches, and nothing keeps it where it is until it jumps: it may stroll, or leap (LeapAtTargetGoal), one
    # time in twenty or so. From nearer than two blocks and a half it then bites as it goes up, and from too far off it lands short of her and
    # bites as ever: it has not fallen, and that is no smash. So: until it comes down on her. What a blow is goes by the fall, each time.
    for _ in range(8):
        blow, fell = _fox_hunts(a, 'equipment:{mainhand:{id:"minecraft:mace"}}')
        assert blow == ("minecraft:mace_smash" if fell > 1.5 else "minecraft:mob_attack"), (blow, fell)
        if fell > 1.5:
            break
    assert fell > 1.5
    # (On the ground or in the air: by what was last known of her, who is not moved.)
    assert [e for e in a.level_events if e[0] == 2013]
    assert {mc.SOUND["kItemMaceSmashGround"], mc.SOUND["kItemMaceSmashAir"]} & {s[0] for s in a.heard}


def _fox_hunts(a: Client, tag: str) -> tuple:
    """A fox and a hen, eleven blocks from it: how it comes to her. What its first blow is, and how far it had fallen then."""
    x, y, z = SPAWN
    fox = _mob(a, "kFox", f"summon fox {x + 4} {y} {z - 6} {{{tag}}}")
    hen = _mob(a, "kChicken", f"summon chicken {x + 4} {y} {z + 5} {{NoAI:1b}}")
    blows = len(a.damage_events)        # (an id is given again: she may have that of the hen before her)
    first = fell = None
    seen = []       # (tick, flags) as they change
    for tick in range(1, 1201):
        step_game(a, 1)
        flags = _fox_flags(a, fox) & (FOX_CROUCHES | FOX_INTERESTED | FOX_POUNCES)
        if not seen or seen[-1][1] != flags:
            seen.append((tick, flags))
        if first is None and (first := next((e for e in a.damage_events[blows:] if e[0] == hen.id), None)):
            # (It bites before it moves, and what it smashed holds it up: Vec3.with(Y, 0.01). So this is the fall it had.)
            fell = float(_entity_tag(a, "@e[type=fox,limit=1]", "fall_distance").rstrip("d"))
        if hen.id not in a.entities:
            break
    assert hen.id not in a.entities and first and first[2] == fox.id, (first, seen)
    creeps = FOX_CROUCHES | FOX_INTERESTED
    pounced = [i for i, (_, flags) in enumerate(seen) if flags & FOX_POUNCES]
    assert pounced and pounced[0] > 0 and seen[pounced[0] - 1][1] == creeps, seen
    assert seen[pounced[0]][0] - seen[pounced[0] - 1][0] >= 25, seen
    run_command(a, "kill @e[type=fox]")
    step_game(a, 22)
    return next(name for name, i in mc.DAMAGE_TYPE.items() if i == first[1]), fell


@test()
def test_fox_lands_in_the_snow(srv: Server):
    """Fox.FoxPounceGoal.tick and FaceplantGoal: the hen is gone from where it jumps to, and it comes down head first in a layer of
    snow: there it sticks for forty ticks, after nobody, and the snow flies about it (level event 2001); then it is up again."""
    a = monster_start(srv)
    x, y, z = SPAWN
    fx, fy, fz = math.floor(x), math.floor(y), math.floor(z)
    snow = run_command(a, f"setblock {fx + 4} {fy} {fz} snow")["blocks"][(fx + 4, fy, fz)]
    run_command(a, f"fill {fx - 2} {fy} {fz - 7} {fx + 10} {fy} {fz + 12} snow")
    fox = _mob(a, "kFox", f"summon fox {x + 4} {y} {z - 6} {{}}")
    _mob(a, "kChicken", f"summon chicken {x + 4} {y} {z + 3} {{NoAI:1b}}")
    # The goal is asked every other tick, and between two of them it looks at the hen again, up to thirty degrees a tick (LookControl): if it
    # comes down in the tick behind one that asked, it is hardly pitched when it is asked, and only stands there. So: until it sticks - a jump
    # in two or so; twenty of them.
    for _ in range(20):
        _fox_until(a, 1200, lambda: _fox_flags(a, fox) & FOX_POUNCES)
        # (It goes eight blocks at the most: 0.8 a tick, and 0.91 of that in the next. She is ten further on than she was.)
        run_command(a, f"tp @e[type=chicken] {x + 4} {y} {z + 13}")
        events = len(a.level_events)
        _fox_until(a, 60, lambda: _fox_flags(a, fox) & FOX_FACEPLANTED or not _fox_flags(a, fox) & FOX_POUNCES)
        if _fox_flags(a, fox) & FOX_FACEPLANTED:
            break
        run_command(a, f"tp @e[type=fox] {x + 4} {y} {z - 6}")
        run_command(a, f"tp @e[type=chicken] {x + 4} {y} {z + 3}")
    assert _fox_flags(a, fox) & FOX_FACEPLANTED
    _fox_until(a, 45, lambda: not _fox_flags(a, fox) & FOX_FACEPLANTED)
    # (One tick in five: that forty of them have none is one time in 7000.)
    assert [e for e in a.level_events[events:] if e[0] == 2001 and e[2] == snow], a.level_events[events:]


@test()
def test_fox_asleep_is_not_smothered(srv: Server):
    """LivingEntity.isInWall asks whether one sleeps: of two foxes in a wall the one that sleeps loses nothing."""
    a = monster_start(srv)
    x, y, z = SPAWN
    fx, fy, fz = math.floor(x), math.floor(y), math.floor(z)
    foxes = {tag: _mob(a, "kFox", f'summon fox {x + dx} {y} {z} {{NoAI:1b,{more}Tags:["{tag}"]}}')
             for tag, dx, more in (("asleep", 3, "Sleeping:1b,"), ("awake", 6, ""))}
    run_command(a, f"fill {fx + 2} {fy} {fz - 1} {fx + 7} {fy + 1} {fz + 1} stone")
    step_game(a, 30)
    health = {tag: float(_entity_tag(a, f"@e[tag={tag},limit=1]", "Health").rstrip("f")) for tag in foxes}
    assert health["asleep"] == 10.0 and health["awake"] < 10.0, health


@test()
def test_fox_runs_from_whom_it_does_not_trust(srv: Server):
    """AvoidEntityGoal, with Fox's own words: a survivor within sixteen blocks it runs from - not one that sneaks, nor one it trusts,
    nor one who has everything."""
    a = monster_start(srv)
    x, y, z = SPAWN

    def runs(tag: str, ticks: int = 60) -> bool:
        """(It looks for a way on every second tick, and finds one within ten places it draws: thirty times that.)"""
        fox = _mob(a, "kFox", f"summon fox {x + 5} {y} {z} {{{NO_SPEED}{tag}}}")
        ran = False
        for _ in range(ticks):
            step_game(a, 1)
            if "AvoidEntityGoal" in _running(a, fox):
                ran = True
                break
        run_command(a, "kill @e[type=!player]")
        step_game(a, 22)
        return ran

    assert not runs("")
    change_mode(a, "gamemode survival")
    assert runs("")
    alice = _uuid_shown(mc.offline_uuid("Alice")).replace("I; ", "I;")
    assert not runs(f",Trusted:[{alice}]") and not runs(f",Trusted:[[I;1,2,3,4],{alice}]")
    assert runs(",Trusted:[[I;1,2,3,4]]")
    a.send("player_input", bytes([INPUT_SHIFT]))
    settle(a)
    assert not runs("")
    a.send("player_input", bytes([0]))
    settle(a)
    assert runs("")


@test()
def test_fox_defends_whom_it_trusts(srv: Server):
    """Fox.DefendTrustedTargetGoal: a zombie that has hit whom it trusts it is after - it is heard, shown as one that defends, and
    bites; one that trusts nobody is after no zombie. With the zombie gone it defends nobody."""
    a = monster_start(srv)
    x, y, z = SPAWN
    change_mode(a, "gamemode survival")
    run_command(a, "effect give Alice minecraft:regeneration 1000 4 true")
    alice = _uuid_shown(mc.offline_uuid("Alice")).replace("I; ", "I;")
    friend = _mob(a, "kFox", f"summon fox {x + 2.2} {y} {z} {{{NO_SPEED},Trusted:[{alice}]}}")
    other = _mob(a, "kFox", f"summon fox {x + 1} {y} {z + 1.4} {{{NO_SPEED}}}")
    zombie = _mob(a, "kZombie", f'summon zombie {x + 1} {y} {z} {{{NO_SPEED},Tags:["z"]}}')
    heard = len(a.heard)
    # (The zombie is after her within some looks and hits her; the fox passes one look in five of every second tick.)
    _fox_until(a, 300, lambda: _fox_flags(a, friend) & FOX_DEFENDS)
    assert not _fox_flags(a, other) & FOX_DEFENDS
    assert mc.SOUND["kEntityFoxAggro"] in [s[0] for s in a.heard[heard:]]
    _fox_until(a, 60, lambda: mc.SOUND["kEntityFoxBite"] in [s[0] for s in a.heard[heard:]])
    assert (zombie.id, friend.id) in [(eid, cause) for eid, _, cause, _, _ in a.damage_events], a.damage_events
    run_command(a, "kill @e[tag=z]")
    step_game(a, 4)
    assert not _fox_flags(a, friend) & FOX_DEFENDS and "FoxMeleeAttackGoal" not in _running(a, friend)


@test()
def test_fox_young_trusts_who_bred_it(srv: Server):
    """Fox.FoxBreedGoal and onOffspringSpawnedFromEgg: the young one of two that Alice fed is of their colour and trusts her - as the
    one does that her egg makes of a fox -, and its parents trust nobody."""
    a = monster_start(srv)
    x, y, z = SPAWN
    alice = "[" + _uuid_shown(mc.offline_uuid("Alice")) + "]"
    parents = [_mob(a, "kFox", f'summon fox {x + 3} {y} {z + dz} {{{NO_SPEED},Type:"snow"}}') for dz in (0, 1.5)]
    step_game(a, 3)
    for fox in parents:
        _use_on(a, fox, I["kSweetBerries"])
    kits = lambda: [e for e in of_type(a, "kFox").values() if e.id not in [p.id for p in parents]]     # noqa: E731
    # (BreedGoal: two in love within eight blocks, together for sixty ticks)
    _fox_until(a, 200, kits)
    (kit,) = kits()
    assert _entity_tag(a, _by_uuid(kit), "Trusted") == alice and _entity_tag(a, _by_uuid(kit), "Type") == '"snow"'
    assert kit.data[mc.AGEABLE_DATA["kBaby"]] == (mc.SERIALIZER["kBoolean"], True)
    assert [_entity_tag(a, _by_uuid(fox), "Trusted") for fox in parents] == ["[]"] * 2
    before = {e.id for e in of_type(a, "kFox").values()}
    give(a, 36, I["kFoxSpawnEgg"])
    hold(a, 0)
    a.send("interact", mc.interact(parents[0].id))
    settle(a)
    (young,) = [e for e in of_type(a, "kFox").values() if e.id not in before]
    assert _entity_tag(a, _by_uuid(young), "Trusted") == alice and _entity_tag(a, _by_uuid(young), "Type") == '"snow"'
    assert young.data[mc.AGEABLE_DATA["kBaby"]] == (mc.SERIALIZER["kBoolean"], True)


@test()
def test_fox_picks_berries(srv: Server):
    """Fox.FoxEatBerriesGoal: it goes to a bush that is ripe, stands there for forty ticks, and picks it - one berry is in its mouth,
    one or two lie there, the bush is at its second age - and so with vines that glow, whose berries fall (CaveVines.use), but not while
    the rule mob_griefing is off."""
    a = monster_start(srv)
    x, y, z = SPAWN
    fy = math.floor(y)

    def pen(cx: int, cz: int, lines: tuple) -> tuple:
        """Walls of glass about seven blocks by seven, what `lines` set in the middle, and a fox."""
        for at in (f"{cx - 3} {fy} {cz - 3} {cx - 3} {fy + 2} {cz + 3}", f"{cx + 3} {fy} {cz - 3} {cx + 3} {fy + 2} {cz + 3}",
                   f"{cx - 3} {fy} {cz - 3} {cx + 3} {fy + 2} {cz - 3}", f"{cx - 3} {fy} {cz + 3} {cx + 3} {fy + 2} {cz + 3}"):
            run_command(a, f"fill {at} glass")
        for line in lines:
            state = run_command(a, f"setblock {cx} {line}".replace("Z", str(cz)))["blocks"][(cx, int(line.split()[0]), cz)]
        # (With a tag: without one, one in five has something in its mouth.)
        return (cx, fy, cz), state, _mob(a, "kFox", f"summon fox {cx + 2.5} {y} {cz + 2.5} {{}}")

    run_command(a, "gamerule minecraft:mob_griefing false")
    fx, fz = math.floor(x) + 6, math.floor(z)
    bush, _, picks = pen(fx, fz - 4, (f"{fy} Z sweet_berry_bush[age=3]",))
    vine, ripe, pulls = pen(fx, fz + 4, (f"{fy + 1} Z stone", f"{fy} Z cave_vines[berries=true]"))
    # MoveToBlockGoal looks at once, and then once in a hundred to two hundred looks, every second tick one; it walks some blocks. A
    # hundred ticks of the goal by what it goes to: it has been there for more than forty.
    there, changed = {picks.id: 0, pulls.id: 0}, {}
    for _ in range(900):
        changed.update(step_game(a, 1))
        for fox, (bx, _, bz) in ((picks, bush), (pulls, vine)):
            by_it = "FoxEatBerriesGoal" in _running(a, fox) and _flat_distance(fox, bx + 0.5, bz + 0.5) < 2.0
            there[fox.id] = there[fox.id] + 1 if by_it else 0
        if min(there.values()) >= 100:
            break
    assert min(there.values()) >= 100 and bush not in changed and vine not in changed and _fox_mouth(a, picks) is None, (there, changed)
    run_command(a, "gamerule minecraft:mob_griefing true")
    # In one tick, once - and in the next again, it may be: whether there is a bush to pick is asked in every other tick.
    changed = step_game(a, 1)
    assert changed.get(bush) == mc.BLOCK["kSweetBerryBush"] + 1 and changed.get(vine) == ripe + 1, (changed, ripe)
    lying = dict(_fox_lying(a))
    assert lying.pop(I["kGlowBerries"]) == 1, lying
    ((item, count),) = lying.items()
    assert item == I["kSweetBerries"] and count in (1, 2), (item, count)      # ("1 + nextInt(2)", one more of a ripe one, one in its mouth)
    heard = [s[0] for s in a.heard]
    assert mc.SOUND["kBlockSweetBerryBushPickBerries"] in heard and mc.SOUND["kBlockCaveVinesPickBerries"] in heard
    step_game(a, 1)         # (what it has in its mouth is shown at the head of the next)
    assert _fox_mouth(a, picks) == (I["kSweetBerries"], 1, {}) and _fox_mouth(a, pulls) is None, _fox_mouth(a, picks)
