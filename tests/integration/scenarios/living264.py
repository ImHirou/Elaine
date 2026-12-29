# SPDX-License-Identifier: GPL-3.0-or-later
# What 26.4 changed of whatever is alive, flies, hangs or is ridden (Entity, LivingEntity and their kin): how a fall is counted, frost, what a
# vehicle held, fireballs high over the world.


def _living_blocks(a: Client, line: str) -> None:
    assert said_one(a, line)["translate"] in ("commands.fill.success", "commands.setblock.success"), line


def _living_number(a: Client, tag: str, path: str) -> float:
    return float(_entity_tag(a, f"@e[tag={tag},limit=1]", path).rstrip("dfsb"))


@test()
def test_living264_the_effect_freezing_freezes(srv: Server):
    """FreezingMobEffect.applyEffectTick: "mob.freezeForTicks(1)", every tick - on dry land as in powder snow, and nothing thaws while it lasts
    (LivingEntity.aiStep) -, slower for it though it stands on nothing; frozen through it is hurt by a point and a half every fortieth tick of its
    life. Who is on fire does not freeze (Entity.canFreeze) and what is dead already cannot have it (#immune_to_freezing). It is heard to begin."""
    a = wet_start(srv)
    x, y, z = SPAWN[0], int(SPAWN[1]), SPAWN[2]
    frost, INT = mc.DATA["kTicksFrozen"], mc.SERIALIZER["kInt"]
    cow = _mob(a, "kCow", f"summon cow {x + 3} {y} {z} {{{NO_SPEED},Tags:[cold]}}")
    hung = _mob(a, "kArmorStand", f"summon armor_stand {x - 3} {y + 5} {z} {{NoGravity:1b,Tags:[hung]}}")
    burns = _mob(a, "kPig", f"summon pig {x + 6} {y} {z} {{{NO_SPEED},Tags:[burns],Fire:400s,attributes:[{{id:\"minecraft:max_health\",base:100.0d}}],Health:100f}}")
    step_game(a, 1)
    mark = len(a.heard)
    for tag in ("cold", "hung", "burns"):
        assert said_one(a, f"effect give @e[tag={tag}] freezing 1000")["translate"].startswith("commands.effect.give.success"), tag
    begins = [s for s in a.heard[mark:] if s[0] == mc.SOUND["kEventMobEffectFreezing"]]
    assert len(begins) == 3, a.heard[mark:]
    skeleton = _mob(a, "kSkeleton", f"summon skeleton {x} {y} {z + 5} {{NoAI:1b,Tags:[dead]}}")
    refused = said_one(a, "effect give @e[tag=dead] freezing 1000")
    assert refused.get("extra", [{}])[0].get("translate") == "commands.effect.give.failed.single", refused

    step_game(a, 50)
    assert cow.data[frost] == (INT, 50), cow.data.get(frost)
    assert hung.data[frost] == (INT, 50), "an armor stand lives as well"
    slow = said_one(a, "attribute @e[tag=cold,limit=1] minecraft:movement_speed modifier value get minecraft:powder_snow")
    assert abs(slow["with"][-1] - -0.05 * 50 / 140) < 1e-6, slow
    slow = said_one(a, "attribute @e[tag=hung,limit=1] minecraft:movement_speed modifier value get minecraft:powder_snow")
    assert abs(slow["with"][-1] - -0.05 * 50 / 140) < 1e-6, ("nothing is under it", slow)
    assert burns.data.get(frost, (INT, 0)) == (INT, 0), "it is on fire"
    assert frost not in skeleton.data

    # Frozen through at a hundred and forty; then every tick of its life that is a fortieth takes a point and a half.
    step_game(a, 90)
    assert cow.data[frost] == (INT, 140)
    before, hits = _living_number(a, "cold", "Health"), len(a.damage_events)
    step_game(a, 40)
    assert cow.data[frost] == (INT, 140), "and it does not thaw"
    assert _living_number(a, "cold", "Health") == before - 1.5
    freeze = mc.DAMAGE_TYPE["minecraft:freeze"]
    assert [e[:2] for e in a.damage_events[hits:] if e[0] == cow.id] == [(cow.id, freeze)], a.damage_events[hits:]

    # ...and without it two ticks thaw a tick.
    run_command(a, "effect clear @e[tag=cold]")
    step_game(a, 10)
    assert cow.data[frost] == (INT, 120)


@test()
def test_living264_a_fall_is_what_its_way_was(srv: Server):
    """Entity.updateFallDistanceAndCheckFallDamage: a fall hurts by as far as the ways of its ticks took it down, and by no more than what is left
    of it under a cobweb it came through (#fall_damage_resetting) - and is over on the ground."""
    a = wet_start(srv)
    x, y, z = SPAWN[0], int(SPAWN[1]), SPAWN[2]
    # Two shafts of glass, a block wide: in one hangs a cobweb, six blocks over the ground.
    for at in (x + 4, x + 8):
        _living_blocks(a, f"fill {int(at) - 1} {y} {int(z) - 1} {int(at) + 1} {y + 32} {int(z) + 1} glass hollow")
        _living_blocks(a, f"setblock {int(at)} {y + 32} {int(z)} air")
        _living_blocks(a, f"fill {int(at)} {y} {int(z)} {int(at)} {y} {int(z)} air")
    _living_blocks(a, f"setblock {int(x) + 4} {y + 6} {int(z)} cobweb")
    for tag, at in (("webbed", x + 4), ("plain", x + 8)):
        run_command(a, f"summon sheep {at} {y + 25} {z} {{{NO_SPEED},Tags:[{tag}],attributes:[{{id:\"minecraft:max_health\",base:100.0d}}],Health:100f}}")
    step_game(a, 200)
    # LivingEntity.calculateFallDamage: "floor((fallDistance + 1.0E-6 - 3.0) * 1.0)", of 25 blocks.
    assert _living_number(a, "plain", "Health") == 100.0 - 22.0, _living_number(a, "plain", "Health")
    assert _living_number(a, "webbed", "Health") > 100.0 - 4.0, "the web took what was over it"
    assert _living_number(a, "plain", "fall_distance") == 0.0


@test()
def test_living264_what_a_vehicle_held_falls_by_the_rule(srv: Server):
    """ContainerEntity.chestVehicleRemoved: "if (reason.shouldDestroy() && getGameRules().get(ENTITY_DROPS)) Containers.dropContents(...)", of a
    cart and of a boat that are killed: with the rule off what they held is gone with them."""
    a = wet_start(srv)
    x, y, z = SPAWN[0], int(SPAWN[1]), SPAWN[2]
    for rule, left in (("true", 5), ("false", 0)):
        run_command(a, f"gamerule entity_drops {rule}")
        for kind in ("chest_minecart", "oak_chest_boat"):
            run_command(a, f'summon {kind} {x + 6} {y} {z} {{Items:[{{Slot:0b,id:"minecraft:apple",count:5}}]}}')
            run_command(a, f"kill @e[type={kind}]")
            settle(a)
            assert sum(e.data[D_ITEM][1][1] for e in items_of(a, "kApple")) == left, (rule, kind)
            run_command(a, "kill @e[type=item]")
            step_game(a, 1)


@test()
def test_living264_a_fireball_bursts_high_over_the_world(srv: Server):
    """AbstractHurtingProjectile.killIfTooHigh: more than thirty blocks over the highest there is, a ghast's fireball bursts where it is, a
    wither's skull and a wind charge do, and a blaze's is only gone. One that is no higher than that flies on."""
    a = wet_start(srv)
    x, y, z = SPAWN[0], int(SPAWN[1]), SPAWN[2]
    top = 319                                                                  # Level.getMaxY
    run_command(a, f"tp Alice {x} {top + 1} {z}")
    settle(a)
    for kind, name, bursts in (("fireball", "kFireball", True), ("wither_skull", "kWitherSkull", True), ("wind_charge", "kWindCharge", True),
                               ("small_fireball", "kSmallFireball", False)):
        shot = _mob(a, name, f"summon {kind} {x + 8} {top + 30} {z} {{Motion:[0.0d,0.0d,0.0d],acceleration_power:0.0d}}")
        step_game(a, 3)
        assert shot.id in a.entities, (kind, "it is not too high")
        run_command(a, f"kill @e[type={kind}]")
        shot = _mob(a, name, f"summon {kind} {x + 8} {top + 31} {z} {{Motion:[0.0d,0.0d,0.0d],acceleration_power:0.0d}}")
        mark = len(a.explosions)
        step_game(a, 1)
        assert shot.id not in a.entities, kind
        assert (len(a.explosions) > mark) == bursts, (kind, a.explosions[mark:])


@test()
def test_living264_a_frame_on_a_ceiling_drops_lower(srv: Server):
    """ItemFrame.dropItem: "getDirection() == Direction.DOWN ? -0.25f : 0.0f" - what one that hangs from a ceiling was, and what it held, lie a
    quarter of a block under it; of one on a wall, where it was."""
    a = wet_start(srv)
    x, y, z = SPAWN[0], int(SPAWN[1]), SPAWN[2]
    _living_blocks(a, f"fill {int(x) + 4} {y + 2} {int(z)} {int(x) + 4} {y + 3} {int(z)} stone")
    for facing, at in ((0, (int(x) + 4, y + 1, int(z))), (5, (int(x) + 5, y + 2, int(z)))):
        run_command(a, f'summon item_frame {at[0]} {at[1]} {at[2]} {{Facing:{facing}b,Item:{{id:"minecraft:apple",count:1}}}}')
        assert len(of_type(a, "kItemFrame")) == 1
        hangs = at[1] + (0.96875 if facing == 0 else 0.5)          # HangingEntity.calculateBoundingBox: the middle of its box
        run_command(a, "damage @e[type=item_frame,limit=1] 1 minecraft:explosion")
        lie = [e.pos[1] for name in ("kItemFrame", "kApple") for e in items_of(a, name)]
        assert len(lie) == 2 and all(abs(h - (hangs - (0.25 if facing == 0 else 0.0))) < 1e-3 for h in lie), (facing, hangs, lie)
        run_command(a, "kill @e[type=item]")
        step_game(a, 1)


@test()
def test_living264_a_fire_hisses_once_in_a_while(srv: Server):
    """Entity.playEntityOnFireExtinguishedSound: "if (extinguishSoundCooldown > 0) return; extinguishSoundCooldown = 20; if (isSilent()) return":
    one that is lit again and again in a pool is heard to go out once in twenty ticks, and one that is silent never."""
    a = wet_start(srv)
    x, y, z = SPAWN[0], int(SPAWN[1]), SPAWN[2]
    hiss = mc.SOUND["kEntityGenericExtinguishFire"]
    _living_blocks(a, f"fill {int(x) + 3} {y - 1} {int(z) - 1} {int(x) + 9} {y - 1} {int(z) + 1} water")
    for tag, at, silent in (("loud", x + 4, ""), ("mute", x + 8, ",Silent:1b")):
        run_command(a, f"summon cow {at} {y - 1} {z} {{NoAI:1b,Tags:[{tag}]{silent}}}")
    step_game(a, 3)

    def heard(tag: str, ticks: int) -> int:
        mark = len(a.heard)
        for _ in range(ticks):
            run_command(a, f"data merge entity @e[tag={tag},limit=1] {{Fire:100s}}", ticks=1)
            step_game(a, 1)
            assert _living_number(a, tag, "Fire") <= 0, "the water puts it out"
        return sum(s[0] == hiss for s in a.heard[mark:])

    assert heard("loud", 20) == 1
    assert heard("loud", 21) == 2, "in its twenty-first tick, and twenty behind that"
    assert heard("mute", 5) == 0
