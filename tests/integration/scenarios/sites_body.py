# SPDX-License-Identifier: GPL-3.0-or-later
# What a player's body, a fight and a death say to its statistics and its advancements (server/records/tracks.hpp, entities/damage.cpp,
# combat.cpp, effects.cpp, projectiles.cpp, lightning.cpp, riding.cpp, travel.cpp; docs/conventions/records.md).
#
# A trigger is heard where an advancement hangs on it, so each is asked for by one: that is done when the trigger comes with what it is
# to come with, and - what the scenario tries first - not before, by something that is nearly it.

_SITES_BODY_OF_A_FIGHT = {f"custom/minecraft:{name}" for name in (
    "damage_dealt", "damage_dealt_absorbed", "damage_dealt_resisted", "damage_taken", "damage_blocked_by_shield", "damage_absorbed",
    "damage_resisted", "deaths", "mob_kills", "player_kills")} | {"used/minecraft:totem_of_undying"}


def _sites_body_counts(c: Client) -> dict:
    """What a player has done and suffered in fights, all told and without what is nought: {"damage_dealt": 60, "killed/pig": 1}."""
    c.ask_stats()
    return {name.replace("custom/", "").replace("minecraft:", ""): n for name, n in c.stats.items()
            if n and (name in _SITES_BODY_OF_A_FIGHT or name.startswith(("killed/", "killed_by/")))}


# (The scenarios of an axolotl ask by it as well: axolotl.py.)
def _sites_body_done(c: Client, name: str) -> bool:
    """(One that is too far from anything its player has done is not sent at all: AdvancementVisibilityEvaluator.)"""
    return f"minecraft:{name}" in c.advancements and c.advancement_done(f"minecraft:{name}")


def _sites_body_uuid(hexes: str) -> str:
    """A UUID as a tag has it."""
    return "[I;%d,%d,%d,%d]" % struct.unpack(">iiii", bytes.fromhex(hexes))


@test(gamemode="survival")
def test_sites_body_a_hit_is_counted_in_tenths(srv: Server):
    """Player.attack counts what its victim lost (DAMAGE_DEALT), Player.actuallyHurt what got through to a player (DAMAGE_TAKEN), what
    golden hearts took of it (DAMAGE_ABSORBED) and LivingEntity.getDamageAfterMagicAbsorb what resistance did (DAMAGE_RESISTED) - of a
    mob both are its attacker's (DAMAGE_DEALT_ABSORBED, _RESISTED) -, LivingEntity.hurtServer what a shield kept off: a player's own,
    each ten a point. A /damage by somebody is no attack of theirs, a hit within the cooldown counts for what it is more, and one
    that does nothing for nothing. A projectile that a shield kept off is an advancement (ENTITY_HURT_PLAYER, `blocked`)."""
    a, b, ida, idb, pig = fight_start(srv, "iron_sword")
    assert _sites_body_counts(a) == {} and _sites_body_counts(b) == {}

    # ---- a mob: six points of a sword.
    again(srv, a, b, 0)
    strike(srv, a, b, pig)
    assert a.entities[pig].data[D_HEALTH][1] == 194.0
    assert _sites_body_counts(b) == {"damage_dealt": 60}
    # ...a fifth of them resisted, and then four of them taken by golden hearts.
    run_command(a, "effect give @e[type=pig] resistance 1000 0")
    again(srv, a, b)
    strike(srv, a, b, pig)
    assert _sites_body_counts(b) == {"damage_dealt": 60 + 48, "damage_dealt_resisted": 12}
    run_command(a, "effect clear @e[type=pig]")
    run_command(a, "effect give @e[type=pig] absorption 1000 0")
    again(srv, a, b)
    strike(srv, a, b, pig)
    told = {"damage_dealt": 60 + 48 + 20, "damage_dealt_resisted": 12, "damage_dealt_absorbed": 40}
    assert _sites_body_counts(b) == told

    # ---- a player: ten points, of which two are resisted and four absorbed. All of that is hers, and none of it his.
    run_command(a, "effect give Alice resistance 1000 0")
    run_command(a, "effect give Alice absorption 1000 0")
    run_command(a, "damage Alice 10 minecraft:mob_attack by Bob")
    settle(a, b, ticks=24)
    assert _sites_body_counts(a) == {"damage_taken": 40, "damage_resisted": 20, "damage_absorbed": 40}
    assert _sites_body_counts(b) == told
    run_command(a, "effect clear Alice")
    # Two, then one, which is less than what it was just hurt by, and then five, which are three more.
    run_command(a, "damage Alice 2 minecraft:generic")
    assert run_command(a, "damage Alice 1 minecraft:generic")["said"] == [failure(tr("commands.damage.invulnerable"))]
    run_command(a, "damage Alice 5 minecraft:generic")
    settle(a, b, ticks=24)
    hers = {"damage_taken": 40 + 20 + 30, "damage_resisted": 20, "damage_absorbed": 40}
    assert _sites_body_counts(a) == hers

    # ---- a shield. An arrow's hit with none before it is no deflected one.
    run_command(a, "damage Alice 2 minecraft:arrow by Bob")
    settle(a, b, ticks=24)
    hers["damage_taken"] += 20
    assert not _sites_body_done(a, "story/deflect_arrow")
    run_command(a, "give Alice shield")
    settle(a, b)
    use(a, 1, -90.0, 0.0)       # (she looks east, at Bob)
    collect(a)
    settle(a, b, ticks=10)
    run_command(a, "damage Alice 5 minecraft:arrow by Bob")
    settle(a, b, ticks=24)
    assert _sites_body_counts(a) == hers | {"damage_blocked_by_shield": 50}
    assert _sites_body_done(a, "story/deflect_arrow") and not _sites_body_done(b, "story/deflect_arrow")
    # His sword: six more that she kept off, and he has dealt nothing.
    b.send("move_player_rot", struct.pack(">ffB", 90.0, 0.0, 1))
    settle(a, b, ticks=30)
    strike(srv, a, b, ida)
    assert _sites_body_counts(a) == hers | {"damage_blocked_by_shield": 110}
    assert _sites_body_counts(b) == told


@test(gamemode="survival")
def test_sites_body_who_is_credited_with_a_death(srv: Server):
    """LivingEntity.die and ServerPlayer.die: whoever is to be credited (getKillCredit: the player who hurt it in the last hundred ticks,
    else who hurt it last) has killed a mob or a player (awardKillScore: MOB_KILLS, PLAYER_KILLS, PLAYER_KILLED_ENTITY), whatever it
    died of - and `killed` is of whoever dealt the last blow (Player.killedEntity), and of no player. A player that dies has died
    (DEATHS), of whom it says (ENTITY_KILLED_BY, ENTITY_KILLED_PLAYER), and has lived for no time (TIME_SINCE_DEATH)."""
    a, b, ida, idb, pig = fight_start(srv)
    run_command(a, "difficulty normal")
    # ---- nobody's.
    run_command(a, "kill @e[type=pig]")
    settle(a, b, ticks=24)
    assert _sites_body_counts(b) == {} and not _sites_body_done(b, "adventure/root")
    # ---- his fist, and then something that is nobody's: credited, and not of his doing.
    one = _mob(a, "kPig", 'summon pig {} {} {} {{{},Tags:["one"]}}'.format(*PIG_AT, NO_SPEED))
    settle(a, b, ticks=30)
    strike(srv, a, b, one.id)
    run_command(a, "damage @e[tag=one,limit=1] 100 minecraft:out_of_world")
    settle(a, b, ticks=4)
    assert _sites_body_counts(b) == {"damage_dealt": 10, "mob_kills": 1}
    assert _sites_body_done(b, "adventure/root") and not _sites_body_done(a, "adventure/root")
    # ---- a blow of his: both.
    run_command(a, 'summon pig {} {} {} {{{},Tags:["two"]}}'.format(*PIG_AT, NO_SPEED))
    run_command(a, "damage @e[tag=two,limit=1] 100 minecraft:player_attack by Bob")
    settle(a, b, ticks=4)
    assert _sites_body_counts(b) == {"damage_dealt": 10, "mob_kills": 2, "killed/pig": 1}

    def rises() -> None:
        come_back(a)
        a.send("player_loaded")
        settle(a, b, ticks=6)

    # ---- the bite of a wolf that is his (LivingEntity.resolvePlayerResponsibleForDamage): he is credited, and it dealt the blow.
    run_command(a, f'summon wolf {SPAWN[0]} {SPAWN[1]} {SPAWN[2] + 6} {{NoAI:1b,Tags:["wolf"],Owner:{_sites_body_uuid(mc.offline_uuid("Bob"))}}}')
    run_command(a, 'summon pig {} {} {} {{{},Tags:["three"]}}'.format(*PIG_AT, NO_SPEED))
    run_command(a, "damage @e[tag=three,limit=1] 100 minecraft:mob_attack by @e[tag=wolf,limit=1]")
    settle(a, b, ticks=4)
    assert _sites_body_counts(b) == {"damage_dealt": 10, "mob_kills": 3, "killed/pig": 1}

    # ---- a player, by a mob.
    x, y, z = SPAWN
    run_command(a, f'summon husk {x} {y} {z + 4} {{NoAI:1b,Tags:["husk"]}}')
    run_command(a, "damage Alice 100 minecraft:mob_attack by @e[tag=husk,limit=1]")
    until(b, lambda _: a.death_message is not None, others=(a,))
    assert _sites_body_counts(a) == {"deaths": 1, "damage_taken": 1000, "killed_by/husk": 1}
    assert a.stats["custom/minecraft:time_since_death"] == 0 < a.stats["custom/minecraft:play_time"], a.stats
    assert _sites_body_done(a, "adventure/root")
    rises()
    # ---- by him: a player killed, which is no mob, and not `killed`.
    run_command(a, "damage Alice 100 minecraft:player_attack by Bob")
    until(b, lambda _: a.death_message is not None, others=(a,))
    assert _sites_body_counts(b) == {"damage_dealt": 10, "mob_kills": 3, "killed/pig": 1, "player_kills": 1}
    assert _sites_body_counts(a) == {"deaths": 2, "damage_taken": 2000, "killed_by/husk": 1, "killed_by/player": 1}
    rises()
    # ---- of nothing. (Whoever comes back remembers nobody's hit.)
    run_command(a, "damage Alice 100 minecraft:generic")
    until(b, lambda _: a.death_message is not None, others=(a,))
    assert _sites_body_counts(a) == {"deaths": 3, "damage_taken": 3000, "killed_by/husk": 1, "killed_by/player": 1}
    assert _sites_body_counts(b)["player_kills"] == 1


@test()
def test_sites_body_who_is_dying_kills_all_the_same(srv: Server):
    """LivingEntity.getKillCredit asks for nobody's health: a skeleton that has died a tick before its arrow lands is there for twenty
    ticks more, and is who killed her - for her statistics (ENTITY_KILLED_BY) and for ENTITY_KILLED_PLAYER."""
    a = wet_start(srv)
    x, y, z = SPAWN
    run_command(a, "time set 18000")
    run_command(a, "difficulty normal")
    change_mode(a, "gamemode survival")
    skeleton = _mob(a, "kSkeleton", f"summon skeleton {x + 6} {y} {z + 3} {{NoAI:1b}}")
    run_command(a, f"summon arrow {x + 2.6} {y + 1} {z} {{Motion:[-1.5d,0.0d,0.0d],NoGravity:1b,damage:40.0d,Owner:{_sites_body_uuid(skeleton.uuid)}}}")
    run_command(a, "kill @e[type=skeleton]")
    assert a.death_message is None and not _sites_body_done(a, "adventure/root")
    run_command(a, "tick step 3", ticks=8)      # (its death is a line of the chat as well: not step_game's)
    assert a.death_message is not None, a.health
    assert skeleton.id in a.entities, "it is falling over still"
    counts = _sites_body_counts(a)
    assert (counts["deaths"], counts.get("killed_by/skeleton")) == (1, 1), counts
    assert _sites_body_done(a, "adventure/root")


@test()
def test_sites_body_who_lit_a_tnt_is_behind_what_it_does(srv: Server):
    """PrimedTnt.getOwner, Explosion.getIndirectSourceEntity: whoever lights a TNT kills what it kills, and what the TNT kills that it sets
    off (TntBlock.wasExploded); the owner is in its tag. One that nobody lit kills for nobody."""
    a = wet_start(srv)
    x, y, z = (math.floor(v) for v in SPAWN)

    def pig(px: int, pz: int) -> None:
        run_command(a, f"summon pig {px + 0.5} {y} {pz + 0.5} {{NoAI:1b,Health:5f}}")

    # ---- one of a command's; and one that a tag says is hers.
    pig(x + 2, z + 14)
    run_command(a, f"summon tnt {x + 0.5} {y} {z + 14.5} {{fuse:1}}")
    step_game(a, 24)
    assert not of_type(a, "kPig") and _sites_body_counts(a) == {}
    hers = _sites_body_uuid(mc.offline_uuid("Alice"))
    pig(x + 2, z - 14)
    run_command(a, f"summon tnt {x + 0.5} {y} {z - 13.5} {{fuse:20,owner:{hers}}}")
    assert _entity_tag(a, "@e[type=tnt,limit=1]", "owner").replace(" ", "") == hers
    step_game(a, 44)
    assert not of_type(a, "kPig") and _sites_body_counts(a) == {"mob_kills": 1, "killed/pig": 1}

    run_command(a, f"fill {x + 1} {y - 1} {z - 3} {x + 14} {y - 1} {z + 4} obsidian")    # (no crater: what is set off stays up here)
    # ---- flint and steel. A pig beside it; and one nine blocks away, out of its reach and in that of the TNT it sets off.
    run_command(a, f"setblock {x + 3} {y} {z} tnt")
    run_command(a, f"setblock {x + 6} {y} {z} tnt")
    pig(x + 3, z + 2)
    pig(x + 12, z)
    give(a, 36, I["kFlintAndSteel"])
    hold(a, 0)
    click(a, (x + 3, y, z), 1, seq=1)
    collect(a)
    assert len(of_type(a, "kTnt")) == 1
    step_game(a, 81)
    assert _sites_body_counts(a) == {"mob_kills": 2, "killed/pig": 2} and len(of_type(a, "kTnt")) == 1
    step_game(a, 52)
    assert _sites_body_counts(a) == {"mob_kills": 3, "killed/pig": 3} and not of_type(a, "kPig")


@test(gamemode="survival")
def test_sites_body_a_totem_is_used(srv: Server):
    """LivingEntity.checkTotemDeathProtection: a totem that keeps a player alive is one it has used (ITEM_USED, USED_TOTEM), and it has not
    died; one that cannot help is not. And a hit of more than any number (/kill) is counted by no statistic but the death."""
    a, b, ida, idb = hurt_start(srv)
    said_one(a, "give Bob totem_of_undying")
    settle(a, b)
    assert not _sites_body_done(b, "adventure/totem_of_undying")
    run_command(a, "damage Bob 1000")
    settle(a, b, ticks=4)
    assert _sites_body_counts(b) == {"damage_taken": 10000, "used/totem_of_undying": 1}
    assert _sites_body_done(b, "adventure/totem_of_undying")
    said_one(a, "give Bob totem_of_undying")
    settle(a, b, ticks=24)
    run_command(a, "kill Bob")
    until(a, lambda _: b.death_message is not None, others=(b,))
    assert _sites_body_counts(b) == {"damage_taken": 10000, "used/totem_of_undying": 1, "deaths": 1}


@test()
def test_sites_body_an_arrow_counts_whom_it_killed(srv: Server):
    """AbstractArrow.onHitEntity, of a player's arrow: KILLED_BY_ARROW with whom it killed - of one that pierces with all it has killed so
    far -, and the weapon it was shot with. Two phantoms by one arrow are an advancement at the second. An arrow is no Player.attack:
    it deals no damage_dealt, and kills all the same."""
    a = wet_start(srv)
    run_command(a, "time set 18000")        # (by day a phantom burns)
    x, y, z = SPAWN[0] + 2, SPAWN[1], SPAWN[2] + 5
    shot = f"{{Motion:[1.5d,0.0d,0.0d],NoGravity:1b,Owner:{_sites_body_uuid(mc.offline_uuid('Alice'))},weapon:{{id:\"minecraft:crossbow\",count:1}}"

    def flies(*at: float, more: str = "") -> None:
        for dx in at:
            _mob(a, "kPhantom", f"summon phantom {x + dx} {y + 1} {z} {{NoAI:1b,Health:1f}}")
        run_command(a, f"summon arrow {x} {y + 1.2} {z} {shot}{more}}}")

    # ---- one that does not pierce: one of the two, and no two birds.
    flies(3.0, 6.0)
    step_game(a, 8)
    settle(a)
    assert _sites_body_counts(a) == {"mob_kills": 1, "killed/phantom": 1}
    assert _sites_body_done(a, "adventure/shoot_arrow") and not _sites_body_done(a, "adventure/two_birds_one_arrow")
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)
    # ---- one that does: at the first it has killed one, at the second two.
    flies(3.0, 9.0, more=",PierceLevel:3b")
    step_game(a, 3)
    settle(a)
    assert _sites_body_counts(a) == {"mob_kills": 2, "killed/phantom": 2} and not _sites_body_done(a, "adventure/two_birds_one_arrow")
    step_game(a, 5)
    settle(a)
    assert _sites_body_counts(a) == {"mob_kills": 3, "killed/phantom": 3} and _sites_body_done(a, "adventure/two_birds_one_arrow")


@test(gamemode="survival")
def test_sites_body_a_spear_counts_whom_it_touched(srv: Server):
    """KineticWeapon.damageEntities: a spear that is held out and touches somebody says how many that live it has touched since it was raised
    (SPEAR_MOBS): four are none of the five an advancement asks for, and four before it was lowered and one behind are not five. Each is
    an attack of its holder's (Player.stabAttack: DAMAGE_DEALT)."""
    a, b, ida, idb, pig = fight_start(srv, "iron_spear")
    run_command(a, "kill @e[type=pig]")
    bob_at = (SPAWN[0] + 2, SPAWN[1], SPAWN[2])
    hold(b, 0)

    def runs_into(pigs: int, seq: int) -> None:
        """a_spear's: raised looking away; then he turns, and comes on by half a block."""
        for i in range(pigs):
            run_command(a, f"summon pig {bob_at[0]} {bob_at[1]} {bob_at[2] + 3.0} {{NoAI:1b,Health:200f,attributes:"
                           f"[{{id:\"minecraft:max_health\",base:200d}}]}}")
        settle(a, b, ticks=20)
        b.send("use_item", varint(0) + varint(seq) + struct.pack(">ff", 0.0, -60.0))
        collect(b)
        settle(a, b, ticks=30)
        b.send("move_player_pos_rot", struct.pack(">dddffB", bob_at[0], bob_at[1], bob_at[2] + 0.5, 0.0, 21.3, 1))
        settle(a, b, ticks=2)
        b.send("client_tick_end")
        settle(a, b, ticks=4)
        b.send("player_action", varint(6) + mc.pack_block_pos(0, 0, 0) + b"\x00" + varint(0))      # RELEASE_USE_ITEM
        b.send("move_player_pos", struct.pack(">dddB", *bob_at, 1))
        settle(a, b, ticks=4)
        b.send("client_tick_end")
        run_command(a, "kill @e[type=pig]")
        settle(a, b, ticks=24)

    runs_into(4, 1)
    assert _sites_body_counts(b)["damage_dealt"] == 4 * 90 and not _sites_body_done(b, "adventure/spear_many_mobs")
    runs_into(1, 2)
    assert _sites_body_counts(b)["damage_dealt"] == 5 * 90 and not _sites_body_done(b, "adventure/spear_many_mobs")
    runs_into(5, 3)
    assert _sites_body_counts(b)["damage_dealt"] == 10 * 90 and _sites_body_done(b, "adventure/spear_many_mobs")


@test()
def test_sites_body_lightning_is_seen_and_called(srv: Server):
    """LightningBolt.tick: as a bolt goes, every player within 256 blocks has seen it (LIGHTNING_STRIKE), with whoever stood within fifteen of
    it and was not struck, and how many fires it lit; and one that a player called has struck who was there (CHANNELED_LIGHTNING), as
    they were before it: a villager, who is a witch by then."""
    a, bolt = lightning_start(srv)
    x, y, z = SPAWN[0], SPAWN[1], SPAWN[2] + 6
    SEEN, STRUCK = "adventure/lightning_rod_with_villager_no_fire", "adventure/very_very_frightening"
    # ---- a villager beside a bolt that lights the grass; one that lights nothing, with nobody beside it.
    villager = _mob(a, "kVillager", f"summon villager {x + 4} {y} {z} {{NoAI:1b,Invulnerable:1b}}")
    run_command(a, "gamerule minecraft:fire_spread_radius_around_player 128")
    bolt_ends(a, bolt(x + 12, y, z))
    settle(a)
    assert not _sites_body_done(a, SEEN)
    run_command(a, "gamerule minecraft:fire_spread_radius_around_player 0")
    run_command(a, f"fill {int(x) + 5} {int(y)} {int(z) - 7} {int(x) + 19} {int(y) + 2} {int(z) + 7} air replace fire")
    run_command(a, "tp @e[type=villager] ~ ~ ~25")
    step_game(a, 2)
    bolt_ends(a, bolt(x + 12, y, z))
    settle(a)
    assert not _sites_body_done(a, SEEN)
    # ---- no fire, and a villager beside it.
    run_command(a, f"tp @e[type=villager] {x + 4} {y} {z}")
    step_game(a, 2)
    bolt_ends(a, bolt(x + 12, y, z))
    settle(a)
    assert _sites_body_done(a, SEEN) and villager.id in a.entities
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)

    # ---- a trident that calls the thunder: a cow; a villager, by a trident that is nobody's; and hers.
    said_one(a, "weather thunder 1d")
    step_game(a, 105)

    def called(kind: str, name: str, whose: str) -> None:
        for other in list(of_type(a, "kLightningBolt").values()):
            bolt_ends(a, other)
        run_command(a, "kill @e[type=!player]")
        step_game(a, 22)
        _mob(a, kind, f'summon {name} {x + 2.5} {y} {z} {{NoAI:1b,Health:100f,attributes:[{{id:"minecraft:max_health",base:100d}}]}}')
        step_game(a, 1)
        run_command(a, f"summon trident {x} {y + 0.4} {z} {{NoGravity:1b,Motion:[1.0d,0.0d,0.0d]{whose},"
                       'item:{id:"minecraft:trident",count:1,components:{"minecraft:enchantments":{"minecraft:channeling":1}}}}')
        step_game(a, 7)
        settle(a)

    hers = f",Owner:{_sites_body_uuid(mc.offline_uuid('Alice'))}"
    called("kCow", "cow", hers)
    assert not _sites_body_done(a, STRUCK)
    called("kVillager", "villager", "")
    assert of_type(a, "kWitch") and not _sites_body_done(a, STRUCK)
    called("kVillager", "villager", hers)
    assert of_type(a, "kWitch") and _sites_body_done(a, STRUCK)


@test()
def test_sites_body_every_change_of_its_effects_is_told(srv: Server):
    """ServerPlayer.onEffectAdded: EFFECTS_CHANGED with every effect that comes. An advancement asks for eighteen at once: it is done with the
    last, and not with seventeen of them and one that went again."""
    a = wet_start(srv)
    names = ("fire_resistance", "freezing", "infested", "invisibility", "jump_boost", "night_vision", "oozing", "poison", "regeneration", "resistance",
             "slow_falling", "slowness", "speed", "strength", "water_breathing", "weakness", "weaving", "wind_charged")
    run_command(a, "effect give @s minecraft:wind_charged 1000")
    run_command(a, "effect clear @s minecraft:wind_charged")
    for name in names[:-1]:
        run_command(a, f"effect give @s minecraft:{name} 1000")
    settle(a)
    assert not _sites_body_done(a, "nether/all_potions")
    run_command(a, "effect give @s minecraft:wind_charged 1000")
    settle(a)
    assert _sites_body_done(a, "nether/all_potions")


@test()
def test_sites_body_how_far_it_rose_and_fell(srv: Server):
    """ServerPlayer.tick and resetFallDistance: LEVITATION every tick it levitates, from where it began to; FALL_FROM_HEIGHT as a fall ends, from
    where a tick found it falling. Fifty blocks up are an advancement, and forty-five none; from the top of the world to its bottom is
    one, and from twenty blocks lower none. Water leaves nothing of a fall and does not end it: that is told where he stands on its bottom."""
    a = wet_start(srv)
    x, y, z = SPAWN

    def goes(to: float, ground: bool = False) -> None:
        a.go(x, to, z, ground=ground)
        settle(a)

    # ---- up. (The first sixty are gone before the effect comes.)
    goes(y + 60.0)
    goes(y, True)
    run_command(a, "effect give @s minecraft:levitation 1000 0")
    goes(y + 45.0)
    assert not _sites_body_done(a, "end/levitate")
    # It is over, and begins again up there: forty-five more are forty-five.
    run_command(a, "effect clear @s")
    run_command(a, "effect give @s minecraft:levitation 1000 0")
    goes(y + 90.0)
    assert not _sites_body_done(a, "end/levitate")
    goes(y + 96.0)
    assert _sites_body_done(a, "end/levitate")
    run_command(a, "effect clear @s")

    # ---- down: a tick finds it falling half a block under where that began.
    for top, done in ((300.0, False), (320.0, True)):
        goes(y, True)
        run_command(a, f"tp @s {x} {top} {z}")
        goes(top - 0.5)
        assert not _sites_body_done(a, "adventure/fall_from_world_height")
        goes(y, True)
        assert _sites_body_done(a, "adventure/fall_from_world_height") == done, top

    # ---- another, into water.
    b = _rider_joins(srv, a, "Bob")
    run_command(a, f"setblock {int(x) + 4} {int(y)} {int(z)} water")
    run_command(a, f"tp Bob {x + 4} 320 {z}")
    run_command(b, "list")                      # (his client takes the teleport)
    for to, stands in ((319.5, False), (y, False), (y, True)):
        b.go(x + 4, to, z, ground=stands)
        settle(a, b)
        assert _sites_body_done(b, "adventure/fall_from_world_height") == stands, (to, stands)


@test(gamemode="survival")
def test_sites_body_a_charge_throws_it_and_it_falls(srv: Server):
    """ServerPlayer.onExplosionHit remembers where a blast threw it and what that was; as it begins to fall, no lower than that, that is told
    (FALL_AFTER_EXPLOSION) and forgotten. Seven blocks up by a wind charge are an advancement: four are not, and neither are eight
    that follow once those four have been told."""
    a, b, ida, idb = hurt_start(srv)
    a.ignore = b.ignore = {"block_changed_ack", "block_update", "section_blocks_update", "light_update"}
    bx, by, bz = SPAWN[0] + 2, SPAWN[1], SPAWN[2]
    ROCKETS = "adventure/who_needs_rockets"
    said_one(a, "give Bob wind_charge 8")
    settle(a, b)

    def bursts_at_his_feet(seq: int) -> None:
        blasts = len(b.explosions)
        b.send("client_tick_end")
        use(b, seq, 0.0, 90.0)
        for _ in range(12):
            settle(a, b, ticks=1)
            if len(b.explosions) > blasts:
                break
        assert len(b.explosions) == blasts + 1 and b.explosions[-1]["knockback"][1] > 1.0, b.explosions[blasts:]

    def up_and_down(height: float) -> None:
        """Up, half a block down in the air - which a tick finds - and to the ground."""
        for dy, ground in ((height, 0), (height - 0.5, 0), (0.0, 1)):
            b.send("move_player_pos", struct.pack(">dddB", bx, by + dy, bz, ground))
            settle(a, b, ticks=3)

    bursts_at_his_feet(500)
    up_and_down(4.0)
    assert not _sites_body_done(b, ROCKETS)
    up_and_down(8.0)
    assert not _sites_body_done(b, ROCKETS)
    settle(a, b, ticks=45)
    bursts_at_his_feet(501)
    up_and_down(8.0)
    assert _sites_body_done(b, ROCKETS)
    # ---- thrown, he leaves in the air; and is back there, and falls from where he was thrown all the same.
    settle(a, b, ticks=45)
    b.send("move_player_pos", struct.pack(">dddB", bx, by, bz, 1))
    settle(a, b)
    bursts_at_his_feet(502)
    b.send("move_player_pos", struct.pack(">dddB", bx, by + 8.0, bz, 0))
    settle(a, b, ticks=2)
    was = _entity_tag(a, "Bob", "current_explosion_impact_pos")
    assert was == f"[{bx}d, {by}d, {bz}d]"
    a.ignore |= {"player_info_update", "player_info_remove"}
    b.close()
    srv.wait_log("Bob left the game")
    b = srv.client()
    join(b, "Bob")
    b.ignore = a.ignore
    b.send("player_loaded")
    settle(b)
    assert _entity_tag(a, "Bob", "current_explosion_impact_pos") == was


@test()
def test_sites_body_a_journey_through_the_nether_is_measured(srv: Server):
    """ServerPlayer.triggerDimensionChangeTriggers: CHANGED_DIMENSION wherever it comes to, and NETHER_TRAVEL as it comes back into the overworld,
    from where it left that the last time - which its file keeps (entered_nether_pos). Seven thousand blocks are an advancement: five
    thousand are not. (The second journey ends two thousand from where the first began.)"""
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    y = SPAWN[1]
    assert not _sites_body_done(a, "story/enter_the_nether")
    # (`execute in` scales the place it is given by nothing.)
    cross_over(a, "execute in minecraft:the_nether run tp @s 8.5 90 8.5")
    assert _sites_body_done(a, "story/enter_the_nether") and _sites_body_done(a, "nether/root")
    assert not _sites_body_done(a, "story/enter_the_end")
    cross_over(a, f"execute in minecraft:overworld run tp @s 5008.5 {y} 8.5")
    assert not _sites_body_done(a, "nether/fast_travel")
    cross_over(a, "execute in minecraft:the_nether run tp @s 8.5 90 8.5")
    # ---- gone, and back: it is in the nether, and left for it from 5008.5.
    a.close()
    srv.wait_log("Alice left the game")
    a = srv.client()
    back = join(a, "Alice")
    assert back["login"]["dimension"] == "minecraft:the_nether", back["login"]
    a.send("player_loaded")
    settle(a)
    cross_over(a, f"execute in minecraft:overworld run tp @s -2091.5 {y} 8.5")
    assert _sites_body_done(a, "nether/fast_travel")
    # ---- and the end.
    cross_over(a, "execute in minecraft:the_end run tp @s 100.5 60 0.5")
    assert _sites_body_done(a, "story/enter_the_end") and _sites_body_done(a, "end/root")


@test()
def test_sites_body_who_sits_there_when_somebody_gets_on(srv: Server):
    """Entity.startRiding: STARTED_RIDING of every player on it, whoever got on. A boat alone is no advancement, and one with a goat is: the
    goat gets in behind her. And RIDE_ENTITY_IN_LAVA from where what she rides came into it: fifty blocks on a strider, and forty not."""
    a = wet_start(srv)
    x, y, z = (math.floor(v) for v in SPAWN)
    GOAT, LAVA = "husbandry/ride_a_boat_with_a_goat", "nether/ride_strider_in_overworld_lava"
    boat = _mob(a, "kOakBoat", f"summon oak_boat {x + 2.5} {y} {z + 0.5}")
    step_game(a, 2)
    assert gets_on(a, boat) and not _sites_body_done(a, GOAT)
    _mob(a, "kGoat", f"summon goat {x + 2.5} {y} {z + 3.5} {{NoAI:1b}}")
    run_command(a, "ride @e[type=goat,limit=1] mount @e[type=oak_boat,limit=1]")
    settle(a)
    assert len(boat.passengers) == 2 and _sites_body_done(a, GOAT), boat.passengers
    gets_off(a)
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)

    x, z = -29, 20      # (from there on east, fifty-eight blocks of it: all in the chunks that are here)
    run_command(a, f"fill {x + 1} {y - 2} {z - 1} {x + 58} {y - 1} {z + 1} lava")
    run_command(a, f"tp @s {x + 0.5} {y} {z + 0.5} -90 0")
    a.sync_chunks(2)
    run_command(a, "give @s warped_fungus_on_a_stick")
    hold(a, 0)
    one = _mob(a, "kStrider", f'summon strider {x + 2.5} {y - 0.5} {z + 0.5} {{{SADDLED},OnGround:1b}}')
    assert gets_on(a, one)
    a.send("move_player_rot", struct.pack(">ffB", -90.0, 0.0, 1))
    collect(a, 3, teleports=[])

    def rides(begin: int, end: int) -> None:
        """Half a block a tick."""
        for i in range(begin, end + 1):
            a.send("move_vehicle", mc.move_vehicle(x + 2.5 + 0.5 * i, y - 0.5, z + 0.5, -90.0, 0.0, True))
            collect(a, 1, teleports=[])
        assert a.vehicle_moves == [], a.vehicle_moves

    rides(1, 80)
    assert not _sites_body_done(a, LAVA)
    rides(81, 104)
    collect(a, 3, teleports=[])
    assert _sites_body_done(a, LAVA)


@test()
def test_sites_body_whose_item_it_picks_up(srv: Server):
    """ServerPlayer.onItemPickup: THROWN_ITEM_PICKED_UP_BY_PLAYER, with who threw it. A cookie that lies there is no advancement; one that an
    allay threw is."""
    a = wet_start(srv)
    x, y, z = SPAWN
    allay = _mob(a, "kAllay", f"summon allay {x + 5} {y} {z} {{NoAI:1b}}")
    lies = f"summon item {x} {y} {z} {{Item:{{id:\"minecraft:cookie\",count:1}},PickupDelay:0s"
    for count, whose in ((1, ""), (2, f",Thrower:{_sites_body_uuid(allay.uuid)}")):
        assert not _sites_body_done(a, "husbandry/allay_deliver_item_to_player")
        run_command(a, lies + whose + "}")
        step_game(a, 3)
        settle(a)
        assert server_menu(a)[36] == plain("kCookie", count), server_menu(a)[36]
    assert _sites_body_done(a, "husbandry/allay_deliver_item_to_player")
