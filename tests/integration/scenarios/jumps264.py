# SPDX-License-Identifier: GPL-3.0-or-later
# What came out as the ways through vanilla's methods were held against ours, jump by jump: an ore that a player's TNT breaks, water that is poured out
# where it does not last, a sheep that is shorn of what is worn through.


@test()
def jumps264_what_a_players_tnt_breaks_gives_experience(srv: Server):
    """BlockBehaviour.onExplosionHit: "doDropExperienceHack = explosion.getIndirectSourceEntity() instanceof Player" - an ore and a spawner give the
    experience they have where a player is behind the blast; where nobody is, or a pig, there is none."""
    a = wet_start(srv)
    x, y, z = (int(v) for v in SPAWN)
    ores = ((x, y, z + 15), (x + 2, y, z + 15))                 # (farther off than an orb is drawn from)
    run_command(a, f"fill {x - 3} {y - 1} {z + 11} {x + 5} {y - 1} {z + 19} obsidian")
    run_command(a, f"summon pig {x + 8.5} {y} {z - 7.5} {{NoAI:1b,UUID:[I;1,2,3,4]}}")

    def blast(owner: str) -> tuple:
        for at, what in zip(ores, ("diamond_ore", "spawner")):
            assert setblock(a, at, what).get(at) not in (None, AIR), at
        mark = len(a.entity_log)
        run_command(a, f"summon tnt {x + 1.5} {y} {z + 15.5} {{fuse:1{owner}}}")
        changed = step_game(a, 3)
        assert all(changed.get(at) == AIR for at in ores), changed
        got = tuple(sum(orbs_at(a, at, mark)) for at in ores)
        run_command(a, "kill @e[type=!player,type=!pig]")
        return got

    assert blast("") == (0, 0)
    assert blast(",owner:[I;1,2,3,4]") == (0, 0)
    ore, spawner = blast(f",owner:{_sites_body_uuid(mc.offline_uuid('Alice'))}")
    assert 3 <= ore <= 7 and 15 <= spawner <= 43, (ore, spawner)            # (orbs that joined are seen as one: no more than there is)


@test()
def jumps264_water_goes_up_in_smoke_in_the_nether(srv: Server):
    """BucketItem.emptyContents where water evaporates: a hiss, and eight puffs of large smoke at the block's own corner (RandomizationType.ALTERNATIVE),
    which who emptied the bucket is shown as well - its client makes none. Nothing of it where water stays."""
    a = wet_start(srv)
    gun = Gun(a)
    a.particles.clear()
    assert gun.fire("water_bucket", "air")[2].get(gun.front) == mc.BLOCK["kWater"] and not a.particles, a.particles
    cross_over(a, "execute in minecraft:the_nether run tp @s 8.5 70 8.5 0 90")
    a.send("player_loaded")
    settle(a)
    run_command(a, "fill 0 69 0 20 69 20 obsidian")
    run_command(a, "fill 0 70 0 20 74 20 air")
    smoke = lambda at: (mc.PARTICLE["kLargeSmoke"], tuple(float(v) for v in at), (1.0, 1.0, 1.0), (0.0, 0.0, 0.0), 8)
    gun = Gun(a, (12, 70, 12))
    a.particles.clear()
    _, holds, changed = gun.fire("water_bucket", "air")
    assert changed.get(gun.front, AIR) == AIR and "minecraft:bucket" in holds, (changed, holds)
    assert a.particles == [smoke(gun.front)] and gun.heard("kBlockFireExtinguish") == [4], (a.particles, a.sounds[-3:])
    # ---- out of her hand, at her feet: she hears it by herself
    give(a, 36, I["kWaterBucket"])
    hold(a, 0)
    settle(a)
    a.particles.clear()
    mark = len(a.sounds)
    use(a, 1, 0.0, 90.0)
    assert collect(a).get((8, 70, 8), AIR) == AIR
    assert a.particles == [smoke((8, 70, 8))] and not [s for s in a.sounds[mark:] if s[0] == mc.SOUND["kBlockFireExtinguish"]], (a.particles, a.sounds[mark:])


@test()
def jumps264_a_sheep_is_shorn_of_nothing_that_is_worn_through(srv: Server):
    """Sheep.shear by Entity.spawnAtLocation: of a stack as worn as it can be (ItemStack.isBroken: a pack's table may give one) nothing lies there; the
    rest does, and the sheep is shorn."""
    a = wet_start(srv)
    sword = lambda left: _loot_one("minecraft:iron_sword", modifier={"type": "minecraft:set_damage", "damage": left})["pools"]
    _loot_pack(a, srv, {"minecraft/loot_table/shearing/sheep.json": {"pools": _loot_one("minecraft:white_wool")["pools"] + sword(0.0) + sword(0.5)}})
    gun = Gun(a)
    x, y, z = gun.front
    sheep = _mob(a, "kSheep", f"summon sheep {x + 0.5} {y} {z + 0.5} {{NoAI:1b}}")
    gun.fire("shears")
    assert sheep.data[mc.SHEEP_DATA["kWool"]][1] & 16, sheep.data
    assert [e.data[D_ITEM][1][2].get("kDamage", 0) for e in items_of(a, "kIronSword")] == [125], [e.data for e in items_of(a, "kIronSword")]
    assert len(items_of(a, "kWhiteWool")) == 1
