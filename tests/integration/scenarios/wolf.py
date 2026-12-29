# SPDX-License-Identifier: GPL-3.0-or-later
# The wolf (src/server/mobs/mob_wolf.cpp), and what is tame's of it (docs/conventions/taming.md).

WOLF_DATA, TAMABLE_DATA = mc._constants("entities.hpp", "wolf"), mc._constants("entities.hpp", "tamable_animal")
WOLF_GOALS = [(1, "FloatGoal"), (1, "TamableAnimalPanicGoal"), (2, "SitWhenOrderedToGoal"), (3, "WolfAvoidEntityGoal"), (4, "LeapAtTargetGoal"),
              (5, "MeleeAttackGoal"), (6, "FollowOwnerGoal"), (7, "BreedGoal"), (8, "WaterAvoidingRandomStrollGoal"), (9, "BegGoal"),
              (10, "LookAtPlayerGoal"), (10, "RandomLookAroundGoal")]
WOLF_SITS, WOLF_TAME = 1, 4     # TamableAnimal.DATA_FLAGS_ID
# (what_is_a_mobs_own_is_kept)
OWN_KEYS["wolf"] = {"variant": '"minecraft:snowy"', "sound_variant": '"minecraft:cute"', "CollarColor": "4b", "Owner": "[I; 5, 6, 7, 8]",
                    "Sitting": "1b", **ANGER}


def _wolf_owner(name: str) -> str:
    return "Owner:[I;%d,%d,%d,%d]" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(name)))


# One that is Alice's, that stands where it is put, with the health of a tame one: a tag that says whose it is gives it none
# (TamableAnimal.readAdditionalSaveData: "setTame(true, false)").
WOLF_HERS = f'{_wolf_owner("Alice")},OnGround:1b,attributes:[{NO_SPEED_ATTRIBUTE},{{id:"minecraft:max_health",base:40d}}]'


def _wolf(a: Client, dx: float, dz: float, more: str):
    return _mob(a, "kWolf", f"summon wolf {SPAWN[0] + dx} {SPAWN[1]} {SPAWN[2] + dz} {{{more}}}")


def _wolf_tag(a: Client, tag: str, path: str) -> str:
    return _entity_tag(a, f"@e[tag={tag},limit=1]", path)


def _wolf_shows(e, accessor: str, otherwise):
    return e.data.get({**TAMABLE_DATA, **WOLF_DATA}[accessor], (None, otherwise))[1]


def _wolf_start(srv: Server) -> tuple:
    """monster_start, with Bob two blocks east of Alice."""
    a = monster_start(srv)
    b = srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    b.send("move_player_pos", struct.pack(">dddB", SPAWN[0] + 2, SPAWN[1], SPAWN[2], 1))
    b.ignore = {"player_info_update", "player_abilities", "game_event"}     # (of the game mode of either, whenever it changes)
    settle(a, b)
    return a, b


@test()
def wolf_takes_to_who_gives_it_bones(srv: Server):
    """A wild wolf takes a bone, and is somebody's one time in three (Wolf.tryToTame: hearts, or smoke): it sits, whose it is is
    shown, and it has forty points of health. Its owner's empty hand has it stand up and sit down again; anybody else's does
    nothing. One that is angry takes none, and what it is until when is shown (DATA_ANGER_END_TIME)."""
    a, b = _wolf_start(srv)
    wolf = _wolf(a, 1, 1.5, f'{NO_SPEED},OnGround:1b,Tags:["w"]')
    step_game(a, 3)
    told = a.debug_values[(wolf.id, mc.DEBUG_SUBSCRIPTION["kGoalSelectors"])]
    assert [(priority, name) for priority, _, name in told] == WOLF_GOALS, told
    assert _wolf_tag(a, "w", "Health") == "8.0f" and _wolf_shows(wolf, "kFlags", 0) == 0 and _wolf_shows(wolf, "kOwneruuid", None) is None

    change_mode(a, "gamemode survival")
    run_command(a, "give @s bone 64")
    hold(a, 0)
    given = 0
    while True:     # (sixty that it does not take to her for: one run in 10^10)
        given += 1
        assert given <= 60
        mark = len(a.entity_log)
        _use_on(a, wolf, None)
        got = _events_of(a, wolf, mark)
        assert got in ([6], [7]), got
        if got == [7]:
            break
        assert _wolf_shows(wolf, "kFlags", 0) == 0, wolf.data
    assert server_menu(a)[36] == plain("kBone", 64 - given), a.slots[36]
    step_game(a, 2)
    assert _wolf_shows(wolf, "kFlags", 0) == WOLF_TAME | WOLF_SITS, wolf.data
    assert _wolf_shows(wolf, "kOwneruuid", None) == mc.offline_uuid("Alice"), wolf.data
    assert _wolf_tag(a, "w", "Health") == "40.0f" and _wolf_tag(a, "w", "Sitting") == "1b"
    # Bob's hand, and hers.
    hold(b, 8)
    _use_on(b, wolf, None)
    assert _wolf_tag(a, "w", "Sitting") == "1b"
    hold(a, 8)
    _use_on(a, wolf, None)
    assert _wolf_tag(a, "w", "Sitting") == "0b"
    step_game(a, 2)
    assert _wolf_shows(wolf, "kFlags", 0) == WOLF_TAME, wolf.data
    _use_on(a, wolf, None)
    step_game(a, 2)
    assert _wolf_shows(wolf, "kFlags", 0) == WOLF_TAME | WOLF_SITS, wolf.data

    # One that is angry - at nobody who is here.
    mad = _wolf(a, 1, -1.5, f'{NO_SPEED},OnGround:1b,anger_end_time:1000000000L,angry_at:[I;9,9,9,9],Tags:["m"]')
    step_game(a, 2)
    assert _wolf_shows(mad, "kAngerEndTime", -1) == 1000000000, mad.data
    hold(a, 0)
    had, mark = server_menu(a)[36], len(a.entity_log)
    for _ in range(8):
        _use_on(a, mad, None)
    assert server_menu(a)[36] == had and not _events_of(a, mad, mark), (a.slots[36], a.entity_log[mark:])
    # ...and no lead (Wolf.canBeLeashed: "!isAngry()"), which one that is calm does, whoever has it in the hand.
    for one, led in ((mad, False), (wolf, True)):
        _use_on(b, one, I["kLead"])
        step_game(a, 1)
        assert bool(one.leash_holder) == led, (led, one.leash_holder)


@test()
def wolf_eats_and_wears_a_collar(srv: Server):
    """One that is hurt mends by twice what its food is worth, whoever feeds it (Wolf.mobInteract, TamableAnimal.feed) - and a stew
    leaves its bowl -; one that is whole is in love of it. Its collar is dyed by its owner alone, and the dye it has already is
    not used: it sits down for it, as for any other thing (up to 26.3 it did not)."""
    a, b = _wolf_start(srv)
    hurt = _wolf(a, 1, 1.5, f'{WOLF_HERS},Health:10f,Tags:["h"]')
    whole = _wolf(a, 1, -1.5, f'{WOLF_HERS},Health:40f,Tags:["f"]')
    step_game(a, 1)
    assert _wolf_shows(hurt, "kCollarColor", 14) == 14 and _wolf_tag(a, "h", "CollarColor") == "14b"
    change_mode(a, "gamemode survival")
    for line in ("beef 3", "rabbit_stew 1", "blue_dye 2"):
        run_command(a, f"give @s {line}")
    left = lambda: server_menu(a)[36:39]      # noqa: E731
    hold(a, 0)
    _use_on(a, hurt, None)
    assert _wolf_tag(a, "h", "Health") == "16.0f" and left()[0] == plain("kBeef", 2), a.slots[36:39]
    hold(a, 1)
    _use_on(a, hurt, None)
    assert _wolf_tag(a, "h", "Health") == "36.0f" and left()[1] == plain("kBowl"), a.slots[36:39]
    hold(a, 0)
    mark = len(a.entity_log)
    _use_on(a, whole, None)
    assert left()[0] == plain("kBeef", 1) and _wolf_tag(a, "f", "InLove") != "0" and _events_of(a, whole, mark) == [18], a.entity_log[mark:]
    assert _wolf_tag(a, "f", "Sitting") == "0b"

    hold(a, 2)
    for sits in ("0b", "1b", "0b"):      # (from the second on it is of the colour it has)
        _use_on(a, hurt, None)
        assert _wolf_tag(a, "h", "CollarColor") == "11b" and _wolf_tag(a, "h", "Sitting") == sits
        assert left()[2] == plain("kBlueDye", 1), a.slots[36:39]
    step_game(a, 1)
    assert _wolf_shows(hurt, "kCollarColor", 14) == 11, hurt.data
    _use_on(b, hurt, I["kLimeDye"])
    assert _wolf_tag(a, "h", "CollarColor") == "11b" and _wolf_tag(a, "h", "Sitting") == "0b"


@test()
def wolf_armor_takes_the_hits(srv: Server):
    """The armor in its owner's hand goes onto a wolf - not onto a young one. A hit wears it by all it is worth and does not hurt
    the wolf, but one of what no such armor holds (#bypasses_wolf_armor); it is heard to crack where it is a step nearer to its end
    (Crackiness.WOLF_ARMOR), and is mended by a scute while the wolf sits, an eighth of it. Whatever hits it, it stands up. Shears take
    it off in its owner's hand alone."""
    a, b = _wolf_start(srv)
    BODY = mc.EQUIPMENT_SLOT["kBody"]
    wolf = _wolf(a, 1, 1.5, f'{WOLF_HERS},Health:40f,Tags:["w"]')
    pup = _wolf(a, 1, -1.5, f'{WOLF_HERS},Health:40f,Age:-24000,Tags:["p"]')
    step_game(a, 1)         # (what is put on one that has had no tick yet nobody hears)
    change_mode(a, "gamemode survival")
    run_command(a, "give @s wolf_armor")
    run_command(a, "give @s armadillo_scute 3")
    hold(a, 0)
    _use_on(a, pup, None)
    assert server_menu(a)[36] == plain("kWolfArmor") and _wolf_tag(a, "p", "Sitting") == "1b", a.slots[36]     # (it sits down for it)
    del a.sounds[:]
    _use_on(a, wolf, None)
    step_game(a, 1)
    assert wolf.equipment == {BODY: plain("kWolfArmor")} and not pup.equipment and server_menu(a)[36] is None, (wolf.equipment, a.slots[36])
    assert _hears_of(a, "kItemArmorEquipWolf") == [(1.0, 1.0)], a.sounds

    def hit(points: int, kind: str) -> tuple:
        """What a hit does, twenty ticks after the last: (its health, how worn its armor is, whether that cracked)."""
        step_game(a, 20)
        del a.sounds[:]
        run_command(a, f"damage @e[tag=w,limit=1] {points} minecraft:{kind}")
        step_game(a, 1)
        worn = wolf.equipment.get(BODY)
        return _wolf_tag(a, "w", "Health"), worn and worn[2].get("kDamage", 0), len(_hears_of(a, "kItemWolfArmorCrack"))

    hold(a, 8)
    _use_on(a, wolf, None)
    step_game(a, 2)
    assert _wolf_shows(wolf, "kFlags", 0) == WOLF_TAME | WOLF_SITS, wolf.data
    shown_of = lambda: [p for p in a.particles if p[0] == mc.PARTICLE["kItem"]]      # noqa: E731
    assert hit(10, "generic") == ("40.0f", 10, 1), wolf.equipment       # (54 of 64 left: under 0.95)
    assert len(_hears_of(a, "kItemWolfArmorDamage")) == 1 and len(shown_of()) == 1, (a.sounds, a.particles)
    assert _wolf_tag(a, "w", "Sitting") == "0b"
    assert hit(1, "generic") == ("40.0f", 11, 0), wolf.equipment
    assert hit(4, "magic") == ("36.0f", 11, 0) and not _hears_of(a, "kItemWolfArmorDamage"), (wolf.equipment, a.sounds)

    # A scute has one that stands sit down, and mends the armor of one that sits.
    hold(a, 1)
    _use_on(a, wolf, None)
    step_game(a, 2)
    assert wolf.equipment[BODY][2] == {"kDamage": 11} and server_menu(a)[37] == plain("kArmadilloScute", 3), (wolf.equipment, a.slots[37])
    del a.sounds[:]
    _use_on(a, wolf, None)
    step_game(a, 1)
    assert wolf.equipment[BODY][2] == {"kDamage": 3} and server_menu(a)[37] == plain("kArmadilloScute", 2), (wolf.equipment, a.slots[37])
    assert _hears_of(a, "kItemWolfArmorRepair") == [(1.0, 1.0)], a.sounds
    # ...and at the next it is as good as new: nothing is said of a damage. A third finds nothing to mend, and it stands up.
    _use_on(a, wolf, None)
    step_game(a, 1)
    assert wolf.equipment[BODY] == plain("kWolfArmor") and server_menu(a)[37] == plain("kArmadilloScute", 1), (wolf.equipment, a.slots[37])
    _use_on(a, wolf, None)
    assert server_menu(a)[37] == plain("kArmadilloScute", 1) and _wolf_tag(a, "w", "Sitting") == "0b", a.slots[37]

    # Shears: Bob's, and hers.
    known = set(of_type(a, "kItem"))
    _use_on(b, wolf, I["kShears"])
    step_game(a, 1)
    assert BODY in wolf.equipment and set(of_type(a, "kItem")) == known
    run_command(a, "give @s shears")
    hold(a, 0)
    _use_on(a, wolf, None)
    step_game(a, 1)
    (lies,) = set(of_type(a, "kItem")) - known
    assert not wolf.equipment and a.entities[lies].data[mc.ITEM_DATA["kItem"]][1] == plain("kWolfArmor"), wolf.equipment
    # ...and a hit that is more than the armor holds: it is gone, and the wolf none the worse.
    whole = _wolf(a, 1, -3, f'{WOLF_HERS},Health:40f,equipment:{{body:{{id:"minecraft:wolf_armor",count:1}}}},Tags:["b"]')
    step_game(a, 1)
    mark = len(a.entity_log)
    run_command(a, "damage @e[tag=b,limit=1] 100 minecraft:generic")
    step_game(a, 1)
    assert not whole.equipment and _wolf_tag(a, "b", "Health") == "40.0f" and 65 in _events_of(a, whole, mark), a.entity_log[mark:]

    # Whose armor wears else: what is on a horse's body, by a quarter of the hit, if it is made to (Horse.hurtArmor: what a horse
    # puts on is not - this a tag put there); no cow's, and no helmet under an anvil but a player's (LivingEntity.hurtHelmet: nothing).
    WORN = 'equipment:{body:{id:"minecraft:wolf_armor",count:1}}'
    for kind, name, more, slot, hit_by, damage in (
            ("kHorse", "horse", WORN, BODY, "mob_attack", 2), ("kCow", "cow", WORN, BODY, "mob_attack", 0),
            ("kZombie", "zombie", 'equipment:{head:{id:"minecraft:iron_helmet",count:1}}', mc.EQUIPMENT_SLOT["kHead"], "falling_anvil", 0)):
        one = _mob(a, kind, f'summon {name} {SPAWN[0] + 3} {SPAWN[1]} {SPAWN[2] + 3} {{{NO_SPEED},{more},Tags:["{name}"]}}')
        step_game(a, 1)
        run_command(a, f"damage @e[tag={name},limit=1] 8 minecraft:{hit_by}")
        step_game(a, 1)
        assert one.equipment[slot][2].get("kDamage", 0) == damage, (name, one.equipment)
        run_command(a, f"kill @e[tag={name}]")


@test()
def wolf_hunts_what_it_hunts(srv: Server):
    """A wild one is after a sheep, and one that is somebody's is not; neither is after a cow; both are after a skeleton
    (Wolf.registerGoals: NonTameRandomTargetGoal, NearestAttackableTargetGoal). A wild one keeps away from a llama that is strong
    enough, which spits at it; one that is somebody's does neither, nor does the llama."""
    a = monster_start(srv)
    ATTACKS = "MeleeAttackGoal"

    def beside(more: str, other: str, kind: str, off: float = 5) -> tuple:
        run_command(a, "kill @e[type=!player]")
        step_game(a, 22)
        run_command(a, "kill @e[type=!player]")         # (what they left)
        step_game(a, 2)
        it = _mob(a, kind, f"summon {other.replace('@', '%r %r %r' % (SPAWN[0] + 3 + off, SPAWN[1], SPAWN[2]))}")
        return _wolf(a, 3, 0, more), it

    wild, hers = f"{NO_SPEED},OnGround:1b", WOLF_HERS + ",Health:40f"
    # (Its target goals look on every second tick, and pass one look in five; its attack asks once in twenty ticks.)
    for more, other, kind, wants in ((wild, f"sheep @ {{{NO_SPEED}}}", "kSheep", True), (hers, f"sheep @ {{{NO_SPEED}}}", "kSheep", False),
                                     (wild, f"cow @ {{{NO_SPEED}}}", "kCow", False), (hers, f"skeleton @ {{{NO_SPEED}}}", "kSkeleton", True),
                                     (wild, f"skeleton @ {{{NO_SPEED}}}", "kSkeleton", True)):
        wolf, _ = beside(more, other, kind)
        went = _until(a, lambda: ATTACKS in _running(a, wolf), 400 if wants else 80)
        assert (went is not None) == wants, (more, other, went)

    for more, wants in ((wild, True), (hers, False)):
        # (A llama looks for one within a quarter of the sixteen blocks it follows for: LlamaAttackWolfGoal.getFollowDistance.)
        wolf, llama = beside(more, f"llama @ {{{NO_SPEED},Strength:5}}", "kLlama", 3.5)
        seen: set = set()

        def both() -> bool:
            seen.update(name for name in _running(a, wolf) + _running(a, llama) if name in ("WolfAvoidEntityGoal", "RangedAttackGoal"))
            return len(seen) == 2
        _until(a, both, 400 if wants else 80)
        assert seen == ({"WolfAvoidEntityGoal", "RangedAttackGoal"} if wants else set()), (more, seen)


@test()
def wolf_fights_for_its_owner(srv: Server):
    """Whoever hurts its owner has the wolf at them (OwnerHurtByTargetGoal), and whom its owner hurts (OwnerHurtTargetGoal) - but one
    that was told to sit; what it bites remembers its owner for it: a skeleton that nobody else touched leaves experience, as of a
    player's hand. When it dies, its owner reads of what (TamableAnimal.die), and nobody else - in the nether, too."""
    a, b = _wolf_start(srv)
    x, y, z = SPAWN
    change_mode(a, "gamemode survival")
    run_command(a, "gamemode survival Bob")
    settle(a, b)
    still = _wolf(a, 2, -1.5, f'{WOLF_HERS},Health:40f,Sitting:1b,Tags:["s"]')
    wolf = _wolf(a, 2, 1.2, f'{WOLF_HERS},Health:40f,Tags:["w"]')
    step_game(a, 3)
    had = b.health
    run_command(a, "damage Alice 1 minecraft:player_attack by Bob")
    # (Where players may not harm each other a wolf harms none for its owner: Wolf.wantsToAttack, "owner.canHarmPlayer(target)". Who
    # hurt her is kept in mind for a hundred ticks of her own, which pass while the game stands still too: so
    # each half is one step, of as many ticks as it takes a wolf that may - two for its target, twenty for its attack.)
    run_command(a, "gamerule minecraft:pvp false")
    step_game(a, 26)
    assert "MeleeAttackGoal" not in _running(a, wolf), _running(a, wolf)
    run_command(a, "gamerule minecraft:pvp true")
    step_game(a, 26)
    assert "MeleeAttackGoal" in _running(a, wolf), _running(a, wolf)
    assert _until(a, lambda: settle(b) or b.health < had, 60) is not None, b.health
    # (Four points on normal, of which he has mended one at the most by the time he is asked.)
    assert 3.0 <= had - b.health <= 4.0 and "MeleeAttackGoal" not in _running(a, still), b.health
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)

    # A cow she hits, which no wolf hunts. (What hurt her is minded for a hundred ticks: until then a new one is at Bob.)
    step_game(a, 100)
    wolf = _wolf(a, 3, 1.2, f"{WOLF_HERS},Health:40f")
    cow = _mob(a, "kCow", f"summon cow {x + 3} {y} {z} {{{NO_SPEED}}}")
    assert _until(a, lambda: "MeleeAttackGoal" in _running(a, wolf), 40) is None
    a.send_together(("attack", varint(cow.id)), ("punch",))
    settle(a)
    assert _until(a, lambda: "MeleeAttackGoal" in _running(a, wolf), 60) is not None
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)
    run_command(a, "kill @e[type=!player]")
    step_game(a, 2)

    # A skeleton with a bite's worth of life in it, far from her: what it leaves is seen in the tick it dies.
    wolf = _wolf(a, 9, 1.2, f"{WOLF_HERS},Health:40f")
    _mob(a, "kSkeleton", f"summon skeleton {x + 9} {y} {z} {{{NO_SPEED},Health:4f}}")
    assert _until(a, lambda: of_type(a, "kExperienceOrb") or not of_type(a, "kSkeleton"), 400) is not None
    assert of_type(a, "kExperienceOrb"), a.entities
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)

    # Its death.
    _wolf(a, 2, 1.2, f'{WOLF_HERS},Health:40f,Tags:["w"]')
    step_game(a, 1)
    said = run_command(a, "kill @e[tag=w]")["said"]
    assert [m["translate"] for m in said] == ["death.attack.genericKill", "commands.kill.success.single"], said
    assert said[0]["with"][0]["translate"] == "entity.minecraft.wolf", said
    settle(b)
    of_wolves = lambda c: [m for m in c.chat if m[0] == "system" and isinstance(m[1], dict) and m[1].get("translate", "").startswith("death.")]  # noqa: E731
    assert not of_wolves(b), b.chat
    # ...and she neither, while the rule show_death_messages is off.
    _wolf(a, 2, 1.2, f'{WOLF_HERS},Health:40f,Tags:["w"]')
    step_game(a, 1)
    run_command(a, "gamerule minecraft:show_death_messages false")
    said = run_command(a, "kill @e[tag=w]")["said"]
    assert [m["translate"] for m in said] == ["commands.kill.success.single"], said
    run_command(a, "gamerule minecraft:show_death_messages true")
    _wolf(a, 2, 1.2, f'{WOLF_HERS},Health:40f,Tags:["far"],CustomName:"Rex"')
    run_command(a, "tick unfreeze")
    cross_over(a, "execute in minecraft:the_nether run tp @s 8.5 70 8.5")
    before = len(of_wolves(a))
    srv.console("kill @e[tag=far]")
    pass_ticks((a, b), lambda _: len(of_wolves(a)) > before)
    assert of_wolves(a)[before][1]["translate"] == "death.attack.genericKill" and not of_wolves(b), a.chat


@test()
def wolf_shakes_itself_dry(srv: Server):
    """One that was in water shakes itself in the first tick it stands on land and goes nowhere (entity event 8), and is heard to; in
    water it says so in every tick and takes it back (56) in the same (aiStep begins it, tick ends it), as it does where it gets wet
    again before it is through."""
    a = monster_start(srv)
    at = (math.floor(SPAWN[0]) + 2, math.floor(SPAWN[1]), math.floor(SPAWN[2]))
    # (NoAI: it has no goal that could send it off, and does not swim up: it stands there.)
    wolf = _wolf(a, 2, 0, "NoAI:1b,OnGround:1b")

    def said(ticks: int) -> list:
        """What it says in so many ticks."""
        mark = len(a.entity_log)
        step_game(a, ticks)
        return _events_of(a, wolf, mark)

    def bathe() -> list:
        """Two ticks of water where it stands (which flows with its fifth), and none."""
        setblock(a, at, "water")
        got = said(2)
        setblock(a, at, "air")
        return got

    assert said(20) == []           # (it is dry)
    assert bathe() == [8, 56]       # (in the first tick it gets wet, in the second it begins and stops)
    del a.sounds[:]
    assert said(1) == [8]
    ((loud, high),) = _hears_of(a, "kEntityWolfShake")
    assert loud == 0.4 and 0.8 <= high <= 1.2, a.sounds
    assert said(80) == [] and len(_hears_of(a, "kEntityWolfShake")) == 1        # (two seconds of it, and it is dry)
    assert bathe() == [8, 56]
    assert said(10) == [8]
    assert bathe() == [56, 8, 56]   # (still shaking: it stops; and begins and stops)


@test()
def wolf_has_its_pups_and_its_kinds(srv: Server):
    """Two of hers that are in love have a pup that is hers too, its collar of what theirs make together (blue and red:
    purple), and as healthy as they; a wild one, and one that sits, is nobody's match (Wolf.canMate). An egg makes the wolf its
    components say; one that begs is shown to (DATA_INTERESTED_ID) while the player that is nearest to it holds a bone. What it is
    goes with it into another dimension."""
    a, b = _wolf_start(srv)
    x, y, z = SPAWN
    LOVE = "InLove:600"
    hers = f"{WOLF_HERS},Health:40f"
    _wolf(a, 5, 0, f'{hers},{LOVE},CollarColor:11b,variant:"minecraft:snowy",Tags:["one"]')
    _wolf(a, 6.2, 0, f'{hers},{LOVE},CollarColor:14b,variant:"minecraft:snowy",Tags:["two"]')
    known = set(of_type(a, "kWolf"))
    assert _until(a, lambda: set(of_type(a, "kWolf")) - known, 200) is not None
    (pup,) = set(of_type(a, "kWolf")) - known
    who = "@e[type=wolf,tag=!one,tag=!two,limit=1]"
    assert _entity_tag(a, who, "CollarColor") == "10b" and _entity_tag(a, who, "Health") == "40.0f", a.entities[pup].data
    assert _entity_tag(a, who, "variant") == '"minecraft:snowy"' and int(_entity_tag(a, who, "Age")) < 0
    assert _wolf_shows(a.entities[pup], "kOwneruuid", None) == mc.offline_uuid("Alice"), a.entities[pup].data
    for more in (f"{NO_SPEED},OnGround:1b,{LOVE}", f"{hers},Sitting:1b,{LOVE}"):
        run_command(a, "kill @e[type=!player]")
        step_game(a, 22)
        one = _wolf(a, 5, 0, f"{hers},{LOVE}")
        _wolf(a, 6.2, 0, more)
        known = set(of_type(a, "kWolf"))
        # (Whose turn it is asks whether the other sits: hers is the one that may not find it.)
        assert _until(a, lambda: "BreedGoal" in _running(a, one), 70) is None and set(of_type(a, "kWolf")) == known, more
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)

    # ---- begging: of the nearest player alone. (Bob, whose hand is empty, is a block from the first, and five from the second.)
    give(a, 36, I["kBone"])
    hold(a, 0)
    settle(a)
    his = _wolf(a, 3, 0, f"{NO_SPEED},OnGround:1b")
    assert _until(a, lambda: _wolf_shows(his, "kInterested", False), 60) is None, his.data
    run_command(a, "kill @e[type=wolf]")
    step_game(a, 22)
    hold(a, 8)
    settle(a)
    wild = _wolf(a, -3, 0, f'{NO_SPEED},OnGround:1b,Tags:["w"]')
    step_game(a, 20)
    assert not _wolf_shows(wild, "kInterested", False), wild.data
    hold(a, 0)
    settle(a)
    # (Nothing but its LookAtPlayerGoal, its RandomLookAroundGoal and its stroll stands before it, of a lower rank or soon over.)
    assert _until(a, lambda: _wolf_shows(wild, "kInterested", False), 200) is not None and "BegGoal" in _running(a, wild)
    hold(a, 8)
    settle(a)
    assert _until(a, lambda: not _wolf_shows(wild, "kInterested", False), 4) is not None, wild.data

    # ---- its egg
    run_command(a, "kill @e[type=wolf]")
    step_game(a, 22)
    run_command(a, 'give @s wolf_spawn_egg[wolf/variant="woods",wolf/sound_variant="sad",wolf/collar="blue"]')
    egg = next(i for i, stack in enumerate(server_menu(a)[36:45]) if stack and stack[0] == I["kWolfSpawnEgg"])
    hold(a, egg)
    click(a, (math.floor(x) + 2, math.floor(y) - 1, math.floor(z)), 1, seq=9100)
    collect(a)
    paths = ("variant", "sound_variant", "CollarColor")
    assert tuple(_entity_tag(a, "@e[type=wolf,limit=1]", path) for path in paths) == ('"minecraft:woods"', '"minecraft:sad"', "11b")
    run_command(a, "kill @e[type=wolf]")
    step_game(a, 22)

    # ...and on one that is hers: a pup that is hers from its birth (Wolf.getBreedOffspring, of itself and itself).
    grown = _wolf(a, 2, 1.2, f"{hers},Tags:[\"one\"]")
    known = set(of_type(a, "kWolf"))
    _use_on(a, grown, I["kWolfSpawnEgg"])
    (pup,) = set(of_type(a, "kWolf")) - known
    who = "@e[type=wolf,tag=!one,limit=1]"
    assert int(_entity_tag(a, who, "Age")) < 0 and _entity_tag(a, who, "Health") == "40.0f", a.entities[pup].data
    assert _wolf_shows(a.entities[pup], "kOwneruuid", None) == mc.offline_uuid("Alice"), a.entities[pup].data
    run_command(a, "kill @e[type=wolf]")
    step_game(a, 22)

    # ---- to the end, and what it is there
    _wolf(a, 2, 1.2, f'{hers},Sitting:1b,CollarColor:3b,variant:"minecraft:ashen",sound_variant:"minecraft:big",anger_end_time:1000000000L,'
                     'angry_at:[I;9,9,9,9],Tags:["k"]')
    paths = ("Owner", "Sitting", "CollarColor", "variant", "sound_variant", "Health", "angry_at")
    was = [_wolf_tag(a, "k", path) for path in paths]
    left = int(_wolf_tag(a, "k", "anger_end_time").rstrip("L")) - _game_time(a)
    run_command(a, "tick unfreeze")
    cross_over(a, "execute in minecraft:the_end run tp @s 8.5 70 8.5")
    run_command(a, "fill 4 69 4 12 69 12 stone")
    reaches(a, "execute in minecraft:the_end run tp @e[tag=k] 10.5 70 8.5", (b,))
    pass_ticks((a, b), lambda _: of_type(a, "kWolf"))
    run_command(a, "tick freeze")
    # (A selector goes over all three dimensions: what it finds is said some loops later.)
    there = lambda path: shown(reaches(a, f"data get entity @e[tag=k,limit=1] {path}", (b,))[0]["with"][-1])      # noqa: E731
    assert [there(path) for path in paths] == was, was
    now = int(there("anger_end_time").rstrip("L")) - _game_time(a)
    assert 0 <= left - now < 2000, (left, now)
