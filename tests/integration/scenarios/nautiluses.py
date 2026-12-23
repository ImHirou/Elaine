# SPDX-License-Identifier: GPL-3.0-or-later
# A nautilus and a zombie nautilus (src/server/mobs/mob_nautilus.cpp): how one is tamed, fed, bred and dressed, its screen, who rides
# it and what that gives them, its dash, whom it charges at, its home. The numbers are AbstractNautilus's, NautilusAi's and
# ChargeAttack's of the 26.3 jar; what a vanilla server shows of the same is tools/vanilla/mob_steps/nautiluses.py.

NAUTILUS_DASH = mc._constants("entities.hpp", "abstract_nautilus")["kDash"]
NAUTILUS_FLAGS, NAUTILUS_OWNER = (mc._constants("entities.hpp", "tamable_animal")[key] for key in ("kFlags", "kOwneruuid"))
NAUTILUS_TAME = 4               # TamableAnimal.setTame: a bit of its flags
NAUTILUS_SMOKE, NAUTILUS_HEARTS, NAUTILUS_LOVES = 6, 7, 18     # its entity events
NAUTILUS_ARMOR = 'body:{id:"minecraft:iron_nautilus_armor",count:1}'
NAUTILUS_SADDLE = 'saddle:{id:"minecraft:saddle",count:1}'


def _nautilus_pool(a: Client, x1: int = 11, z1: int = 5, x2: int = 17, z2: int = 11, deep: int = 3) -> None:
    """Water so many blocks deep on the grass, in a box of glass, and a lid of it on top."""
    run_command(a, f"fill {x1 - 1} -60 {z1 - 1} {x2 + 1} {-60 + deep} {z2 + 1} glass")
    run_command(a, f"fill {x1} -60 {z1} {x2} {-61 + deep} {z2} water")


def _nautilus_of(name: str = "Alice") -> str:
    return "Owner:[I;%d,%d,%d,%d]" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(name)))


def _nautilus(a: Client, tag: str, at: tuple, more: str = "", kind: str = "nautilus") -> object:
    """One that swims nowhere by itself, unless its tag gives it a speed."""
    speed = "" if "attributes" in more else NO_SPEED + ","
    return _mob(a, "kNautilus" if kind == "nautilus" else "kZombieNautilus",
                f"summon {kind} {at[0]} {at[1]} {at[2]} {{{speed}{more}{',' if more else ''}Tags:[\"{tag}\"]}}")


def _nautilus_tag(a: Client, tag: str, path: str) -> str | None:
    """What its tag says under `path`; None: it says nothing of that."""
    said = run_command(a, f"data get entity @e[tag={tag},limit=1] {path}")["said"][0]
    return shown(said["with"][-1]) if said.get("translate") == "commands.data.entity.query" else None


def _nautilus_is_tame(e) -> bool:
    return bool(e.data.get(NAUTILUS_FLAGS, (BYTE, 0))[1] & NAUTILUS_TAME)


def _nautilus_heard(c: Client, mark: int, *names: str) -> list:
    """Of these sounds, those that were heard since: their names, in order."""
    known = {mc.SOUND[name]: name for name in names}
    return [known[s[0]] for s in c.sounds[mark:] if s[0] in known]


def _nautilus_fed(a: Client, e) -> tuple:
    """A click with what is in the hand: what the hand holds behind it, the entity events it was answered with, what of them all was
    heard to eat."""
    mark, sounds = len(a.entity_log), len(a.sounds)
    a.send("interact", mc.interact(e.id))
    settle(a)
    eats = _nautilus_heard(a, sounds, "kEntityNautilusEat", "kEntityBabyNautilusEat", "kEntityZombieNautilusEat")
    return server_menu(a)[36], _events_of(a, e, mark), eats


def _nautilus_gone(a: Client) -> None:
    """Whoever is no player is gone, and what they left."""
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)
    run_command(a, "kill @e[type=!player]")
    step_game(a, 1)


@test()
def test_nautilus_is_tamed_by_a_pufferfish(srv: Server):
    """AbstractNautilus.mobInteract, tryToTame: a pufferfish is what tames one - one time in three, hearts; smoke else -, out of a
    bucket too, which stays with its water. Another fish does nothing for a wild one that is grown, and nobody gets on it. A young one
    is fed with it, and is nobody's. And whoever was touched stays (interact: setPersistenceRequired)."""
    a = brain_start(srv)
    _nautilus_pool(a)
    wild = _nautilus(a, "wild", (13.5, -59.5, 6.5))
    second = _nautilus(a, "second", (13.5, -59.5, 9.5))
    baby = _nautilus(a, "baby", (12.0, -59.5, 8.0), "Age:-24000")
    zombie = _nautilus(a, "zombie", (12.5, -59.5, 10.5), kind="zombie_nautilus")
    change_mode(a, "gamemode survival")
    hold(a, 0)
    assert [_nautilus_tag(a, tag, "PersistenceRequired") for tag in ("wild", "zombie")] == ["0b", "0b"]
    run_command(a, "give @s cod 2")
    assert _nautilus_fed(a, wild) == (plain("kCod", 2), [], []) and _nautilus_tag(a, "wild", "InLove") == "0"
    run_command(a, "clear @s")
    a.send("interact", mc.interact(wild.id))
    collect(a, 4, teleports=[])
    assert a.rides() is None and not wild.passengers, "nobody sits on one that is nobody's"
    assert [_nautilus_tag(a, tag, "PersistenceRequired") for tag in ("wild", "zombie")] == ["1b", "0b"]

    # (nextInt(3) == 0: that it is still nobody's after sixty-four is one time in 185 billion.)
    run_command(a, "give @s pufferfish 64")
    for left in range(63, -1, -1):
        held, events, eats = _nautilus_fed(a, wild)
        assert held == (plain("kPufferfish", left) if left else None) and eats == ["kEntityNautilusEat"], (left, held, eats)
        assert events in ([NAUTILUS_SMOKE], [NAUTILUS_HEARTS]), events
        assert _nautilus_is_tame(wild) == (events == [NAUTILUS_HEARTS]), wild.data
        if events == [NAUTILUS_HEARTS]:
            break
    alice = "[I; %d, %d, %d, %d]" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid("Alice")))
    assert _nautilus_is_tame(wild) and wild.data[NAUTILUS_OWNER][1] is not None and _nautilus_tag(a, "wild", "Owner") == alice, wild.data

    run_command(a, "clear @s")
    run_command(a, "give @s pufferfish_bucket")
    held, events, eats = _nautilus_fed(a, second)
    assert held == plain("kWaterBucket") and len(events) == 1 and events[0] in (NAUTILUS_SMOKE, NAUTILUS_HEARTS), (held, events)
    assert eats == ["kEntityNautilusEat"], eats

    # (Animal.mobInteract: a tenth of what is left of its twenty minutes, in whole seconds.)
    run_command(a, "clear @s")
    run_command(a, "give @s pufferfish 3")
    assert _nautilus_fed(a, baby) == (plain("kPufferfish", 2), [], ["kEntityBabyNautilusEat"])
    assert _nautilus_tag(a, "baby", "Age") == "-21600" and _nautilus_tag(a, "baby", "Owner") is None and not _nautilus_is_tame(baby)
    held, events, eats = _nautilus_fed(a, zombie)
    assert held == plain("kPufferfish", 1) and eats == ["kEntityZombieNautilusEat"], (held, eats)
    assert events in ([NAUTILUS_SMOKE], [NAUTILUS_HEARTS]) and _nautilus_is_tame(zombie) == (events == [NAUTILUS_HEARTS]), events


@test()
def test_nautilus_that_is_tame_mends_by_its_food_and_loves(srv: Server):
    """TamableAnimal.feed(player, hand, stack, 2.0f, 1.0f): every point a fish is worth is two of its fifteen - of a fish in a bucket,
    which nobody could eat, as well, and the bucket stays with its water -, and one where a stack says that it is no food. One that is
    whole falls in love for it (Animal's). Two of a kind have a young one, which is their owner's; an egg used on one makes one that is
    too, and none of a zombie nautilus, which has no young."""
    a = brain_start(srv)
    _nautilus_pool(a)
    hers = _nautilus_of("Alice")
    ill = _nautilus(a, "ill", (13.5, -59.5, 8.0), f"{hers},Health:2f")
    change_mode(a, "gamemode survival")
    hold(a, 0)
    health = lambda: _nautilus_tag(a, "ill", "Health")          # noqa: E731
    for given, held, after in (("cod", None, "6.0f"), ("cod_bucket", plain("kWaterBucket"), "10.0f"), ("pufferfish_bucket", plain("kWaterBucket"), "12.0f"),
                               ("cod[!food]", None, "13.0f"), ("cooked_salmon", None, "15.0f")):
        run_command(a, "clear @s")
        run_command(a, f"give @s {given}")
        assert _nautilus_fed(a, ill) == (held, [], ["kEntityNautilusEat"]), given
        assert health() == after, (given, health())
    run_command(a, "clear @s")
    run_command(a, "give @s tropical_fish_bucket")
    assert _nautilus_fed(a, ill) == (plain("kWaterBucket"), [NAUTILUS_LOVES], ["kEntityNautilusEat"])
    assert _nautilus_tag(a, "ill", "InLove") == "600"

    # The egg of its kind, on one that is hers, on one that is nobody's, and on what has no young (nobody's: she would sit on hers).
    change_mode(a, "gamemode creative")
    run_command(a, "clear @s")
    wild = _nautilus(a, "wild", (15.5, -59.5, 6.5))
    zombie = _nautilus(a, "zombie", (15.5, -59.5, 9.5), kind="zombie_nautilus")
    born = lambda: [e for e in of_type(a, "kNautilus").values() if e.id not in (ill.id, wild.id)]       # noqa: E731
    for parent, tame in ((ill, True), (wild, False)):
        known = {e.id for e in born()}
        _use_on(a, parent, I["kNautilusSpawnEgg"])
        (young,) = [e for e in born() if e.id not in known]
        assert young.data[mc.AGEABLE_DATA["kBaby"]] == (BOOL, True) and _nautilus_is_tame(young) == tame, young.data
        assert (young.data.get(NAUTILUS_OWNER) == ill.data[NAUTILUS_OWNER]) == tame, (young.data, ill.data)
    _use_on(a, zombie, I["kZombieNautilusSpawnEgg"])
    assert len(of_type(a, "kZombieNautilus")) == 1, "a zombie nautilus has a young one"
    _nautilus_gone(a)

    # Two that love each other (AnimalMakeLove: they go to each other, and it is there 60 to 109 ticks after they found each other).
    run_command(a, "clear @s")
    swims = 'attributes:[{id:"minecraft:movement_speed",base:1d}]'
    pair = [_nautilus(a, tag, (at, -59.5, 8.0), f"{hers},InLove:600,{swims}") for tag, at in (("one", 12.0), ("two", 16.5))]
    young = []
    for _ in range(40):
        step_game(a, 10)
        young = [e for e in of_type(a, "kNautilus").values() if e not in pair]
        if young:
            break
    assert len(young) == 1, [_brain(a, e) for e in pair]
    assert young[0].data[mc.AGEABLE_DATA["kBaby"]] == (BOOL, True) and _nautilus_is_tame(young[0]), young[0].data
    assert young[0].data[NAUTILUS_OWNER] == pair[0].data[NAUTILUS_OWNER], (young[0].data, pair[0].data)
    assert int(_nautilus_tag(a, "one", "Age")) > 5900 and _nautilus_tag(a, "one", "InLove") == "0"


@test()
def test_nautilus_wears_what_it_is_given(srv: Server):
    """canUseSlot: a saddle and an armor go onto one that is tame and grown, by anybody's hand (Equippable.equipOnTarget) or a
    dispenser's, and onto no other; a saddle is heard as it is where its eyes are (getEquipSound). What is not made for it, and what it
    has already, has whoever clicks sit on it. Shears take one after the other off again, of who carries nobody."""
    a = brain_start(srv)
    x, y, z = SPAWN
    SADDLE, BODY = mc.EQUIPMENT_SLOT["kSaddle"], mc.EQUIPMENT_SLOT["kBody"]
    PUT_ON = ("kItemNautilusSaddleEquip", "kItemNautilusSaddleUnderwaterEquip", "kItemArmorEquipNautilus", "kItemArmorUnequipNautilus",
              "kItemSaddleUnequip")
    _nautilus_pool(a)
    theirs = _nautilus_of("Bob")
    land = _nautilus(a, "land", (x + 1.0, y, z - 3.0), theirs)
    sea = _nautilus(a, "sea", (12.5, -59.5, 8.0), theirs)
    wild = _nautilus(a, "wild", (x - 2.0, y, z - 2.0))
    baby = _nautilus(a, "baby", (x - 2.0, y, z), f"{theirs},Age:-24000")
    step_game(a, 3)         # (what is put on one that has had no tick yet nobody hears - and that its eyes are under water it knows a tick later)
    change_mode(a, "gamemode survival")

    def clicks(e, item: str | None) -> list:
        """A click with one of `item`: what was heard of what is put on and taken off."""
        run_command(a, "clear @s")
        if item:
            run_command(a, f"give @s {item}")
        mark = len(a.sounds)
        a.send("interact", mc.interact(e.id))
        collect(a, 4, teleports=[])
        step_game(a, 1)
        return _nautilus_heard(a, mark, *PUT_ON)

    hold(a, 0)
    for e in (wild, baby):
        for item in ("saddle", "iron_nautilus_armor"):
            assert clicks(e, item) == [] and not e.equipment and server_menu(a)[36] is not None and a.rides() is None, (item, e.equipment)
    # (LivingEntity.onEquipItem, for the two of them: each is heard once.)
    assert clicks(land, "saddle") == ["kItemNautilusSaddleEquip"] and server_menu(a)[36] is None, a.sounds[-4:]
    assert clicks(sea, "saddle") == ["kItemNautilusSaddleUnderwaterEquip"], a.sounds[-4:]
    assert clicks(land, "iron_nautilus_armor") == ["kItemArmorEquipNautilus"]
    assert land.equipment == {SADDLE: plain("kSaddle"), BODY: plain("kIronNautilusArmor")} and sea.equipment == {SADDLE: plain("kSaddle")}
    # (The attribute_modifiers of that armor: five points, on the body.)
    assert _attribute(a, [land, sea], "armor get") == [5.0, 0.0]

    # An armor that it has already, and a horse's: she sits on it, and has it still.
    for item, e in (("golden_nautilus_armor", land), ("iron_horse_armor", sea)):
        assert clicks(e, item) == [] and a.rides() == e.id and server_menu(a)[36] is not None, (item, a.rides(), e.equipment)
        # ...and nobody's shears take anything of who carries somebody.
        assert clicks(e, "shears") == [], e.equipment
        gets_off(a)
    assert land.equipment[BODY] == plain("kIronNautilusArmor") and BODY not in sea.equipment, (land.equipment, sea.equipment)

    # Shears, by who does not own it: the body before the saddle (EquipmentSlot's order), one a click.
    assert clicks(land, "shears") == ["kItemArmorUnequipNautilus"] and set(land.equipment) == {SADDLE}, land.equipment
    assert clicks(land, "shears") == ["kItemSaddleUnequip"] and not land.equipment, land.equipment
    assert clicks(land, "shears") == [], "there is nothing left to take"
    gets_off(a)             # (...and a click that takes nothing off has her sit on it)
    assert {e.data[D_ITEM][1][0] for e in of_type(a, "kItem").values()} >= {I["kIronNautilusArmor"], I["kSaddle"]}

    # A dispenser: onto the tame one, which is one that stays for it; before the others the thing falls out.
    change_mode(a, "gamemode creative")
    run_command(a, "clear @s")
    _nautilus_gone(a)
    gun, front = (4, -60, 4), (5.5, -60.0, 4.5)
    for kind, more, wears in (("nautilus", theirs, True), ("zombie_nautilus", theirs, True), ("nautilus", "", False),
                              ("nautilus", f"{theirs},Age:-24000", False)):
        e = _nautilus(a, "one", front, more, kind)
        step_game(a, 2)
        for item, slot in (("diamond_nautilus_armor", BODY), ("saddle", SADDLE)):
            setblock(a, (4, -60, 5), "air")
            setblock(a, gun, "air")
            setblock(a, gun, f'dispenser[facing=east]{{Items:[{{Slot:0b,id:"minecraft:{item}",count:1}}]}}')
            setblock(a, (4, -60, 5), "redstone_block")
            step_game(a, 6)
            assert (slot in e.equipment) == wears and bool(of_type(a, "kItem")) == (not wears), (kind, more, item, e.equipment)
        assert _nautilus_tag(a, "one", "PersistenceRequired") == ("1b" if wears else "0b"), (kind, more)
        _nautilus_gone(a)


@test()
def test_nautilus_opens_its_screen(srv: Server):
    """openCustomInventoryScreen, ServerPlayer.openNautilusInventory: who sneaks at a tame one sees what it wears - a horse's screen,
    with two places and no chest -, and so does who sits on it and asks (OPEN_INVENTORY); nobody else as long as somebody does. What
    is put there it wears, for all to see. Of a wild one there is none. It shuts when the nautilus is gone."""
    a, b = brain_start(srv), srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    settle(a, b)
    x, y, z = SPAWN
    SADDLE, BODY = mc.EQUIPMENT_SLOT["kSaddle"], mc.EQUIPMENT_SLOT["kBody"]
    wild = _nautilus(a, "wild", (x + 2.0, y, z + 3.0))
    tame = _nautilus(a, "tame", (x + 2.0, y, z), _nautilus_of("Bob"))
    step_game(a, 1)
    for slot, item, count in ((36, "kSaddle", 1), (37, "kIronNautilusArmor", 1), (38, "kIronHorseArmor", 1), (39, "kCod", 3)):
        give(a, slot, I[item], count)
    hold(a, 4)
    settle(a)
    assert _look_into(a, wild) is None and not wild.passengers, a.window
    window = _look_into(a, tame)
    assert window and (window["mount"], window["columns"], len(window["slots"])) == (tame.id, 0, 38), window
    assert not tame.passengers
    mark = len(a.sounds)
    menu_click(a, 31, 0, QUICK_MOVE)        # (a horse's armor: no place of it takes that)
    settle(a)
    assert a.window["slots"][:2] == [None, None], a.window["slots"][:2]
    for slot in (29, 30):
        menu_click(a, slot, 0, QUICK_MOVE)
    settle(a)
    assert a.window["slots"][:2] == [plain("kSaddle"), plain("kIronNautilusArmor")], a.window["slots"][:2]
    # (ArmorSlot.setByPlayer, and the slot itself: each is heard twice, as a horse's.)
    assert _nautilus_heard(a, mark, "kItemNautilusSaddleEquip", "kItemArmorEquipNautilus") == \
        ["kItemNautilusSaddleEquip"] * 2 + ["kItemArmorEquipNautilus"] * 2, a.sounds[mark:]
    step_game(a, 2)
    settle(b)
    assert b.entities[tame.id].equipment == {SADDLE: plain("kSaddle"), BODY: plain("kIronNautilusArmor")}, b.entities[tame.id].equipment
    close_window(a)

    # Who sits on it asks by a key; whoever stands by may not look into it now.
    assert gets_on(a, tame)
    settle(b)
    hold(b, 0)
    assert _look_into(b, b.entities[tame.id]) is None and b.entities[tame.id].passengers == [a.entity_id], b.window
    a.send("player_command", varint(a.entity_id) + varint(OPEN_INVENTORY) + varint(0))
    settle(a)
    assert a.window and a.window["mount"] == tame.id, a.window
    close_window(a)
    gets_off(a)

    assert _look_into(a, tame)
    run_command(a, "tp @e[tag=tame] ~ -300 ~")      # (out of the world it is hurt until it is no more)
    until(a, lambda _: step_game(a, 5) is not None and tame.id not in a.entities, ticks=200)
    settle(a)
    assert a.window is None, a.window


@test()
def test_nautilus_carries_who_steers_it_by_its_saddle(srv: Server):
    """AbstractNautilus.tickRidden: with a saddle on, who sits in front has it turn - by half of what is left of the way in every tick,
    and half as far up or down as they look -, and it goes where their client takes it, in water too, however fast. Without one they are
    only carried. In front one breathes under water (applyEffects: BREATH_OF_THE_NAUTILUS, three seconds of it), and no more of it once
    they are off."""
    a, b = riding_start(srv, "Bob")
    _nautilus_pool(a, 11, 4, 21, 12, 5)         # (deep enough for her eyes to be in it as she sits there)
    BREATH, AIR = mc.EFFECT["kBreathOfTheNautilus"], mc.DATA["kAirSupply"]
    hers = _nautilus_of("Alice")
    one = _nautilus(a, "one", (13.0, -59.0, 8.0), f"{hers},Rotation:[-90f,0f],equipment:{{{NAUTILUS_SADDLE}}}")
    change_mode(a, "gamemode survival")
    settle(b)
    hold(a, 1)
    assert gets_on(a, one) and one.passengers == [a.entity_id]
    settle(b)
    seen = b.entities[one.id]
    # A right angle: what is left of it is halved with every tick, and it is told with every third at the least - so of 45, 22.5 and 11.25
    # degrees one is the first that is told (a horse is there at once), and after ten ticks a tenth of a degree is left.
    mark = len(b.entity_log)
    a.send("move_player_rot", struct.pack(">ffB", 0.0, 40.0, 0))
    collect(a, 14, teleports=[])
    settle(b)
    heads = [what * 360 / 256 for name, eid, what in b.entity_log[mark:] if (name, eid) == ("rotate_head", one.id)]
    assert heads and -50.0 < heads[0] < -10.0 and abs(heads[-1]) < 1.5, heads
    assert abs(seen.yaw) < 1.5 and abs(seen.pitch - 20.0) < 1.5, (seen.yaw, seen.pitch)

    # Under water, three quarters of a block a tick - its dash is faster than it swims -, and nothing has it back.
    backs = len(a.vehicle_moves)
    for i in range(1, 9):
        a.send("move_vehicle", mc.move_vehicle(13.0 + 0.75 * i, -59.0, 8.0, 0.0, 20.0, False))
        collect(a, 1, teleports=[])
    settle(b)
    assert a.vehicle_moves[backs:] == [] and math.dist(seen.pos, (19.0, -59.0, 8.0)) < 1e-3, (a.vehicle_moves[backs:], seen.pos)

    # (MobEffectInstance(BREATH_OF_THE_NAUTILUS, 60, 0, true, true, true): ambient, seen, with its icon - 1, 2, 4; 8 is a client's to
    # fade in what is new.)
    breath = lambda: a.effects.get(a.entity_id, {}).get(BREATH)          # noqa: E731
    air = lambda: a.own_data.get(AIR, (INT, 300))[1]                     # noqa: E731
    assert breath() and (breath()[0], breath()[2] & 7) == (0, 7) and 0 < breath()[1] <= 60, a.effects
    # Ninety ticks: more than the sixty she was given as she sat down, and as many points of air as she would have lost by now.
    collect(a, 90, teleports=[])
    assert breath() and air() > 290 and a.health == 20.0, (a.effects, air(), a.health)
    gets_off(a)
    run_command(a, "tp @s 19.5 -60 10.5")       # (wherever she was put, to the bottom)
    assert loops_until(a, lambda: breath() is None, 64) is not None, a.effects
    collect(a, 20, teleports=[])
    assert air() < 295, air()

    # No saddle: it turns with nobody, and what her client says of it nobody hears. She breathes all the same.
    run_command(a, "effect clear @s")
    bare = _nautilus(a, "bare", (13.0, -59.0, 10.0), f"{hers},Rotation:[-90f,0f],NoAI:1b")
    run_command(a, "tp @s 12.0 -60 9.0")
    assert gets_on(a, bare)
    a.send("move_player_rot", struct.pack(">ffB", 90.0, 0.0, 0))
    a.send("move_vehicle", mc.move_vehicle(13.5, -59.0, 10.0, 90.0, 0.0, False))
    collect(a, 8, teleports=[])
    settle(b)
    seen = b.entities[bare.id]
    assert abs(seen.yaw + 90.0) < 1.5 and math.dist(seen.pos, (13.0, -59.0, 10.0)) < 0.05, (seen.yaw, seen.pos)
    assert breath(), a.effects


@test()
def test_nautilus_dashes_for_its_rider(srv: Server):
    """handleStartJump, setDashing: when the rider lets go of the key a nautilus is heard and seen to dash - as it is where its eyes
    are -, whoever listens is told (ENTITY_ACTION), and it is over with the seventh tick ("dashCooldown < 35", of forty); with the
    fortieth it is heard to be ready again. Not for a jump of no power, nor without a saddle, nor for who only stands by. A zombie
    nautilus has sounds of its own."""
    a, b = riding_start(srv, "Bob")
    S = mc.SOUND
    x, y, z = SPAWN
    _nautilus_pool(a)
    hers = _nautilus_of("Alice")

    def jump(who: Client, power: int = 80) -> None:
        who.send("player_command", varint(who.entity_id) + varint(RIDE_JUMP) + varint(power))

    dashes = lambda e: e.data.get(NAUTILUS_DASH, (BOOL, False)) == (BOOL, True)         # noqa: E731
    told = events_told(a)
    hold(a, 8)
    for kind, at, dash, ready in (("nautilus", (12.5, -59.5, 8.5), "kEntityNautilusDash", "kEntityNautilusDashReady"),
                                  ("nautilus", (x - 2.0, y, z - 3.0), "kEntityNautilusDashLand", "kEntityNautilusDashReadyLand"),
                                  ("zombie_nautilus", (x - 2.0, y, z - 3.0), "kEntityZombieNautilusDashLand", "kEntityZombieNautilusDashReadyLand")):
        e = _nautilus(a, "one", at, f"{hers},equipment:{{{NAUTILUS_SADDLE}}}", kind)
        step_game(a, 3)
        assert gets_on(a, e)
        settle(b)
        mark = len(b.sounds)
        told()
        jump(b)
        jump(a, 0)
        collect(a, 3, teleports=[])
        settle(b)
        assert not dashes(e) and _nautilus_heard(b, mark, dash, ready) == [] and told("EntityAction") == [], (kind, e.data)
        jump(a)
        assert loops_until(a, lambda: dashes(e), 3) is not None, e.data
        ends = loops_until(a, lambda: not dashes(e), 12)
        # (Six ticks find it dashing; what a tick changed comes behind the answer to the ping it read.)
        assert ends is not None and 5 <= ends <= 8, ends
        settle(b)
        assert _nautilus_heard(b, mark, dash, ready) == [dash], (kind, b.sounds[mark:])
        assert told("EntityAction") == [("EntityAction", tuple(math.floor(v) for v in e.pos))]
        # (With the fortieth tick: seven of them are over, and the few that Bob took to hear of it.)
        waited = loops_until(b, lambda: _nautilus_heard(b, mark, ready) == [ready], 50)
        assert waited is not None and 20 <= waited <= 36, waited
        (heard,) = [s for s in b.sounds[mark:] if s[0] == S[ready]]
        assert math.dist(heard[2], e.pos) < 1.0 and 0.8 <= heard[4] <= 1.2, (heard, e.pos)        # (LivingEntity.getVoicePitch)
        gets_off(a)
        _nautilus_gone(a)

    bare = _nautilus(a, "bare", (x - 2.0, y, z - 3.0), hers)
    step_game(a, 2)
    assert gets_on(a, bare)
    mark = len(b.sounds)
    jump(a)
    collect(a, 4, teleports=[])
    settle(b)
    assert not dashes(bare) and _nautilus_heard(b, mark, "kEntityNautilusDashLand") == [], bare.data


@test()
def test_nautilus_charges_at_who_hurt_it(srv: Server):
    """AbstractNautilus.hurtServer, NautilusAi.setAngerTarget, ChargeAttack: hurt by somebody, a wild one is angry with them for twenty
    seconds. Where both are in the water it comes straight at them, six tenths of a block a tick, heard, hits for three points and
    throws them, and lets eighty ticks pass before the next. Nobody has it on a lead meanwhile. On land it does nothing of it, and a
    tame one and a young one never."""
    a = brain_start(srv)
    S = mc.SOUND
    x, y, z = SPAWN
    _nautilus_pool(a, 11, 5, 20, 11)
    change_mode(a, "gamemode survival")
    ready = 'Brain:{memories:{"minecraft:attack_target_cooldown":{value:100000}}}'      # (no pufferfish is its business here)
    wild = _nautilus(a, "wild", (17.5, -59.5, 8.5), ready)
    tame = _nautilus(a, "tame", (17.5, -59.5, 10.5), f"{_nautilus_of('Bob')},{ready}")
    young = _nautilus(a, "young", (17.5, -59.5, 6.5), f"Age:-24000,{ready}")
    land = _nautilus(a, "land", (x - 3.0, y, z), ready)
    run_command(a, "tp @s 13.5 -60 8.5")
    step_game(a, 3)         # (not long: one that does not swim is lifted by its MoveControl, a twentieth of a block a tick in the end)
    assert _brain(a, wild)["activities"] == ["core", "idle"] and _memories(a, wild)["angry_at"] == "-", _brain(a, wild)

    mark = len(a.sounds)
    for tag in ("wild", "tame", "young", "land"):
        run_command(a, f"damage @e[tag={tag},limit=1] 1 minecraft:player_attack by Alice")
    step_game(a, 1)
    hits = len(a.damage_events)
    for e in (wild, tame, young, land):
        assert _memories(a, e)["angry_at"] != "-", _memories(a, e)
    assert _until(a, lambda: _brain(a, wild)["activities"] == ["core", "fight"], 4) is not None, _brain(a, wild)
    lets_her_be = lambda: [(_memories(a, e)["attack_target"], _brain(a, e)["activities"]) for e in (tame, young, land)]        # noqa: E731
    assert lets_her_be() == [("-", ["core", "idle"])] * 3, lets_her_be()
    # (The hit has it a quarter of a block further off.) Between the two of them are 4.28 - 0.4375 - 0.3 blocks: six tenths a tick, and it is
    # there with the sixth, and hits with the seventh.
    came = _until(a, lambda: len(a.damage_events) > hits, 12)
    assert came is not None and 4 <= came <= 8, (came, wild.pos, _brain(a, wild))
    assert a.damage_events[hits:] == [(a.entity_id, mc.DAMAGE_TYPE["minecraft:mob_attack"], wild.id, wild.id, None)], a.damage_events[hits:]
    assert a.health == 17.0, a.health
    dashes = [s for s in a.sounds[mark:] if s[0] == S["kEntityNautilusDash"]]
    assert len(dashes) == 1 and dashes[0][3:] == (1.0, 1.0) and math.dist(dashes[0][2], (17.5, -59.5, 8.5)) < 0.7, dashes
    # Thrown away from it, to the west: 0.4 for the hit, of which the second throw leaves her half, and that is 0.4 as well - twice 0.2, the
    # least there is of what goes by its speed (Mth.clamp): it has none.
    assert abs(a.own_velocity[0] + 0.6) < 0.05 and abs(a.own_velocity[2]) < 0.1, a.own_velocity
    memory = _memories(a, wild)
    assert memory["attack_target"] == "-" and 78 <= int(memory["charge_cooldown_ticks"]) <= 80, memory
    assert _brain(a, wild)["activities"] == ["core", "idle"], _brain(a, wild)

    # She is in reach of it with a lead, and does not get it on: isAggravated. Out of the water she is nobody to charge at.
    run_command(a, "give @s lead")
    hold(a, 0)
    run_command(a, "tp @s 9.0 -60 8.5")
    a.send("interact", mc.interact(wild.id))
    settle(a)
    assert wild.leash_holder == 0 and server_menu(a)[36] == plain("kLead"), wild.leash_holder
    hits = len(a.damage_events)
    # Four hundred ticks after the hit it is angry no more.
    step_game(a, 300)
    assert _memories(a, wild)["angry_at"] != "-" and lets_her_be() == [("-", ["core", "idle"])] * 3, lets_her_be()
    step_game(a, 200)
    memory = _memories(a, wild)
    assert (memory["angry_at"], memory["attack_target"]) == ("-", "-"), memory
    assert not [hit for hit in a.damage_events[hits:] if hit[0] == a.entity_id], a.damage_events[hits:]      # (the one on land has no air left)
    a.send("interact", mc.interact(wild.id))
    settle(a)
    assert wild.leash_holder == a.entity_id and server_menu(a)[36] is None, wild.leash_holder


@test()
def test_nautilus_is_led_but_no_zombie_with_a_mob_on_it(srv: Server):
    """canBeLeashed: a calm one is, by anybody and whatever sits on it - but a zombie nautilus that a mob rides (isMobControlled), as the
    drowned that came on it does."""
    a = brain_start(srv)
    x, y, z = SPAWN
    RIDDEN = 'Passengers:[{id:"minecraft:drowned",NoAI:1b}]'
    for kind, more, led in (("nautilus", "", True), ("nautilus", RIDDEN, True), ("zombie_nautilus", "", True), ("zombie_nautilus", RIDDEN, False)):
        e = _nautilus(a, "one", (x + 2.0, y, z), more, kind)
        assert len(e.passengers) == bool(more), e.passengers
        _use_on(a, e, I["kLead"])
        assert (e.leash_holder == a.entity_id) == led, (kind, more, e.leash_holder)
        _nautilus_gone(a)


@test()
def test_nautilus_follows_who_holds_a_fish(srv: Server):
    """FollowTemptation, TemptingSensor: whoever holds a fish (#nautilus_food) is swum after - by a wild one, too, which would eat no more of
    it than a pufferfish -, until it is three and a half blocks from them; who puts it away is not, nor who holds something else."""
    a = brain_start(srv)
    _nautilus_pool(a, 11, 5, 20, 11)
    swims = 'attributes:[{id:"minecraft:movement_speed",base:1d}],Brain:{memories:{"minecraft:attack_target_cooldown":{value:100000}}}'
    run_command(a, "tp @s 11.5 -60 8.5")
    give(a, 36, I["kSeagrass"])
    give(a, 37, I["kCod"])
    hold(a, 0)
    for kind in ("nautilus", "zombie_nautilus"):
        one = _nautilus(a, "one", (19.5, -59.0, 8.5), swims, kind)
        step_game(a, 45)
        assert not _does(a, one, "FollowTemptation") and _memories(a, one)["tempting_player"] == "-", _brain(a, one)
        hold(a, 1)
        # (The sensor looks every twenty ticks, ten blocks far: wherever it is in this water she is within that.)
        assert _until(a, lambda: _does(a, one, "FollowTemptation"), 25) is not None, _brain(a, one)
        assert _memories(a, one)["tempting_player"] == "Alice", _memories(a, one)
        # (0.011 * 1.3 a tick - a zombie's 0.9 -, of which a tenth is lost with each: a seventh of a block a tick, a zombie a tenth. Of nine
        # blocks five and a half are fifty-five ticks to that one, and it takes some to get going.)
        assert _until(a, lambda: math.dist(one.pos, (11.5, -60.0, 8.5)) < 3.5, 160) is not None, (one.pos, _brain(a, one))
        hold(a, 0)
        assert _until(a, lambda: not _does(a, one, "FollowTemptation"), 25) is not None, _brain(a, one)
        assert 95 <= int(_memories(a, one)["temptation_cooldown_ticks"]) <= 100, _memories(a, one)
        _nautilus_gone(a)


@test()
def test_nautilus_stays_with_who_touched_it(srv: Server):
    """removeWhenFarAway, requiresCustomPersistence, interact: a wild one is gone as soon as nobody is within a hundred and twenty-eight
    blocks of it; not one that is somebody's, and not one that anybody's hand was on."""
    a = brain_start(srv)
    x, y, z = SPAWN
    for tag, more, dz in (("wild", "", -3.0), ("touched", "", 0.0), ("tame", _nautilus_of("Bob"), 3.0)):
        _nautilus(a, tag, (x + 2.0, y, z + dz), more)
    touched = next(e for e in of_type(a, "kNautilus").values() if e.pos[2] == z)
    a.send("interact", mc.interact(touched.id))
    settle(a)
    step_game(a, 1)
    assert all(_nautilus_tag(a, tag, "Health") == "15.0f" for tag in ("wild", "touched", "tame"))
    # (Up there is as far as over there.)
    run_command(a, f"tp @s {x} {y + 140.0} {z}")
    step_game(a, 1)
    assert [_nautilus_tag(a, tag, "Health") for tag in ("wild", "touched", "tame")] == [None, "15.0f", "15.0f"]


@test()
def test_nautilus_goes_for_a_pufferfish_now_and_then(srv: Server):
    """NautilusAi.findNearestValidAttackTarget: when the time between two such attacks is over it is drawn anew - 2400 to 3600 ticks -, and
    one time in two a wild one goes for the nearest pufferfish it sees in the water. As it is made it has that time before it already
    (initMemories)."""
    a = brain_start(srv)
    _nautilus_pool(a)
    fresh = _mob(a, "kNautilus", "summon nautilus 12.5 -59.5 6.5")
    assert 2399 <= int(re.search(r'attack_target_cooldown"?: \{value: (\d+)', _entity_tag(a, "@e[type=nautilus,limit=1]", "Brain")).group(1)) <= 3600
    run_command(a, "kill @e[type=nautilus]")
    step_game(a, 22)
    assert fresh.id not in a.entities or a.entities[fresh.id].type != mc.ENTITY_TYPE["kNautilus"]
    went = stayed = 0
    # (Each draws once: that none of twenty goes, or all do, is one time in a million.)
    for i in range(20):
        fish = _mob(a, "kPufferfish", f"summon pufferfish 16.0 -59.0 8.0 {{NoAI:1b,Tags:[\"fish\"]}}")
        # (Its sensors have looked by then: every twenty ticks. And it has been lifted to the lid, a block above the fish.)
        one = _nautilus(a, "one", (12.5, -59.0, 8.0), 'Brain:{memories:{"minecraft:attack_target_cooldown":{value:42}}}')
        step_game(a, 41)
        assert _memories(a, one)["attack_target"] == "-" and int(_memories(a, one)["attack_target_cooldown"]) <= 2, _memories(a, one)
        hits = len(a.damage_events)
        step_game(a, 16)        # (two ticks to draw and to begin, six for three and a half blocks less what is of the two of them, and the hit)
        assert 2380 <= int(_memories(a, one)["attack_target_cooldown"]) <= 3600, _memories(a, one)
        if a.damage_events[hits:]:
            assert a.damage_events[hits:] == [(fish.id, mc.DAMAGE_TYPE["minecraft:mob_attack"], one.id, one.id, None)], a.damage_events[hits:]
            went += 1
        else:
            assert _memories(a, one)["attack_target"] == "-", _memories(a, one)
            stayed += 1
        run_command(a, "kill @e[type=!player]")
        step_game(a, 22)
        run_command(a, "kill @e[type=!player]")
        if went and stayed:
            break
    assert went and stayed, (went, stayed)


@test()
def test_nautilus_keeps_to_where_it_is_let(srv: Server):
    """checkRestriction: a tame one has its home where it is - thirty-two blocks about it, sixteen of one that wears a saddle or is young
    -, and another once it is eight more than that away. A wild one has none, and one on a lead has its holder's. What is ridden keeps
    its own."""
    a = brain_start(srv)
    hers = _nautilus_of("Alice")
    x, y = 6.5, -60.0
    home = lambda tag: (_nautilus_tag(a, tag, "home_pos"), _nautilus_tag(a, tag, "home_radius"))         # noqa: E731
    at = lambda z: "[I; 6, -60, %d]" % z          # noqa: E731
    _nautilus(a, "wild", (x, y, 4.5))
    _nautilus(a, "tame", (x, y, 6.5), hers)
    one = _nautilus(a, "one", (x, y, -4.5), f"{hers},equipment:{{{NAUTILUS_SADDLE}}}")
    _nautilus(a, "baby", (x, y, 9.5), f"{hers},Age:-24000")
    step_game(a, 1)
    assert home("wild") == (None, None)
    assert [home(tag) for tag in ("tame", "one", "baby")] == [(at(6), "32"), (at(-5), "16"), (at(9), "16")]
    # (closerThan(blockPosition(), 16 + 8): twenty-three blocks are, twenty-four are not.)
    run_command(a, f"tp @e[tag=one] {x} {y} 18.5")
    step_game(a, 1)
    assert home("one") == (at(-5), "16")
    run_command(a, f"tp @e[tag=one] {x} {y} 19.5")
    step_game(a, 1)
    assert home("one") == (at(19), "16")
    # The saddle off: another radius, and so another home, wherever it is.
    run_command(a, f"tp @e[tag=one] {x} {y} 11.5")
    _use_on(a, one, I["kShears"])
    step_game(a, 1)
    assert home("one") == (at(11), "32")

    # Ridden: its home stays where it was, and so it does when she is off.
    give(a, 36, 0, 0)
    assert gets_on(a, one)
    gets_off(a)
    step_game(a, 1)
    assert home("one") == (at(11), "32")
    _use_on(a, one, I["kLead"])
    step_game(a, 1)
    assert one.leash_holder == a.entity_id and home("one")[1] == "5", home("one")
    _use_on(a, one, None)
    step_game(a, 1)
    assert one.leash_holder == 0 and home("one") == ("[I; %d, %d, %d]" % tuple(math.floor(v) for v in one.pos), "32"), (home("one"), one.pos)


@test()
def test_nautilus_of_the_dead_and_the_sun(srv: Server):
    """The sun burns a zombie nautilus (#burn_in_daylight) - not in water, and not one with an armor on its body, which is what covers it
    (sunProtectionSlot). On the plains one is of the temperate kind, unless its egg says another (zombie_nautilus/variant)."""
    a = monster_start(srv, night=False)
    x, y, z = SPAWN
    _nautilus_pool(a)
    burns = lambda e: bool(e.data.get(D_FLAGS, (BYTE, 0))[1] & 1)          # noqa: E731
    bare = _nautilus(a, "bare", (x + 1.0, y, z - 4.0), kind="zombie_nautilus")
    armored = _nautilus(a, "armored", (x - 2.0, y, z - 4.0), f"equipment:{{{NAUTILUS_ARMOR}}}", "zombie_nautilus")
    swims = _nautilus(a, "swims", (12.5, -59.0, 8.0), kind="zombie_nautilus")
    # (A draw a tick, one in twenty-five at noon: that it is not lit in four hundred is one time in twelve million.)
    lit = set()
    for _ in range(40):
        step_game(a, 10)
        lit |= {name for name, e in (("bare", bare), ("armored", armored), ("swims", swims)) if burns(e)}
        if "bare" in lit:
            break
    step_game(a, 100)
    lit |= {name for name, e in (("armored", armored), ("swims", swims)) if burns(e)}
    assert lit == {"bare"}, lit
    assert armored.equipment[mc.EQUIPMENT_SLOT["kBody"]] == plain("kIronNautilusArmor"), "it wears for nobody"
    _nautilus_gone(a)

    VARIANT, KINDS = mc.ZOMBIE_NAUTILUS_DATA["kVariant"], mc.load_registry("zombie_nautilus_variant")
    kind_of = lambda e: KINDS[e.data[VARIANT][1]] if VARIANT in e.data else "minecraft:temperate"        # noqa: E731
    plain_one = _mob(a, "kZombieNautilus", f"summon zombie_nautilus {x + 1.0} {y} {z - 4.0}")
    assert kind_of(plain_one) == "minecraft:temperate", plain_one.data
    known = set(of_type(a, "kZombieNautilus"))
    run_command(a, "clear @s")
    run_command(a, 'give @s zombie_nautilus_spawn_egg[zombie_nautilus/variant="minecraft:warm"]')
    hold(a, 0)
    click(a, (math.floor(x) + 1, math.floor(y) - 1, math.floor(z) + 2), 1, seq=9100)
    collect(a)
    (hatched,) = [e for eid, e in of_type(a, "kZombieNautilus").items() if eid not in known]
    assert kind_of(hatched) == "minecraft:warm", hatched.data


@test()
def test_nautilus_of_the_warm_ocean():
    """ZombieNautilus.finalizeSpawn: where the biome is a warm ocean (#spawns_coral_variant_zombie_nautilus) one is of the warm kind - by
    /summon and by an egg."""
    world = flat_world_of("warm_ocean")
    srv = None
    try:
        srv = Server(EXE, world=world)
        a = srv.client()
        join(a, "Alice")
        a.send("player_loaded")
        settle(a)
        make_op(srv, a, "Alice")
        assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
        x, y, z = SPAWN
        _mob(a, "kZombieNautilus", f"summon zombie_nautilus {x + 2.0} {y} {z}")
        assert _entity_tag(a, "@e[type=zombie_nautilus,limit=1]", "variant") == '"minecraft:warm"'
        run_command(a, "kill @e[type=zombie_nautilus]")
        step_game(a, 22)
        give(a, 36, I["kZombieNautilusSpawnEgg"])
        hold(a, 0)
        click(a, (math.floor(x) + 2, math.floor(y) - 1, math.floor(z)), 1, seq=9200)
        collect(a)
        assert _entity_tag(a, "@e[type=zombie_nautilus,limit=1]", "variant") == '"minecraft:warm"'
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def test_nautilus_is_heard_as_old_and_as_wet_as_it_is(srv: Server):
    """getHurtSound, getDeathSound: of a young one and of a grown one, with its eyes under water and out of it (isUnderWater)."""
    a = brain_start(srv)
    x, y, z = SPAWN
    _nautilus_pool(a)
    names = [f"kEntity{who}{what}{where}" for who in ("Nautilus", "BabyNautilus", "ZombieNautilus") for what in ("Hurt", "Death") for where in ("", "Land")]
    for kind, more, who in (("nautilus", "", "Nautilus"), ("nautilus", "Age:-24000,", "BabyNautilus"), ("zombie_nautilus", "", "ZombieNautilus")):
        for at, where in (((13.5, -59.5, 8.0), ""), ((x - 2.0, y, z - 3.0), "Land")):
            _nautilus(a, "one", at, f"{more}NoAI:1b", kind)
            step_game(a, 3)
            mark = len(a.sounds)
            run_command(a, "damage @e[tag=one,limit=1] 1 minecraft:generic")
            step_game(a, 12)        # (for ten ticks a hit of no more points is none)
            run_command(a, "damage @e[tag=one,limit=1] 1000 minecraft:generic")
            assert _nautilus_heard(a, mark, *names) == [f"kEntity{who}Hurt{where}", f"kEntity{who}Death{where}"], (kind, more, at, a.sounds[mark:])
            _nautilus_gone(a)


@test()
def test_nautilus_goes_to_the_nether_and_comes_back(srv: Server):
    """Whose it is, what it wears, how whole it is and its home go with it into another dimension and home again."""
    a, b = brain_start(srv), srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    settle(a, b)
    b.order, mark = [], len(a.chat)
    a.send("chat_command", mc.mc_str("execute in minecraft:the_nether run tp Bob 8.5 100 8.5"))
    crossed(b, said=False)
    pass_ticks((a, b), lambda _: a.said(mark))
    x, y, z = SPAWN
    for kind, name, more in (("kNautilus", "nautilus", ""), ("kZombieNautilus", "zombie_nautilus", 'variant:"minecraft:warm",')):
        one = _mob(a, kind, f'summon {name} {x + 2} {y} {z} {{NoAI:1b,{_nautilus_of("Alice")},Health:9f,home_pos:[I;1,-60,3],home_radius:16,{more}'
                            f'equipment:{{{NAUTILUS_SADDLE},{NAUTILUS_ARMOR}}},Tags:["{name}"],'
                            'Brain:{memories:{"minecraft:attack_target_cooldown":{value:3000}}}}')
        entries = lambda said: {key: value for key, value in _entries(shown(said["with"][-1])).items()         # noqa: E731
                                if key not in ("Pos", "Rotation", "Motion", "OnGround", "PortalCooldown", "attributes")}
        (said,) = run_command(a, f"data get entity @e[tag={name},limit=1]")["said"]
        before = entries(said)
        assert {"Owner", "equipment", "home_pos", "Brain"} <= set(before), before
        reaches(a, f"execute in minecraft:the_nether run tp @e[tag={name}] 10.5 100 8.5", (b,))
        pass_ticks((a, b), lambda _: of_type(b, kind) and one.id not in a.entities)
        (there,) = of_type(b, kind).values()
        assert _nautilus_is_tame(there) and set(there.equipment) == {mc.EQUIPMENT_SLOT["kSaddle"], mc.EQUIPMENT_SLOT["kBody"]}, (there.data, there.equipment)
        (said,) = reaches(a, f"execute in minecraft:the_nether run data get entity @e[tag={name},limit=1]", (b,))
        assert entries(said) == before, (entries(said), before)
        reaches(a, f"execute in minecraft:overworld run tp @e[tag={name}] {x + 2} {y} {z}", (b,))
        pass_ticks((a, b), lambda _: of_type(a, kind) and not of_type(b, kind))
        (said,) = run_command(a, f"data get entity @e[tag={name},limit=1]")["said"]
        assert entries(said) == before, (entries(said), before)
        run_command(a, "kill @e[type=!player]")
        step_game(a, 22)
