# SPDX-License-Identifier: GPL-3.0-or-later
# The warden (server/mobs/mob_warden.cpp). What a vanilla server shows of the same: tools/vanilla/mob_steps/warden.py.
#
# Ticks are counted from the one it was summoned in, its first; whatever comes with a sensor's turn or with the first look at its
# suspects' UUIDs (AngerManagement.conversionDelay: one second or two) is waited for, and counted from there. What a memory has n
# ticks for is gone n ticks later if it was set before its brain's tick (what it hears, who hits it), and n + 1 if in it.

W_HEARD = {value: name[len("kEntityWarden"):] for name, value in mc.SOUND.items() if name.startswith("kEntityWarden")}
W_ANGER = mc.WARDEN_DATA["kClientAngerLevel"]
W_NOT_YET = '"minecraft:dig_cooldown":{value:{},ttl:1200L}'      # it is not to dig itself in within a minute


def _warden(a: Client, x: float, y: float, z: float, more: str = "", memories: str = W_NOT_YET, tag: str = "w"):
    """A warden that stands where it is put. (One with a tag is finished by it: what its Brain holds is what this says.)"""
    return _mob(a, "kWarden", f'summon warden {x} {y} {z} {{Tags:["{tag}"],{NO_SPEED},OnGround:1b,Brain:{{memories:{{{memories}}}}}{"," + more if more else ""}}}')


def _warden_is(tag: str = "w") -> str:
    """The warden of that tag - near who asks, and so in this dimension: of what is in any the answer comes some loops later."""
    return f"@e[tag={tag},limit=1,distance=..99]"


def _warden_shield(a: Client, chest: str | None = None) -> None:
    """She has a shield in her other hand - and something on her chest -, and holds it up to the south, for long enough that it blocks."""
    change_mode(a, "gamemode creative")
    give(a, 45, I["kShield"])
    if chest:
        give(a, 6, I[chest])
    collect(a)
    change_mode(a, "gamemode survival")
    use(a, 1, 0.0, 0.0, hand=1)
    collect(a, ticks=8)


def _warden_pose(e) -> str:
    at = e.data.get(D_POSE, (POSE_T, mc.POSE["kStanding"]))[1]
    return next(name[1:] for name, value in mc.POSE.items() if value == at)


def _warden_heard(a: Client, mark: int, *but: str) -> list:
    """What was heard of a warden since then, but for what it says by itself: that is at its own volume, 4 (getSoundVolume), and what
    it says on purpose never is."""
    return [W_HEARD[s[0]] for s in a.sounds[mark:] if s[0] in W_HEARD and s[3] != 4.0 and W_HEARD[s[0]] not in but]


def _warden_anger(a: Client, tag: str = "w") -> dict:
    """At whom it is angry, by the first int of their UUID, and how much: its `anger`, as an operator is told it."""
    said = said_one(a, f"data get entity {_warden_is(tag)} anger.suspects")
    if said.get("translate") != "commands.data.entity.query":
        return {}       # (none: the list is not there)
    return {int(who): int(anger) for who, anger in re.findall(r"uuid: \[I; (-?\d+),[^\]]*\], anger: (-?\d+)", shown(said["with"][-1]))}


def _warden_int(uuid: str) -> int:
    return struct.unpack(">i", bytes.fromhex(uuid.replace("-", ""))[:4])[0]


def _warden_angry_at(uuid: str, anger: int) -> str:
    """The tag of a warden that is as angry as that at whoever has this UUID."""
    ints = ",".join(map(str, struct.unpack(">iiii", bytes.fromhex(uuid.replace("-", "")))))
    return f"anger:{{suspects:[{{uuid:[I;{ints}],anger:{anger}}}]}}"


W_ALICE = mc.offline_uuid("Alice")


def _warden_steps(a: Client, ticks: int) -> None:
    """step_game(), of ticks in which somebody may die, which is said."""
    run_command(a, f"tick step {ticks}", ticks=ticks + 4)


def _warden_events(a: Client, mark: int, e) -> list:
    return [what[2] for what in a.entity_log[mark:] if what[:2] == ("entity_event", e.id)]


@test(gamemode="survival")
def warden_comes_up_where_a_shrieker_calls_it(srv: Server):
    """SculkShriekerBlockEntity.trySummonWarden, Warden.finalizeSpawn (TRIGGERED), Emerging: the fourth warning is answered by a warden,
    within five blocks. Its client has it come up from the first (ClientboundAddEntityPacket's data, its pose); for as long as that
    takes nothing hurts it but what hurts everything; then it stands - also to who comes to see it only then."""
    a = brain_start(srv)
    at = (8, -60, 20)
    setblock(a, at, "sculk_shrieker[can_summon=true,shrieking=true]{warning_level:4}")
    a.sounds.clear()
    setblock(a, at, "air destroy")
    (e,) = of_type(a, "kWarden").values()
    x, y, z = e.spawned[0]
    assert abs(math.floor(x) - at[0]) <= 5 and abs(math.floor(z) - at[2]) <= 5 and y == -60.0 and x % 1 == z % 1 == 0.5, e.spawned
    assert e.object_data == 1 and _warden_pose(e) == "Emerging", (e.object_data, e.data)
    assert [s for s in a.sounds if s[0] in W_HEARD] == [(mc.SOUND["kEntityWardenAgitated"], 5, (x, y, z), 5.0, 1.0)], a.sounds
    assert a.effects[a.entity_id][mc.EFFECT["kDarkness"]][1] == 260, a.effects
    change_mode(a, "gamemode creative")       # (or it would sniff for her as soon as it can: TryToSniff)
    # It begins to come up in its second tick: in its first its brain chooses to. (EMERGE_DURATION: 134, and it is over in the tick
    # behind those.)
    mark = len(a.sounds)
    step_game(a, 1)
    assert _warden_heard(a, mark) == [], a.sounds[mark:]
    step_game(a, 1)
    assert _warden_heard(a, mark) == ["Emerge"] and set(_brain(a, e)["activities"]) == {"core", "emerge"}, (a.sounds[mark:], _brain(a, e))
    ONE = "@e[type=warden,limit=1]"
    assert said_one(a, f"damage {ONE} 100 minecraft:player_attack") == failure(tr("commands.damage.invulnerable"))
    assert said_one(a, f"damage {ONE} 100 minecraft:explosion") == failure(tr("commands.damage.invulnerable"))
    step_game(a, 134)
    assert _warden_pose(e) == "Emerging" and e.pos == (x, y, z), (e.data, e.pos)
    step_game(a, 1)
    assert _warden_pose(e) == "Standing" and _memories(a, e)["is_emerging"] == "-", (e.data, _memories(a, e))
    assert said_one(a, f"damage {ONE} 1 minecraft:player_attack")["translate"] == "commands.damage.success"
    b = srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    settle(a, b)
    (seen,) = of_type(b, "kWarden").values()
    assert seen.object_data == 0 and _warden_pose(seen) == "Standing", (seen.object_data, seen.data)


@test()
def warden_digs_itself_in(srv: Server):
    """Digging, WardenAi.setDigCooldown: one that nothing has kept for a minute digs - for a hundred ticks, in which nothing hurts it,
    pushes or throws it (isPushable, ignoreExplosion) - and is gone, and leaves nothing; one that was given to stay has its minute anew
    with every tick; one that swims is heard, and gone at once; and one that rides gets off first (ForceUnmount)."""
    a = brain_start(srv)
    x, y, z = SPAWN
    e = _warden(a, x + 3, y, z + 10, memories="", tag="digs")
    kept = _warden(a, x - 3, y, z + 10, "PersistenceRequired:1b", '"minecraft:dig_cooldown":{value:{},ttl:5L}', tag="kept")
    let = _warden(a, x - 7, y, z + 10, memories='"minecraft:dig_cooldown":{value:{},ttl:5L}', tag="let")
    mark = len(a.sounds)
    # In its first tick it chooses to; in its second it does not stand yet (what is new stands on nothing before that is over).
    step_game(a, 2)
    assert _warden_pose(e) == "Standing" and set(_brain(a, e)["activities"]) == {"core", "dig"}, (e.data, _brain(a, e))
    step_game(a, 1)
    assert _warden_pose(e) == "Digging", e.data
    dig = [s for s in a.sounds[mark:] if W_HEARD.get(s[0]) == "Dig"]
    assert [(s[1], s[3], s[4]) for s in dig] == [(5, 5.0, 1.0)], a.sounds[mark:]
    assert said_one(a, "damage @e[tag=digs,limit=1] 100 minecraft:player_attack") == failure(tr("commands.damage.invulnerable"))
    # What it had five ticks for is gone in the sixth, of the one that was not told to stay.
    step_game(a, 2)
    assert _memories(a, let)["dig_cooldown"] == _memories(a, kept)["dig_cooldown"] == "INSTANCE (ttl)"
    step_game(a, 1)
    assert _memories(a, let)["dig_cooldown"] == "-" and set(_brain(a, let)["activities"]) == {"core", "dig"}, _brain(a, let)
    # A boat beside the one that stands shoves it, a cow in the same place pushes it, and what bursts beside it throws it up: none of
    # them does so to the one that digs.
    where = (x + 3, y, z + 10)
    for w in (e, kept):
        run_command(a, f"summon oak_boat {w.pos[0] + 0.9} {y} {w.pos[2]} {{OnGround:1b}}")
    step_game(a, 3)
    assert e.pos == where and kept.pos[0] < x - 3.01, (e.pos, kept.pos)
    run_command(a, "kill @e[type=oak_boat]")
    was = kept.pos[0]
    for w in (e, kept):
        run_command(a, f"summon cow {w.pos[0] + 0.3} {y} {w.pos[2]} {{{NO_SPEED}}}")
    step_game(a, 3)
    assert e.pos == where and kept.pos[0] < was - 0.01, (e.pos, kept.pos)
    run_command(a, "kill @e[type=cow]")
    for w in (e, kept):
        run_command(a, f"summon wind_charge {w.pos[0] + 0.8} {y + 0.6} {w.pos[2]} {{Motion:[0.0d,-0.5d,0.0d],acceleration_power:0.0d}}")
    step_game(a, 3)
    assert e.pos == where and kept.pos[1] > y + 0.2 and not of_type(a, "kWindCharge"), (e.pos, kept.pos)
    step_game(a, 88)        # (its 103rd: a hundred ticks behind the one it began in)
    assert _warden_pose(e) == "Digging" and e.id in a.entities and e.pos == where
    step_game(a, 1)
    assert e.id not in a.entities and not items_of(a, "kSculkCatalyst") and not of_type(a, "kExperienceOrb"), a.entities
    assert _memories(a, kept)["dig_cooldown"] == "INSTANCE (ttl)" and _warden_pose(kept) == "Standing", _memories(a, kept)
    run_command(a, "kill @e[type=warden]")
    step_game(a, 21)
    # ---- on a pig, in its second tick. (It had time to set off for somewhere, and digs once it has given that up.)
    pig = _mob(a, "kPig", f'summon pig {x} {y} {z + 10} {{NoAI:1b,Silent:1b,Passengers:[{{id:"minecraft:warden",{NO_SPEED},Brain:{{memories:{{}}}}}}]}}')
    (rider,) = of_type(a, "kWarden").values()
    assert pig.passengers == [rider.id]
    step_game(a, 1)
    assert pig.passengers == [rider.id]
    step_game(a, 1)
    assert pig.passengers == [] and rider.id in a.entities, pig.passengers
    assert _until_by(a, lambda: _warden_pose(rider) == "Digging", 400, 10) and rider.pos[1] == y, (_brain(a, rider), rider.pos)
    run_command(a, "kill @e[type=!player]")
    step_game(a, 21)
    run_command(a, "kill @e[type=!player]")     # (what the pig left would splash, and that is heard)
    # ---- in five blocks of water: it is in a liquid, and does not stand. (Where it set off for in its first tick it gives up first.)
    bx, bz = math.floor(x), math.floor(z) + 12
    run_command(a, f"fill {bx - 4} -60 {bz - 4} {bx + 4} -55 {bz + 4} stone")
    run_command(a, f"fill {bx - 3} -60 {bz - 3} {bx + 3} -56 {bz + 3} water")
    swims = _warden(a, bx + 0.5, -58.5, bz + 0.5, memories="", tag="swims")
    mark = len(a.sounds)
    assert _until(a, lambda: swims.id not in a.entities, 300) is not None, _brain(a, swims)
    assert _warden_heard(a, mark) == ["Agitated"], a.sounds[mark:]


@test(gamemode="survival")
def warden_grows_angrier_at_what_it_hears(srv: Server):
    """Warden.VibrationUser, AngerManagement, WardenAi.setDisturbanceLocation: a stone that Alice sets nine blocks from it is on its way
    to its ears for a tick a block; then its tendrils click, it is thirty-five angrier at her and goes to look; for two seconds it
    hears nothing more. The third it hears makes a hundred of it: it roars at her, for eighty-four ticks, and is after her."""
    a = brain_start(srv)
    x, y, z = SPAWN[0], SPAWN[1], SPAWN[2] + 10
    # (It is not to sniff for her meanwhile, for as long as nothing disturbs it.)
    e = _warden(a, x, y, z, memories=W_NOT_YET + ',"minecraft:sniff_cooldown":{value:{},ttl:100000L}')
    run_command(a, "give Alice minecraft:stone 8")
    step_game(a, 1)
    hers = _warden_int(W_ALICE)
    seq = iter(range(1, 100))

    def sets(bx: int) -> tuple:
        """She sets a stone, two blocks before her: where."""
        click(a, (bx, -61, 10), 1, next(seq))
        collect(a)
        assert a.block_at((bx, -60, 10)) == mc.BLOCK["kStone"], bx
        return (bx, -60, 10)
    at = sets(8)
    a.vibrations.clear()
    # (From the middle of the block to its eyes, 2.465 over its feet: sqrt(1.965 ** 2 + 8 ** 2) = 8.24.)
    step_game(a, 1)
    (way,) = a.vibrations
    assert way[0] == (8.5, -59.5, 10.5) and way[1][:2] == ("entity", e.id) and abs(way[1][2] - 2.465) < 1e-6 and way[2] == 8, way
    mark, events = len(a.sounds), len(a.entity_log)
    step_game(a, 6)
    assert _warden_heard(a, mark) == _warden_events(a, events, e) == [] and _warden_anger(a) == {}
    step_game(a, 1)         # its ninth
    assert _warden_heard(a, mark) == ["TendrilClicks", "Listening"] and _warden_events(a, events, e) == [61], a.sounds[mark:]
    assert [(s[1], s[3]) for s in a.sounds[mark:] if s[0] in W_HEARD and s[3] != 4.0] == [(5, 5.0), (5, 10.0)], a.sounds[mark:]
    assert _warden_anger(a) == {hers: 35}
    assert _place(a, e, "disturbance_location") == at and set(_brain(a, e)["activities"]) == {"core", "investigate"}, _brain(a, e)
    # ---- it does not hear for forty ticks: not at once, and not in the last of them
    a.vibrations.clear()
    sets(7)
    step_game(a, 39)        # its 48th
    sets(9)
    step_game(a, 1)
    assert not a.vibrations and _warden_anger(a) == {hers: 33}, "a point less a second, in its 20th tick and its 40th"
    assert e.data[W_ANGER][1] == _brain(a, e)["anger"] == 33, (e.data, _brain(a, e))
    mark = len(a.sounds)
    sets(6)
    step_game(a, 1)         # its fiftieth: two blocks aside, sqrt(1.965 ** 2 + 8 ** 2 + 2 ** 2) = 8.48
    assert [v[2] for v in a.vibrations] == [8], a.vibrations
    step_game(a, 7)
    assert _warden_heard(a, mark) == ["TendrilClicks", "ListeningAngry"] and _warden_anger(a) == {hers: 68}, "AGITATED from forty on"
    # ---- its 97th tick; and what it hears then is with it in its 105th
    step_game(a, 40)
    mark = len(a.sounds)
    sets(10)
    step_game(a, 8)
    assert _warden_heard(a, mark) == ["TendrilClicks", "ListeningAngry"] and _warden_anger(a) == {hers: 100}, a.sounds[mark:]
    assert _memories(a, e)["roar_target"] == "Alice" and _warden_pose(e) == "Standing", _memories(a, e)
    step_game(a, 1)         # Roar.start: twenty more
    assert _warden_pose(e) == "Roaring" and _warden_anger(a) == {hers: 120} and set(_brain(a, e)["activities"]) == {"core", "roar"}
    step_game(a, 25)
    assert "Roar" not in _warden_heard(a, mark), a.sounds[mark:]
    step_game(a, 1)
    roar = [s for s in a.sounds[mark:] if W_HEARD.get(s[0]) == "Roar"]
    assert [(s[1], s[3], s[4]) for s in roar] == [(5, 3.0, 1.0)], a.sounds[mark:]
    step_game(a, 58)        # (eighty-four behind the one it began in)
    assert _warden_pose(e) == "Roaring" and _memories(a, e)["attack_target"] == "-", (e.data, _memories(a, e))
    step_game(a, 1)
    memory = _memories(a, e)
    assert _warden_pose(e) == "Standing" and (memory["attack_target"], memory["roar_target"]) == ("Alice", "-"), memory
    assert set(_brain(a, e)["activities"]) == {"core", "fight"}
    # Within twenty blocks of it it is dark: once in a hundred and twenty ticks (applyDarknessAround).
    assert a.effects[a.entity_id][mc.EFFECT["kDarkness"]][:2] == (0, 260), a.effects


@test(gamemode="survival")
def warden_hears_whose_arrow_it_was(srv: Server):
    """Warden.VibrationUser.onReceiveVibration, of a projectile: the first that lands makes it ten angrier at whose it was, and it goes to
    where that fell; another within five seconds thirty-five, and it goes to where they stand. What somebody in creative mode does it
    does not hear at all."""
    a = brain_start(srv)
    x, y, z = SPAWN[0], SPAWN[1], SPAWN[2] + 10
    e = _warden(a, x, y, z, memories=W_NOT_YET + ',"minecraft:sniff_cooldown":{value:{},ttl:100000L}')
    hers = _warden_int(W_ALICE)
    owner = ",".join(map(str, struct.unpack(">iiii", bytes.fromhex(W_ALICE))))
    change_mode(a, "gamemode creative")
    give(a, 36, I["kStone"])
    hold(a, 0)
    click(a, (8, -61, 10), 1, 1)
    collect(a)
    assert a.block_at((8, -60, 10)) == mc.BLOCK["kStone"]
    step_game(a, 2)
    assert not a.vibrations, a.vibrations
    change_mode(a, "gamemode survival")

    def lands() -> int:
        """An arrow of hers falls four blocks from it, and it hears that: after how many ticks."""
        a.vibrations.clear()
        run_command(a, f"summon arrow {x + 4} {y + 1} {z} {{Motion:[0.0d,-0.5d,0.0d],HasBeenShot:1b,LeftOwner:1b,Owner:[I;{owner}]}}")
        ticks = _until(a, lambda: a.vibrations, 8)
        assert ticks is not None, "it never landed"
        (way,) = a.vibrations       # (from the middle of the block it fell on: sqrt(4 ** 2 + 2.965 ** 2) = 4.98)
        assert way[0] == (x + 4, y - 0.5, z) and way[1][:2] == ("entity", e.id) and way[2] == 4, way
        step_game(a, 3)
        return ticks + 3
    first = 2 + lands()
    assert _warden_heard(a, 0) == ["TendrilClicks", "Listening"] and _warden_anger(a) == {hers: 10}, (a.sounds, _warden_anger(a))
    assert _place(a, e, "disturbance_location") == (12, -61, 18) and _memories(a, e)["recent_projectile"] == "INSTANCE (ttl)", _brain(a, e)
    step_game(a, 40)        # (VIBRATION_COOLDOWN)
    mark = len(a.sounds)
    second = first + 40 + lands()
    assert _warden_heard(a, mark) == ["TendrilClicks", "ListeningAngry"], a.sounds[mark:]
    assert _warden_anger(a) == {hers: 10 + 35 - (second // 20 - first // 20)}, (first, second, _warden_anger(a))
    assert _place(a, e, "disturbance_location") == (math.floor(x), -60, math.floor(SPAWN[2])), _brain(a, e)


@test()
def warden_minds_nothing_beyond_the_border(srv: Server):
    """WorldBorder.isWithinBounds, of a border that is thirty million blocks from the middle but for sixteen: a tag's `listener` may say of
    any place that something was there (VibrationSystem.Data.CODEC), and it clicks for it, but goes and looks inside the border alone
    (WardenAi.setDisturbanceLocation). What is done beyond it is not heard (VibrationUser.canReceiveVibration), at whoever sticks out of
    it it is not angry (canTargetEntity), and none is called up there (SpawnUtil.trySpawnMob)."""
    a = brain_start(srv)
    x, y, z = SPAWN
    EDGE, NO_SNIFF = 29999984, ',"minecraft:sniff_cooldown":{value:{},ttl:100000L}'
    for n, (far, within) in enumerate(((EDGE - 0.5, True), (EDGE, False), (-EDGE, True), (-EDGE - 0.5, False), (2.0e9, False), (-2.2e9, False))):
        heard = f'listener:{{event:{{game_event:"minecraft:step",distance:1.0f,pos:[{float(far)!r}d,64.0d,{float(far)!r}d]}},selector:{{tick:-1L}},event_delay:1}}'
        mark = len(a.sounds)
        e = _warden(a, x - 5 + 2 * n, y, z + 9, heard, W_NOT_YET + NO_SNIFF, tag=f"far{n}")
        step_game(a, 1)
        assert _warden_heard(a, mark) == ["TendrilClicks"], (far, a.sounds[mark:])
        assert _place(a, e, "disturbance_location") == ((math.floor(far), 64, math.floor(far)) if within else None), (far, _brain(a, e))
        assert ("investigate" in _brain(a, e)["activities"]) == within, (far, _brain(a, e))
    # ---- at the border itself. (The answer to a command that asks for no more than what is near comes at once.)
    # (A block that breaks leaves nothing: what lay in the border's wall would be pushed out of it, and be heard where it lands.)
    run_command(a, "gamerule block_drops false")
    sent_to_chunk(srv, a, {"view": 2}, "Alice", EDGE - 13.5, y, z)
    a.send("player_loaded")
    settle(a)
    e = _warden(a, EDGE - 8.5, y, z, memories=W_NOT_YET + NO_SNIFF)
    step_game(a, 2)
    for at, within in ((EDGE, False), (EDGE - 1, True)):
        setblock(a, (at, -60, 8), "stone")
        mark = len(a.sounds)
        setblock(a, (at, -60, 8), "air destroy")
        step_game(a, 12)
        assert _warden_heard(a, mark) == (["TendrilClicks"] if within else []), (at, a.sounds[mark:])
        assert _place(a, e, "disturbance_location") == ((at, -60, 8) if within else None), (at, _brain(a, e))
    for n, (at, within) in enumerate(((EDGE - 0.4, False), (EDGE - 0.5, True))):       # (a cow is nine tenths of a block wide)
        cow = _mob(a, "kCow", f'summon cow {at} {y} {z + 3 * n - 1} {{NoAI:1b,Silent:1b,Tags:["cow{n}"]}}')
        hit = said_one(a, f"damage {_warden_is()} {n + 1} minecraft:mob_attack by {_warden_is(f'cow{n}')}")
        assert hit["translate"] == "commands.damage.success", hit
        assert _warden_anger(a) == ({_warden_int(cow.uuid): 100} if within else {}), (at, _warden_anger(a))
    # ---- a shrieker in the last block of the world has twenty tries at a place for one, five blocks about: there is a floor everywhere and
    # too low a roof, so that each is a voice - but for the ones beyond the border, about nine.
    run_command(a, "kill @e[type=!player]")
    for low, high in ((-58, -58), (-55, -54)):
        run_command(a, f"fill {EDGE - 7} {low} 2 {EDGE + 5} {high} 14 stone")
    setblock(a, (EDGE - 1, -60, 8), "sculk_shrieker[can_summon=true,shrieking=true]{warning_level:4}")
    mark = len(a.sounds)
    setblock(a, (EDGE - 1, -60, 8), "air destroy")
    tries = [s[2] for s in a.sounds[mark:] if W_HEARD.get(s[0]) == "Agitated"]
    assert 0 < len(tries) < 20 and all(at[0] < EDGE for at in tries), tries


@test(gamemode="survival")
def warden_knows_again_who_left(srv: Server):
    """WardenAi.onTargetInvalid, AngerManagement.tick, Mob.getTarget: who leaves the game while it is after them is not dead. It lets them
    be, roars once more where they were, and from its next look on it knows them by their UUID: when they are back it roars at them.
    Whom it was after and is dead is no target: whoever hits it then it is after at once."""
    a = brain_start(srv)
    a.ignore |= {"player_info_remove"}

    def bob() -> Client:
        b = srv.client()
        join(b, "Bob")
        a.expect("player_info_update")
        b.send("player_loaded")
        b.ignore |= PASSED_BY
        settle(a, b)
        return b
    b = bob()
    x, y, z = SPAWN
    his = _warden_int(mc.offline_uuid("Bob"))
    e = _warden(a, x, y, z + 9, memories=W_NOT_YET + ',"minecraft:sniff_cooldown":{value:{},ttl:100000L}')
    step_game(a, 1)
    assert said_one(a, f"damage {_warden_is()} 1 minecraft:player_attack by Bob")["translate"] == "commands.damage.success"
    step_game(a, 3)
    assert _memories(a, e)["attack_target"] == "Bob" and _warden_anger(a) == {his: 100}, (_brain(a, e), _warden_anger(a))
    b.close()
    pass_ticks((a,), lambda got: b.entity_id not in a.entities)
    # (An operator is told no more of what goes on in a mob once somebody has stopped seeing it, before somebody comes to see it anew:
    # TrackingDebugSynchronizer.dropEntity.)
    step_game(a, 1)         # its fifth
    assert _warden_pose(e) == "Standing" and _warden_anger(a) == {his: 100}, (e.data, _warden_anger(a))
    step_game(a, 2)
    assert _warden_pose(e) == "Roaring" and _warden_anger(a) == {his: 120}, (e.data, _warden_anger(a))
    step_game(a, 84)
    assert _warden_pose(e) == "Roaring", e.data
    step_game(a, 2)         # its 93rd: a tick behind the end of that, and four seconds have taken a point each
    assert _warden_pose(e) == "Standing" and _warden_anger(a) == {his: 116}, (e.data, _warden_anger(a))
    # (It looks for who has that UUID every other second - in its hundredth tick or its 120th - and roars in the second behind that.)
    b = bob()
    ticks = _until(a, lambda: _warden_pose(e) == "Roaring", 40)
    assert ticks in (9, 29) and _warden_anger(a) == {his: 135 if ticks == 9 else 134}, (ticks, _warden_anger(a))
    step_game(a, 85)
    assert _memories(a, e)["attack_target"] == "Bob", _brain(a, e)
    run_command(a, "kill Bob")
    assert said_one(a, f"damage {_warden_is()} 1 minecraft:player_attack by Alice")["translate"] == "commands.damage.success"
    step_game(a, 1)
    assert _memories(a, e)["attack_target"] == "Alice", _brain(a, e)


@test(gamemode="survival")
def warden_shrieks_through_a_wall(srv: Server):
    """SonicBoom: at whom it is after and does not get at for ten seconds it shrieks, within fifteen blocks: it draws breath for
    thirty-four ticks, and then no wall, no armor and no shield is between. A ring for each block of the way and six behind; it throws
    her away from it; and two seconds after it is through with that it does it again."""
    a = brain_start(srv)
    x, y, z = SPAWN[0], SPAWN[1], SPAWN[2] + 10
    bx, bz = math.floor(x), math.floor(z)
    run_command(a, f"fill {bx - 6} -60 {bz - 5} {bx + 6} -55 {bz - 5} stone")
    _warden_shield(a, "kDiamondChestplate")
    e = _warden(a, x, y, z, _warden_angry_at(W_ALICE, 150))
    # (Its first look at who has that UUID is in its 20th tick or its 40th; it roars in the second behind that.)
    assert _until(a, lambda: _warden_pose(e) == "Roaring", 42) in (22, 42), _brain(a, e)
    step_game(a, 84)
    assert _warden_pose(e) == "Roaring", e.data
    step_game(a, 1)
    assert _warden_pose(e) == "Standing" and _memories(a, e)["attack_target"] == "Alice", _brain(a, e)
    # TIME_TO_USE_MELEE_UNTIL_SONIC_BOOM: two hundred.
    mark, events = len(a.sounds), len(a.entity_log)
    step_game(a, 200)
    assert _warden_events(a, events, e) == [] and _warden_heard(a, mark) == [], a.sounds[mark:]
    step_game(a, 1)
    assert _warden_events(a, events, e) == [62] and _warden_heard(a, mark) == ["SonicCharge"], a.sounds[mark:]
    a.particles.clear()
    step_game(a, 34)
    assert a.health == 20.0 and _warden_heard(a, mark) == ["SonicCharge"] and not a.particles, (a.health, a.sounds[mark:])
    step_game(a, 1)
    assert a.health == 10.0 and _warden_heard(a, mark) == ["SonicCharge", "SonicBoom"], (a.health, a.sounds[mark:])
    assert mc.SOUND["kItemShieldBlock"] not in [s[0] for s in a.sounds[mark:]] and not a.cooldowns, a.sounds[mark:]
    # From its chest, 1.6 over its feet, to her eyes, 1.62 over hers and ten blocks off: floor(10.00002) + 7 = 17, from one on.
    rings = [p for p in a.particles if p[0] == mc.PARTICLE["kSonicBoom"]]
    assert [round(z - p[1][2], 2) for p in rings] == [float(n) for n in range(1, 17)] and {p[4] for p in rings} == {1}, rings
    assert all(abs(p[1][0] - x) < 1e-6 and abs(p[1][1] - (-60 + 1.6)) < 0.04 for p in rings), rings
    # (KNOCKBACK_HORIZONTAL: 2.5, of which the ground has left 0.6 * 0.91 by the time it is told.)
    assert a.own_velocity[2] < -1.3 and abs(a.own_velocity[0]) < 1e-3, a.own_velocity
    assert a.block_at((bx, -59, bz - 5)) == mc.BLOCK["kStone"]
    # Its sixty ticks are over with the 61st, forty more and one it waits. (That she was hurt it hears, ten ticks later.)
    of_that = ("TendrilClicks", "ListeningAngry")
    step_game(a, 11)
    assert _warden_heard(a, mark)[2:] == list(of_that), a.sounds[mark:]
    step_game(a, 14 + 41 - 1)
    assert _warden_heard(a, mark, *of_that) == ["SonicCharge", "SonicBoom"], a.sounds[mark:]
    step_game(a, 2)
    assert _warden_heard(a, mark, *of_that) == ["SonicCharge", "SonicBoom", "SonicCharge"], a.sounds[mark:]


@test(gamemode="survival")
def warden_strikes_and_puts_a_shield_down(srv: Server):
    """Warden.doHurtTarget, getSecondsToDisableBlocking: it hits whom it gets at - thirty points, and heard for it - in the tick after its
    roar is over, and nineteen ticks later again. A shield takes the first of that, and is down for five seconds. Whom it has killed it
    is angry at no more (WardenAi.onTargetInvalid)."""
    a = brain_start(srv)
    x, y, z = SPAWN[0], SPAWN[1], SPAWN[2] + 1.3      # (0.45 + 0.8283 + 0.3 = 1.578: DEFAULT_ATTACK_REACH between their two boxes)
    _warden_shield(a)
    e = _warden(a, x, y, z, _warden_angry_at(W_ALICE, 150))
    assert _until(a, lambda: _warden_pose(e) == "Roaring", 42) in (22, 42), _brain(a, e)
    step_game(a, 85)
    assert _memories(a, e)["attack_target"] == "Alice", _brain(a, e)
    mark, events = len(a.sounds), len(a.entity_log)
    step_game(a, 1)
    blows = lambda: _warden_events(a, events, e).count(4)       # noqa: E731 (that a shield went down it hears, two ticks later)
    assert blows() == 1 and _warden_heard(a, mark) == ["AttackImpact"], a.sounds[mark:]
    assert [s[3] for s in a.sounds[mark:] if W_HEARD.get(s[0]) == "AttackImpact"] == [10.0]
    assert a.health == 20.0 and a.cooldowns == [("minecraft:shield", 100)], (a.health, a.cooldowns)
    step_game(a, 18)
    assert blows() == 1 and a.health == 20.0
    _warden_steps(a, 1)
    assert blows() == 2 and a.health <= 0.0 and a.death_message, a.health
    step_game(a, 1)
    memory = _memories(a, e)
    assert memory["attack_target"] == "-" and "fight" not in _brain(a, e)["activities"] and _warden_anger(a) == {}, (memory, _warden_anger(a))


@test(gamemode="survival")
def warden_notices_whom_it_bumps_into(srv: Server):
    """Warden.doPush: who is in its box - a cow that stands in the very middle of it, which pushes neither - has it thirty-five angrier
    once in twenty-one ticks, and it looks there. Two wardens in one place mind each other no more than an armor stand."""
    a = brain_start(srv)
    x, y, z = SPAWN[0] + 4, SPAWN[1], SPAWN[2] + 12
    cow = _mob(a, "kCow", f"summon cow {x} {y} {z} {{NoAI:1b,Silent:1b}}")
    e = _warden(a, x, y, z)
    for n in range(2):
        _warden(a, x - 8, y, z, tag=f"two{n}")
    mark = len(a.sounds)
    step_game(a, 1)
    its = _warden_int(cow.uuid)
    assert _warden_anger(a) == {its: 35} and _warden_heard(a, mark) == ["Listening"], a.sounds[mark:]
    step_game(a, 1)         # (it touched it behind its brain's tick: it goes to look from the next on)
    assert _place(a, e, "disturbance_location") == (math.floor(x), -60, math.floor(z)), _brain(a, e)
    assert "investigate" in _brain(a, e)["activities"], _brain(a, e)
    step_game(a, 19)
    assert _warden_anger(a) == {its: 34}, _warden_anger(a)       # less the one of its twentieth tick
    step_game(a, 1)
    assert _warden_anger(a) == {its: 69}, _warden_anger(a)
    assert _warden_anger(a, "two0") == _warden_anger(a, "two1") == {}


@test(gamemode="survival")
def warden_sniffs_out_who_keeps_still(srv: Server):
    """WardenEntitySensor, TryToSniff, Sniffing: with somebody within its follow range it sniffs, for eighty-four ticks; whoever is within
    six blocks then it is angrier at, and where anybody is it goes. Not for one in creative mode."""
    a = brain_start(srv)
    x, y, z = SPAWN
    change_mode(a, "gamemode creative")
    near = _warden(a, x, y, z + 5, tag="near")
    step_game(a, 40)
    assert _warden_pose(near) == "Standing" and _memories(a, near)["nearest_attackable"] == "-", _brain(a, near)
    change_mode(a, "gamemode survival")
    far = _warden(a, x, y, z - 9, tag="far")
    where = (math.floor(x), -60, math.floor(z))
    a.sounds.clear()
    began, over = {}, {}
    for tick in range(1, 21 + 86):      # (their sensors' turn comes once in twenty ticks)
        step_game(a, 1)
        for tag, e in (("near", near), ("far", far)):
            if tag not in began and _warden_pose(e) == "Sniffing":
                began[tag] = tick
                assert _memories(a, e)["nearest_attackable"] == "Alice" and "sniff" in _brain(a, e)["activities"], _brain(a, e)
            elif tag in began and tag not in over and _warden_pose(e) != "Sniffing":
                over[tag] = tick
                # (It is angrier in its brain's tick; what a second takes off that is taken behind it, in every twentieth of either.)
                anger = {_warden_int(W_ALICE): 35 if tick % 20 else 34} if tag == "near" else {}
                assert _warden_pose(e) == "Standing" and _warden_anger(a, tag) == anger, (tag, tick, _brain(a, e), _warden_anger(a, tag))
                assert _place(a, e, "disturbance_location") == where and _memories(a, e)["is_sniffing"] == "-", _brain(a, e)
    # (It chooses to in the tick its pose is told; it sniffs from the next on, and that is over in the 85th behind it.)
    assert {tag: over[tag] - began[tag] for tag in began} == {"near": 86, "far": 86}, (began, over)
    sniffs = [s for s in a.sounds if W_HEARD.get(s[0]) == "Sniff"]
    assert len(sniffs) == 2 and all((s[1], s[3], s[4]) == (5, 5.0, 1.0) for s in sniffs), a.sounds
    assert _warden_heard(a, 0, "Sniff") == ["Listening"], a.sounds


@test(gamemode="survival")
def warden_goes_for_who_hits_it(srv: Server):
    """Warden.hurtServer: a hundred angrier at whoever is behind a blow, and after them at once if they dealt it with their own hand or
    stand within five blocks - else it roars first. Not one that has no mind to (NoAI). Whom it may not be after any more it lets be, and
    has forgotten (canTargetEntity: a game mode)."""
    a = brain_start(srv)
    x, y, z = SPAWN
    e = _warden(a, x, y, z + 9)
    stands = _warden(a, x - 6, y, z + 9, "NoAI:1b", tag="still")
    _mob(a, "kArmorStand", f"summon armor_stand {x + 5} {y} {z}")
    step_game(a, 1)
    hers = _warden_int(W_ALICE)
    for tag in ("w", "still"):
        assert said_one(a, f"damage {_warden_is(tag)} 1 minecraft:player_attack by Alice")["translate"] == "commands.damage.success"
    assert _warden_anger(a) == {hers: 100} and _warden_anger(a, "still") == {} and stands.id in a.entities
    step_game(a, 1)
    assert _memories(a, e)["attack_target"] == "Alice" and set(_brain(a, e)["activities"]) == {"core", "fight"}, _brain(a, e)
    change_mode(a, "gamemode creative")
    step_game(a, 1)
    assert _memories(a, e)["attack_target"] == "-" and _warden_anger(a) == {}, (_brain(a, e), _warden_anger(a))
    change_mode(a, "gamemode survival")
    # ---- by something of hers, from nine blocks off; and from four
    for tag, at, after in (("by_far", (x + 6, y, z + 9), ("-", "Alice")), ("by_near", (x + 4, y, z), ("Alice", "-"))):
        e = _warden(a, *at, tag=tag)
        step_game(a, 1)
        said = said_one(a, f"damage {_warden_is(tag)} 1 minecraft:arrow by @e[type=armor_stand,limit=1] from Alice")
        assert said.get("translate") == "commands.damage.success", said
        assert _warden_anger(a, tag) == {hers: 100}
        step_game(a, 1)
        memory = _memories(a, e)
        assert (memory["attack_target"], memory["roar_target"]) == after, (tag, memory)


@test()
def warden_takes_its_anger_along(srv: Server):
    """Warden.addAdditionalSaveData, readAdditionalSaveData: in the nether it is as angry as it was at whom it was angry at, known by their
    UUID whether or not they are about, has as long until it digs itself in, and what was on its way to it still is."""
    a, b = _lead_start(srv)
    x, y, z = SPAWN
    _is_sent_to(a, b, "the_nether", (x, 90.0, z + 3.0))
    reaches(a, "execute in minecraft:the_nether run fill 4 89 4 13 94 13 stone", (b,))       # (room for it, whatever is there, and a floor)
    reaches(a, "execute in minecraft:the_nether run fill 5 90 5 12 93 12 air", (b,))
    sound = f'listener:{{event:{{game_event:"minecraft:step",distance:5.5f,pos:[{x}d,{y}d,{z}d]}},selector:{{tick:-1L}},event_delay:2000}}'
    e = _warden(a, x + 2, y, z + 4, _warden_angry_at("00000001000000020000000300000004", 90) + "," + sound)
    step_game(a, 41)        # (two seconds have gone by, and it has looked for that one)
    assert _warden_anger(a) == {1: 88}
    ANYWHERE = "@e[tag=w,limit=1]"
    a.send("chat_command", mc.mc_str(f"execute in minecraft:the_nether run tp {ANYWHERE} {x} 90 {z}"))
    pass_ticks((a, b), lambda got: e.id not in a.entities and bool(of_type(b, "kWarden")))
    settle(a)
    asked = lambda path: shown(reaches(a, f"execute in minecraft:the_nether run data get entity {ANYWHERE} {path}", (b,))[0]["with"][-1])    # noqa: E731
    assert asked("anger") == "{suspects: [{uuid: [I; 1, 2, 3, 4], anger: 88}]}", asked("anger")
    left = int(re.search(r"ttl: (\d+)L", asked("Brain.memories")).group(1))
    assert 1200 - 41 - 5 <= left <= 1200 - 41, left
    assert asked("listener.event.game_event") == '"minecraft:step"' and 2000 - 41 - 5 <= int(asked("listener.event_delay")) <= 2000 - 41, asked("listener")
