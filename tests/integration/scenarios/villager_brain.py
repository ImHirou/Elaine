# SPDX-License-Identifier: GPL-3.0-or-later
# What a villager does by itself (server/mobs/villager_{places,work,sleep,raid,social,senses}.cpp): it finds a workplace and a bed,
# works, sleeps, is afraid, talks, has children, hides. What it is and what is done to it is villager.py's.
#
# When it does something is drawn nearly everywhere - which of its idle doings is next (RunOne shuffles them), when it looks for a
# place again -, so a wait here is "within so many ticks", and what the number is made of stands beside it. What it does then is not
# drawn. The day goes on meanwhile, frozen game or not, by a tick a step: a wait that may outlast an hour of it sets the clock again.

VBRAIN = (8, -60, 8)                # the block Alice stands in
VBRAIN_BONEMEALED, VBRAIN_COMPOSTED, VBRAIN_BROKEN = 1505, 1500, 2001       # LevelEvent
# FireworkExplosion.defaultFireworkTint, of white and on to black.
VBRAIN_ROCKETS = (15790320, 15435844, 12801229, 6719955, 14602026, 4312372, 14188952, 4408131, 11250603, 2651799, 8073150, 2437522,
                  5320730, 3887386, 11743532, 1973019)


def _vbrain_start(srv: Server) -> Client:
    """brain_start, at a thousand ticks a second: a step of one is five loops of the server, and most of what a villager does is waited for."""
    a = brain_start(srv)
    run_command(a, "tick rate 1000")
    return a


def _vbrain_told(a: Client, yes: bool) -> None:
    """Whether she is told what their brains hold. Of many of them in every tick that is a long read: a long wait for something else does
    without it."""
    a.send("debug_subscription_request", mc.debug_subscription_request(*(("kBrains",) if yes else ())))
    settle(a)


def _vbrain_asks(a: Client, what, ticks: int, every: int = 10) -> int | None:
    """_vbrain_waits, for what the brains of many say: they are asked every so many ticks, and tell her nothing in between."""
    for passed in range(0, ticks + 1, every):
        _vbrain_told(a, True)
        if what():
            return passed
        _vbrain_told(a, False)
        step_game(a, every)
    return None


def _vbrain(a: Client, dx: float, dz: float, more: str = "", tag: str = "v"):
    """A villager, so far from Alice, that stands on the ground - and what else its tag says."""
    x, y, z = VBRAIN
    e = _mob(a, "kVillager", f'summon villager {x + dx} {y} {z + dz} {{OnGround:1b,Tags:["{tag}"]{more}}}')
    settle(a, ticks=1)                              # (what its brain holds is told behind the villager itself)
    return e


def _vbrain_one(tag: str = "v") -> str:
    return f"@e[tag={tag},limit=1]"


def _vbrain_knows(**places: tuple) -> str:
    """...that it remembers these places: home=(x, y, z)."""
    return ",Brain:{memories:{" + ",".join(
        f'"minecraft:{key}":{{value:{{dimension:"minecraft:overworld",pos:[I;{at[0]},{at[1]},{at[2]}]}}}}'
        for key, at in places.items()) + "}}"


def _vbrain_trade(trade: str, xp: int = 1) -> str:
    """...that it has this trade; with some experience, or it loses it where it has no workplace (ResetProfession)."""
    return f',VillagerData:{{type:"minecraft:plains",profession:"minecraft:{trade}",level:1}},Xp:{xp}'


def _vbrain_carries(**items: int) -> str:
    return ",Inventory:[" + ",".join(f'{{id:"minecraft:{item}",count:{n}}}' for item, n in items.items()) + "]"


def _vbrain_has(a: Client, tag: str = "v") -> dict:
    """What it carries: how many of what."""
    has: dict = {}
    for stack in re.findall(r"\{[^{}]*\}", _entity_tag(a, _vbrain_one(tag), "Inventory")):
        item, count = re.search(r'id: "minecraft:(\w+)"', stack), re.search(r"count: (\d+)", stack)
        has[item[1]] = has.get(item[1], 0) + int(count[1])
    return has


def _vbrain_heard(a: Client, tag: str) -> dict:
    """What it has heard of whom: {of whom: (what, how much of it)}, in no order that anybody may count on."""
    n = _entity_tag(a, _vbrain_one(tag), "Gossips").count("Target: ")
    return {of: tuple(said) for of, *said in (_gossip(a, _vbrain_one(tag), i) for i in range(n))}


def _vbrain_waits(a: Client, what, ticks: int, step: int = 5) -> int | None:
    """After how many ticks, of so many at the most, `what` is so; None: it is not."""
    for passed in range(0, ticks + 1, step):
        if what():
            return passed
        step_game(a, step)
    return None


def _vbrain_now(a: Client) -> int:
    (said,) = run_command(a, "time query gametime")["said"]
    return int(said["with"][0])


def _vbrain_told_place(at: tuple) -> str:
    return f"BlockPos{{x={at[0]}, y={at[1]}, z={at[2]}}}"


def _vbrain_bed(a: Client, dx: int, dz: int) -> tuple:
    """A red bed whose foot is so far from Alice and whose head is south of it: (foot, head)."""
    x, y, z = VBRAIN
    foot, head = (x + dx, y, z + dz), (x + dx, y, z + dz + 1)
    run_command(a, f"setblock {foot[0]} {foot[1]} {foot[2]} red_bed[facing=south]")
    run_command(a, f"setblock {head[0]} {head[1]} {head[2]} red_bed[facing=south,part=head]")
    return foot, head


def _vbrain_lies(e) -> tuple | None:
    """The bed it is shown to lie in; None: it is up."""
    lies = e.data.get(D_POSE, (POSE_T, mc.POSE["kStanding"])) == (POSE_T, mc.POSE["kSleeping"])
    bed_of = e.data.get(mc.DATA["kSleepingPos"], (0, None))[1]
    assert lies == (bed_of is not None), e.data
    return bed_of


def _vbrain_profession(e) -> int:
    # (One of the plains without a trade is what a client makes of it by itself.)
    return e.data.get(mc.VILLAGER_DATA["kVillagerData"], (0, (0, mc.VILLAGER_PROFESSION["kNone"], 1)))[1][1]


@test()
def villager_brain_takes_up_a_trade(srv: Server):
    """One without a trade finds a workplace that nobody has (AcquirePoi), goes there (GoToPotentialJobSite) and has its trade when it is
    two blocks from it (AssignProfessionFromJobSite: stars, and its client is told); the next one finds that taken, and a nitwit
    looks for none. When the workplace is gone so is the trade (ValidateNearbyPoi, ResetProfession) - not that of one that has sold
    something."""
    a = _vbrain_start(srv)
    run_command(a, "time set 2500")                 # (WORK, until 9000)
    x, y, z = VBRAIN
    P = mc.VILLAGER_PROFESSION
    job = (x + 8, y, z)
    _vbrain_pen(a, 3, -4, 7, 10, high=2)            # (nobody is thirty blocks off when its turn comes)
    run_command(a, f"setblock {job[0]} {job[1]} {job[2]} composter")
    nitwit = _vbrain(a, 7.5, 2.5, ',VillagerData:{type:"minecraft:plains",profession:"minecraft:nitwit",level:1}', tag="nitwit")
    v = _vbrain(a, 3.5, 0.5)
    step_game(a, 1)
    assert _memories(a, v)["job_site"] == _memories(a, v)["potential_job_site"] == "-"
    mark = len(a.entity_log)
    # The first look is within twenty ticks, and one that found no way - of a villager that does not stand yet - is made again when
    # forty to eighty more have gone by, at the next look, twenty to forty later. Two blocks and a half are twenty ticks' walk.
    assert _vbrain_waits(a, lambda: _vbrain_profession(v) == P["kFarmer"], 300) is not None, _brain(a, v)
    memory = _memories(a, v)
    assert (memory["job_site"], memory["potential_job_site"]) == (_vbrain_told_place(job), "-"), memory
    assert [what for name, eid, what in a.entity_log[mark:] if name == "entity_event" and eid == v.id] == [14]
    assert math.dist(v.pos, (job[0] + 0.5, job[1] + 0.5, job[2] + 0.5)) < 2.0, v.pos

    second = _vbrain(a, 4.5, 4.5, tag="second")
    step_game(a, 160)
    for e in (second, nitwit):
        memory = _memories(a, e)
        assert (memory["job_site"], memory["potential_job_site"]) == ("-", "-"), memory
    assert _vbrain_profession(second) == P["kNone"] and _vbrain_profession(nitwit) == P["kNitwit"]
    # The first is gone, and gave it back (Villager.releaseAllPois): the second has it.
    run_command(a, f"kill {_vbrain_one()}")
    assert _vbrain_waits(a, lambda: _vbrain_profession(second) == P["kFarmer"], 300) is not None, _brain(a, second)
    sold = _vbrain(a, 5.5, -3.5, _vbrain_trade("mason"), tag="sold")
    run_command(a, f"setblock {job[0]} {job[1]} {job[2]} air")
    assert _vbrain_waits(a, lambda: _vbrain_profession(second) == P["kNone"], 4, step=1) is not None, _brain(a, second)
    assert _memories(a, second)["job_site"] == "-"
    step_game(a, 40)
    assert _vbrain_profession(sold) == P["kMason"]


@test()
def villager_brain_gives_way_to_who_is_further_in_the_trade(srv: Server):
    """Two that have the same workplace in mind (PoiCompetitorScan): who has less experience loses it, in the tick after they know of
    each other - or after one that the other has known for long is given it, and not only when either looks about it again."""
    a = _vbrain_start(srv)
    run_command(a, "time set 2500")
    x, y, z = VBRAIN
    job = (x + 5, y, z)
    run_command(a, f"setblock {job[0]} {job[1]} {job[2]} composter")
    knows = _vbrain_knows(job_site=job)
    old = _vbrain(a, 3.5, 0.5, f",{NO_SPEED}" + _vbrain_trade("farmer", 40) + knows, tag="old")
    new = _vbrain(a, 7.5, 0.5, f",{NO_SPEED}" + _vbrain_trade("farmer", 9) + knows, tag="new")
    # (NEAREST_LIVING_ENTITIES is made every twenty ticks, the first time within twenty.)
    assert _vbrain_waits(a, lambda: _memories(a, new)["job_site"] == "-", 25, step=1) is not None, _brain(a, new)
    assert _memories(a, old)["job_site"] == _vbrain_told_place(job)
    run_command(a, "kill @e[tag=new]")
    step_game(a, 41)                                # (the list of the one that is left is one without the other, and it is through with it)
    late = _vbrain(a, 7.5, 0.5, f",{NO_SPEED}" + _vbrain_trade("farmer", 9) + knows, tag="late")
    assert _vbrain_waits(a, lambda: _memories(a, late)["job_site"] == "-", 25, step=1) is not None, _brain(a, late)
    assert _memories(a, old)["job_site"] == _vbrain_told_place(job)
    run_command(a, "kill @e[tag=late]")
    step_game(a, 1)
    # One that the other has seen stand there for long has it in mind, two blocks from it, and is given it a step nearer
    # (AssignProfessionFromJobSite): it has it for the rest of that tick, though the other's list is the one it was.
    given = _vbrain(a, 7.5, 0.5, f",{NO_SPEED}" + _vbrain_trade("farmer", 9), tag="given")
    # (villager_brain_takes_up_a_trade: a first look that falls into the tick before it stands finds no way, and the next is up to 120 later.)
    assert _vbrain_waits(a, lambda: _memories(a, given)["potential_job_site"] == _vbrain_told_place(job), 200) is not None, _brain(a, given)
    step_game(a, SETTLED)
    run_command(a, f"tp {_vbrain_one('given')} {x + 6.9} {y} {z + 0.5}")
    step_game(a, 1)
    assert _memories(a, given)["job_site"] == _memories(a, old)["job_site"] == _vbrain_told_place(job), (_brain(a, given), _brain(a, old))
    step_game(a, 1)
    assert _memories(a, given)["job_site"] == "-" and _memories(a, old)["job_site"] == _vbrain_told_place(job), (_brain(a, given), _brain(a, old))


@test()
def villager_brain_lets_who_has_the_trade_have_it(srv: Server):
    """YieldJobSite: one of no trade that has a workplace in mind lets one of that trade have it, who is about it, has none and can get there.
    What nobody has got to within a minute is free again (GoToPotentialJobSite)."""
    a = _vbrain_start(srv)
    run_command(a, "time set 2500")
    x, y, z = VBRAIN
    job = (x + 6, y, z)
    place = _vbrain_told_place(job)
    run_command(a, f"setblock {job[0]} {job[1]} {job[2]} composter")
    potential = lambda e: _memories(a, e)["potential_job_site"]                          # noqa: E731
    # (Three blocks and a half from it: two are what it takes to have it, and neither goes anywhere.)
    looks = _vbrain(a, 3.0, 0.5, f",{NO_SPEED}", tag="looks")
    assert _vbrain_waits(a, lambda: potential(looks) == place, 300, step=1) is not None, _brain(a, looks)
    assert _does(a, looks, "GoToPotentialJobSite")
    farmer = _vbrain(a, 6.5, -3.5, f",{NO_SPEED}" + _vbrain_trade("farmer"), tag="farmer")
    # (It is known to the other with that one's next look, one in twenty ticks.)
    assert _vbrain_waits(a, lambda: potential(farmer) == place, 25, step=1) is not None, _brain(a, farmer)
    assert potential(looks) == "-" and _memories(a, farmer)["job_site"] == "-", (_brain(a, looks), _brain(a, farmer))
    step_game(a, 1190)
    assert potential(farmer) == place and potential(looks) == "-", (_brain(a, looks), _brain(a, farmer))
    assert _vbrain_waits(a, lambda: potential(farmer) == "-", 14, step=1) is not None, _brain(a, farmer)
    # Whoever looks first has it now: within forty ticks.
    assert _vbrain_waits(a, lambda: place in (potential(farmer), potential(looks)), 45, step=1) is not None, (_brain(a, looks), _brain(a, farmer))


@test()
def villager_brain_works_at_its_composter(srv: Server):
    """WorkAtComposter: a farmer makes bread of its wheat, three loaves at a time, and compost of the seeds it has more than ten of, twenty
    at a time - the first onto an empty one always, any other three times in ten -, and empties one that is ready before. Everybody
    hears it work: three hundred ticks after it last did, and then with every second tick that comes, for a coin is thrown first
    (WorkAtPoi). When it did it does not remember: nothing of its brain asks for LAST_WORKED_AT_POI, and what nobody asks for a brain does
    not keep (Brain.registerMemory)."""
    a = _vbrain_start(srv)
    run_command(a, "time set 2500")
    x, y, z = VBRAIN
    one, two = (x + 4, y, z), (x + 4, y, z + 6)
    empty = mc.BLOCK["kComposter"]
    run_command(a, f"setblock {one[0]} {one[1]} {one[2]} composter")
    run_command(a, f"setblock {two[0]} {two[1]} {two[2]} composter[level=8]")
    farmer = f",{NO_SPEED}" + _vbrain_trade("farmer")
    v = _vbrain(a, 5.5, 0.5, farmer + _vbrain_knows(job_site=one) + _vbrain_carries(wheat=11, wheat_seeds=30))
    w = _vbrain(a, 5.5, 6.5, farmer + _vbrain_knows(job_site=two) + _vbrain_carries(beetroot_seeds=12), tag="w")
    del a.sounds[:], a.level_events[:]
    # A world begins at the time nought, and so does what they last worked at. What else they do there meanwhile is a stroll they
    # cannot make, by which none of it waits.
    assert _vbrain_waits(a, lambda: a.block_at(one) != empty and a.block_at(two) != empty + 8, 700, step=10) is not None, (_brain(a, v), _brain(a, w))
    step_game(a, 1)
    has, level = _vbrain_has(a), a.block_at(one) - empty
    assert (has.get("bread"), has.get("wheat")) == (3, 2), has
    used = 30 - has["wheat_seeds"]
    # (Twenty ticks after the seventh it is ready, by itself.)
    assert 1 <= used <= 20 and (used == 20 or level >= 7) and 1 <= level <= 8, (used, level)
    assert _vbrain_has(a, "w") == {"beetroot_seeds": 10} and a.block_at(two) - empty in (1, 2), (_vbrain_has(a, "w"), a.block_at(two) - empty)
    (meal,) = items_of(a, "kBoneMeal")
    # (Thrown up from the middle of it, a tenth of a block a tick any way, and it slides: some two blocks at the most.)
    assert meal.data[D_ITEM][1] == plain("kBoneMeal") and math.dist(meal.pos[::2], (two[0] + 0.5, two[2] + 0.5)) < 3.0, meal.pos
    heard = [s[0] for s in a.sounds]
    assert heard.count(mc.SOUND["kEntityVillagerWorkFarmer"]) >= 2 and heard.count(mc.SOUND["kBlockComposterEmpty"]) == 1, a.sounds
    assert {(VBRAIN_COMPOSTED, one, 1, False), (VBRAIN_COMPOSTED, two, 1, False)} <= set(a.level_events), a.level_events
    assert "last_worked_at_poi" not in _memories(a, v) and "last_worked_at_poi" not in _entity_tag(a, _vbrain_one(), "Brain")


@test()
def villager_brain_tends_its_field(srv: Server):
    """HarvestFarmland and UseBonemeal, of a farmer on its field: what is ripe it breaks, and sows where nothing stands a tick later, a
    seed of its own - while mobs may change the world (mob_griefing) -; and what grows still it gives bone meal, which it holds in its
    hand for as long as it is at it, two a second at the most."""
    a = _vbrain_start(srv)
    run_command(a, "time set 2500")
    x, y, z = VBRAIN
    sown = mc.BLOCK["kWheat"]
    ripe = sown + 7
    # Fields of three by three with a fence about each, twelve blocks from the next and from Alice - whoever sees another within eight
    # may look at them, and does nothing here as long as it looks -, and no further off than she hears one sow (sixteen).
    fields = [(x + 13, z), (x + 7, z + 11), (x - 7, z + 11)]
    meal = (x - 13, z)
    farmers = []
    for i, (cx, cz) in enumerate(fields + [meal]):
        run_command(a, f"fill {cx - 2} {y} {cz - 2} {cx + 2} {y} {cz + 2} oak_fence")
        run_command(a, f"fill {cx - 1} {y} {cz - 1} {cx + 1} {y} {cz + 1} air")
        run_command(a, f"fill {cx - 1} {y - 1} {cz - 1} {cx + 1} {y - 1} {cz + 1} farmland[moisture=7]")
        run_command(a, f"fill {cx - 1} {y} {cz - 1} {cx + 1} {y} {cz + 1} wheat[age={0 if i == 3 else 7}]")
        run_command(a, f"setblock {cx} {y} {cz + 3} composter")
        carries = _vbrain_carries(bone_meal=40) if i == 3 else _vbrain_carries(wheat_seeds=4)
        farmers.append(_vbrain(a, cx - x + 0.5, cz - z + 0.5, _vbrain_trade("farmer") + _vbrain_knows(job_site=(cx, y, cz + 3)) + carries,
                               tag=f"f{i}"))
    cells = lambda i: [(cx + dx, y, cz + dz) for cx, cz in [(fields + [meal])[i]] for dx in (-1, 0, 1) for dz in (-1, 0, 1)]     # noqa: E731
    now = lambda i: [a.block_at(at) for at in cells(i)]                 # noqa: E731
    hand = mc.EQUIPMENT_SLOT["kMainhand"]
    del a.level_events[:], a.sounds[:]
    run_command(a, "gamerule mob_griefing false")
    step_game(a, 240)
    assert all(now(i) == [ripe] * 9 for i in range(3)), [now(i) for i in range(3)]
    run_command(a, "gamerule mob_griefing true")
    held = 0

    def seen() -> bool:
        nonlocal held
        held += farmers[3].equipment.get(hand) == plain("kBoneMeal")
        return held and any(sown in now(i) for i in range(3)) and max(now(3)) > sown

    # Of the six things there are to do at work the field is two parts in twenty-five and the bone meal four; the walks are over in a
    # second or two and rest for four to nine: a try of each is some hundred ticks off, in three fields one within forty.
    assert _vbrain_waits(a, seen, 1500, step=10) is not None, [now(i) for i in range(4)] + [_brain(a, e) for e in farmers]
    for i in range(3):
        planted = [at for at, state in zip(cells(i), now(i)) if state == sown]
        assert set(now(i)) <= {sown, ripe, AIR}, now(i)
        assert _vbrain_has(a, f"f{i}").get("wheat_seeds", 0) == 4 - len(planted), (planted, _vbrain_has(a, f"f{i}"))
        for at in planted:
            assert (VBRAIN_BROKEN, at, ripe, False) in a.level_events, a.level_events
            assert [s[2] for s in a.sounds if s[0] == mc.SOUND["kItemCropPlant"]].count(tuple(float(v) for v in at)) == 1, a.sounds
    assert items_of(a, "kWheat"), "what it broke lies there"
    given = [e for e in a.level_events if e[0] == VBRAIN_BONEMEALED]
    assert given and all(at in cells(3) and data == 15 for _, at, data, _ in given), given
    assert _vbrain_has(a, "f3") == {"bone_meal": 40 - len(given)}, (given, _vbrain_has(a, "f3"))


@test()
def villager_brain_sleeps_in_its_bed(srv: Server):
    """By night one that has found a bed (AcquirePoi) goes there and lies in it (SleepInBed) - asleep, a little over the bed, which is
    taken, as everyone sees - until it is morning (WakeUp), somebody clicks on the bed (AbstractBedBlock.kickVillagerOutOfBed),
    something hurts it or the bed is no more: then it is up, beside it. Woken it lies down again five seconds later, and no sooner."""
    a = _vbrain_start(srv)
    foot, head = _vbrain_bed(a, 5, 0)
    _, far = _vbrain_bed(a, -10, 0)
    v = _vbrain(a, 4.0, 1.5, f",{NO_SPEED}")        # (a block and a half from the middle of its bed's head: it need not walk)
    walks = _vbrain(a, -5.5, 0.5, tag="walks")
    taken = {foot: bed("kRedBed", "south", occupied=True), head: bed("kRedBed", "south", "head", True)}
    free = {foot: bed("kRedBed", "south"), head: bed("kRedBed", "south", "head")}
    shown_bed = lambda: {at: a.block_at(at) for at in (foot, head)}                     # noqa: E731
    asleep = lambda: _vbrain_lies(v) == head                                            # noqa: E731

    def up(where: str) -> None:
        assert _vbrain_lies(v) is None and shown_bed() == free, (where, v.data, shown_bed())
        # (It is put a hair over the floor and comes down with the next tick.)
        assert 0 <= v.pos[1] - VBRAIN[1] < 0.05 and 0.7 < math.dist(v.pos[::2], (head[0] + 0.5, head[2] + 0.5)) < 2.5, (where, v.pos)

    # (The bed is found as a workplace is: villager_brain_takes_up_a_trade.)
    assert _vbrain_waits(a, asleep, 250, step=1) is not None, _brain(a, v)
    assert shown_bed() == taken
    # (It is laid an eighth of a block over the bed, which is nine sixteenths high - LivingEntity.setPosToBed -, and falls onto it.)
    lies_at = lambda up: math.dist(v.pos, (head[0] + 0.5, head[1] + 0.5625 + up, head[2] + 0.5)) < 0.001                 # noqa: E731
    assert lies_at(0.125), v.pos
    told = _brain(a, v)
    assert set(told["activities"]) == {"core", "rest"} and "SleepInBed" in told["behaviors"], told
    assert _memories(a, v)["home"] == _vbrain_told_place(head) and _memories(a, v)["last_slept"].isdigit(), _memories(a, v)
    assert _entity_tag(a, _vbrain_one(), "sleeping_pos") == f"[I; {head[0]}, {head[1]}, {head[2]}]"
    step_game(a, 60)
    assert asleep() and lies_at(0.0), v.pos

    # A hand on the bed: it is thrown out, and nobody is told that the bed is taken.
    mark = len(a.chat)
    click(a, foot, 1, seq=1, cursor=(0.5, 0.5, 0.5))
    collect(a)
    up("kicked out")
    assert not [m for m in a.chat[mark:] if m[0] == "system"], a.chat[mark:]
    step_game(a, 98)                                # SleepInBed.COOLDOWN_AFTER_BEING_WOKEN: a hundred
    assert _vbrain_lies(v) is None
    assert _vbrain_waits(a, asleep, 5, step=1) is not None, _brain(a, v)

    # A blow: it is up at once, and in a panic until that is forgotten - which it is in forty ticks, and looked at every twenty.
    run_command(a, f"damage {_vbrain_one()} 1")
    up("hurt")
    assert _entity_tag(a, _vbrain_one(), "Health") == "19.0f"
    assert _vbrain_waits(a, lambda: "panic" in _brain(a, v)["activities"], 25) is not None, _brain(a, v)
    assert _vbrain_waits(a, asleep, 200) is not None, _brain(a, v)

    # The morning: what the day has for it is asked every twenty ticks (Brain.updateActivityFromSchedule).
    run_command(a, "time set 1000")
    assert _vbrain_waits(a, lambda: _vbrain_lies(v) is None, 24, step=1) is not None, _brain(a, v)
    up("morning")
    assert "idle" in _brain(a, v)["activities"]
    # It has turned to the bed it stands beside, and moved: so its body is turned like that at once (BodyRotationControl.clientTick), and its
    # head as near to it as it reaches, 75 degrees. (An angle on the wire is a 256th of a circle.)
    x, z = head[0] + 0.5 - v.pos[0], head[2] + 0.5 - v.pos[2]
    apart = lambda one, other: abs((one - other + 180) % 360 - 180)                      # noqa: E731
    assert apart(v.yaw, math.degrees(math.atan2(-x, z))) < 1.5, (v.yaw, v.pos)
    assert apart(v.head * 360 / 256, v.yaw) < 76.5, (v.head * 360 / 256, v.yaw)
    run_command(a, "time set 18000")
    assert _vbrain_waits(a, asleep, 200) is not None, _brain(a, v)
    # The bed is no more: it is up in its next tick, and has none.
    run_command(a, f"setblock {head[0]} {head[1]} {head[2]} air")
    step_game(a, 1)
    assert _vbrain_lies(v) is None and _memories(a, v)["home"] == "-", (v.data, _memories(a, v))
    # The one that had to walk is in the other: by now, or as soon as it has slept off the morning.
    assert _vbrain_waits(a, lambda: _vbrain_lies(walks) == far, 600, step=10) is not None, _brain(a, walks)


@test()
def villager_brain_lies_there_still_when_the_server_comes_back():
    """What a villager has in its brain is kept - its bed, its workplace, its bell, when it slept -, where it sleeps, and that its bed is one
    villager's: after a server has stopped and started again it lies in it, and another finds none."""
    world = tempfile.mkdtemp(prefix="mc-world-")
    srv = None
    try:
        srv = Server(EXE, world=world)
        a = _vbrain_start(srv)
        x, y, z = VBRAIN
        _, head = _vbrain_bed(a, 5, 0)
        job, bell = (x + 5, y, z + 4), (x + 8, y, z)
        run_command(a, f"setblock {job[0]} {job[1]} {job[2]} lectern")
        run_command(a, f"setblock {bell[0]} {bell[1]} {bell[2]} bell")
        v = _vbrain(a, 4.0, 1.5, f",{NO_SPEED}" + _vbrain_trade("librarian") + _vbrain_knows(job_site=job))
        knows = lambda: {key: _memories(a, v)[key] for key in ("home", "job_site", "meeting_point", "last_slept")}      # noqa: E731
        assert _vbrain_waits(a, lambda: _vbrain_lies(v) == head and knows()["meeting_point"] != "-", 300) is not None, _brain(a, v)
        step_game(a, 30)                            # (it falls onto its bed, and lies still)
        before = knows()
        assert before == {"home": _vbrain_told_place(head), "job_site": _vbrain_told_place(job), "meeting_point": _vbrain_told_place(bell),
                          "last_slept": before["last_slept"]} and before["last_slept"].isdigit(), before
        at = v.pos
        assert srv.stop() == 0, srv.read_log()

        srv = Server(EXE, world=world)
        a = _vbrain_start(srv)
        (v,) = of_type(a, "kVillager").values()
        assert _vbrain_lies(v) == head and math.dist(v.pos, at) < 0.001 and a.block_at(head) == bed("kRedBed", "south", "head", True), (v.data, v.pos)
        step_game(a, 30)
        assert knows() == before, (knows(), before)
        assert _vbrain_lies(v) == head and math.dist(v.pos, at) < 0.001, (v.data, v.pos)
        other = _vbrain(a, 7.5, 3.5, tag="other")
        step_game(a, 200)
        assert _memories(a, other)["home"] == "-" and _vbrain_lies(other) is None, _brain(a, other)
        assert _vbrain_lies(v) == head
        # In its first tick one whose tag has it asleep is laid over its bed, wherever it was (LivingEntity.baseTick), and falls onto it.
        _, second = _vbrain_bed(a, 11, 0)
        put = _vbrain(a, 9.5, 5.5, f",sleeping_pos:[I;{second[0]},{second[1]},{second[2]}]", tag="put")
        where = lambda: tag_numbers(_entity_tag(a, _vbrain_one("put"), "Pos"))                      # noqa: E731
        step_game(a, 1)
        assert _vbrain_lies(put) == second and math.dist(where(), (second[0] + 0.5, second[1] + 0.6875, second[2] + 0.5)) < 1e-9, where()
        # (Its tag does not say that the bed is taken. So when it finds that bed for its own - its first look is drawn, of twenty ticks - it is laid
        # over it once more: SleepInBed.)
        on_it = (second[0] + 0.5, second[1] + 0.5625, second[2] + 0.5)
        assert _vbrain_waits(a, lambda: math.dist(where(), on_it) < 1e-9, 10, step=1) is not None, where()
    finally:
        if srv is not None:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def villager_brain_finds_somebody_in_its_bed(srv: Server):
    """ValidateNearbyPoi, by night: a bed that somebody lies in while its owner is up is forgotten, and whoever looks for one has it when it is
    free again - but of one that a villager lies in the ticket is not given back, and nobody has it any more."""
    a = _vbrain_start(srv)
    _, head = _vbrain_bed(a, 8, 0)
    place = _vbrain_told_place(head)

    def lain_in(yes: bool) -> None:
        run_command(a, f"setblock {head[0]} {head[1]} {head[2]} red_bed[facing=south,part=head,occupied={str(yes).lower()}]")

    v = _vbrain(a, 3.5, 0.5, f",{NO_SPEED}")        # (five blocks from it, and it cannot walk)
    home = lambda: _memories(a, v)["home"]                                              # noqa: E731
    assert _vbrain_waits(a, lambda: home() == place, 300, step=1) is not None, _brain(a, v)
    lain_in(True)
    step_game(a, 1)
    assert home() == "-", _brain(a, v)
    step_game(a, 60)
    assert home() == "-", "it has seen that somebody lies there, and looks for another"
    lain_in(False)
    # (It looks every twenty to forty ticks, and a bed that is taken is not one it found no way to. But two times in five it was on a walk as it
    # found the bed, and as long as it is on that one a look for the same bed is handed the walk's own path, and is in vain, as vanilla's is -
    # PathNavigation.createPath: "targets.contains(this.targetPos)". A walk of one that cannot walk lasts 150 to 250 ticks.)
    assert _vbrain_waits(a, lambda: home() == place, 300, step=1) is not None, _brain(a, v)

    lies = _vbrain(a, 9.5, 3.5, f",sleeping_pos:[I;{head[0]},{head[1]},{head[2]}]", tag="lies")
    step_game(a, 3)                                 # (it is laid there in its first tick)
    assert home() == place
    lain_in(True)
    assert _until(a, lambda: home() == "-", 2) is not None and _vbrain_lies(lies) == head, (_brain(a, v), lies.data)
    run_command(a, "kill @e[tag=lies]")
    lain_in(False)
    step_game(a, 300)                               # (...so that it has looked behind the walk it is on now)
    assert home() == "-", _brain(a, v)


@test()
def villager_brain_gives_up_what_it_cannot_get_to(srv: Server):
    """By night: a bed in another dimension is given up as it would set out for it, one that no way has led to for a minute as well
    (SetWalkTargetFromBlockMemory). Who looks for one passes by a bed it can not get to, and looks at it again after a while, each time a
    longer one (AcquirePoi.JitteredLinearRetry): when there is a way it has it."""
    a = _vbrain_start(srv)
    x, y, z = VBRAIN
    run_command(a, f"fill {x + 5} {y} {z - 7} {x + 7} {y + 1} {z - 4} glass")
    _, shut = _vbrain_bed(a, 6, -6)
    place = _vbrain_told_place(shut)
    nether = ',Brain:{memories:{"minecraft:home":{value:{dimension:"minecraft:the_nether",pos:[I;8,64,8]}}}}'
    three = [_vbrain(a, dx, dz, f",{NO_SPEED}" + more) for dx, dz, more in ((-1.5, -5.5, nether), (1.5, -3.5, _vbrain_knows(home=shut)), (1.5, -7.5, ""))]
    homes = lambda: [_memories(a, e)["home"] for e in three]                             # noqa: E731
    step_game(a, 3)
    assert homes() == ["-", place, "-"], homes()
    step_game(a, 1190)
    assert homes() == ["-", place, "-"] and _memories(a, three[1])["cant_reach_walk_target_since"].isdigit(), [_brain(a, e) for e in three]
    # (The minute begins when it first looks for a way there: when it is through with the first walk it had in mind, which it cannot make.)
    assert _vbrain_waits(a, lambda: homes() == ["-"] * 3, 300, step=2) is not None, [_brain(a, e) for e in three]
    run_command(a, f"fill {x + 5} {y} {z - 7} {x + 5} {y + 1} {z - 4} air")
    # (No wait is longer than four hundred ticks, and it is looked at within forty behind that. It has room for one.)
    assert _vbrain_waits(a, lambda: place in homes(), 450, step=2) is not None, [_brain(a, e) for e in three]
    assert sorted(homes()) == ["-", "-", place], homes()


@test()
def villager_brain_stays_by_a_bed_it_cannot_have(srv: Server):
    """SetClosestHomeAsWalkTarget: one that has no bed of its own goes at night to where the nearest one is, whoever has it."""
    a = _vbrain_start(srv)
    _, head = _vbrain_bed(a, 5, 0)
    has = _vbrain(a, 4.0, 1.5, f",{NO_SPEED}", tag="has")
    assert _vbrain_waits(a, lambda: _vbrain_lies(has) == head, 250) is not None, _brain(a, has)
    other = _vbrain(a, -6.5, 7.5, tag="other")      # (its way there is not through Alice)
    by_it = lambda: _flat_distance(other, head[0] + 0.5, head[2] + 0.5) < 3             # noqa: E731
    assert not by_it()
    # (It is one of four things it may do then, once in one to two seconds, and thirteen blocks are a hundred ticks' walk.)
    assert _vbrain_waits(a, by_it, 2500, step=10) is not None, (other.pos, _brain(a, other))
    assert _memories(a, other)["home"] == "-" and _vbrain_lies(has) == head


@test()
def villager_brain_grows_up_in_its_sleep(srv: Server):
    """Villager.ageBoundaryReached: one that is grown now has another brain, and what the old one was at it leaves (Brain.stopAll): it gets
    up, and lies down again five seconds later."""
    a = _vbrain_start(srv)
    _, head = _vbrain_bed(a, 5, 0)
    v = _vbrain(a, 4.0, 1.5, f",{NO_SPEED},Age:-60" + _vbrain_knows(home=head))
    assert _vbrain_waits(a, lambda: _vbrain_lies(v) == head, 30, step=1) is not None, _brain(a, v)
    assert _vbrain_waits(a, lambda: _vbrain_lies(v) is None, 62, step=1) is not None, _brain(a, v)
    assert _entity_tag(a, _vbrain_one(), "Age") == "0" and _memories(a, v)["home"] == _vbrain_told_place(head), _brain(a, v)
    step_game(a, 98)
    assert _vbrain_lies(v) is None
    assert _vbrain_waits(a, lambda: _vbrain_lies(v) == head, 5, step=1) is not None, _brain(a, v)


@test()
def villager_brain_is_afraid_and_calls_for_a_golem(srv: Server):
    """VillagerHostilesSensor, VillagerPanicTrigger: one that sees a zombie within eight blocks panics and gets away from it
    (SetWalkTargetAwayFrom), and when it sees it no more it is what it was (VillagerCalmDown). Three about each other that have slept within
    a day and seen no golem call for one, once in a hundred ticks (Villager.spawnGolemIfNeeded) - and then none for half a minute."""
    a = _vbrain_start(srv)
    run_command(a, "time set 3000")                 # (nobody burns here: the zombie has a hat)
    x, y, z = VBRAIN
    v = _vbrain(a, 6.5, 0.5)
    step_game(a, SETTLED)
    assert _memories(a, v)["nearest_hostile"] == "-" and "panic" not in _brain(a, v)["activities"], _brain(a, v)
    vx, _, vz = v.pos
    _mob(a, "kZombie", f'summon zombie {vx + 4} {y} {vz} {{NoAI:1b,Silent:1b,equipment:{{head:{{id:"minecraft:stone_button"}}}}}}')
    # (Seen with the next look about it, one in twenty ticks: SensorType.NEAREST_LIVING_ENTITIES, VILLAGER_HOSTILES.)
    assert _vbrain_waits(a, lambda: "panic" in _brain(a, v)["activities"], 45) is not None, _brain(a, v)
    # (Within six blocks it goes somewhere up to sixteen away from it, beyond that two blocks this way or that, until it is over eight
    # away; then the next look sees nobody, and the core of its brain has it calm down.)
    away = lambda: math.hypot(v.pos[0] - (vx + 4), v.pos[2] - vz)               # noqa: E731
    assert _vbrain_waits(a, lambda: away() > 8, 600) is not None, (v.pos, _brain(a, v))
    assert _vbrain_waits(a, lambda: "panic" not in _brain(a, v)["activities"], 200) is not None, _brain(a, v)
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)

    slept = ',Brain:{memories:{"minecraft:last_slept":{value:1L}}}'
    crowd = [_vbrain(a, dx, 10.5, f",{NO_SPEED}{slept}", tag=f"c{dx}") for dx in (-2.5, -0.5)]
    # (Looking away from it nobody is afraid of it: it is in its sight whatever it looks at, for a villager has eyes all round -
    # NearestVisibleLivingEntities asks for a line, not for an angle.)
    _mob(a, "kZombie", f'summon zombie {x - 1.5} {y} {z + 16.5} {{NoAI:1b,Silent:1b,equipment:{{head:{{id:"minecraft:stone_button"}}}}}}')
    step_game(a, 240)
    assert all("panic" in _brain(a, e)["activities"] for e in crowd), [_brain(a, e) for e in crowd]
    assert not of_type(a, "kIronGolem"), "two are not three"
    crowd.append(_vbrain(a, 1.5, 10.5, f",{NO_SPEED}{slept}", tag="third"))
    # (Within a look, and the hundredth tick behind it. Ten places are tried, on this ground each of them good but where somebody
    # stands: SpawnUtil.trySpawnMob.)
    assert _vbrain_waits(a, lambda: of_type(a, "kIronGolem"), 260) is not None, [_brain(a, e) for e in crowd]
    assert all(_memories(a, e)["golem_detected_recently"].startswith("true") for e in crowd), [_memories(a, e) for e in crowd]
    step_game(a, 220)
    assert len(of_type(a, "kIronGolem")) == 1


@test()
def villager_brain_runs_from_who_hits_it(srv: Server):
    """HurtBySensor, VillagerPanicTrigger: a blow frightens it, and who dealt it does as long as they are within six blocks
    (VillagerCalmDown) - which it gets out of, if it can (SetWalkTargetAwayFrom of HURT_BY_ENTITY)."""
    a = _vbrain_start(srv)
    run_command(a, "time set 1000")
    x, y, z = VBRAIN
    stays = _vbrain(a, 2.5, 0.5, f",{NO_SPEED}", tag="stays")
    runs = _vbrain(a, -1.5, 0.5, tag="runs")
    step_game(a, SETTLED)
    scared = lambda e: "panic" in _brain(a, e)["activities"]                             # noqa: E731
    apart = lambda e: _flat_distance(e, SPAWN[0], SPAWN[2])                              # noqa: E731
    assert not scared(stays) and not scared(runs)
    for tag in ("stays", "runs"):
        run_command(a, f"damage {_vbrain_one(tag)} 1 minecraft:player_attack by Alice")
    # (It is asked what hurt it every twenty ticks, and knows for forty.)
    assert _vbrain_waits(a, lambda: scared(stays) and scared(runs), 25, step=1) is not None, (_brain(a, stays), _brain(a, runs))
    assert _memories(a, stays)["hurt_by_entity"] == "Alice" and _memories(a, stays)["hurt_by"] != "-", _memories(a, stays)
    assert _vbrain_waits(a, lambda: apart(runs) > 6 and not scared(runs), 400) is not None, (runs.pos, _brain(a, runs))
    step_game(a, 60)
    memory = _memories(a, stays)
    assert scared(stays) and (memory["hurt_by"], memory["hurt_by_entity"]) == ("-", "Alice"), memory
    a.go(x - 5.0, y, z + 0.5)
    settle(a)
    assert _until(a, lambda: not scared(stays), 3) is not None and _memories(a, stays)["hurt_by_entity"] == "-", _brain(a, stays)


@test()
def villager_brain_talks_of_a_golem(srv: Server):
    """Villager.gossip: when one is told something and five about it, itself among them, have slept within a day and seen no golem, there is
    one (spawnGolemIfNeeded). Four are not enough - where three are, of those that are afraid."""
    a = _vbrain_start(srv)
    step_game(a, 1210)                              # (villager_brain_shares_what_it_has_too_much_of: the first minute)
    run_command(a, "time set 1000")
    _vbrain_pen(a, 7, 0, 3, 3)
    # (None of them is of an age to have a child, and each has something of its own to tell.)
    slept = ',Age:6000,Brain:{memories:{"minecraft:last_slept":{value:1L}}}'
    news = lambda i: slept + f',Gossips:[{{Type:"minor_negative",Value:100,Target:[I;{i},2,3,4]}}]'                    # noqa: E731
    crowd = [_vbrain(a, 7.5 + 2 * (i % 2), 0.5 + 2 * (i // 2), news(i), tag=f"g{i}") for i in range(4)]
    told = lambda: any(len(_vbrain_heard(a, f"g{i}")) > 1 for i in range(4))            # noqa: E731
    assert _vbrain_waits(a, told, 2500, step=20) is not None, [_brain(a, e) for e in crowd]
    assert not of_type(a, "kIronGolem"), "four are not five"
    crowd.append(_vbrain(a, 8.5, 1.5, news(4), tag="g4"))
    # (Who has talked does not for a minute: two of the five have it behind them by then.)
    assert _vbrain_waits(a, lambda: of_type(a, "kIronGolem"), 4000, step=20) is not None, [_brain(a, e) for e in crowd]
    assert len(of_type(a, "kIronGolem")) == 1
    assert all(_memories(a, e)["golem_detected_recently"].startswith("true") for e in crowd), [_memories(a, e) for e in crowd]


def _vbrain_pen(a: Client, dx: int, dz: int, wide: int, deep: int, high: int = 1) -> None:
    """A fence about so many blocks by so many: the first of them, in the north-west, is so far from Alice. (Off a bed beside it one gets over a
    single fence, here as in vanilla: 1.5 is no more than a jump above 0.5625.)"""
    x, y, z = VBRAIN[0] + dx, VBRAIN[1], VBRAIN[2] + dz
    run_command(a, f"fill {x - 1} {y} {z - 1} {x + wide} {y + high - 1} {z + deep} oak_fence")
    run_command(a, f"fill {x} {y} {z} {x + wide - 1} {y + high - 1} {z + deep - 1} air")


@test()
def villager_brain_gives_its_bed_back_as_the_server_stops():
    """Villager.releasePoi: one that dies in the nether gives its bed in the overworld back, and be it in the breath in which the server is
    told to stop: what is said to a game that goes no more round is heard before it writes down which places are taken."""
    world = tempfile.mkdtemp(prefix="mc-world-")
    srv = None
    try:
        srv = Server(EXE, world=world)
        a = _vbrain_start(srv)
        x, y, z = VBRAIN
        _, head = _vbrain_bed(a, 5, 0)
        place = _vbrain_told_place(head)
        home = lambda e: _memories(a, e)["home"]                                        # noqa: E731
        v = _vbrain(a, 3.5, 4.5, f",{NO_SPEED}")
        assert _vbrain_waits(a, lambda: home(v) == place, 250) is not None, _brain(a, v)
        run_command(a, "execute in minecraft:the_nether run tp @e[tag=v] 10.5 70 8.5")
        cross_over(a, "execute in minecraft:the_nether run tp @s 8.5 70 8.5")
        pass_ticks((a,), lambda _: len(of_type(a, "kVillager")) == 1)
        # (Twenty loops a second: what is mailed to the overworld and that it is to stop reach it in the same one.)
        run_command(a, "tick rate 20")
        a.send_together(("chat_command", mc.mc_str("kill @e[type=villager]")), ("chat_command", mc.mc_str("stop")))
        assert srv.proc.wait(timeout=30) == 0, srv.read_log()
        srv.stop()

        srv = Server(EXE, world=world)
        a = _vbrain_start(srv)
        cross_over(a, f"execute in minecraft:overworld run tp @s {SPAWN[0]} {SPAWN[1]} {SPAWN[2]}")
        assert a.block_at(head) == bed("kRedBed", "south", "head")
        other = _vbrain(a, 3.5, 4.5, f",{NO_SPEED}", tag="other")
        assert _vbrain_waits(a, lambda: home(other) == place, 250) is not None, _brain(a, other)
    finally:
        if srv is not None:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def villager_brain_shares_what_it_has_too_much_of(srv: Server):
    """TradeWithVillager: one that is idle goes to another (InteractWith), and while they stand together it is told what the other has
    heard - once a minute, and it is worth less to who is told -, and a farmer throws the other its food: of more than half a
    stack the half, and of the rest what is over twenty-four; and half its wheat, if that is more than half a stack. What the other's
    trade asks for and its own does not it is thrown as well."""
    a = _vbrain_start(srv)
    # (Nobody tells anybody anything in the first minute of a world: Villager.gossip counts from nought.)
    step_game(a, 1210)
    run_command(a, "time set 1000")                 # (idle until 12000: who has no workplace and no bell has nothing else)
    of_whom = {"farmer": "[I; 5, 6, 7, 8]", "other": "[I; 1, 2, 3, 4]"}       # ...each has heard something
    gossips = lambda tag: f',Gossips:[{{Type:"minor_negative",Value:100,Target:{of_whom[tag]}}}]'      # noqa: E731
    _vbrain_pen(a, 7, 0, 3, 3)
    farmer = _vbrain(a, 7.5, 0.5, _vbrain_trade("farmer") + _vbrain_carries(bread=64, wheat=40) + gossips("farmer"), tag="farmer")
    other = _vbrain(a, 9.5, 2.5, _vbrain_trade("librarian") + _vbrain_carries(wheat_seeds=50) + gossips("other"), tag="other")
    thrown = lambda what: sum(e.data[D_ITEM][1][1] for e in items_of(a, what))          # noqa: E731
    # Of the seven things there are to do one starts at once, two parts in five it is this one; the walks in the pen and the pauses are
    # half a hundred ticks each.
    assert _vbrain_waits(a, lambda: thrown("kBread") == 40 and thrown("kWheatSeeds") == 26, 2000) is not None, \
        (_brain(a, farmer), _brain(a, other), {what: thrown(what) for what in ("kBread", "kWheat", "kWheatSeeds")})
    assert _vbrain_has(a, "farmer") == {"bread": 24, "wheat": 20} and thrown("kWheat") == 20, _vbrain_has(a, "farmer")
    assert _vbrain_has(a, "other") == {"wheat_seeds": 24}, "half of fifty, and then the one over twenty-four"
    for what, who in (("kBread", farmer), ("kWheatSeeds", other)):
        assert _entity_tag(a, _dashed(items_of(a, what)[0]), "Thrower") == _uuid_shown(who.uuid), what
    # (Whichever of the two came first to the other is told, and that is all for a minute: of the other nobody asks any more.)
    knows = {tag: _vbrain_heard(a, tag) for tag in of_whom}
    (told,) = [tag for tag, those in knows.items() if len(those) == 2]
    (teller,) = of_whom.keys() - {told}
    assert knows[teller] == {of_whom[teller]: ('"minor_negative"', "100")}, knows
    assert knows[told] == {of_whom[told]: ('"minor_negative"', "100"), of_whom[teller]: ('"minor_negative"', "80")}, knows


@test()
def villager_brain_has_a_child_where_there_is_a_bed_for_it(srv: Server):
    """VillagerMakeLove: two that have eaten, or have enough with them, find each other, and after some fifteen seconds of it they have a
    child, in a bed that nobody has and that they can get to: that is its bed. Where there is none they are cross - and have eaten all the
    same."""
    a = _vbrain_start(srv)
    run_command(a, "time set 1000")
    x, y, z = VBRAIN
    # Three beds for two in the one pen, none in the other, whose fence nobody gets over.
    _vbrain_pen(a, 7, -2, 7, 5, high=2)
    heads = {_vbrain_bed(a, dx, -2)[1] for dx in (8, 10, 12)}
    _vbrain_pen(a, -13, -2, 5, 5)
    fed = _vbrain_carries(bread=3)                  # (four each: twelve are what a child takes)
    parents = [_vbrain(a, dx, 1.5, fed, tag=f"p{i}") for i, dx in enumerate((8.5, 11.5))]
    cross = [_vbrain(a, dx, 0.5, fed, tag=f"q{i}") for i, dx in enumerate((-12.5, -9.5))]
    mark = len(a.entity_log)
    events = lambda e: [what for name, eid, what in a.entity_log[mark:] if name == "entity_event" and eid == e.id]      # noqa: E731
    child = lambda: [e for e in of_type(a, "kVillager").values() if e.data.get(mc.AGEABLE_DATA["kBaby"], (0, False))[1]]    # noqa: E731
    # (Finding each other is one part in six of what begins at once - and then 275 to 324 ticks.)
    assert _vbrain_waits(a, lambda: child() and all(13 in events(e) for e in cross), 3000, step=10) is not None, \
        [(_brain(a, e), events(e)) for e in parents + cross]
    (young,) = child()
    homes = [_memories(a, e)["home"] for e in (*parents, young)]
    assert sorted(homes) == sorted(_vbrain_told_place(at) for at in heads), homes
    assert _brain(a, young)["profession"] == "minecraft:none" and _entity_tag(a, _dashed(young), "Age").startswith("-2")
    for i, e in enumerate(parents):
        assert 18 in events(e) and 13 not in events(e), events(e)
        assert 0 < int(_entity_tag(a, _vbrain_one(f"p{i}"), "Age")) <= 6000
        assert _vbrain_has(a, f"p{i}") == {} and _entity_tag(a, _vbrain_one(f"p{i}"), "FoodLevel") == "0b"
    for i, e in enumerate(cross):
        assert 18 in events(e) and events(e).count(13) == 1, events(e)
        assert _vbrain_has(a, f"q{i}") == {} and _entity_tag(a, _vbrain_one(f"q{i}"), "Age") == "0"
    assert len(of_type(a, "kVillager")) == 5


@test()
def villager_brain_shows_what_it_gives(srv: Server):
    """ShowTradesToPlayer: who stands before it with something in the hand that it asks for sees in its hand what it gives for that - of
    several one after the other, two seconds each, none that is sold out -, another thing as soon as another is held, and nothing when
    it asks for none of it."""
    a = _vbrain_start(srv)
    run_command(a, "time set 1000")
    offer = lambda buy, sell, more="": f'{{buy:{{id:"minecraft:{buy}",count:1}},sell:{{id:"minecraft:{sell}",count:1}},maxUses:9{more}}}'     # noqa: E731
    offers = ",".join((offer("emerald", "diamond", ",uses:9"), offer("emerald", "bone"), offer("stick", "apple"),
                       offer("coal", "book", ',buyB:{id:"minecraft:emerald",count:2}')))
    v = _vbrain(a, 3.5, 0.5, f",{NO_SPEED}" + _vbrain_trade("librarian") + ",Offers:{Recipes:[" + offers + "]}")
    hand = lambda: v.equipment.get(mc.EQUIPMENT_SLOT["kMainhand"])              # noqa: E731
    give(a, 36, I["kEmerald"])
    give(a, 37, I["kStick"])
    hold(a, 0)
    settle(a)
    # (Who is about it is looked for every twenty ticks; what it does with whom it sees begins in the next.)
    assert _vbrain_waits(a, lambda: hand() == plain("kBone"), 45, step=1) is not None, (hand(), _brain(a, v))
    # (Whom it deals with it is told anew in every tick, and has forgotten by the end of it: the gate of TradeWithVillager, which is at
    # nothing with a player, begins, ends and has INTERACTION_TARGET erased - GateBehavior.doStop.)
    memory = _memories(a, v)
    assert "ShowTradesToPlayer" in _brain(a, v)["behaviors"] and (memory["interaction_target"], memory["look_target"]) == ("-", "Alice"), _brain(a, v)
    # The tick it began in is the first of the forty.
    assert _until(a, lambda: hand() == plain("kBook"), 45) == 39 and _until(a, lambda: hand() == plain("kBone"), 45) == 40
    # (What a thought puts into its hand is told in its next tick: LivingEntity.detectEquipmentUpdates stands ahead of the brain.)
    hold(a, 1)
    settle(a)
    assert _until(a, lambda: hand() == plain("kApple"), 4) == 2, (hand(), _brain(a, v))
    hold(a, 2)
    settle(a)
    assert _until(a, lambda: not hand(), 4) == 2, hand()

    # A stack that is used up in the hand is no other one: what was shown for it is shown on. One that went elsewhere whole - into the
    # other hand, out of a creative player's inventory - is.
    def goes(how, shown_on: bool, what: str) -> None:
        hold(a, 2)
        give(a, 36, I["kEmerald"])
        hold(a, 0)
        settle(a)
        step_game(a, 1)
        assert _vbrain_waits(a, lambda: hand() == plain("kBone"), 45, step=1) is not None, (what, hand(), _brain(a, v))
        how()
        settle(a)
        step_game(a, 4)
        assert hand() == (plain("kBone") if shown_on else None), (what, hand())
        run_command(a, "kill @e[type=item]")

    goes(lambda: action(a, DROP_ALL), True, "dropped")
    goes(lambda: action(a, SWAP_HANDS), False, "in the other hand")
    goes(lambda: give(a, 36, 0, 0), False, "taken away")
    # And so is the empty hand of somebody else who stands nearer.
    goes(lambda: action(a, DROP_ALL), True, "dropped again")
    give(a, 36, I["kEmerald"])
    b = srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    settle(a, b)
    step_game(a, 25)
    assert hand() in (plain("kBone"), plain("kBook")), hand()       # (one after the other, all along)
    b.go(VBRAIN[0] + 2.0, VBRAIN[1], VBRAIN[2] + 0.5)
    settle(a, b)
    assert _until(a, lambda: not hand(), 25) is not None, (hand(), _brain(a, v))


@test()
def villager_brain_thanks_a_hero(srv: Server):
    """GiveGiftToHero: when a hero of a village has been in its sight for half a minute it turns to them, and a second later throws them a
    gift of its trade's."""
    a = _vbrain_start(srv)
    run_command(a, "time set 1000")
    v = _vbrain(a, 3.5, 0.5, f",{NO_SPEED}" + _vbrain_trade("armorer"))
    step_game(a, SETTLED)
    run_command(a, "effect give Alice hero_of_the_village 1000")
    step_game(a, 600)
    assert not of_type(a, "kItem")
    assert _vbrain_waits(a, lambda: of_type(a, "kItem"), 40, step=2) is not None, _brain(a, v)
    (gift,) = of_type(a, "kItem").values()
    assert gift.data[D_ITEM][1][0] in {I[f"kChainmail{part}"] for part in ("Helmet", "Chestplate", "Leggings", "Boots")}, gift.data
    assert _entity_tag(a, _dashed(gift), "Thrower") == _uuid_shown(v.uuid)
    where, how = gift.spawned
    assert math.dist(where, v.pos) < 2.5 and how[0] < 0 and abs(how[2]) < 0.1, (gift.spawned, v.pos)         # (at her, who is west of it)


@test()
def villager_brain_comes_to_who_trades(srv: Server):
    """LookAndFollowTradingPlayerSink: whoever trades with it is looked at and followed, to two blocks, as long as they are within four -
    and it goes its way when they close the screen."""
    a = _vbrain_start(srv)
    run_command(a, "time set 1000")
    offers = ',Offers:{Recipes:[{buy:{id:"minecraft:stick",count:1},sell:{id:"minecraft:bone",count:1},maxUses:9}]}'
    v = _vbrain(a, 3.8, 0.5, _vbrain_trade("librarian") + offers)
    step_game(a, 1)
    _use_on(a, v, None)
    assert a.window and a.window["type"] == "kMerchant", a.window
    step_game(a, 3)
    assert _does(a, v, "LookAndFollowTradingPlayerSink") and _memories(a, v)["walk_target"] == _memories(a, v)["look_target"] == "Alice", _brain(a, v)
    step_game(a, 60)
    assert _flat_distance(v, SPAWN[0], SPAWN[2]) < 2.6 and _does(a, v, "LookAndFollowTradingPlayerSink"), (v.pos, _brain(a, v))
    close_window(a)
    settle(a)
    # (What it stops it forgets behind all that begins in that tick. In the next one it may come to her again of its own accord: it looks at who
    # is near, and SetWalkTargetFromLookTarget is one of the things it does when idle.)
    step_game(a, 1)
    assert not _does(a, v, "LookAndFollowTradingPlayerSink") and _memories(a, v)["walk_target"] == "-", _brain(a, v)


@test()
def villager_brain_is_left_alone(srv: Server):
    """Whom it is about to have a child with (VillagerMakeLove) or trades with (TradeWithVillager) dies in the middle of it: that is over in
    its next tick (BehaviorUtils.targetIsValid), nothing is eaten and nobody is born, and it goes on with its day."""
    a = _vbrain_start(srv)
    _vbrain_pen(a, 7, 0, 3, 3)
    for behavior, memory, age in (("VillagerMakeLove", "breed_target", 0), ("TradeWithVillager", "interaction_target", 6000)):
        run_command(a, "time set 1000")
        two = {tag: _vbrain(a, dx, dz, f",Age:{age}" + _vbrain_carries(bread=3), tag=tag) for tag, dx, dz in (("p", 7.5, 0.5), ("q", 9.5, 2.5))}
        at_it = lambda: [tag for tag, e in two.items() if _does(a, e, behavior)]        # noqa: E731, B023
        assert _vbrain_waits(a, at_it, 2500, step=2) is not None, (behavior, [_brain(a, e) for e in two.values()])
        tag = at_it()[0]
        one, (other,) = two[tag], [e for t, e in two.items() if t != tag]
        assert _memories(a, one)[memory] == _brain(a, other)["name"], (behavior, _brain(a, one))
        run_command(a, f"kill @e[type=villager,tag=!{tag}]")
        step_game(a, 1)
        assert not _does(a, one, behavior) and _memories(a, one)[memory] == "-", (behavior, _brain(a, one))
        step_game(a, 330)
        assert len(of_type(a, "kVillager")) == 1 and _vbrain_has(a, tag) == {"bread": 3}, (behavior, _vbrain_has(a, tag))
        assert "idle" in _brain(a, one)["activities"]
        run_command(a, "kill @e[type=villager]")
        step_game(a, 21)


@test()
def villager_brain_plays(srv: Server):
    """The young play by day: one runs after another, and that one from it (PlayTagWithOtherKids), and one that is alone jumps on a bed (NearestBedSensor,
    JumpOnBed) - as often as it likes, and nobody lies in it."""
    a = _vbrain_start(srv)
    run_command(a, "time set 3000")                 # (PLAY, until 6000)
    young = ",Age:-20000"
    # Who is chased runs to some place in the village - so there has to be one: where somebody has a workplace.
    run_command(a, f"setblock {VBRAIN[0] - 6} {VBRAIN[1]} {VBRAIN[2]} composter")
    works = _vbrain(a, -4.5, 0.5, f",{NO_SPEED}", tag="works")
    assert _vbrain_waits(a, lambda: _vbrain_profession(works) == mc.VILLAGER_PROFESSION["kFarmer"], 150) is not None, _brain(a, works)
    run_command(a, "time set 3000")
    one, two = _vbrain(a, 9.5, 0.5, young, tag="one"), _vbrain(a, 11.5, 0.5, young, tag="two")
    chases = lambda who, whom: _memories(a, who)["interaction_target"] == _brain(a, whom)["name"]          # noqa: E731
    step_game(a, 1)
    assert _brain(a, one)["name"] and _brain(a, one)["name"] != _brain(a, two)["name"]
    # (They see each other within twenty ticks, twice - VILLAGER_BABIES counts what NEAREST_LIVING_ENTITIES has found -, and then it is one
    # time in ten.)
    assert _vbrain_waits(a, lambda: chases(one, two) or chases(two, one), 300) is not None, (_brain(a, one), _brain(a, two))
    assert "play" in _brain(a, one)["activities"]
    runs = lambda who, by: chases(by, who) and _memories(a, who)["walk_target"].startswith("BlockPos")      # noqa: E731
    assert _vbrain_waits(a, lambda: runs(one, two) or runs(two, one), 1500, step=2) is not None, (_brain(a, one), _brain(a, two))
    run_command(a, "kill @e[type=villager]")
    step_game(a, 22)
    run_command(a, "time set 3000")
    # (In a pen: one that has strolled off by then gives its bed up after a hundred ticks on the way, MAX_TIME_TO_REACH_BED.)
    _vbrain_pen(a, 7, -1, 5, 6, high=2)
    foot, head = _vbrain_bed(a, 9, 0)
    alone = _vbrain(a, 7.5, 2.5, young, tag="alone")
    # Two parts in five or six of what begins at once, and the rest is over in half a hundred ticks.
    assert _vbrain_waits(a, lambda: _does(a, alone, "JumpOnBed"), 1500) is not None, _brain(a, alone)
    assert _memories(a, alone)["nearest_bed"] == _vbrain_told_place(head), _memories(a, alone)
    # A bed is nine sixteenths high: a leap, of a block and a quarter, is over it by more than half a block at its height.
    leaps = lambda: alone.pos[1] > VBRAIN[1] + 1.1 and math.dist(alone.pos[::2], (head[0] + 0.5, head[2])) < 1.8       # noqa: E731
    # (One that thinks of the bed in its first tick is not on the ground yet, and gets no way there: it stands for its hundred ticks, and thinks of it
    # again later.)
    assert _vbrain_waits(a, leaps, 1500, step=2) is not None, (alone.pos, _brain(a, alone))
    assert a.block_at(head) == bed("kRedBed", "south", "head")


@test()
def villager_brain_meets_at_the_bell(srv: Server):
    """The bell it has found is where it goes in the afternoon (SetWalkTargetFromBlockMemory of MEETING_POINT, to six blocks of it): it is its
    own as a bed is, with room for thirty-two of them. Two that stand by it talk."""
    a = _vbrain_start(srv)
    x, y, z = VBRAIN
    bell = (x + 14, y, z)
    run_command(a, "time set 9000")                 # (MEET, until 11000)
    run_command(a, f"setblock {bell[0]} {bell[1]} {bell[2]} bell")
    crowd = [_vbrain(a, -9.5, dz, tag=f"m{dz}") for dz in (-1.5, 1.5)]
    apart = lambda e: sum(abs(math.floor(p) - b) for p, b in zip(e.pos, bell))                         # noqa: E731
    assert all(apart(e) > 20 for e in crowd)
    # (Found within two hundred ticks, as a bed is; twenty blocks are a hundred and fifty ticks' walk.)
    # They stroll about it meanwhile, once in nine seconds.
    assert _vbrain_waits(a, lambda: all(apart(e) <= 6 for e in crowd), 1500, step=10) is not None, [(e.pos, _brain(a, e)) for e in crowd]
    for e in crowd:
        assert _memories(a, e)["meeting_point"] == _vbrain_told_place(bell) and "meet" in _brain(a, e)["activities"], _brain(a, e)
    run_command(a, "kill @e[type=villager]")
    run_command(a, "time set 9000")
    # Who stands within four blocks of it turns to another it sees there, one tick in a hundred (SocializeAtBell). What it does with them is
    # what it does with whom it meets elsewhere (TradeWithVillager), and here nothing else begins that.
    here = [_vbrain(a, dx, 2.5, f",{NO_SPEED}{_vbrain_knows(meeting_point=bell)}", tag="here") for dx in (13.0, 15.5)]
    step_game(a, SETTLED)
    talks = lambda one, to: _does(a, one, "TradeWithVillager") and _memories(a, one)["interaction_target"] == _brain(a, to)["name"]     # noqa: E731
    assert _vbrain_waits(a, lambda: talks(*here) or talks(*reversed(here)), 1200, step=2) is not None, [_brain(a, e) for e in here]


@test()
def villager_brain_hides_from_a_bell(srv: Server):
    """ReactToBell, LocateHidingPlace, SetHiddenState: who hears a bell that is rung goes to a bed, any within 32 blocks, to two blocks of
    it, and is there until fifteen seconds after the bell; then it goes on with its day. One that has no bed to hide by, and none of its
    own, has nowhere to go and stays frightened; one that is further than 32 blocks from the bell has not heard it."""
    a = _vbrain_start(srv)
    run_command(a, "time set 3000")
    x, y, z = VBRAIN
    bell = (x, y, z - 4)
    run_command(a, f"setblock {bell[0]} {bell[1]} {bell[2]} bell")
    near = _vbrain(a, 3.5, 2.5, tag="near")
    # (33 blocks from the bell: within the 48 it looks for ears in, over the 32 it is heard - and Alice sees nobody beyond 32 of her.)
    far = _vbrain(a, 0.5, 29.5, f",{NO_SPEED}", tag="far")
    step_game(a, SETTLED)

    def ring(seq: int) -> None:
        click(a, bell, 3, seq=seq, cursor=(0.5, 0.5, 1.0))
        collect(a)
        step_game(a, 1)                             # (the ring is an event of this tick, ahead of its entities)

    def hides(e) -> bool:
        return "hide" in _brain(a, e)["activities"]

    ring(1)
    assert hides(near) and _memories(a, near)["heard_bell_time"] == "0 ticks ago", _brain(a, near)
    assert not hides(far) and _memories(a, far)["heard_bell_time"] == "-", _brain(a, far)
    step_game(a, 320)
    assert hides(near) and _memories(a, near)["hiding_place"] == "-", _brain(a, near)

    _, head = _vbrain_bed(a, 16, 0)
    place = _vbrain_told_place(head)
    ring(2)
    rung = _vbrain_now(a)
    # (A stroll it is on ends first: eleven blocks at the most.)
    assert _until(a, lambda: _memories(a, near)["hiding_place"] == place, 150) is not None, _brain(a, near)
    left = 299 - (_vbrain_now(a) - rung)
    there = _until(a, lambda: _flat_distance(near, head[0] + 0.5, head[2] + 0.5) < 2.7, left)
    assert there is not None and hides(near), (near.pos, _brain(a, near))
    step_game(a, left - there)
    assert hides(near) and _memories(a, near)["heard_bell_time"] == "299 ticks ago", _brain(a, near)
    step_game(a, 1)
    memory = _memories(a, near)
    assert not hides(near) and "idle" in _brain(a, near)["activities"], _brain(a, near)
    assert (memory["heard_bell_time"], memory["hiding_place"]) == ("-", "-"), memory


# RaidVillage and what begins with _raid: raids.py.
@test()
def villager_brain_lives_through_a_raid():
    """SetRaidStatus, once in twenty looks: while the next wave is waited for a villager rings the bell it is by (RingBell) - from which nobody hides
    then -; while one is there it hides by a bed within 24 blocks (LocateHidingPlace); and when the raid is won it cheers and sends up
    rockets of one colour (CelebrateVillagersSurvivedRaid) until that is over. Then it is what the hour says (ResetRaidStatus)."""
    BELL_RINGS, CHEERS = mc.SOUND["kBlockBellUse"], mc.SOUND["kEntityVillagerCelebrate"]
    # The first wave of two is over, and nobody of it left: the second comes when its three hundred ticks have gone by.
    with _raid_village([_raid(groups=2, spawned=1, cooldown=300, health=0.0)]) as v:
        a = _vbrain_start(v.srv)
        run_command(a, "time set 1000")
        _raid_come(a)
        # Eight about the bell, 18 to 22 blocks from the bed.
        bell = (156, -60, 6)
        setblock(a, bell, "bell[attachment=floor,facing=north]")
        crowd = [_mob(a, "kVillager", f"summon villager {bell[0] + dx + 0.5} -60 {bell[2] + dz + 0.5} "
                                      f"{{OnGround:1b,{NO_SPEED}{_vbrain_knows(meeting_point=bell)}}}")
                 for dx in (-2, 0, 2) for dz in (-1, 0, 1) if (dx, dz) != (0, 0)]
        at_it = lambda what: [e for e in crowd if what in _brain(a, e)["activities"]]                   # noqa: E731
        mark = len(a.sounds)
        rings = lambda: [s for s in a.sounds[mark:] if s[0] == BELL_RINGS]                              # noqa: E731
        # Each finds out within so many ticks, one in twenty a tick, and rings then as often: of eight one has long before a hundred.
        assert _until(a, rings, 100) is not None, [_brain(a, e) for e in crowd]
        assert at_it("pre_raid") and not at_it("hide"), [_brain(a, e) for e in crowd]
        assert math.dist(rings()[0][2], (bell[0] + 0.5, bell[1] + 0.5, bell[2] + 0.5)) < 0.01, rings()

        # One of the wave is there again, which none of them sees.
        lead = _mob(a, "kVindicator", "summon vindicator 136.5 -60 24.5 {RaidId:4,Wave:1,CanJoinRaid:1b,NoAI:1b}")
        hides = lambda: [e for e in at_it("raid") if _memories(a, e)["hiding_place"] == _vbrain_told_place(RAID_BED)]     # noqa: E731
        # (Before the wave they stroll, and none of them can: such a walk is given up after 150 to 250 ticks, and with one in mind nobody hides.)
        assert _vbrain_asks(a, hides, 300) is not None, [_brain(a, e) for e in crowd]
        assert all(_memories(a, e)["heard_bell_time"].endswith(" ticks ago") for e in crowd) and not at_it("hide"), [_brain(a, e) for e in crowd]

        # It is gone, and the second wave as it comes: the raid is won forty ticks later.
        _vbrain_told(a, False)
        mark = len(a.sounds)
        run_command(a, f"kill {_by_uuid(lead)}")
        # (It may come where she does not see it, but she hears it.)
        assert _until(a, lambda: mc.SOUND["kEventRaidHorn"] in [s[0] for s in a.sounds[mark:]], 320) is not None, a.bar_log[-3:]
        for kind in ("vindicator", "pillager", "evoker", "witch", "ravager"):
            run_command(a, f"kill @e[type={kind}]")
        assert _until(a, lambda: bars_of(a) and bars_of(a)[0]["name"] == tr("event.minecraft.raid.victory.full"), 100) is not None, bars_of(a)
        mark = len(a.sounds)
        # (One look in two hundred is a rocket, of eight for some five hundred ticks: that there is none is one time in five hundred million.)
        assert _until(a, lambda: of_type(a, "kFireworkRocket"), 540) is not None
        _vbrain_told(a, True)
        assert any(_does(a, e, "CelebrateVillagersSurvivedRaid") for e in at_it("raid")), [_brain(a, e) for e in crowd]
        _vbrain_told(a, False)
        rocket = next(iter(of_type(a, "kFireworkRocket").values()))
        thing = _entity_tag(a, _dashed(rocket), "FireworksItem")
        shown = re.fullmatch(r'\{(.*)\}', thing)[1]
        assert 'id: "minecraft:firework_rocket"' in shown and "count: 1" in shown and shown.count("shape: ") == 1, thing
        flight, colour = re.search(r"flight_duration: (\d+)b", thing), re.search(r"colors: \[(\d+)\]", thing)
        assert 'shape: "burst"' in shown and colour and int(colour[1]) in VBRAIN_ROCKETS and (flight is None or int(flight[1]) < 3), thing

        assert _until(a, lambda: not a.bars, 640) is not None, bars_of(a)
        assert CHEERS in [s[0] for s in a.sounds[mark:]], "nobody cheered"
        # (All of them have heard the bell, and now that no raid is about they hide from it, as late as it is: until they know where.)
        assert _vbrain_asks(a, lambda: len(at_it("idle")) == len(crowd), 600) is not None, [_brain(a, e) for e in crowd]


@test()
def villager_brain_is_told_anything(srv: Server):
    """A tag may have a villager remember any place, of any dimension, and any time, lie anywhere and be of any age: it thinks through
    a day of that, and the server is none the worse for it."""
    a = _vbrain_start(srv)
    lowest, highest = -2 ** 31, 2 ** 31 - 1
    never, ever = f"{-2 ** 63}L", f"{2 ** 63 - 1}L"
    place = lambda of, *at: f'{{value:{{dimension:"minecraft:{of}",pos:[I;{at[0]},{at[1]},{at[2]}]}}}}'      # noqa: E731
    tags = []
    for of in ("overworld", "the_nether", "nowhere"):
        for at in ((highest, highest, highest), (lowest, lowest, lowest), (lowest, 0, highest), (8, highest, 8), (8, lowest, 8), (8, -61, 8),
                   (0, 0, 0)):
            memories = ",".join(f'"minecraft:{key}":{place(of, *at)}' for key in ("home", "job_site", "meeting_point"))
            tags.append(f",Brain:{{memories:{{{memories}}}}}" + _vbrain_trade("farmer"))
            tags.append(f',Brain:{{memories:{{"minecraft:potential_job_site":{place(of, *at)}}}}}')
    for when in (never, ever, "0L", "-1L"):
        times = ",".join(f'"minecraft:{key}":{{value:{when}}}' for key in ("last_slept", "last_woken", "last_worked_at_poi"))
        tags.append(f',Brain:{{memories:{{{times},"minecraft:golem_detected_recently":{{value:1b,ttl:{when}}}}}}}')
    tags += [f",sleeping_pos:[I;{at},{at},{at}]" for at in (lowest, highest, 0)] + [f",Age:{age}" for age in (lowest, highest, -1, 1)]
    tags += [",sleeping_pos:[I;8,-61,8]", ',Brain:{memories:{"minecraft:home":7,"minecraft:job_site":{value:{pos:[I;1]}}}}', ",Brain:[]"]
    # On a field with something of everything to do, and a fence about it: who has a place ten thousand miles off does not get there.
    x, y, z = VBRAIN
    _vbrain_pen(a, 2, -6, 13, 18)
    run_command(a, f"fill {x + 4} {y - 1} {z - 4} {x + 12} {y - 1} {z + 4} farmland[moisture=7]")
    run_command(a, f"fill {x + 4} {y} {z - 4} {x + 12} {y} {z + 4} wheat[age=7]")
    for i, block in enumerate(("composter[level=8]", "bell", "lectern", "barrel")):
        run_command(a, f"setblock {x + 4} {y} {z + 6 + i} {block}")
    _vbrain_bed(a, 8, 6)
    for i, more in enumerate(tags):
        _vbrain(a, 4.5 + i % 9, -3.5 + i // 9, more, tag=f"t{i}")
    for hour in (18000, 2500, 9500, 11500, 3500, 18000):
        run_command(a, f"time set {hour}")
        _vbrain_told(a, False)
        step_game(a, 115)
        _vbrain_told(a, True)                       # (...and tells an operator all of it)
        step_game(a, 5)
        run_command(a, f"damage {_vbrain_one('t3')} 0.1")
    alive = of_type(a, "kVillager")
    # (One of an age of its own is grown for ever, or for a very long time young; none of them has gone.)
    assert len(alive) == len(tags), (len(alive), len(tags))
