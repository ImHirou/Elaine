# SPDX-License-Identifier: GPL-3.0-or-later
# The cat and the ocelot (server/mobs/mob_felines.cpp). What a vanilla server shows of the same: tools/vanilla/mob_steps/cats.py.

CAT_SHOWN = {**mc._constants("entities.hpp", "tamable_animal"), **mc.CAT_DATA}
OCELOT_SHOWN = mc._constants("entities.hpp", "ocelot")
CAT_SITS, CAT_TAME = 1, 4       # TamableAnimal.DATA_FLAGS_ID
# registerGoals, and behind it what reassessTameGoals gives to one that is nobody's.
CAT_GOALS = [(1, "FloatGoal"), (1, "TamableAnimalPanicGoal"), (2, "SitWhenOrderedToGoal"), (3, "CatRelaxOnOwnerGoal"), (4, "CatTemptGoal"),
             (5, "CatLieOnBlockGoal"), (6, "FollowOwnerGoal"), (7, "CatSitOnBlockGoal"), (8, "LeapAtTargetGoal"), (9, "OcelotAttackGoal"),
             (10, "BreedGoal"), (11, "WaterAvoidingRandomStrollGoal"), (12, "LookAtPlayerGoal"), (4, "CatAvoidEntityGoal")]
OCELOT_GOALS = [(1, "FloatGoal"), (3, "OcelotTemptGoal"), (7, "LeapAtTargetGoal"), (8, "OcelotAttackGoal"), (9, "BreedGoal"),
                (10, "WaterAvoidingRandomStrollGoal"), (11, "LookAtPlayerGoal"), (4, "OcelotAvoidEntityGoal")]
CAT_GIFTS = {I[k] for k in ("kRabbitHide", "kRabbitFoot", "kChicken", "kFeather", "kRottenFlesh", "kString", "kPhantomMembrane")}


def _cat_owner(name: str) -> str:
    return "Owner:[I;%d,%d,%d,%d]" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(name)))


CAT_HERS = _cat_owner("Alice") + ",OnGround:1b"
CAT_STANDS = f"{NO_SPEED},OnGround:1b"


def _cat(a: Client, dx: float, dz: float, more: str, dy: float = 0.0):
    return _mob(a, "kCat", f"summon cat {SPAWN[0] + dx} {SPAWN[1] + dy} {SPAWN[2] + dz} {{{more}}}")


def _cat_tag(a: Client, tag: str, path: str) -> str:
    return _entity_tag(a, f"@e[tag={tag},limit=1]", path)


def _cat_shows(e, accessor: str, otherwise=False):
    return e.data.get(CAT_SHOWN[accessor], (None, otherwise))[1]


def _cat_flags(e) -> int:
    return _cat_shows(e, "kFlags", 0)


def _cats_gone(a: Client) -> None:
    """Nobody is about, nor what they left."""
    for _ in range(2):
        run_command(a, "kill @e[type=!player]")
        step_game(a, 22)


@test()
def cat_is_tamed_by_a_fish(srv: Server):
    """A stray takes a fish, and is somebody's one time in three (Cat.tryToTame: hearts, or smoke) - each is eaten, and heard to be: it
    sits, whose it is is shown, and it keeps away from players no more (reassessTameGoals). Its owner's empty hand has it stand up and
    sit down again; anybody else's does nothing."""
    a = monster_start(srv)
    b = _rider_joins(srv, a, "Bob")
    cat = _cat(a, 1, 1.5, f'{CAT_STANDS},Tags:["c"]')
    step_game(a, 3)
    assert _goals_told(a, cat) == CAT_GOALS, _goals_told(a, cat)
    assert _cat_flags(cat) == 0 and _cat_shows(cat, "kOwneruuid", None) is None, cat.data
    change_mode(a, "gamemode survival")
    run_command(a, "give @s cod 64")
    hold(a, 0)
    given, heard = 0, len(a.sounds)
    while True:     # (sixty that it does not take to her for: one run in 10^10)
        given += 1
        assert given <= 60
        mark = len(a.entity_log)
        _use_on(a, cat, None)
        got = _events_of(a, cat, mark)
        assert got in ([6], [7]), got
        if got == [7]:
            break
        assert _cat_flags(cat) == 0, cat.data
    assert server_menu(a)[36] == plain("kCod", 64 - given), a.slots[36]
    # "playSound(getSoundSet().eatSound().value(), 1.0f, 1.0f)": no pitch is drawn.
    assert [s[3:] for s in a.sounds[heard:] if s[0] == mc.SOUND["kEntityCatEat"]] == [(1.0, 1.0)] * given, a.sounds[heard:]
    step_game(a, 2)
    assert _cat_flags(cat) == CAT_TAME | CAT_SITS and _cat_shows(cat, "kOwneruuid", None) == mc.offline_uuid("Alice"), cat.data
    assert _goals_told(a, cat) == CAT_GOALS[:-1], _goals_told(a, cat)
    assert _cat_tag(a, "c", "Sitting") == _cat_tag(a, "c", "PersistenceRequired") == "1b"
    # Bob's hand, and hers.
    hold(b, 8)
    _use_on(b, cat, None)
    assert _cat_tag(a, "c", "Sitting") == "1b"
    hold(a, 8)
    for sits in (0, CAT_SITS):
        _use_on(a, cat, None)
        assert _cat_tag(a, "c", "Sitting") == f"{sits}b"
        step_game(a, 2)
        assert _cat_flags(cat) == CAT_TAME | sits, cat.data


@test()
def cat_eats_and_wears_a_collar(srv: Server):
    """One that is hurt mends by what the fish is worth (TamableAnimal.feed, a factor of one), one that is whole is in love of it. Its
    collar is dyed by its owner alone; the dye it has already is not used, and is a hand like any other: it sits down."""
    a = monster_start(srv)
    b = _rider_joins(srv, a, "Bob")
    hurt = _cat(a, 1, 1.5, f'{CAT_HERS},{NO_SPEED},Health:3f,Tags:["h"]')
    whole = _cat(a, 1, -1.5, f'{CAT_HERS},{NO_SPEED},Health:10f,Tags:["f"]')
    step_game(a, 1)
    assert _cat_shows(hurt, "kCollarColor", 14) == 14 and _cat_tag(a, "h", "CollarColor") == "14b"
    change_mode(a, "gamemode survival")
    for line in ("cod 3", "blue_dye 2"):
        run_command(a, f"give @s {line}")
    left = lambda: server_menu(a)[36:38]      # noqa: E731
    hold(a, 0)
    _use_on(a, hurt, None)
    assert _cat_tag(a, "h", "Health") == "5.0f" and left()[0] == plain("kCod", 2), a.slots[36:38]
    mark = len(a.entity_log)
    _use_on(a, whole, None)
    assert left()[0] == plain("kCod", 1) and _cat_tag(a, "f", "InLove") != "0" and _events_of(a, whole, mark) == [18], a.entity_log[mark:]
    assert _cat_tag(a, "f", "Sitting") == "0b"

    give(b, 36, I["kLimeDye"])
    hold(b, 0)
    _use_on(b, hurt, None)
    assert _cat_tag(a, "h", "CollarColor") == "14b"
    hold(a, 1)
    for sits in ("0b", "1b"):
        _use_on(a, hurt, None)
        assert (_cat_tag(a, "h", "CollarColor"), _cat_tag(a, "h", "Sitting")) == ("11b", sits)
        assert left()[1] == plain("kBlueDye", 1), a.slots[36:38]
    assert _cat_shows(hurt, "kCollarColor", 14) == 11, hurt.data


@test()
def cat_keeps_away_until_it_is_somebodys(srv: Server):
    """A stray runs from a player within sixteen blocks of it (CatAvoidEntityGoal): it sprints while they are within seven, which is shown.
    Not from one who has everything, and not one that is hers."""
    a = monster_start(srv)
    x, y, z = SPAWN
    away = lambda e: "CatAvoidEntityGoal" in _running(a, e)      # noqa: E731
    stray = _cat(a, 4, 0, "OnGround:1b")
    assert _until(a, lambda: away(stray), 40) is None, _running(a, stray)
    _cats_gone(a)
    change_mode(a, "gamemode survival")
    stray, hers = _cat(a, 4, 0, "OnGround:1b"), _cat(a, 0, 4, CAT_HERS)
    sprinted = False
    for _ in range(120):    # (sixty looks, each with a place to run to nine times in ten)
        step_game(a, 1)
        assert not away(hers), _running(a, hers)
        sprinted = sprinted or bool(stray.data.get(D_FLAGS, (BYTE, 0))[1] & 0x08)
        if _flat_distance(stray, x, z) > 9:
            break
    assert sprinted and _flat_distance(stray, x, z) > 9, (sprinted, stray.pos)


@test()
def cat_on_a_chest_keeps_it_shut(srv: Server):
    """A chest a cat sits on does not open, nor does a comparator see into it (ChestBlock.isCatSittingOnChest), and neither does the other
    half of a double one; a cat that only stands there
    is in nobody's way, nor is one that sits on an ender chest. Hers sits down on a chest by itself (CatSitOnBlockGoal) - which is
    shown, and is nothing it was told -, and gets up when the chest is gone."""
    a = monster_start(srv)
    x, y, z = (math.floor(v) for v in SPAWN)
    chest, comparator = (x + 2, y, z), (x + 2, y, z + 1)
    on = (2, 0)
    full = 'chest[facing=west]{Items:[{Slot:0b,id:"minecraft:stone",count:64}]}'

    def opens(pos: tuple, seq: int) -> bool:
        click(a, pos, 1, seq=seq)
        collect(a)
        if not a.window:
            return False
        close_window(a)
        collect(a, 12)      # (...and its lid is down again)
        return True

    def reads() -> str:
        """What the comparator makes of the chest that is put before it now: it looks where something beside it changes."""
        setblock(a, chest, full)
        step_game(a, 4)
        return block_data(srv, comparator, "OutputSignal")

    setblock(a, comparator, "comparator[facing=north]")
    _cat(a, *on, f"{CAT_STANDS},NoAI:1b", 0.875)
    assert reads() == "1" and opens(chest, 100)         # (floor(1 / 27 * 14) + 1)
    setblock(a, chest, "air")
    _cats_gone(a)
    cat = _cat(a, *on, f"{CAT_HERS},{NO_SPEED},Sitting:1b", 0.875)
    assert reads() == "0" and not opens(chest, 101)
    assert _cat_flags(cat) == CAT_TAME | CAT_SITS, cat.data
    setblock(a, chest, "ender_chest[facing=west]")
    assert opens(chest, 102)
    # ---- a double one, whose left half the comparator is behind: she sits on the right one.
    setblock(a, chest, "air")
    _cats_gone(a)
    full = 'chest[facing=north,type=left]{Items:[{Slot:0b,id:"minecraft:stone",count:64}]}'
    setblock(a, (x + 3, y, z), "chest[facing=north,type=right]")
    assert reads() == "1" and opens(chest, 104)
    setblock(a, chest, "air")
    setblock(a, (x + 3, y, z), "chest[facing=north,type=right]")
    _cat(a, on[0] + 1, on[1], f"{CAT_HERS},{NO_SPEED},Sitting:1b", 0.875)
    assert reads() == "0" and not opens(chest, 105)
    for pos in (chest, (x + 3, y, z), comparator):
        setblock(a, pos, "air")
    _cats_gone(a)

    # ---- by itself: the first look of the goal finds the chest, and it goes there and sits.
    setblock(a, chest, "chest[facing=west]")
    cat = _cat(a, 2, 3, f'{CAT_HERS},Tags:["c"]')
    assert _until(a, lambda: _cat_flags(cat) & CAT_SITS, 400) is not None, (cat.pos, _running(a, cat))
    assert "CatSitOnBlockGoal" in _running(a, cat) and _cat_tag(a, "c", "Sitting") == "0b", _running(a, cat)
    assert not opens(chest, 103)
    setblock(a, chest, "air")
    assert _until(a, lambda: not _cat_flags(cat) & CAT_SITS, 4) is not None, (cat.data, _running(a, cat))


@test()
def cat_lies_down_on_a_bed(srv: Server):
    """Hers finds a bed that is two blocks over the floor it is on and lies there (CatLieOnBlockGoal), which is shown, and purrs every
    five ticks - until it is told to sit. A stray does not. On a bed that stands on its own floor it only sits: the goal looks two to
    five blocks over it and three to seven under it (verticalSearchStart: -2, from which the search never comes to nought)."""
    a = monster_start(srv)
    x, y, z = (math.floor(v) for v in SPAWN)
    row = z + 1
    setblock(a, (x + 3, y, row), "red_bed[facing=west]")
    setblock(a, (x + 2, y, row), "red_bed[facing=west,part=head]")
    cat = _cat(a, 7, 1, CAT_HERS)
    sat = False
    for _ in range(300):
        step_game(a, 1)
        assert not _cat_shows(cat, "kIsLying") and "CatLieOnBlockGoal" not in _running(a, cat), (cat.pos, _running(a, cat))
        sat = sat or bool(_cat_flags(cat) & CAT_SITS)
    assert sat, (cat.pos, _running(a, cat))
    _cats_gone(a)
    for px in (x + 3, x + 2):
        setblock(a, (px, y, row), "air")
    # A step, one of two blocks, and the bed behind it.
    run_command(a, f"fill {x + 5} {y} {row} {x + 5} {y} {row} stone")
    run_command(a, f"fill {x + 4} {y} {row} {x + 4} {y + 1} {row} stone")
    setblock(a, (x + 3, y + 2, row), "red_bed[facing=west]")
    setblock(a, (x + 2, y + 2, row), "red_bed[facing=west,part=head]")
    stray = _cat(a, 7, 1, CAT_STANDS)
    step_game(a, 100)
    assert not _cat_shows(stray, "kIsLying") and "CatLieOnBlockGoal" not in _running(a, stray), _running(a, stray)
    _cats_gone(a)
    cat = _cat(a, 7, 1, CAT_HERS)
    assert _until(a, lambda: _cat_shows(cat, "kIsLying"), 400) is not None, (cat.pos, _running(a, cat))
    assert "CatLieOnBlockGoal" in _running(a, cat), _running(a, cat)
    mark = len(a.sounds)
    step_game(a, 20)
    purrs = [s for s in a.sounds[mark:] if s[0] == mc.SOUND["kEntityCatPurr"]]
    # "0.6f + 0.4f * (nextFloat() - nextFloat())", and always as high.
    assert len(purrs) == 4 and all(0.2 <= s[3] <= 1.0 and s[4] == 1.0 for s in purrs), purrs
    _use_on(a, cat, None)
    step_game(a, 3)
    assert not _cat_shows(cat, "kIsLying") and _cat_flags(cat) == CAT_TAME | CAT_SITS, cat.data


@test()
def cat_brings_something_in_the_morning(srv: Server):
    """Hers comes to her bed while she sleeps (CatRelaxOnOwnerGoal), is at ease, and lies. When she rises in the morning it brings her
    something, seven times in ten - and never when she rises in the night."""
    a = monster_start(srv)
    x, y, z = (math.floor(v) for v in SPAWN)
    run_command(a, "gamerule minecraft:players_sleeping_percentage 101")     # (nobody sleeps the night away)
    foot = (x + 2, y, z + 1)
    setblock(a, foot, "red_bed[facing=south]")
    setblock(a, (x + 2, y, z + 2), "red_bed[facing=south,part=head]")
    seq = [200]

    def sleeps() -> None:
        seq[0] += 1
        click(a, foot, 1, seq=seq[0], cursor=(0.5, 0.5, 0.5))
        collect(a, 4, teleports=[])
        assert a.own_data[D_POSE] == (POSE_T, mc.POSE["kSleeping"]), a.own_data

    def beside_her():
        """A cat of hers that lies by her."""
        _cats_gone(a)
        cat, eased = _cat(a, 5, 1, CAT_HERS), False
        for _ in range(400):
            step_game(a, 1)
            eased = eased or bool(_cat_shows(cat, "kRelaxStateOne"))
            if eased and _cat_shows(cat, "kIsLying") and not _cat_shows(cat, "kRelaxStateOne"):
                break
        else:
            raise AssertionError((cat.pos, cat.data, _running(a, cat)))
        assert "CatRelaxOnOwnerGoal" in _running(a, cat), _running(a, cat)
        return cat

    def brought() -> set:
        return {e.data[D_ITEM][1][0] for e in of_type(a, "kItem").values()}

    # ---- in the night: she gets up (ServerboundPlayerCommandPacket.Action.STOP_SLEEPING)
    sleeps()
    for _ in range(3):
        cat = beside_her()
        run_command(a, "tick step 20", ticks=1)
        a.send("player_command", varint(a.entity_id) + varint(0) + varint(0))
        collect(a, 30, teleports=[])
        assert not _cat_shows(cat, "kRelaxStateOne") and not brought(), (cat.data, brought())
        sleeps()
    # ---- in the morning. (Nothing in twelve: one time in two million - and some more, for what falls at her feet she has before it is seen.)
    for _ in range(12):
        beside_her()
        run_command(a, "tick step 20", ticks=1)
        run_command(a, "time set 100", ticks=20)
        collect(a, 10, teleports=[])
        assert a.own_data[D_POSE] == (POSE_T, mc.POSE["kStanding"]), a.own_data
        if brought():
            break
        run_command(a, "time set 18000")
        step_game(a, 2)
        sleeps()
    assert len(brought()) == 1 and brought() <= CAT_GIFTS, brought()


@test()
def cat_begs_and_hunts(srv: Server):
    """A stray that is held a fish asks for it, every hundredth tick of its own (Cat.tick). It is after rabbits; hers is not
    (NonTameRandomTargetGoal)."""
    a = monster_start(srv)
    look(a, 0, 0)
    give(a, 36, I["kCod"])
    hold(a, 0)
    settle(a)
    cat = _cat(a, 2, 1, CAT_STANDS)
    mark = len(a.sounds)
    assert _until(a, lambda: "CatTemptGoal" in _running(a, cat), 20) is not None, _running(a, cat)
    step_game(a, 100)
    begs = [s[3:] for s in a.sounds[mark:] if s[0] == mc.SOUND["kEntityCatBegForFood"]]
    assert begs == [(1.0, 1.0)], a.sounds[mark:]
    hold(a, 8)
    _cats_gone(a)
    hunts = lambda e: "OcelotAttackGoal" in _running(a, e)      # noqa: E731
    _mob(a, "kRabbit", f"summon rabbit {SPAWN[0] + 9} {SPAWN[1]} {SPAWN[2]} {{{CAT_STANDS}}}")
    hers = _cat(a, 5, 1, f"{CAT_HERS},{NO_SPEED}")
    assert _until(a, lambda: hunts(hers), 100) is None, _running(a, hers)
    stray = _cat(a, 5, -1, CAT_STANDS)
    assert _until(a, lambda: hunts(stray), 200) is not None, _running(a, stray)       # (one look in five)


@test()
def cat_has_kittens(srv: Server):
    """Two of hers that are in love have a kitten that is hers too, its collar of what theirs make together (Cat.getBreedOffspring); a
    stray is nobody's match (Cat.canMate)."""
    a = monster_start(srv)
    love = f"{CAT_HERS},InLove:600"
    _cat(a, 5, 0, f'{love},CollarColor:14b,variant:"minecraft:siamese",Tags:["one"]')
    _cat(a, 6.2, 0, f'{love},CollarColor:4b,variant:"minecraft:siamese",Tags:["two"]')
    known = set(of_type(a, "kCat"))
    assert _until(a, lambda: set(of_type(a, "kCat")) - known, 300) is not None
    (kitten,) = set(of_type(a, "kCat")) - known
    who = "@e[type=cat,tag=!one,tag=!two,limit=1]"
    assert _entity_tag(a, who, "CollarColor") == "1b" and _entity_tag(a, who, "variant") == '"minecraft:siamese"', a.entities[kitten].data
    assert int(_entity_tag(a, who, "Age")) < 0
    assert _cat_shows(a.entities[kitten], "kOwneruuid", None) == mc.offline_uuid("Alice"), a.entities[kitten].data
    _cats_gone(a)
    for more in (f"{love},{NO_SPEED}", f"{CAT_STANDS},InLove:600"):       # (hers and a stray; two strays)
        one = _cat(a, 5, 0, more)
        _cat(a, 6.2, 0, f"{CAT_STANDS},InLove:600")
        known = set(of_type(a, "kCat"))
        assert _until(a, lambda: "BreedGoal" in _running(a, one), 70) is None and set(of_type(a, "kCat")) == known, more
        _cats_gone(a)


@test()
def cat_is_what_its_egg_says_wherever_it_goes(srv: Server):
    """An egg makes the cat its components say (Cat.applyImplicitComponents); and what a cat is goes with it into another dimension. One
    that is made with nothing said of it is any of ten, and a black one among them under a full moon alone (cat_variant)."""
    a = monster_start(srv)
    x, y, z = SPAWN
    run_command(a, 'give @s cat_spawn_egg[cat/variant="persian",cat/sound_variant="royal",cat/collar="lime"]')
    egg = next(i for i, stack in enumerate(server_menu(a)[36:45]) if stack and stack[0] == I["kCatSpawnEgg"])
    hold(a, egg)
    click(a, (math.floor(x) + 2, math.floor(y) - 1, math.floor(z)), 1, seq=300)
    collect(a)
    assert [_entity_tag(a, "@e[type=cat,limit=1]", path) for path in ("variant", "sound_variant", "CollarColor")] == \
        ['"minecraft:persian"', '"minecraft:royal"', "5b"]
    _cats_gone(a)

    names = list(mc.load_registry("cat_variant"))
    black = names.index("minecraft:all_black")

    def kinds() -> list:
        """Of a hundred that are made so."""
        said = _ask_all(a, [f"summon cat {x + 2 + i % 10 / 2} {y} {z + i // 10 / 2}" for i in range(100)])
        assert all(m["translate"] == "commands.summon.success" for m in said), said
        settle(a)
        made = [_cat_shows(e, "kVariant", names.index("minecraft:black")) for e in of_type(a, "kCat").values()]
        assert len(made) == 100
        _cats_gone(a)
        return made
    full = kinds()              # (the first night: DimensionType.MOON_BRIGHTNESS_PER_PHASE[0])
    assert black in full, full      # (none of a hundred: one time in fourteen thousand)
    run_command(a, "time set 42000")
    less = kinds()
    assert black not in less and len(set(less)) >= 7, less

    # ---- to the end, and what it is there
    _cat(a, 2, 1.2, f'{CAT_HERS},{NO_SPEED},Sitting:1b,CollarColor:3b,variant:"minecraft:jellie",sound_variant:"minecraft:royal",Tags:["k"]')
    paths = ("Owner", "Sitting", "CollarColor", "variant", "sound_variant", "Health")
    was = [_cat_tag(a, "k", path) for path in paths]
    run_command(a, "tick unfreeze")
    cross_over(a, "execute in minecraft:the_end run tp @s 8.5 70 8.5")
    run_command(a, "fill 4 69 4 12 69 12 stone")
    reaches(a, "execute in minecraft:the_end run tp @e[tag=k] 10.5 70 8.5")
    pass_ticks((a,), lambda _: of_type(a, "kCat"))
    # (A selector goes over all three dimensions: what it finds is said some loops later.)
    assert [shown(reaches(a, f"data get entity @e[tag=k,limit=1] {path}")[0]["with"][-1]) for path in paths] == was, was


@test()
def cat_of_a_witchs_hut_is_black():
    """Whoever is made a cat in a piece of a swamp hut is black, whatever the moon (cat_variant/all_black: #cats_spawn_as_black, before
    the others) - and not in the box around it, beside its pieces. The chunk is told of the boxes while the server is away."""
    cx, cz = 2, 0
    hut = (("swamp_hut", False, (0, 2, 0), (15, 9, 7)), ("swamp_hut", True, (0, 2, 0), (15, 9, 15)))
    hut = tuple((name, whole, (x0, -60 + y0, z0), (x1, -60 + y1, z1)) for name, whole, (x0, y0, z0), (x1, y1, z1) in hut)
    world = tempfile.mkdtemp(prefix="world-hut-")
    srv = None
    try:
        srv = Server(EXE, world=world)
        a = srv.client()
        join(a, "Alice", view=4)
        a.send("player_loaded")
        settle(a)
        make_op(srv, a, "Alice")
        setblock(a, (cx * 16 + 1, -61, cz * 16 + 1), "stone")
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        rewrite_chunk(world, cx, cz, with_structure_boxes(*hut))

        srv = Server(EXE, world=world)
        a = srv.client()
        join(a, "Carol", view=4)
        a.send("player_loaded")
        settle(a)
        make_op(srv, a, "Carol")
        assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
        run_command(a, "time set 42000")
        names = list(mc.load_registry("cat_variant"))
        made = {}
        for where, dz in (("in it", 0.5), ("beside it", 8.5)):
            known = set(of_type(a, "kCat"))
            _ask_all(a, [f"summon cat {cx * 16 + 0.5 + i % 16} -58 {cz * 16 + dz + i // 16}" for i in range(20)])
            settle(a)
            made[where] = {names[_cat_shows(e, "kVariant", names.index("minecraft:black"))] for i, e in of_type(a, "kCat").items() if i not in known}
        assert made["in it"] == {"minecraft:all_black"} and "minecraft:all_black" not in made["beside it"], made
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def ocelot_trusts_who_feeds_it(srv: Server):
    """An ocelot comes for a fish, and is scared off by whoever holds it and turns (TemptGoal.canContinueToUse) - for five seconds, and for
    as long as they look elsewhere than they did when it first came. What is fed to it as it comes, from less than three blocks off,
    has it trust one time in three (hearts, or smoke): it keeps away from nobody any more, which is kept. From further off a fish
    is only a fish."""
    a = monster_start(srv)
    look(a, 0, 0)
    give(a, 36, I["kCod"], 64)
    hold(a, 0)
    settle(a)
    one = _mob(a, "kOcelot", f'summon ocelot {SPAWN[0] + 2} {SPAWN[1]} {SPAWN[2] + 0.5} {{{CAT_STANDS},Tags:["o"]}}')
    comes = lambda: "OcelotTemptGoal" in _running(a, one)        # noqa: E731
    assert _until(a, comes, 10) is not None, _running(a, one)
    assert _goals_told(a, one) == OCELOT_GOALS, _goals_told(a, one)
    step_game(a, 20)
    assert comes(), _running(a, one)
    look(a, 4, 0)       # (five degrees are not too many)
    settle(a)
    step_game(a, 4)
    assert comes(), _running(a, one)
    look(a, 40, 0)
    settle(a)
    assert _until(a, lambda: not comes(), 4) is not None, _running(a, one)
    look(a, 4, 0)
    settle(a)
    # "calmDown = reducedTickDelay(100)": fifty of its looks, one in two ticks.
    assert (when := _until(a, comes, 120)) is not None and when >= 98, (when, _running(a, one))

    trusts = lambda e: e.data.get(OCELOT_SHOWN["kTrusting"], (None, False))[1]        # noqa: E731
    for given in range(61):
        assert given < 60
        mark = len(a.entity_log)
        _use_on(a, one, None)
        got = _events_of(a, one, mark)
        assert got in ([40], [41]), got
        if got == [41]:
            break
        assert not trusts(one), one.data
    step_game(a, 2)
    assert trusts(one) and _goals_told(a, one) == OCELOT_GOALS[:-1], (one.data, _goals_told(a, one))
    assert _entity_tag(a, "@e[tag=o,limit=1]", "Trusting") == "1b"
    mark = len(a.entity_log)
    _use_on(a, one, None)       # (Animal.mobInteract)
    assert _events_of(a, one, mark) == [18], a.entity_log[mark:]

    far = _mob(a, "kOcelot", f'summon ocelot {SPAWN[0]} {SPAWN[1]} {SPAWN[2] + 3.1} {{{CAT_STANDS}}}')
    assert _until(a, lambda: "OcelotTemptGoal" in _running(a, far), 10) is not None, _running(a, far)
    mark = len(a.entity_log)
    _use_on(a, far, None)
    assert _events_of(a, far, mark) == [18] and not trusts(far), a.entity_log[mark:]


@test()
def ocelot_stalks_a_chicken(srv: Server):
    """An ocelot goes for a chicken on its belly - its pose, by which its client draws it - and runs or leaps the last four blocks (OcelotAttackGoal,
    Ocelot.customServerAiStep). While it stalks redstone ore does not light under it and a sculk sensor it goes by does not hear it
    (isSteppingCarefully), and where it runs both do."""
    a = monster_start(srv)
    x, y, z = SPAWN
    # (It stays when it is hit: thrown a block and a half from the ocelot it would be out of its reach and too near to be walked to.)
    stays = '{id:"minecraft:knockback_resistance",base:1d}'
    chicken = _mob(a, "kChicken", f"summon chicken {x + 13} {y} {z} {{attributes:[{NO_SPEED_ATTRIBUTE},{stays}],OnGround:1b}}")
    ocelot = _mob(a, "kOcelot", f'summon ocelot {x + 2} {y} {z} {{OnGround:1b}}')
    # One look in five finds it. (It may stroll first: it is put back.)
    assert _until(a, lambda: "OcelotAttackGoal" in _running(a, ocelot), 200) is not None, _running(a, ocelot)
    run_command(a, f"tp @e[type=ocelot,limit=1] {x + 2} {y} {z}")
    assert _until(a, lambda: ocelot.data.get(D_POSE, (POSE_T, 0))[1] == mc.POSE["kCrouching"], 4) is not None, ocelot.data
    bx, by, bz = math.floor(x), math.floor(y), math.floor(z)
    run_command(a, f"fill {bx + 1} {by - 1} {bz - 6} {bx + 12} {by - 1} {bz + 6} redstone_ore")
    ear = (bx + 7, by, bz + 3)
    setblock(a, ear, "sculk_sensor")
    unlit = mc.BLOCK["kRedstoneOre"]
    lit, ran, heard = set(), False, False
    for _ in range(400):
        told = step_game(a, 1)
        # (Or it leaps, once in five looks from four blocks off: LeapAtTargetGoal. Where it comes down is heard as well.)
        ran = ran or bool(ocelot.data.get(D_FLAGS, (BYTE, 0))[1] & 0x08) or ocelot.pos[1] > y
        lit |= {pos for pos, state in told.items() if pos[1] == by - 1 and state == unlit - 1}
        if ear in told and not heard:       # (its phase: active)
            assert ran, "heard while it stalked"
            heard = True
        if chicken.id not in a.entities:
            break
    assert chicken.id not in a.entities and ran and heard, (ocelot.pos, ocelot.data, heard)
    # (It begins to run four blocks off its middle, and lights what is under its own.)
    far = {pos for pos in lit if math.hypot(pos[0] + 0.5 - (x + 13), pos[2] + 0.5 - z) > 5}
    assert lit and not far, lit


@test()
def cats_go_where_nobody_is(srv: Server):
    """A stray and an ocelot are gone when everybody is far off (Mob.checkDespawn) - once they are two minutes old, and not before; one that
    is somebody's stays, and so does an ocelot that trusts (removeWhenFarAway)."""
    a = monster_start(srv)
    x, y, z = SPAWN
    who = {tag: _mob(a, kind, f'summon {kind[1:].lower()} {x + 3} {y} {z + 2 * i} {{{more},Tags:["{tag}"]}}') for i, (tag, kind, more) in
           enumerate((("stray", "kCat", CAT_STANDS), ("hers", "kCat", f"{CAT_HERS},{NO_SPEED}"),
                      ("shy", "kOcelot", CAT_STANDS), ("trusts", "kOcelot", f"{CAT_STANDS},Trusting:1b")))}
    here = lambda: {tag for tag, e in who.items() if e.id in a.entities}      # noqa: E731
    run_command(a, f"tp @s {x} {y + 150} {z}")      # (a hundred and twenty-eight are too many; the chunks are the same)
    step_game(a, 20)
    assert here() == set(who), here()
    run_command(a, f"tp @s {x} {y} {z}")
    sprint(srv, a, 2400)
    step_game(a, 4)
    assert here() == set(who), here()
    run_command(a, f"tp @s {x} {y + 150} {z}")
    step_game(a, 4)
    assert here() == {"hers", "trusts"}, here()
