#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What does a server show of what flies - an arrow, a snowball, an egg, a pearl? Record it, on vanilla and
on ours, and diff.

    tools/vanilla/compare.py shot_probe                 # both servers, both recordings, the diff
    tools/vanilla/compare.py shot_probe -k throw        # only that part: fly, whose, throw, bow, crossbow, rocket, hook, dispense,
                                                        # blocks, splash, clouds, breath, eye, trident, wind
    shot_probe.py record <port> <out.json> <nameA> <nameB> <console> [--only=...]
    shot_probe.py diff <vanilla.json> <ours.json>

`record` joins two bots (tests/integration/mcproto.py, offline mode): A watches, B acts. The game stands still
(pace.py) but for the ticks a step asks for.

  fly       the console summons projectiles with an exact velocity - nothing of them is drawn - and the game
            takes ticks: an arrow falls and stays in the ground, one flies and is critical, one burns, one hits
            a pig; a snowball breaks; a pearl nobody threw is gone.
  whose     arrows with an `Owner`: of nobody who is here, of a pig that comes when its arrow is in the air, of
            one that is there, of B; one that bounces; whose break a pot and a flower and light a campfire; and a
            pearl of the pig's, which takes the pig along.
  throw     B throws: a snowball, a pearl - which takes it along, for five points, and is not thrown again for
            a second - eggs; as a creative player, a survivor, an adventurer, a spectator.
  bow       B shoots: a bow drawn for so many ticks, with and without arrows, with enchantments; the arrow
            is picked up again.
  crossbow  B loads crossbows and shoots them: a plain one, multishot, piercing, quick charge, one that breaks, from
            the other hand, and one that was given to it loaded.
  rocket    firework rockets: summoned, with and without stars, beside pigs and at them; set off by B on the ground, shot by
            it out of a crossbow; and holding on to B, who glides on an elytra - which wears - and into a wall.
  hook      B fishes: a hook cast and drawn in with nothing, off the ground, out of a pig and off an item; gone as the rod is put
            away and as B watches; into a pond, until something bites; and with a wall beside it and so much luck that nothing
            is caught.
  dispense  a dispenser the console fills and powers: arrows, snowballs, eggs, rockets - and a pearl, which it drops.
  blocks    what an arrow does to the blocks it hits: a target, a wooden button, a plate.
  splash    bottles that break, summoned with what they fly by: water on fire, candles, a campfire and on what water hurts; potions
            by how far off who is there is - pigs, zombies, B -, an effect too short to be given; and a bottle o' enchanting.
  clouds    lingering potions and clouds out of a tag, tick by tick: how wide, waiting, of which particle; whom they reach, whose
            doing it is; smaller and sooner gone by it; two over one; at the end of their time; a creeper's.
  trident   summoned: into a wall, at pigs, a cod and an enderman, with impaling, through water; with loyalty 1 to 3 - of B, who
            takes it out of the air, of a pig, of nobody who is here, of B as a spectator -; into a dripstone; with channeling, in a
            thunderstorm; and thrown by B, who picks it up again. And riptide, by how fast it takes B along: out of water, on dry
            ground, into a pig.
  breath    the dragon's fireball: how it speeds up, the cloud it leaves, about whom; glass bottles filled of a cloud that is a
            dragon's, and with water; mud.
  eye       eyes of ender, summoned: on as they go, through a wall, at the end of their time; and used by B, in a world without a
            stronghold - nothing comes of it (what does in a world that has them: structure_probe.py eyes).
  wind      wind charges out of a tag and out of a hand: how fast, whom they hurt and throw, what they open and press and put out,
            the fall that is forgiven; what a blow and an arrow throw back; a ghast's fireball.

What is compared, step by step, of what each bot was told: the projectiles that appeared (whose they are, the
data they came with), what happened in order - sounds, entity events, hits, the arm, cooldowns, health, a
teleport, level events, the slot in the hand - and, at the end of the step, where each projectile was last said
to be, how turned, how fast, with which data; and which are gone.

Reading the diff:
  * Use names vanilla has not seen.
  * How a projectile is thrown is drawn (Projectile.getMovementToShoot: up to 0.0172275 an axis), and so is the
    pitch of most sounds: a step whose projectiles were thrown and not summoned says that they appeared and
    whose they are, not where they went ("drawn"). The steps of `fly` are exact to the last bit told.
  * A tracker counts loops of the server, and of those a game that stands has as many as the bots take to read:
    WHEN the update of every tenth or twentieth loop falls is each server's own. So what is compared of where a
    projectile is, is the last that was said of it in a step - after it has come to rest, or as it went - and
    not how many packets said so.
  * What B is while it glides goes by its own ticks, one a loop: how its elytra wears, how hard it hits the wall and how it
    heals after are left out of `rocket` (tests/integration/run.py counts them) - that it is hurt, and by what, is there.
  * An egg hatches one time in eight: the chicks are left out. A pearl leaves an endermite one time in twenty:
    left out too.
  * A vanilla server shows a new entity to who is near the moment it is made, ours when its tracker next looks:
    the same tick, another place among that tick's packets - what appeared is listed first. So it is with what is heard of
    an entity where it is (sound_entity): vanilla says it at once, ours behind the tracker - of a trident it is listed first too.
"""
from __future__ import annotations

import json
import math
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tests" / "integration"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import plat  # noqa: E402
plat.utf8_mode()  # (before mcproto reads the generated headers)
import mcproto as mc  # noqa: E402
from pace import Lockstep, console_of  # noqa: E402
from swing_probe import Hands, RELEASE_USE, _sound_names, _stack  # noqa: E402
from mcproto import varint  # noqa: E402

MOVES = {"move_entity_pos", "move_entity_pos_rot", "move_entity_rot", "entity_position_sync", "set_entity_motion",
         "teleport_entity", "rotate_head"}
LOGGED = MOVES | {"add_entity", "remove_entities", "set_entity_data", "entity_event", "take_item_entity", "swing_animation",
                  "damage_event", "hurt_animation", "sound", "level_event", "cooldown", "set_health", "player_position", "sound_entity",
                  "container_set_slot", "container_set_content", "game_event", "update_mob_effect", "remove_mob_effect",
                  "block_update", "section_blocks_update", "disconnect", "projectile_power", "level_particles", "explode", "add_entity_motion"}
# The entities a recording is about, by type: what flies, who throws, and what is hit.
KINDS = {mc.ENTITY_TYPE[k]: label for k, label in (
    ("kArrow", "arrow"), ("kSpectralArrow", "spectral"), ("kSnowball", "ball"), ("kEgg", "egg"), ("kEnderPearl", "pearl"),
    ("kPig", "pig"), ("kItem", "item"), ("kPlayer", "player"), ("kTnt", "tnt"), ("kSmallFireball", "fireball"),
    ("kSplashPotion", "splash"), ("kLingeringPotion", "lingering"), ("kExperienceBottle", "bottle"), ("kDragonFireball", "dragonball"),
    ("kAreaEffectCloud", "cloud"), ("kZombie", "zombie"), ("kBlaze", "blaze"), ("kSnowGolem", "golem"),
    ("kFireworkRocket", "rocket"), ("kEyeOfEnder", "eye"), ("kTrident", "trident"), ("kCod", "cod"),
    ("kWindCharge", "wind"), ("kBreezeWindCharge", "breeze"), ("kFireball", "ghast"), ("kFishingBobber", "hook"),
    ("kLlamaSpit", "spit"))}
# Who is hit: how healthy a new one of the kind is, which is not said of it by ours.
LIVE = {"pig": 10.0, "zombie": 20.0, "blaze": 20.0, "golem": 4.0, "cod": 3.0}
ENCHANTMENT = {n: i for i, n in enumerate(mc.load_registry("enchantment"))}
EAST = -90.0    # the yaw of who looks east
RODS = (36, 37)     # where B has its fishing rods, in the part `hook`


class Thrower(Hands):
    logged = LOGGED


def record(port: int, out_path: str, name_a: str, name_b: str, console: str, only: set = frozenset()) -> None:
    steps: list[dict] = []
    lock = Lockstep(console_of(console))
    section = ["setup"]     # the part of the script a step belongs to (--only): "setup" is always played
    a = Thrower(port, name_a)
    a.begin(lock)
    lock.place((a,), "shot " + name_a + name_b)
    b = Thrower(port, name_b)

    def step(name: str, actions=None, ticks: int = 6, run: int = 0, drawn: bool = False, b_alive: bool = True):
        """`actions`: what B does (or the console) at the start of which client tick - one callable for tick 0, or
        {tick: callable}. `run`: then the game takes so many ticks. `drawn`: what flies in it was thrown, not
        summoned - where it goes is the server's draw."""
        if only and section[0] not in only and section[0] != "setup":
            return
        if callable(actions):
            actions = {0: actions}
        actions = actions or {}
        mark_a, mark_b = len(a.log), len(b.log)
        for i in range(ticks):
            if i in actions:
                actions[i]()
            if not b_alive:
                lock.leave(b)
            elif b in lock.bots:
                b.tick_end()
            lock.mark()
        lock.sync()
        if run:
            lock.run(run)
            lock.sync()
            # (...and loops enough for every tracker to have said where its entity is now: an arrow's speaks every
            # twentieth, counted from when it was made.)
            for _ in range(24):
                lock.mark()
        steps.append({"step": name, "part": section[0], "drawn": drawn, "A": a.log[mark_a:], "B": b.log[mark_b:]})
        print(f"{name}: A {len(a.log) - mark_a}, B {len(b.log) - mark_b} packets")

    def join_b():
        b.begin(lock)
        lock.place((b,), "shot " + name_a + name_b)

    def stand_apart():
        target = (a.pos[0] + 6.0, a.pos[2])
        for _ in range(40):
            dx, dz = target[0] - b.pos[0], target[1] - b.pos[2]
            if abs(dx) < 1e-9 and abs(dz) < 1e-9:
                break
            b.move(dx=max(-2.0, min(2.0, dx)), dz=max(-2.0, min(2.0, dz)))
            b.tick_end()
            lock.mark()
        # (A client tick in which it did not move: what it is known to move by is nothing - which a throw adds.)
        b.tick_end()
        b.tick_end()

    lock.console("gamerule minecraft:spawn_mobs false")
    step("B joins", join_b, ticks=20)
    step("B walks to six blocks from A", stand_apart)
    home = tuple(b.pos)

    def at(dx: float, dy: float, dz: float) -> str:
        return f"{home[0] + dx} {home[1] + dy} {home[2] + dz}"

    def block(dx: int, dy: int, dz: int) -> str:
        """The block that far from the one B stands in (a block's place is whole numbers: /setblock takes no other)."""
        return f"{math.floor(home[0]) + dx} {math.floor(home[1]) + dy} {math.floor(home[2]) + dz}"

    def summon(what: str, dx: float, dy: float, dz: float, nbt: str = "") -> None:
        lock.console(f"summon {what} {at(dx, dy, dz)} {{Tags:[\"shot\"]{',' + nbt if nbt else ''}}}")

    def clear() -> None:
        lock.console("kill @e[tag=shot]")

    def ench(**levels) -> dict:
        return {"kEnchantments": varint(len(levels)) + b"".join(varint(ENCHANTMENT["minecraft:" + k]) + varint(v) for k, v in levels.items())}

    # ---- what flies, summoned with what it flies by: nothing is drawn.
    section[0] = "fly"
    step("an arrow three blocks up, still", lambda: summon("arrow", 0, 3, 2))
    step("...it falls, and stays in the ground", run=24)
    step("...where it is told to be, again and again", run=45)
    step("the block under it goes: it falls on", lambda: lock.console(f"setblock {block(0, -1, 2)} minecraft:air"), run=20)
    step("the block is put back; the arrow is taken away", lambda: (lock.console(f"setblock {block(0, -1, 2)} minecraft:grass_block"), clear()))
    step("an arrow lobbed south, critical", lambda: summon("arrow", 0, 1, 2, "Motion:[0.0d,0.5d,0.6d],crit:1b"))
    step("...lands", run=40)
    step("a fast one, flat: as a bow shoots", lambda: (clear(), summon("arrow", 0, 1.5, 2, "Motion:[0.3d,0.0d,2.9d]")), run=30)
    step("a spectral arrow, burning", lambda: (clear(), summon("spectral_arrow", 0, 2, 2, "Motion:[0.1d,0.2d,0.4d],Fire:200s")), run=30)
    step("an arrow at a pig two blocks off: three of its ten", lambda: (
        clear(), summon("pig", 0, 0, 5, 'NoAI:1b,attributes:[{id:"minecraft:movement_speed",base:0d}]'),
        summon("arrow", 0, 0.5, 3, "Motion:[0.0d,0.0d,1.5d]")), run=4)
    # (A second after the first: a hit within the cooldown of another counts only for what it is harder by.)
    step("the pig's flinch is over", run=20)
    step("a critical one: more, by a draw", lambda: summon("arrow", 0, 0.5, 3, "Motion:[0.0d,0.0d,1.5d],crit:1b"), run=4, drawn=True)
    step("an arrow at a primed TNT: sent back", lambda: (
        clear(), summon("tnt", 0, 0, 5, "fuse:400s,NoGravity:1b"), summon("arrow", 0, 0.5, 3, "Motion:[0.0d,0.0d,1.5d]")),
        run=3, drawn=True)
    step("a snowball thrown south and up", lambda: (clear(), summon("snowball", 0, 2, 2, "Motion:[0.05d,0.3d,0.5d]")))
    step("...breaks where it lands", run=30)
    step("a snowball at a pig: nothing taken, the pig thrown", lambda: (
        summon("pig", 0, 0, 5, 'NoAI:1b,attributes:[{id:"minecraft:movement_speed",base:0d}]'),
        summon("snowball", 0, 0.5, 3, "Motion:[0.0d,0.0d,1.5d]")), run=4)
    step("a pearl nobody threw: gone where it lands", lambda: (clear(), summon("ender_pearl", 0, 1, 2, "Motion:[0.0d,0.2d,0.5d]")),
         run=30)
    step("a snowball that nothing pulls down flies on", lambda: summon("snowball", 0, 2, 2, "Motion:[0.0d,0.0d,0.2d],NoGravity:1b"),
         run=12)
    step("...and is taken away", clear)
    # (A small fireball: faster every tick by its power, slower by the air - AbstractHurtingProjectile.tick.)
    step("a small fireball south: it speeds up", lambda: summon("small_fireball", 0, 2, 2, "Motion:[0.0d,0.0d,0.1d]"), run=12)
    step("one of half the power", lambda: (clear(), summon("small_fireball", 0, 2, 2, "Motion:[0.0d,0.0d,0.1d],acceleration_power:0.05d")),
         run=12)
    step("one that falls: a fire where it lands", lambda: (clear(), summon("small_fireball", 0, 1.5, 3, "Motion:[0.0d,-0.2d,0.0d]")),
         run=8)
    step("a small fireball at a pig: alight, and five of its ten", lambda: (
        lock.console(f"setblock {block(0, 0, 3)} minecraft:air"),
        summon("pig", 0, 0, 5, 'NoAI:1b,attributes:[{id:"minecraft:movement_speed",base:0d}]'),
        summon("small_fireball", 0, 0.4, 2, "Motion:[0.0d,0.0d,0.3d]")), run=6)
    step("...and both are taken away", clear)
    # Whom an arrow does not hurt sends it back - and whoever stands behind that one is hit by it all the same; an enderman, who is
    # not there any more, has none of it (projectileReceivesSideEffectsOnHit), but burns by one that burned.
    step("an arrow at a pig that nothing hurts, and another behind it", lambda: (
        summon("pig", 0, 0, 4, 'NoAI:1b,Invulnerable:1b,attributes:[{id:"minecraft:movement_speed",base:0d}]'),
        summon("pig", 0, 0, 5, 'NoAI:1b,attributes:[{id:"minecraft:movement_speed",base:0d}]'),
        summon("arrow", 0, 0.5, 2.5, "Motion:[0.0d,0.0d,3.0d]")), run=4)
    step("...and they are taken away", clear, run=22)
    step("a burning arrow at an enderman", lambda: (
        summon("enderman", 0, 0, 5, "NoAI:1b"), summon("arrow", 0, 1.5, 3, "NoGravity:1b,Fire:200s,Motion:[0.0d,0.0d,1.5d]")), run=4)
    step("...is taken away with it", lambda: (clear(), lock.console("kill @e[type=enderman]")), run=22)
    # (What a llama spits: LlamaSpit.tick, by itself - it looks along its way before it is there, and is gone in water and where it
    # touches no air.)
    step("a llama's spit south and up: it falls", lambda: summon("llama_spit", 0, 2, 2, "Motion:[0.05d,0.3d,0.5d]"), run=8)
    step("...and is gone where it lands", run=22)
    step("one that is nobody's, at a pig: it goes through it, and hurts nothing", lambda: (
        summon("pig", 0, 0, 5, 'NoAI:1b,attributes:[{id:"minecraft:movement_speed",base:0d}]'),
        summon("llama_spit", 0, 0.5, 3, "Motion:[0.0d,0.0d,0.5d],NoGravity:1b")), run=8)
    # (What the enderman left lies there, and what the pig leaves is drawn: they would splash.)
    step("one into water", lambda: (lock.console("kill @e[type=item]"), lock.console(f"tp @e[type=pig] {home[0]} -300 {home[2]}"), clear(),
                                    lock.console(f"setblock {block(0, 0, 5)} minecraft:water"),
                                    summon("llama_spit", 0, 0.5, 3, "Motion:[0.0d,0.0d,0.4d],NoGravity:1b")), run=10)
    step("...the water is taken away", lambda: (
        clear(), lock.console(f"setblock {block(0, 0, 5)} minecraft:air")), run=22)

    # ---- whose it is (EntityReference): whoever has the UUID that its tag says, at the time it is asked. (A UUID that no
    # vanilla server has seen: a second entity of one is refused.)
    section[0] = "whose"

    def uuid(name: str) -> str:
        return "[I;%d,%d,%d,%d]" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(name)))

    SOW, HIS = uuid("a pig of " + name_a), uuid(name_b)
    still = 'NoAI:1b,attributes:[{id:"minecraft:movement_speed",base:0d}]'

    def arrow_of(owner: str, dy: float = 0.5, more: str = "Motion:[0.0d,0.0d,1.5d]") -> None:
        summon("arrow", 0, dy, 3, f"{more},Owner:{owner},LeftOwner:1b")

    step("nothing is about", clear, run=24)
    step("an arrow of nobody who is here, at a pig: its own", lambda: (summon("pig", 0, 0, 5, still), arrow_of(SOW)), run=4)
    step("the pig's flinch is over", run=20)
    step("a pig that has the UUID comes when the arrow is in the air: the hit is that one's", lambda: (
        arrow_of(SOW), summon("pig", 3, 0, 3, f"{still},UUID:{SOW}")), run=4)
    step("one of a pig that is there, and one of B's", lambda: (
        arrow_of(SOW, 2.0, "NoGravity:1b"), arrow_of(HIS, 2.5, "NoGravity:1b")), run=1)
    step("a llama's spit, a pig's, at the other: a point of its ten, once", lambda: (
        lock.console("kill @e[type=arrow]"), summon("llama_spit", 0, 0.5, 3, f"Motion:[0.0d,0.0d,0.4d],NoGravity:1b,Owner:{SOW},LeftOwner:1b")),
        run=8)
    step("one of a pig's bounces off another that nothing hurts", lambda: (
        lock.console("kill @e[type=arrow]"), summon("pig", -3, 0, 5, f"{still},Invulnerable:1b"),
        summon("arrow", -3, 0.5, 3, f"Motion:[0.0d,0.0d,1.5d],Owner:{SOW},LeftOwner:1b")), run=30, drawn=True)
    # (Projectile.mayBreak and mayInteract: a mob's shot breaks something where mobs may (mob_griefing), nobody's does, and an
    # adventurer's lights a campfire and breaks nothing. From a quarter of a block nearer than a whole one: "blocks", below.)
    POT, STALK, FLOWER, FIRE, level = (-5, 0, 6), (-7, 0, 6), (-7, 1, 6), (-9, 0, 6), "Motion:[0.0d,0.0d,1.0d]"

    def at_both(more: str = "") -> None:
        lock.console("kill @e[type=arrow]")
        summon("arrow", POT[0], 0.5, 4.75, level + more)
        summon("arrow", FLOWER[0], 1.5, 4.75, level + more)

    def both_stand() -> None:
        lock.console("kill @e[type=item]")
        for where, what in ((POT, "decorated_pot"), (STALK, "end_stone"), (FLOWER, "chorus_flower")):
            lock.console(f"setblock {block(*where)} minecraft:{what}")

    step("a pot and a chorus flower: arrows of the pig's break neither where mobs may change nothing", lambda: (
        lock.console("gamerule minecraft:mob_griefing false"), both_stand(), at_both(f",Owner:{SOW},LeftOwner:1b")), run=3)
    step("...and both where they may", lambda: (
        lock.console("gamerule minecraft:mob_griefing true"), at_both(f",Owner:{SOW},LeftOwner:1b")), run=3)
    step("B's, who is an adventurer, break neither; one of B's that burns lights a campfire", lambda: (
        both_stand(), lock.console(f"gamemode adventure {name_b}"), lock.console(f"setblock {block(*FIRE)} minecraft:campfire[lit=false]"),
        at_both(f",Owner:{HIS},LeftOwner:1b"),
        summon("arrow", FIRE[0], 0.2, 4.75, f"{level},Fire:200s,Owner:{HIS},LeftOwner:1b")), run=3)
    step("...nobody's break both", lambda: at_both(), run=3)
    step("...and all of that is taken away", lambda: (
        lock.console("kill @e[type=arrow]"), lock.console("kill @e[type=item]"), lock.console(f"gamemode creative {name_b}"),
        [lock.console(f"setblock {block(*where)} minecraft:air") for where in (POT, FLOWER, STALK, FIRE)]), run=4)
    step("a pearl of the pig's lands: the pig is there, and none the worse", lambda: (
        lock.console("kill @e[type=arrow]"), summon("ender_pearl", 3, 1, 6, f"Motion:[0.0d,-0.5d,0.0d],Owner:{SOW},LeftOwner:1b")), run=6)
    # (One after another: in which order `@e` finds them is each server's own.)
    step("nothing is left of it", lambda: ([lock.console(f"kill @e[type=pig,sort=nearest,limit=1,x={home[0] + dx},y={home[1]},z={home[2] + dz},distance=..1]")
                                            for dx, dz in ((0, 5), (3, 3), (-3, 5))], clear()), run=24)

    # ---- thrown by B: a creative player first.
    section[0] = "throw"
    # (Thrown level, a snowball comes down a dozen blocks off: well within what both bots are shown - a view of two
    # chunks - so that where it breaks is seen. One that flies further is out of sight before it lands, or is not.)
    step("B is creative, with snowballs, pearls and eggs; it looks east", lambda: (
        lock.console(f"gamemode creative {name_b}"), b.give(36, "kSnowball", 16), b.give(37, "kEnderPearl", 4),
        b.give(38, "kEgg", 16), b.give(39, "kBlueEgg", 16), b.give(45, "kSnowball", 2), b.select(0), b.look(EAST, 0.0)), ticks=10)
    step("a snowball thrown: it has as many", b.use, drawn=True)
    step("...flies and breaks", run=20, drawn=True)
    step("the console makes B a survivor in a world that hurts", lambda: (
        lock.console("difficulty normal"), lock.console("gamerule minecraft:natural_health_regeneration false"),
        lock.console(f"gamemode survival {name_b}")), ticks=10)
    step("a snowball thrown: one less", b.use, drawn=True)
    step("...with the off hand, the main one empty", {0: lambda: b.select(8), 3: lambda: b.use(1)}, ticks=9, drawn=True)
    step("...flown out", lambda: b.select(1), run=20, drawn=True)
    step("a pearl thrown down before its feet, and another at once: not that one", {0: lambda: b.look(EAST, 30.0), 2: b.use, 5: b.use},
         ticks=10, drawn=True)
    step("the cooldown runs out, the pearl still in the air of a game that stands", ticks=30)
    step("...it lands: B is there, five points the worse", run=12, drawn=True)
    # (Where the pearl was is a little over the ground: a client would fall the rest, and one that hangs there is
    # put out by a vanilla server for flying.)
    step("B comes down", lambda: b.move(dy=home[1] - b.pos[1]))
    step("an egg at its feet", {0: lambda: (b.select(2), b.look(EAST, 90.0)), 2: b.use}, run=4, drawn=True)
    step("a blue one", {0: lambda: b.select(3), 2: b.use}, run=4, drawn=True)
    step("an adventurer throws too", {0: lambda: (lock.console(f"gamemode adventure {name_b}"), b.select(0), b.look(EAST, 0.0)),
                                      4: b.use}, ticks=10, drawn=True)
    step("a spectator throws nothing", {0: lambda: lock.console(f"gamemode spectator {name_b}"), 4: b.use}, ticks=10, run=20)
    step("B is creative again; nothing lies about", lambda: (
        lock.console(f"gamemode creative {name_b}"), lock.console("kill @e[type=chicken]"), lock.console("kill @e[type=endermite]"),
        lock.console("kill @e[type=item]")), ticks=10)

    # ---- shot by B: a bow drawn in full - how far it is drawn short of that is a count of the server's loops.
    section[0] = "bow"
    step("B is creative, with a bow, arrows, a bow of flame and punch, a spectral arrow in the other hand", lambda: (
        lock.console("difficulty normal"), lock.console(f"gamemode creative {name_b}"), b.give(36, "kBow", 1),
        b.give(37, "kArrow", 3), b.give(38, "kBow", 1, ench(flame=1, punch=1)), b.give(45, None), b.select(0),
        b.look(EAST, 30.0)), ticks=10)
    step("...and a survivor", lambda: lock.console(f"gamemode survival {name_b}"), ticks=10)
    step("the bow drawn in full and let go: a critical arrow, one less, the bow worn", {0: b.use, 26: lambda: b.action(RELEASE_USE)},
         ticks=30, drawn=True)
    step("...it is in the ground before B", run=12, drawn=True)
    step("B walks to it: picked up", lambda: b.move(dx=2.0), drawn=True)
    # (A command is run ahead of the packets of its loop: a mode and what is given in it are a step each.)
    step("B walks back, and is creative", lambda: (b.move(dx=-2.0), lock.console(f"gamemode creative {name_b}")), ticks=10)
    step("a spectral arrow for the other hand", lambda: b.give(45, "kSpectralArrow", 1), ticks=10)
    step("a survivor again, the bow of flame in its hand; a pig three blocks east of it", lambda: (
        lock.console(f"gamemode survival {name_b}"), b.select(2), b.look(EAST, 20.0),
        summon("pig", 3, 0, 0, 'NoAI:1b,Health:100f,attributes:[{id:"minecraft:movement_speed",base:0d},{id:"minecraft:max_health",base:100d}]')),
         ticks=10)       # (a critical hit is drawn: one of ten points would die of some)
    step("the bow of flame shot at the pig: hit by a spectral arrow", {0: b.use, 26: lambda: b.action(RELEASE_USE)},
         ticks=30, run=3, drawn=True)
    step("nothing is left of the bow's", lambda: (clear(), lock.console("kill @e[type=arrow]"), lock.console("kill @e[type=item]"),
                                           lock.console(f"gamemode creative {name_b}"), b.give(45, None), b.select(0)), ticks=10)

    # ---- shot by B out of a crossbow: loaded for as long as that takes and more, let go of, and shot by the next click.
    section[0] = "crossbow"
    step("B is creative, with arrows and crossbows: a plain one, of multishot, of piercing, of quick charge", lambda: (
        lock.console("difficulty normal"), lock.console(f"gamemode creative {name_b}"), b.give(36, "kCrossbow", 1),
        b.give(37, "kArrow", 9), b.give(38, "kCrossbow", 1, ench(multishot=1)), b.give(39, "kCrossbow", 1, ench(piercing=1)),
        b.give(40, "kCrossbow", 1, ench(quick_charge=2)), b.give(41, "kCrossbow", 1, {"kDamage": varint(464)}), b.give(45, None),
        b.select(0), b.look(EAST, 30.0)), ticks=10)
    step("...and a survivor, who has to load them", lambda: lock.console(f"gamemode survival {name_b}"), ticks=10)
    held = {0: b.use, 32: lambda: b.action(RELEASE_USE)}
    # (It is drawn by B's own ticks, of which a vanilla server has more to a packet than ours: at once, or for as long as it takes.)
    step("let go of at once: not heard, not loaded", {0: b.use, 1: lambda: b.action(RELEASE_USE)}, ticks=12)
    step("held for as long as it takes: an arrow is in it", held, ticks=36)
    step("...the next click shoots it: heard, worn, empty", b.use, drawn=True)
    step("...its arrow is in the ground before B", run=12, drawn=True)
    step("B walks to that: picked up", lambda: b.move(dx=2.0), drawn=True)
    step("B walks back, the one of multishot in its hand", lambda: (b.move(dx=-2.0), b.select(2)), ticks=10)
    step("multishot is loaded: three for one", held, ticks=36)
    step("...shot: three uses", b.use, drawn=True)
    step("...they are in the ground", run=12, drawn=True)
    step("piercing in its hand; two pigs east of it, one behind the other", lambda: (
        lock.console("kill @e[type=arrow]"), b.select(3), b.look(EAST, 10.0),
        [summon("pig", dx, 0.6, 0, 'NoAI:1b,NoGravity:1b,Health:100f,attributes:[{id:"minecraft:movement_speed",base:0d},'
                                             '{id:"minecraft:max_health",base:100d}]') for dx in (2, 3.2)]), ticks=10)
    step("piercing is loaded", held, ticks=36)
    step("...shot through both of them", b.use, run=4, drawn=True)
    step("nothing is left of it; quick charge in its hand", lambda: (
        clear(), lock.console("kill @e[type=arrow]"), lock.console("kill @e[type=item]"), b.select(4)), ticks=10)
    step("quick charge is loaded: heard twice", held, ticks=36)
    step("...and put away, loaded; one that has a use left in its hand", lambda: b.select(5), ticks=10)
    step("that one is loaded", held, ticks=36)
    step("...shot: it breaks", b.use, drawn=True)
    step("...its arrow is in the ground", run=12, drawn=True)
    # (A command is run ahead of the packets of its loop: a mode and what is given in it are a step each.)
    step("B is creative again", lambda: (lock.console("kill @e[type=arrow]"), lock.console(f"gamemode creative {name_b}")), ticks=10)
    step("...a crossbow in its other hand, one arrow with a name", lambda: (
        b.give(45, "kCrossbow", 1), b.give(37, "kArrow", 1, {"kCustomName": mc.nbt("Sting")}), b.select(8)), ticks=10)
    step("the other hand's is loaded: the arrow stays", {0: lambda: b.use(1), 32: lambda: b.action(RELEASE_USE)}, ticks=36)
    step("...shot: nobody's to pick up", lambda: b.use(1), drawn=True)
    step("...it flies, and lands", run=12, drawn=True)
    step("one that was given loaded with what is no arrow: an arrow, and stone when it is picked up", {
        0: lambda: b.give(36, "kCrossbow", 1, {"kChargedProjectiles": varint(1) + varint(mc.ITEM["kStone"]) + varint(1) + varint(0) + varint(0)}),
        3: lambda: b.select(0), 6: b.use}, ticks=12, run=12, drawn=True)
    step("nothing is left of all that", lambda: (
        lock.console("kill @e[type=arrow]"), lock.console("kill @e[type=item]"), [b.give(i, None) for i in (36, 37, 38, 39, 40, 41, 45)]), ticks=10)

    # ---- firework rockets. Summoned, nothing of one is drawn: how long it lives is in its tag.
    section[0] = "rocket"

    def rocket(dx: float, dy: float, dz: float, life: int, stars: int = 0, more: str = "") -> None:
        made = ",".join(['{shape:"small_ball",colors:[I;16711680]}'] * stars)
        summon("firework_rocket", dx, dy, dz, f'LifeTime:{life},FireworksItem:{{id:"minecraft:firework_rocket",count:1,components:{{'
                                              f'"minecraft:fireworks":{{flight_duration:1b,explosions:[{made}]}}}}}}{"," + more if more else ""}')

    level = "NoAI:1b,NoGravity:1b,attributes:[{id:\"minecraft:movement_speed\",base:0d},{id:\"minecraft:max_health\",base:100d}],Health:100f"
    step("nothing flies, nobody is hurt; it is noon", lambda: (
        clear(), lock.console("difficulty normal"), lock.console(f"gamemode creative {name_b}"), b.give(36, None), b.give(45, None), b.select(0),
        b.look(EAST, 0.0)), ticks=10, run=22)
    step("a rocket that goes up", lambda: rocket(0, 0.2, 3, 12))
    step("...heard, and faster every tick", run=6)
    step("...and gone when its time is over", run=8)
    step("one that was shot, sideways: no faster", lambda: rocket(0, 2, 3, 40, more="ShotAtAngle:1b,Motion:[0.2d,0.0d,0.4d]"), run=10)
    step("one that goes up at a slant", lambda: (clear(), rocket(0, 1, 3, 40, more="Motion:[0.02d,0.1d,0.05d]")), run=12)
    step("three stars in the middle of pigs: near, behind stone, out of its reach", lambda: (
        clear(), lock.console(f"fill {block(-1, 0, 6)} {block(1, 3, 6)} minecraft:stone"),
        summon("pig", 2, 0, 4, level), summon("pig", 0, 0, 8, level), summon("pig", 0, 0, -3, level), rocket(0, 0.1, 4, 2, 3)), run=5)
    step("one with no star: nobody minds", lambda: rocket(0, 0.1, 4, 2), run=5)
    step("a star at a pig: it goes off there", lambda: (
        rocket(0, 0.5, 1, 40, 1, "ShotAtAngle:1b,Motion:[0.0d,0.0d,-0.8d]")), run=8)
    step("a star at the stone, and none at the stone", lambda: (
        clear(), rocket(0, 1.5, 3, 40, 1, "ShotAtAngle:1b,Motion:[0.0d,0.0d,0.8d]")), run=6)
    step("...which goes on along it", lambda: (clear(), rocket(0, 1.5, 3, 40, 0, "ShotAtAngle:1b,Motion:[0.1d,0.0d,0.8d]")), run=8)
    step("...along the ground, and is heard on it", lambda: (clear(), rocket(-4, 0.3, 2, 40, 0, "ShotAtAngle:1b,Motion:[-0.6d,-0.2d,0.0d]")), run=8)
    step("the stone is taken away", lambda: (clear(), lock.console(f"fill {block(-1, 0, 6)} {block(1, 3, 6)} minecraft:air")), run=22)
    # Set off by B: how it leaves, and how long it lives, is drawn.
    step("B has rockets, and a crossbow", lambda: (
        b.give(36, "kFireworkRocket", 5), b.give(37, "kCrossbow", 1), b.give(38, "kElytra", 1)), ticks=8)
    step("a click on no block: nothing", b.use)
    ground = (math.floor(home[0]) + 1, math.floor(home[1]) - 1, math.floor(home[2]))
    step("...on the ground, by who has everything", lambda: b.use_on(ground), drawn=True)
    step("...and by a survivor: one less", {0: lambda: lock.console(f"gamemode survival {name_b}"), 5: lambda: b.use_on(ground)}, ticks=12, drawn=True)
    step("...an adventurer: nothing", {0: lambda: lock.console(f"gamemode adventure {name_b}"), 5: lambda: b.use_on(ground)}, ticks=12, drawn=True)
    step("they go up, and are gone", lambda: lock.console(f"gamemode creative {name_b}"), run=35, drawn=True)
    step("a rocket in its other hand, the crossbow in this", lambda: (
        b.give(45, "kFireworkRocket", 3, {"kFireworks": varint(3) + varint(0)}), b.select(1), b.look(EAST, -30.0)), ticks=8)
    step("the crossbow is loaded with it", {0: b.use, 32: lambda: b.action(RELEASE_USE)}, ticks=36)
    step("...and shoots it, at an angle", b.use, drawn=True)
    step("...for its time", run=53, drawn=True)

    # B glides: up in the air it stays where it says it is, whatever the server's own body of it does.
    up = lambda dy: lock.console(f"tp {name_b} {at(0, dy, 0)} {EAST} 0")    # noqa: E731
    step("B puts on an elytra, in the air", {0: lambda: (b.give(45, None), b.give(6, "kElytra", 1), b.select(0)), 4: lambda: up(40)}, ticks=16)
    step("B glides, a survivor", {0: lambda: b.c.send("player_command", varint(b.entity_id) + varint(6) + varint(0)),
                                  # (as healthy as it takes to fly into a wall, and into it once more)
                                  3: lambda: (lock.console(f"attribute {name_b} minecraft:max_health base set 200"),
                                              lock.console(f"effect give {name_b} minecraft:instant_health 1 9"),
                                              lock.console(f"gamemode survival {name_b}"))}, ticks=8)
    step("a rocket: B holds on to it", b.use, drawn=True)
    step("...a tick of it, and B is told nothing", run=1, drawn=True)
    step("...until it is gone", run=32, drawn=True)
    step("forty ticks of its wings: two points", ticks=40, drawn=True)
    step("a wall before it", lambda: lock.console(f"fill {block(1, 39, -1)} {block(1, 43, 1)} minecraft:stone"), ticks=8, drawn=True)
    step("...a rocket: into it", b.use, run=3, drawn=True)
    step("the wall is taken away, B is on the ground", {
        0: lambda: (clear(), lock.console(f"fill {block(1, 39, -1)} {block(1, 43, 1)} minecraft:air"),
                    lock.console("kill @e[type=firework_rocket]"), lock.console(f"gamemode creative {name_b}")),
        5: lambda: up(0),
        20: lambda: (lock.console(f"attribute {name_b} minecraft:max_health base set 20"),
                     lock.console(f"effect give {name_b} minecraft:instant_health 1 9"),
                     lock.console(f"effect give {name_b} minecraft:saturation 1 19"))},
         ticks=40, drawn=True)
    step("a rocket with flame in it, on the ground", {0: lambda: b.give(36, "kFireworkRocket", 1, ench(flame=1)), 5: lambda: b.use_on(ground)},
         ticks=12, run=2, drawn=True)
    step("...burns, and is taken away", lambda: lock.console("kill @e[type=firework_rocket]"), run=1, drawn=True)
    step("nothing is left of the rockets", lambda: (clear(), [b.give(i, None) for i in (6, 36, 37, 38, 45)]), ticks=10)

    # ---- a fishing rod. How a hook flies is drawn as it is cast; whom it is in, that it is where they are then, and what it does
    # to the rod is not. Nor is it when a hook is on the ground: every other tick from when it came down, and one that is cast
    # so steeply comes down in the fourth.
    section[0] = "hook"

    def until_it_bites() -> None:
        """The game goes on, a quarter of a second at a time, until B hears something bite - which is there for a second."""
        since = len(b.log)
        lock.sync()
        for _ in range(80):
            lock.run(5)
            lock.sync()
            if any(name == "sound" and mc.Reader(bytes.fromhex(h)).varint() - 1 == mc.SOUND["kEntityFishingBobberSplash"]
                   for name, h in b.log[since:]):
                return
        raise SystemExit("nothing bit in four hundred ticks: is there water, and has the rod its lure?")

    still = 'NoAI:1b,attributes:[{id:"minecraft:movement_speed",base:0d}]'
    wall = f"{block(1, 0, 1)} {block(9, 0, 1)}"
    step("B has a fishing rod, and one that lures", lambda: (
        lock.console(f"gamemode creative {name_b}"), b.give(36, "kFishingRod", 1), b.give(37, "kFishingRod", 1, ench(lure=5)), b.select(0),
        b.look(EAST, 0.0)), ticks=10)
    step("...and is a survivor", lambda: lock.console(f"gamemode survival {name_b}"), ticks=8)
    step("a hook is cast", b.use, drawn=True)
    step("...and drawn in, with nothing", b.use, drawn=True)
    step("one at its feet, for forty ticks", {0: lambda: b.look(EAST, 60.0), 2: b.use}, ticks=8, run=40, drawn=True)
    step("...drawn in", b.use, drawn=True)
    step("one for forty-one", b.use, run=41, drawn=True)
    step("...drawn in: once of the two it was on the ground", b.use, drawn=True)
    step("at a pig", {0: lambda: (b.look(EAST, 15.0), summon("pig", 4, 0, 0, still)), 4: b.use}, ticks=8, run=8, drawn=True)
    step("...it is in it", run=2)
    step("...drawn in: every client pulls the pig, and five of the rod", b.use, drawn=True)
    step("at another, which is killed", {0: lambda: (clear(), summon("pig", 4, 0, 0, still)), 4: b.use}, ticks=8, run=8, drawn=True)
    step("...it is in nobody", clear, run=2, drawn=True)
    step("...drawn in", b.use, run=22, drawn=True)
    step("at an item in the air", {
        0: lambda: (lock.console("kill @e[type=item]"), b.look(EAST, 0.0),
                    summon("item", 1, 1.495, 0, 'Item:{id:"minecraft:stone",count:1},PickupDelay:32767s,NoGravity:1b')),
        4: b.use}, ticks=8, run=1, drawn=True)
    step("...it is in it", run=2)
    step("...drawn in: three", b.use, drawn=True)
    step("the item is taken away; a hook is cast", {0: clear, 4: b.use}, ticks=8, drawn=True)
    step("...and the rod put away: it is gone", lambda: b.select(4), run=1, drawn=True)
    step("another", {0: lambda: b.select(0), 4: b.use}, ticks=8, drawn=True)
    step("...and B only watches: gone", lambda: lock.console(f"gamemode spectator {name_b}"), run=1, drawn=True)
    # (It looks when it is a survivor for certain: who sees it is asked with its movement packet - ChunkMap.move -, and a spectator's
    # takes it from A until it moves again.)
    step("B is a survivor at a pond, with the other rod", {
        0: lambda: (lock.console(f"gamemode survival {name_b}"),
                    lock.console(f"fill {block(1, -4, -4)} {block(9, -1, 4)} minecraft:water"), b.select(1)),
        5: lambda: b.look(EAST, 40.0)}, ticks=10, run=5)
    step("a hook is cast into it", b.use, run=10, drawn=True)
    step("...until something bites", until_it_bites, drawn=True)
    step("...drawn in: one of the rod", b.use, drawn=True)
    step("...what it was comes to B", run=60, drawn=True)
    step("a wall beside the pond, and more luck than there is junk and fish", lambda: (
        lock.console(f"fill {wall} minecraft:stone"), lock.console(f"attribute {name_b} minecraft:luck base set 1024")), ticks=10)
    step("a hook is cast there", b.use, run=10, drawn=True)
    step("...until something bites at the wall", until_it_bites, drawn=True)
    step("...drawn in: one of the rod, and nothing on it", b.use, run=2, drawn=True)
    step("the pond is ground again, B creative and without rods", {
        0: lambda: (lock.console(f"attribute {name_b} minecraft:luck base set 0"), lock.console(f"fill {wall} minecraft:air"),
                    lock.console(f"fill {block(1, -4, -4)} {block(9, -4, 4)} minecraft:bedrock"),
                    lock.console(f"fill {block(1, -3, -4)} {block(9, -2, 4)} minecraft:dirt"),
                    lock.console(f"fill {block(1, -1, -4)} {block(9, -1, 4)} minecraft:grass_block"),
                    lock.console(f"gamemode creative {name_b}")),
        5: lambda: ([b.give(i, None) for i in range(9, 45)], b.select(0), b.look(EAST, 0.0), lock.console("kill @e[type=item]"))},
         ticks=10, drawn=True)

    # ---- a dispenser two blocks south of B, facing south, with one thing in it, and a block of redstone beside it.
    section[0] = "dispense"

    def dispense(name: str, item: str) -> None:
        def load():
            lock.console(f"setblock {block(1, 0, 2)} minecraft:air")
            lock.console(f"setblock {block(0, 0, 2)} minecraft:air")
            lock.console(f"setblock {block(0, 0, 2)} minecraft:dispenser[facing=south]{{Items:[{{Slot:0b,id:\"minecraft:{item.split('[')[0]}\","
                         f"count:1{',components:{' + item.split('[', 1)[1][:-1] + '}' if '[' in item else ''}}}]}}")
            lock.console(f"setblock {block(1, 0, 2)} minecraft:redstone_block")
        step(name, load, run=6, drawn=True)
        step("...flies, and lands", run=40, drawn=True)
        step("...and is taken away", lambda: (lock.console("kill @e[type=arrow]"), lock.console("kill @e[type=spectral_arrow]"),
                                              lock.console("kill @e[type=item]"), lock.console("kill @e[type=chicken]")))

    dispense("a dispenser shoots an arrow", "arrow")
    dispense("a spectral arrow", "spectral_arrow")
    dispense("an arrow of slowness", 'tipped_arrow["minecraft:potion_contents":{potion:"minecraft:slowness"}]')
    dispense("an arrow with a name: it goes by it", 'arrow["minecraft:custom_name":"Sting"]')
    dispense("a snowball", "snowball")
    dispense("an egg", "egg")
    dispense("a pearl: dropped", "ender_pearl")
    dispense("a firework rocket", "firework_rocket")
    dispense("a splash potion of healing", 'splash_potion["minecraft:potion_contents":{potion:"minecraft:healing"}]')
    dispense("a lingering one of poison", 'lingering_potion["minecraft:potion_contents":{potion:"minecraft:poison"}]')
    dispense("a bottle o' enchanting", "experience_bottle")
    dispense("a fire charge", "fire_charge")
    step("nothing of them is left", lambda: (lock.console("kill @e[type=area_effect_cloud]"), lock.console("kill @e[type=experience_orb]")))

    def at_block(name: str, item: str, front: str, count: int = 1) -> None:
        """What a dispenser does to the block before it with a bottle: that block, and what comes out."""
        def load():
            lock.console("kill @e[type=item]")
            for where, what in (((1, 0, 2), "air"), ((0, 0, 2), "air"), ((0, 0, 3), front)):
                lock.console(f"setblock {block(*where)} minecraft:{what}")
            lock.console(f"setblock {block(0, 0, 2)} minecraft:dispenser[facing=south]{{Items:[{{Slot:0b,id:\"minecraft:{item.split('[')[0]}\","
                         f"count:{count}{',components:{' + item.split('[', 1)[1][:-1] + '}' if '[' in item else ''}}}]}}")
            lock.console(f"setblock {block(1, 0, 2)} minecraft:redstone_block")
        step(name, load, run=6, drawn=True)

    WATER = 'potion["minecraft:potion_contents":{potion:"minecraft:water"}]'
    at_block("a bottle of water on dirt: mud", WATER, "dirt")
    at_block("...on coarse dirt", WATER, "coarse_dirt")
    at_block("...on stone: dropped", WATER, "stone")
    at_block("an awkward one on dirt: dropped", 'potion["minecraft:potion_contents":{potion:"minecraft:awkward"}]', "dirt")
    at_block("a glass bottle at water that is held in", "glass_bottle", "oak_slab[waterlogged=true]")
    at_block("...at nothing: dropped, and it is a failure", "glass_bottle", "air")
    at_block("...at a hive that is full, two of them", "glass_bottle", "beehive[honey_level=5]", 2)
    at_block("...at one that is not", "glass_bottle", "beehive[honey_level=4]")
    # ---- what is used on a block (server/redstone/dispense_items.cpp), with what it wants before it and without
    for bucket in ("water", "lava", "powder_snow"):
        for front in ("air", "oak_slab", "short_grass", "stone", "barrier"):
            at_block(f"a bucket of {bucket} at {front}", f"{bucket}_bucket", front)
    at_block("honeycomb on copper, two of it", "honeycomb", "weathered_cut_copper_stairs[facing=east]", 2)
    at_block("...on copper that is waxed", "honeycomb", "waxed_copper_block")
    at_block("...on stone: dropped", "honeycomb", "stone")
    at_block("glowstone into an anchor", "glowstone", "respawn_anchor[charges=1]")
    at_block("...into one that is full: a failure", "glowstone", "respawn_anchor[charges=4]")
    at_block("...at stone: dropped", "glowstone", "stone")
    at_block("bone meal on a sweet berry bush", "bone_meal", "sweet_berry_bush[age=1]")
    at_block("...on one that is grown: a failure", "bone_meal", "sweet_berry_bush[age=3]")
    at_block("...at nothing: a failure", "bone_meal", "air")
    at_block("...into water", "bone_meal", "water")
    at_block("shears at a hive that is full", "shears", "beehive[honey_level=5]")
    at_block("...at one that is not: a failure", "shears", "beehive[honey_level=4]")
    step("what was before it is taken away", lambda: (lock.console(f"setblock {block(0, 0, 3)} minecraft:air"),
                                                      lock.console("kill @e[type=item]")))
    step("the dispenser is taken away", lambda: (lock.console(f"setblock {block(1, 0, 2)} minecraft:air"),
                                                 lock.console(f"setblock {block(0, 0, 2)} minecraft:air")))

    # ---- what a block does when it is hit: everything summoned with what it flies by.
    section[0] = "blocks"
    # (From a quarter of a block nearer than a whole one: an arrow whose tick ends on the very face of a block has
    # not hit it - it is in it the tick after, and stays, without a word to the block.)
    south, down = "Motion:[0.0d,0.0d,1.0d]", "Motion:[0.0d,-1.0d,0.0d]"
    step("a target five blocks south, an arrow into its middle: fifteen", lambda: (
        lock.console(f"setblock {block(0, 0, 5)} minecraft:target"), summon("arrow", 0, 0.5, 3.75, south)), run=2)
    step("...for twenty ticks", run=20)
    step("a snowball into it", lambda: (clear(), summon("snowball", 0, 0.5, 3.75, south)), run=2)
    step("...for eight", run=8)
    step("an arrow off its middle", lambda: summon("arrow", 0.25, 0.75, 3.75, south), run=2)
    step("...and one more while it gives a signal: as it was", lambda: summon("arrow", 0, 0.5, 3.75, south), run=2)
    step("...until the first one's ticks are over", run=20)
    step("TNT: nothing of an arrow", lambda: (clear(), lock.console(f"setblock {block(2, 0, 5)} minecraft:tnt"),
                                              summon("arrow", 2, 0.5, 3.75, south)), run=3)
    step("...primed by one that burns", lambda: (clear(), summon("arrow", 2, 0.5, 3.75, south + ",Fire:200s")), run=2, drawn=True)
    step("the TNT is taken away", lambda: (clear(), lock.console("kill @e[type=tnt]")))
    step("a candle: nothing of an arrow", lambda: (lock.console(f"setblock {block(-2, 0, 5)} minecraft:candle"),
                                                   summon("arrow", -2, 0.15, 3.75, south)), run=3)
    step("...lit by one that burns", lambda: (clear(), summon("arrow", -2, 0.15, 3.75, south + ",Fire:200s")), run=3)
    step("a chorus flower: a pearl breaks nothing", lambda: (
        clear(), lock.console(f"setblock {block(4, 0, 5)} minecraft:end_stone"), lock.console(f"setblock {block(4, 1, 5)} minecraft:chorus_flower"),
        summon("ender_pearl", 4, 1.5, 3.75, south)), run=3)
    step("...a snowball breaks it", lambda: summon("snowball", 4, 1.5, 3.75, south), run=3)
    step("amethyst chimes", lambda: (lock.console("kill @e[type=item]"), lock.console(f"setblock {block(-4, 0, 5)} minecraft:amethyst_block"),
                                     summon("arrow", -4, 0.5, 3.75, south)), run=3)
    step("a wooden button on the ground, an arrow onto it: in", lambda: (
        clear(), lock.console(f"setblock {block(6, 0, 3)} minecraft:oak_button[face=floor]"), summon("arrow", 6, 1.5, 3, down)), run=4)
    step("...and held in for as long as the arrow is there", run=45)
    step("...the arrow gone: out, when its ticks are over", clear, run=32)
    step("a stone button: nothing", lambda: (lock.console(f"setblock {block(6, 0, 3)} minecraft:stone_button[face=floor]"),
                                             summon("arrow", 6, 1.5, 3, down)), run=4)
    step("a wooden plate: down under an arrow", lambda: (
        clear(), lock.console(f"setblock {block(6, 0, 3)} minecraft:oak_pressure_plate"), summon("arrow", 6, 1.5, 3, down)), run=4)
    step("...and up when it is gone", clear, run=22)
    step("the blocks are taken away", lambda: [lock.console(f"setblock {block(dx, dy, dz)} minecraft:air") for dx, dy, dz in (
        (0, 0, 5), (2, 0, 5), (-2, 0, 5), (4, 1, 5), (4, 0, 5), (-4, 0, 5), (6, 0, 3))])
    # A piston under an arrow, which is in the face of what it pushes, and in what it draws away.
    step("a sticky piston that points north, a stone before it, an arrow in the stone", lambda: (
        lock.console(f"setblock {block(0, 0, 7)} minecraft:sticky_piston[facing=north]"), lock.console(f"setblock {block(0, 0, 6)} minecraft:stone"),
        clear(), summon("arrow", 0, 0.5, 4.75, south)), run=3)
    step("...the piston pushes the stone, and the arrow before it", lambda: lock.console(f"setblock {block(0, 0, 8)} minecraft:redstone_block"),
         run=30)
    step("...another arrow in it", lambda: (clear(), summon("arrow", 0, 0.5, 3.75, south)), run=3)
    step("...the piston draws the stone back: the arrow falls", lambda: lock.console(f"setblock {block(0, 0, 8)} minecraft:air"), run=30)
    step("the piston is taken away", lambda: (clear(), [lock.console(f"setblock {block(0, 0, dz)} minecraft:air") for dz in (5, 6, 7)]))

    # ---- bottles that break: summoned with what they fly by.
    section[0] = "splash"

    def bottle(what: str, dx: float, dy: float, dz: float, contents: str = "", more: str = "Motion:[0.0d,-0.5d,0.0d]", scale: str = "") -> None:
        """One of it, of the potion or with the PotionContents that `contents` is."""
        holds = f',components:{{"minecraft:potion_contents":{contents}{scale}}}' if contents else ""
        summon(what, dx, dy, dz, f'{more},Item:{{id:"minecraft:{what}",count:1{holds}}}')

    def splash(dx: float, dy: float, dz: float, potion: str, **kw) -> None:
        bottle("splash_potion", dx, dy, dz, potion if potion.startswith("{") else f'{{potion:"minecraft:{potion}"}}', **kw)

    def put(dx: int, dy: int, dz: int, what: str) -> None:
        lock.console(f"setblock {block(dx, dy, dz)} minecraft:{what}")

    # (A pearl of "throw" took it a drawn way along, and how far off a bottle breaks is what is compared here.)
    step("B stands where it stood", lambda: b.move(dx=home[0] - b.pos[0], dy=home[1] - b.pos[1], dz=home[2] - b.pos[2]))
    step("nothing is about; B is a survivor in a world that hurts", lambda: (
        clear(), lock.console("time set 18000"), lock.console("difficulty normal"),     # (by day a zombie burns, by a draw)
        lock.console("gamerule minecraft:natural_health_regeneration false"), lock.console(f"gamemode survival {name_b}")), ticks=10, run=24)
    step("a bottle of nothing breaks", lambda: summon("splash_potion", 0, 1.5, 4, "Motion:[0.0d,0.2d,0.3d]"), run=30)
    step("one that is silent", lambda: bottle("splash_potion", 0, 1, 5, '{potion:"minecraft:water"}', "Motion:[0.0d,-0.5d,0.0d],Silent:1b"),
         run=5)
    step("water: a fire, candles, a campfire about where it broke are out", lambda: (
        put(0, -1, 5, "netherrack"), put(0, 0, 5, "fire"), put(1, 0, 5, "candle[candles=3,lit=true]"), put(-1, 0, 5, "campfire"),
        put(0, 0, 4, "candle_cake[lit=true]"), put(0, 0, 6, "candle"), splash(0, 1.5, 5, "water")), run=6)
    step("...a potion of something else puts out nothing", lambda: (
        put(1, 0, 5, "candle[candles=3,lit=true]"), put(-1, 0, 5, "campfire"), splash(0, 1.5, 5, "swiftness")), run=6)
    step("...nor water that hits somebody", lambda: (
        summon("pig", 0, 0, 5, still), splash(0, 1.6, 5, "water")), run=6)
    step("...and that is taken away", lambda: (clear(), [put(*w, "air") for w in ((1, 0, 5), (-1, 0, 5), (0, 0, 4), (0, 0, 6), (0, 0, 5))],
                                              put(0, -1, 5, "grass_block")), run=24)
    step("water: a blaze and a golem of snow a point the worse, a pig that burns out, one that is far off not", lambda: (
        summon("blaze", -2, 0, 6, still), summon("snow_golem", 2, 0, 6, still), summon("pig", 1, 0, 7, still + ",Fire:100s"),
        summon("pig", 5, 0, 6, still + ",Fire:100s"), splash(0, 1.5, 6, "water")), run=6)
    step("...as both go on", run=30)
    step("nothing of them is left", clear, run=24)
    step("strong healing: pigs by how far off they are, a zombie is hurt by it", lambda: (
        summon("pig", 0, 0, 7, still + ",Health:1f"), summon("pig", 2, 0, 5, still + ",Health:1f"),
        summon("pig", 3.5, 0, 5, still + ",Health:1f"), summon("zombie", -2, 0, 5, still), splash(0, 1.5, 5, "strong_healing")), run=6)
    step("nothing of those is left", clear, run=24)
    step("swiftness two blocks from B: so much of its time", lambda: splash(0, 1.5, 2.5, "swiftness"), run=6)
    step("...the effects of it are gone", lambda: lock.console(f"effect clear {name_b}"))
    step("the turtle master's two, of a bottle that lasts half as long", lambda: splash(1.5, 1.5, 1, "turtle_master",
                                                                                      scale=',"minecraft:potion_duration_scale":0.5f'), run=6)
    # (One after the other: several at once go in the order of a HashMap of what has no hash of its own.)
    step("...those are gone", lambda: (lock.console(f"effect clear {name_b} minecraft:slowness"),
                                       lock.console(f"effect clear {name_b} minecraft:resistance")))
    step("effects of a second and a half, three blocks off: not given; one for ever: given; one that is not shown", lambda: splash(
        0, 1.5, 3.2, '{custom_effects:[{id:"minecraft:speed",duration:30},{id:"minecraft:haste",duration:-1,amplifier:1b},'
        '{id:"minecraft:jump_boost",duration:600,show_particles:0b,show_icon:1b}]}'), run=6)
    step("...that is gone", lambda: (lock.console(f"effect clear {name_b} minecraft:haste"),
                                     lock.console(f"effect clear {name_b} minecraft:jump_boost")))
    step("harming on B itself: by magic", lambda: splash(0, 3.5, 0, "harming"), run=6)
    step("B is whole again", lambda: lock.console(f"effect give {name_b} minecraft:instant_health 1 5"), run=24)
    step("harming that is a pig's, two blocks from B", lambda: (
        summon("pig", 5, 0, 5, f"{still},UUID:{(PIG := uuid('a second pig of ' + name_a))}"),
        splash(0, 1.5, 2.5, "harming", more=f"Motion:[0.0d,-0.5d,0.0d],Owner:{PIG},LeftOwner:1b")), run=6)
    step("B is whole once more", lambda: (clear(), lock.console(f"effect give {name_b} minecraft:instant_health 1 5")), run=24)
    step("a bottle o' enchanting breaks", lambda: summon("experience_bottle", 0, 1.5, 6, "Motion:[0.0d,-0.3d,0.0d]"), run=5)
    step("...and its points are taken away", lambda: lock.console("kill @e[type=experience_orb]"))

    # ---- clouds.
    section[0] = "clouds"

    def cloud(dx: float, dz: float, more: str) -> None:
        summon("area_effect_cloud", dx, 0, dz, more)

    step("nothing is there; B a survivor", lambda: (
        clear(), lock.console("kill @e[type=area_effect_cloud]"), lock.console("time set 18000"), lock.console("difficulty normal"),
        lock.console("gamerule minecraft:natural_health_regeneration false"), lock.console(f"gamemode survival {name_b}")), ticks=10, run=24)
    step("a lingering potion of poison: a cloud where it broke, that waits", lambda: bottle(
        "lingering_potion", 0, 1.5, 7, '{potion:"minecraft:poison"}'), run=5)
    step("...is there, and smaller with every tick", run=12)
    step("...and smaller", run=20)
    step("one with a name, and a colour of its own, that breaks on a pig", lambda: (
        lock.console("kill @e[type=area_effect_cloud]"), summon("pig", 4, 0, 6, still),
        bottle("lingering_potion", 4, 1.8, 6.2, '{potion:"minecraft:swiftness",custom_color:1193046}', scale=',"minecraft:custom_name":"Fog"')), run=5)
    step("...reaches it", run=20)
    step("a cloud of a tag, without anything in it", lambda: (clear(), lock.console("kill @e[type=area_effect_cloud]"), cloud(0, 5, "Duration:30")))
    step("...waits for a second", run=19)
    step("...no more", run=1)
    step("...is there until its time is over", run=29)
    step("...and gone", run=1)
    step("healing by half, of a cloud: pigs and a zombie; smaller by each, and shorter-lived", lambda: (
        summon("pig", 1, 0, 5, still + ",Health:1f"), summon("pig", 0, 0, 3.5, still + ",Health:1f"), summon("zombie", -1.5, 0, 5, still),
        summon("pig", 2.6, 0, 7.4, still + ",Health:1f"),
        cloud(0, 5, 'WaitTime:0,Duration:200,DurationOnUse:-20,RadiusOnUse:-0.25f,potion_contents:{potion:"minecraft:strong_healing"}')), run=4)
    step("...with its fifth tick", run=1)
    step("...and again when twenty are over", run=21)
    step("nobody is left in it", clear, run=24)
    step("two over B, of one effect and of another; one that is B's", lambda: (
        cloud(0, 0, 'WaitTime:0,Duration:100,ReapplicationDelay:10,RadiusPerTick:-0.02f,potion_contents:{potion:"minecraft:swiftness"},'
                    'potion_duration_scale:0.25f'),
        cloud(0.5, 0.5, f'WaitTime:0,Duration:12,Radius:1.5f,Owner:{uuid(name_b)},potion_contents:{{potion:"minecraft:harming"}}')), run=5)
    step("...later", run=8)
    step("...and later", run=20)
    step("those are gone, and B whole", lambda: (clear(), lock.console(f"effect clear {name_b}"),
                                               lock.console(f"effect give {name_b} minecraft:instant_health 1 5")), run=24)
    step("one that grows, to thirty-two and no more", lambda: cloud(0, 5, "WaitTime:0,Radius:31f,RadiusPerTick:0.75f"), run=3)
    step("one that shrinks away", lambda: (clear(), cloud(0, 5, "WaitTime:0,Radius:1f,RadiusPerTick:-0.25f")), run=2)
    step("...is gone", run=1)
    step("clouds of a particle of their own", lambda: (
        clear(), cloud(0, 5, 'custom_particle:{type:"minecraft:flame"}'), cloud(0, 7, 'custom_particle:{type:"minecraft:dragon_breath",power:0.5f}'),
        cloud(3, 7, 'custom_particle:{type:"minecraft:entity_effect",color:[1.0f,0.5f,0.0f,0.25f]}'),
        cloud(-3, 7, 'custom_particle:{type:"minecraft:entity_effect",color:-65536},potion_contents:{potion:"minecraft:poison"}')))
    step("a creeper with effects goes off: a cloud of them", lambda: (
        clear(), summon("creeper", 0, 0, 7, 'NoAI:0b,ExplosionRadius:0b,Fuse:1s,ignited:1b,attributes:[{id:"minecraft:movement_speed",base:0d}],'
                        'active_effects:[{id:"minecraft:speed",duration:400,amplifier:1b},{id:"minecraft:regeneration",duration:1000}]')), run=3)
    step("...that waits half a second", run=12)
    step("nothing of clouds is left", lambda: lock.console("kill @e[type=area_effect_cloud]"))

    # ---- a dragon's.
    section[0] = "breath"
    DRAGON = uuid("a dragon of " + name_a)
    step("nothing is there at all; a dragon that does nothing, high up; B is creative", lambda: (
        clear(), lock.console("kill @e[type=area_effect_cloud]"), lock.console(f"gamemode creative {name_b}"),
        summon("ender_dragon", 0, 40, 0, f"NoAI:1b,UUID:{DRAGON}")), ticks=10, run=2)
    step("a dragon's fireball south: it speeds up", lambda: summon("dragon_fireball", 0, 3, 2, "Motion:[0.0d,0.0d,0.1d]"), run=10)
    step("one that comes down: a cloud of breath", lambda: (
        clear(), summon("dragon_fireball", 0, 1.5, 5, "Motion:[0.0d,-0.3d,0.0d]"), summon("ender_dragon", 0, 40, 0, f"NoAI:1b,UUID:{uuid('a second dragon of ' + name_a)}")), run=6)
    step("...grows, when its second is over", run=20)
    step("...about a pig that is near", lambda: (
        lock.console("kill @e[type=area_effect_cloud]"), summon("pig", 2.5, 0, 6, still), summon("dragon_fireball", 0, 1.5, 5, "Motion:[0.0d,-0.3d,0.0d]")), run=6)
    step("...which it hurts, in time", run=20)
    step("B holds glass bottles", lambda: (lock.console("kill @e[type=area_effect_cloud]"), lock.console("kill @e[type=pig]"),
                                           lock.console("kill @e[type=ender_dragon]"), b.give(36, "kGlassBottle", 3), b.give(37, "kDirt", 1), b.select(0), b.look(0.0, 0.0)), ticks=10)
    OTHER = uuid("a third dragon of " + name_a)
    step("...and is a survivor beside a cloud that is a dragon's", lambda: (
        lock.console(f"gamemode survival {name_b}"), summon("ender_dragon", 0, 40, 0, f"NoAI:1b,UUID:{OTHER}"),
        cloud(0, 4, f"WaitTime:0,Radius:2.5f,Owner:{OTHER}")), ticks=10, run=1)
    step("a bottle is filled with its breath: it is half a block less", b.use, ticks=10, run=1)
    step("...a cloud that is nobody's gives none", {0: lambda: (lock.console("kill @e[type=area_effect_cloud]"), cloud(0, 4, "WaitTime:0")), 4: b.use},
         ticks=10, run=1)
    step("water that B looks at", {0: lambda: (lock.console("kill @e[type=area_effect_cloud]"), put(0, -1, 2, "water"), b.look(0.0, 41.0)), 4: b.use},
         ticks=10, run=1)
    step("B is creative again", lambda: (lock.console(f"gamemode creative {name_b}"), put(0, -1, 2, "grass_block"), put(1, 0, 2, "dirt")), ticks=10)
    step("...with bottles of water and of something else", lambda: (
        b.give(36, "kPotion", 1, {"kPotionContents": b"\x01\x00\x00\x00\x00"}), b.give(38, "kPotion", 1, {"kPotionContents": b"\x01\x03\x00\x00\x00"}),
        b.give(39, "kSplashPotion", 1, {"kPotionContents": b"\x01\x00\x00\x00\x00"})), ticks=10)
    dirt = tuple(math.floor(v) + d for v, d in zip(home, (1, 0, 2)))
    step("...and a survivor: the other one on dirt does nothing", {0: lambda: (lock.console(f"gamemode survival {name_b}"), b.select(2)),
                                                                   4: lambda: b.use_on(dirt)}, ticks=10, run=1)
    step("...nor does water from below", {0: lambda: b.select(0), 2: lambda: b.use_on(dirt, 0, 0, (0.5, 0.0, 0.5))}, ticks=8, run=1)
    step("water on dirt: mud, and an empty bottle", lambda: b.use_on(dirt), ticks=8, run=1)
    step("water that is to be thrown, on dirt: the same", {0: lambda: (put(1, 0, 2, "coarse_dirt"), b.select(3)), 3: lambda: b.use_on(dirt)}, ticks=9, run=1)
    step("all of it is taken away", lambda: (clear(), put(1, 0, 2, "air"), lock.console("kill @e[type=ender_dragon]"), lock.console("kill @e[type=item]"),
                                            lock.console(f"gamemode creative {name_b}")), ticks=10, run=2)

    # ---- an eye of ender: it goes on as it was sent, and nothing is in its way.
    section[0] = "eye"
    step("an eye that hangs in the air, and one that goes south, at a wall", lambda: (
        clear(), [put(dx, dy, 5, "stone") for dx in (-1, 0, 1) for dy in (0, 1, 2)],
        summon("eye_of_ender", 2, 1, 2), summon("eye_of_ender", 0, 1, 2, "Motion:[0.0d,0.0078125d,0.125d]")), run=20)
    step("...through it", run=20)
    step("...at the end of their eighty ticks", run=40)
    step("...broken with the next", run=1)
    step("one that shows a diamond, and burns", lambda: summon(
        "eye_of_ender", 0, 1, 2, 'Motion:[0.0625d,0.0d,0.0d],Fire:30s,Item:{id:"minecraft:diamond",count:3}'), run=12)
    step("...no more", run=30)
    step("...and it breaks", run=39)
    step("one in water that flows: it is carried along", lambda: (
        put(0, 0, 3, "water"), summon("eye_of_ender", 0.8, 0.1, 3)), run=30)
    step("...and is taken away", lambda: (clear(), put(0, 0, 3, "air"), [put(dx, dy, 5, "air") for dx in (-1, 0, 1) for dy in (0, 1, 2)]), run=30)
    step("B is creative, with eyes", lambda: (
        lock.console(f"gamemode creative {name_b}"), b.give(36, "kEnderEye", 3), b.select(0), b.look(EAST, -90.0)), ticks=10)
    step("...and a survivor who throws one where there is no stronghold", {
        0: lambda: lock.console(f"gamemode survival {name_b}"), 4: b.use, 9: lambda: b.action(RELEASE_USE)}, ticks=14, run=2)
    step("...nor at a frame", {0: lambda: put(0, 2, 0, "end_portal_frame"), 4: b.use, 9: lambda: b.action(RELEASE_USE)}, ticks=14, run=2)
    step("B is creative again, and the frame is gone", lambda: (
        put(0, 2, 0, "air"), b.give(36, None), lock.console(f"gamemode creative {name_b}")), ticks=10)
    # ---- a trident: summoned with what it flies by, nothing of it is drawn but how it is turned as it falls off what it hit.
    section[0] = "trident"
    at_a_wall = "Motion:[0.0d,0.0d,1.0d]"

    def trident(dx: float, dy: float, dz: float, more: str = at_a_wall, **levels) -> None:
        holds = ",".join(f'"minecraft:{k}":{v}' for k, v in levels.items())
        summon("trident", dx, dy, dz, f'{more},item:{{id:"minecraft:trident",count:1,components:{{"minecraft:enchantments":{{{holds}}}}}}}')

    def away() -> None:
        """...and what they leave: how much meat, and whether a pearl, is drawn, and A stands where it could take it."""
        clear()
        lock.console("kill @e[type=item]")

    def arm(components: str | None = None) -> None:
        """B, a survivor, has a trident and nothing else - None: nothing at all. (By the console: a server takes no stack of a survivor's.)"""
        lock.console(f"clear {name_b}")
        if components is not None:
            lock.console(f"give {name_b} minecraft:trident{components}")

    strong = 'NoAI:1b,Health:100f,attributes:[{id:"minecraft:movement_speed",base:0d},{id:"minecraft:max_health",base:100d}]'
    step("B stands where it stood, with nothing", lambda: (
        b.move(dx=home[0] - b.pos[0], dy=home[1] - b.pos[1], dz=home[2] - b.pos[2]), [b.give(i, None) for i in (*range(36, 45), 45)], b.select(0),
        b.look(EAST, 0.0), away(), lock.console("time set 6000"), lock.console("difficulty easy"),
        lock.console(f"fill {block(-1, 0, 6)} {block(1, 3, 6)} minecraft:stone")), ticks=12, run=24)
    step("...and is a survivor", lambda: lock.console(f"gamemode survival {name_b}"), ticks=10)
    step("a trident into a wall", lambda: trident(0, 1.5, 2.25), run=6)
    step("...where it stays: nothing draws it back", run=40)
    step("a pig: eight points, and it falls down before it; the one behind has nothing", lambda: (
        away(), summon("pig", 0, 0, 4, strong), summon("pig", 0, 0, 5.2, strong), trident(0, 0.5, 2.25)), run=12, drawn=True)
    step("...impaling is nothing to a pig", lambda: (
        away(), summon("pig", 0, 0, 4, strong), trident(0, 0.5, 2.25, impaling=5)), run=4, drawn=True)
    step("...it is to a cod", lambda: (away(), summon("cod", 0, 0, 4, strong), trident(0, 0.2, 2.25, impaling=5)), run=4, drawn=True)
    step("one that has hit before hits nobody", lambda: (
        away(), summon("pig", 0, 0, 4, strong), trident(0, 0.5, 2.25, at_a_wall + ",DealtDamage:1b")), run=6)
    step("an enderman: past it", lambda: (
        away(), summon("enderman", 0, 0, 4, "NoAI:1b"), trident(0, 1.5, 2.25, at_a_wall + ",NoGravity:1b")), run=3)
    step("...is taken away with it", lambda: (away(), lock.console("kill @e[type=enderman]")), run=22)
    # (A tank of glass: in it a trident goes nearly as in the air.)
    step("a tank of water", lambda: (lock.console(f"fill {block(3, 0, 2)} {block(5, 4, 10)} minecraft:glass"),
                                     lock.console(f"fill {block(4, 1, 3)} {block(4, 3, 9)} minecraft:water")), run=10)
    step("...a trident through it", lambda: trident(4, 3.5, 3.5, "Motion:[0.0d,0.0d,0.6d]"), run=5)
    step("...an arrow, which it stops", lambda: (away(), summon("arrow", 4, 3.5, 3.5, "Motion:[0.0d,0.0d,0.6d]")), run=5)
    step("the tank is taken away", lambda: (away(), lock.console(f"fill {block(3, 0, 2)} {block(5, 4, 10)} minecraft:air")), run=4)
    # Whose it is, it comes back to - out of the wall, by its own way.
    for level in (1, 2, 3):
        step(f"loyalty {level}, B's: into the wall, and five ticks in it", lambda: (
            away(), trident(0, 1.5, 2.25, f"{at_a_wall},pickup:1b,Owner:{HIS},LeftOwner:1b", loyalty=level)), run=9)
        step(f"...{level}: on its way", run=4)
        step(f"...{level}: a little on", run=3)
        step(f"...{level}: B has it", run=40)
        step(f"...{level}: and it is taken from B", arm, ticks=8)
    step("loyalty that is nobody's to pick up: B takes it out of the air all the same", lambda: (
        trident(0, 1.5, 2.25, f"{at_a_wall},pickup:0b,Owner:{HIS},LeftOwner:1b", loyalty=3)), run=40)
    step("one of nobody who is here waits in the wall", lambda: (
        arm(), trident(0, 1.5, 2.25, f"{at_a_wall},pickup:1b,Owner:{uuid('nobody at all')},LeftOwner:1b", loyalty=3)), run=30)
    step("one of a pig's: gone when it is there", lambda: (
        away(), summon("pig", -4, 0, 1, f"{strong},UUID:{SOW}"),
        trident(0, 1.5, 2.25, f"{at_a_wall},pickup:1b,Owner:{SOW},LeftOwner:1b", loyalty=2)), run=40)
    step("one of B's, who is a spectator by then: it falls as the item", lambda: (
        away(), lock.console(f"gamemode spectator {name_b}"),
        trident(0, 1.5, 2.25, f"{at_a_wall},pickup:1b,Owner:{HIS},LeftOwner:1b", loyalty=3)), run=12, drawn=True)
    step("B is a survivor again", lambda: (away(), lock.console(f"gamemode survival {name_b}")), ticks=10, run=2)
    # Blocks.
    step("a stalagmite: an arrow does nothing to it, nor a trident that is slow", lambda: (
        put(-4, 0, 6, "pointed_dripstone[vertical_direction=up]"), summon("arrow", -4, 0.3, 4.25, at_a_wall),
        trident(-4, 0.3, 4.75, "NoGravity:1b,Motion:[0.0d,0.0d,0.5d]")), run=5)
    step("...a fast one breaks it", lambda: (away(), trident(-4, 0.3, 4.25)), run=3)
    step("a thunderstorm", lambda: (away(), lock.console("weather thunder 1d")), run=110)
    step("channeling, into a lightning rod", lambda: (put(-4, 0, 6, "lightning_rod"), trident(-4, 0.4, 4.25, channeling=1)), run=3)
    step("...into stone: nothing", lambda: (away(), put(-4, 0, 6, "stone"), trident(-4, 0.4, 4.25, channeling=1)), run=3)
    step("...the storm is over", lambda: (away(), put(-4, 0, 6, "air"), lock.console("weather clear 1d"),
                                          lock.console("kill @e[type=lightning_bolt]")), run=110)
    # Thrown by B: how it leaves is drawn.
    let_go = lambda: b.action(RELEASE_USE)      # noqa: E731
    # (Each of them is gone before the next begins: what is told of one is where it was thrown to.)
    step("B has a trident", lambda: (arm(""), b.look(0.0, 0.0)), ticks=10)
    step("...let go of at once: it has it still", {0: b.use, 4: let_go}, ticks=12)
    step("...held up, and thrown at the wall", {0: b.use, 26: let_go}, ticks=32, drawn=True)
    step("...it is in it", run=16, drawn=True)
    step("B goes there", lambda: b.move(dz=2.0), ticks=6, drawn=True)
    step("...a little on, and has it", lambda: b.move(dz=2.0), ticks=6, drawn=True)
    step("B goes back, and has one with loyalty", {0: lambda: b.move(dz=-2.0), 1: lambda: b.move(dz=-2.0), 2: lambda: arm('[enchantments={"minecraft:loyalty":2}]')},
         ticks=12, drawn=True)
    step("...thrown at the wall: how hard it is drawn back, and that it shines", {0: b.use, 26: let_go}, ticks=32, drawn=True)
    step("...it is back", run=50, drawn=True)
    step("one use before its end: not held up", {0: lambda: arm("[damage=249]"), 3: b.use, 28: let_go}, ticks=32)
    step("...and one before that: thrown, as worn as it can be", {0: lambda: arm("[damage=248]"), 3: b.use, 29: let_go}, ticks=34, drawn=True)
    step("...it is taken away", lambda: lock.console("kill @e[type=trident]"), ticks=8, drawn=True)
    # Riptide: how fast it takes B along is what A is told (set_entity_motion), and that it spins.
    back = lambda: b.move(dx=home[0] - b.pos[0], dy=home[1] - b.pos[1], dz=home[2] - b.pos[2])      # noqa: E731
    riptide = lambda level: arm(f'[enchantments={{"minecraft:riptide":{level}}}]')      # noqa: E731
    step("riptide on dry ground: not held up", {0: back, 2: lambda: riptide(1), 5: b.use, 30: let_go}, ticks=34)
    for level in (1, 2, 3):
        step(f"riptide {level} in water, B looking east and up", {
            # (B back where it stood: the one before has lifted it out of the water, to a server that is told nothing by its client.)
            0: lambda: (back(), put(0, 0, 0, "water"), b.look(EAST, -20.0)), 2: lambda: riptide(level), 7: b.use, 33: let_go}, ticks=62)
    step("...into a pig: B is thrown back", {
        0: lambda: (back(), summon("pig", 1.5, 1, 0, strong + ",NoGravity:1b"), b.look(EAST, 0.0)), 25: b.use, 51: let_go}, ticks=60)
    step("all of it is taken away", lambda: (
        away(), back(), put(0, 0, 0, "air"), arm(), lock.console(f"fill {block(-1, 0, 6)} {block(1, 3, 6)} minecraft:air"),
        lock.console("difficulty normal"), lock.console(f"gamemode creative {name_b}")), ticks=10, run=2)

    # ---- wind charges, and what is thrown back.
    section[0] = "wind"
    HANGS, DOWN = "0.0d,0.0d,0.0d", "0.0d,-1.0d,0.0d"

    def charge(dx: float, dy: float, dz: float, motion: str, more: str = "", what: str = "wind_charge") -> None:
        """One that speeds up by nothing, as one that is thrown: a tag that says nothing of that has it speed up as a fireball."""
        summon(what, dx, dy, dz, f"Motion:[{motion}],acceleration_power:0.0d{',' + more if more else ''}")

    def newest(of_type: str) -> int:
        """The entity B was shown last of a type: what the console has just summoned."""
        want = mc.ENTITY_TYPE[of_type]
        for name, h in reversed(b.log):
            if name == "add_entity":
                r = mc.Reader(bytes.fromhex(h))
                eid = r.varint()
                r.take(16)
                if r.varint() == want:
                    return eid
        return 0

    def hit(of_type: str) -> None:
        b.attack(newest(of_type))
        b.punch()

    step("nothing flies; B stands at home, a survivor that heals by nothing", lambda: (
        clear(), b.move(dx=home[0] - b.pos[0], dy=home[1] - b.pos[1], dz=home[2] - b.pos[2]), lock.console("difficulty normal"),
        lock.console("time set 18000"), lock.console("gamerule minecraft:natural_health_regeneration false"),
        lock.console(f"gamemode survival {name_b}")), ticks=10, run=24)
    step("a wind charge south: as fast ever after", lambda: charge(0, 2, 2, "0.0d,0.0d,0.3d"), run=12)
    step("one whose tag says nothing of how it speeds up", lambda: (clear(), summon("wind_charge", 0, 2, 2, "Motion:[0.0d,0.0d,0.1d]")), run=8)
    step("a breeze's, likewise", lambda: (clear(), summon("breeze_wind_charge", 0, 2, 2, "Motion:[0.0d,0.0d,0.1d]")), run=8)
    step("one on the ground beside B: B is thrown", lambda: (clear(), charge(1.5, 0.75, 0, DOWN)), run=1)
    step("a breeze's: wider, and heard as that", lambda: charge(1.5, 0.75, 0, DOWN, what="breeze_wind_charge"), run=1)
    step("a silent one", lambda: charge(1.5, 0.75, 0, DOWN, "Silent:1b"), run=1)
    step("one at a pig: a point of its ten", lambda: (summon("pig", 0, 0, 5, still), charge(0, 0.5, 3, "0.0d,0.0d,1.5d")), run=4)
    step("the pig's flinch from the wind is over", run=20)
    WIND_SOW = uuid("a pig with a wind charge of " + name_a)
    step("...one that is another pig's", lambda: (
        summon("pig", -3, 0, 3, f"{still},UUID:{WIND_SOW}"), charge(0, 0.5, 3, "0.0d,0.0d,1.5d", f"Owner:{WIND_SOW},LeftOwner:1b")), run=4)
    step("one through a crystal and through another", lambda: (
        clear(), summon("end_crystal", 0, 0, 5), charge(0, 1, 8, HANGS), charge(0, 1, 2, "0.0d,0.0d,1.0d")), run=9)
    step("...and they are taken from the way", clear)
    for what, before in (("a trapdoor", "oak_trapdoor"), ("an iron one", "iron_trapdoor"), ("a gate", "oak_fence_gate"),
                         ("a lever", "lever[face=floor]"), ("a stone button", "stone_button[face=floor]"),
                         ("a candle that burns", "candle[lit=true]"), ("glass", "glass"), ("TNT", "tnt")):
        step(f"a burst beside {what}", lambda: (put(3, 0, 4, "air"), put(3, 0, 4, before), charge(4, 0.75, 4, DOWN)), run=1)
    step("a chorus flower that it flies into", lambda: (
        put(3, 0, 4, "air"), put(3, 0, 6, "end_stone"), put(3, 1, 6, "chorus_flower"), charge(2, 1.5, 6, "1.0d,0.0d,0.0d")), run=1)
    step("a target: fifteen, for eight ticks", lambda: (put(3, 1, 6, "air"), put(3, 0, 6, "target"), charge(2, 0.5, 6, "1.0d,0.0d,0.0d")), run=1)
    step("...and that is over", run=8)
    step("what it was about is taken away", lambda: (put(3, 0, 6, "air"), lock.console("kill @e[type=item]")))
    step("thirty blocks over the top of the world, and one more", lambda: [
        lock.console(f'summon wind_charge {home[0]} {height} {home[2] + 3} {{Tags:["shot"],acceleration_power:0.0d}}')
        for height in (349.5, 350.5)], run=2)
    step("...and the one that is left goes", clear)
    # (The fall is B's own word: eight blocks up in one packet, and down in another. That it stands on nothing it says before the
    # burst: on the ground what threw it is forgotten after forty of its ticks, of which a step has as many as it takes.)
    up_and_down = {1: lambda: b.move(dy=8.0, ground=False), 3: lambda: b.move(dy=-8.0)}
    step("a burst at B's side", lambda: (b.move(ground=False), charge(0.6, 0.75, 0, DOWN)), run=1)
    step("...eight blocks up and down again: nothing", up_and_down, ticks=8)
    step("...as far once more, with nothing behind it: five points", {60 + tick: do for tick, do in up_and_down.items()}, ticks=68)
    step("a breeze's at B's side", lambda: (b.move(ground=False), charge(1.2, 0.75, 0, DOWN, what="breeze_wind_charge")), run=1)
    step("...forgives nothing: five more", up_and_down, ticks=8)
    step("B is well again, and creative, with wind charges; it looks east", lambda: (
        lock.console(f"effect give {name_b} minecraft:instant_health 1 9"), lock.console(f"gamemode creative {name_b}"),
        b.give(36, "kWindCharge", 4), b.select(0), b.look(EAST, 0.0)), ticks=10)
    step("a wind charge thrown: it has as many", {0: b.use, 2: b.use}, ticks=30, drawn=True)
    step("...by a survivor", lambda: (lock.console("kill @e[type=wind_charge]"), lock.console(f"gamemode survival {name_b}")), ticks=10, drawn=True)
    step("...one less, and no second one at once", {0: b.use, 2: b.use}, ticks=30, drawn=True)
    step("...they are gone; one hangs before B, for four ticks", lambda: (
        lock.console("kill @e[type=wind_charge]"), b.look(0.0, 0.0), charge(0, 1.5, 2, HANGS)), run=4)
    step("B hits it: it is not to be turned back yet", lambda: hit("kWindCharge"))
    step("...the fifth tick", run=1)
    step("...and again: it goes south, and faster", lambda: hit("kWindCharge"), run=3)
    step("a breeze's, before B", lambda: (clear(), charge(0, 1.5, 2, HANGS, what="breeze_wind_charge")))
    step("...is hit back at once", lambda: hit("kBreezeWindCharge"), run=3)
    step("a ghast's fireball, before B", lambda: (clear(), charge(0, 1, 3, HANGS, what="fireball")))
    step("...is hit back at once, and slowed by the air", lambda: hit("kFireball"), run=3)
    step("B looks north; a charge hangs south-east of it", lambda: (clear(), b.look(180.0, 0.0), charge(3, 1, 6, HANGS)), run=5)
    step("...an arrow of B's into it", lambda: summon("arrow", 1, 1, 6, f"Motion:[1.5d,0.0d,0.0d],NoGravity:1b,LeftOwner:1b,Owner:{HIS}"), run=2, drawn=True)
    step("...it goes north", lambda: lock.console("kill @e[type=arrow]"), run=2)
    step("a shulker's bullet into a breeze's: the way that goes", lambda: (
        clear(), charge(3, 1, 6, HANGS, what="breeze_wind_charge"), summon("shulker_bullet", 1, 1, 6, "Motion:[0.5d,0.0d,0.0d],NoGravity:1b")), run=6)
    step("...into one it is beside as it is made: that hangs on", lambda: (
        clear(), charge(3, 1, 6, HANGS, what="breeze_wind_charge"), summon("shulker_bullet", 2.7, 1, 6, "Motion:[0.5d,0.0d,0.0d],NoGravity:1b")), run=2)
    # (High up, where no block goes and no fire stays.)
    step("a ghast's fireball at a pig in the air: six points, and the blast", lambda: (
        clear(), summon("pig", 0, 6, 7, still), charge(0, 6.4, 4.5, "0.0d,0.0d,1.0d", what="fireball")), run=4)
    step("nothing is left of the wind", lambda: (
        clear(), lock.console("kill @e[type=item]"), lock.console("kill @e[type=experience_orb]"), lock.console(f"gamemode creative {name_b}")), ticks=10, run=2)

    section[0] = "setup"
    step("B disconnects", lambda: b.c.close(), ticks=10, b_alive=False)
    lock.close()
    with open(out_path, "w") as f:
        json.dump({"ids": {"A": a.entity_id, "B": b.entity_id}, "home": home, "steps": steps}, f, indent=1)
    a.c.close()
    print(f"wrote {out_path}: A is entity {a.entity_id}, B is {b.entity_id}")


# ----------------------------------------------------------------------------- diff

class Seen:
    """What a client holds of the entities a recording is about: mcproto's model of them, and of nothing else."""

    def __init__(self, own: int):
        self.entities: dict = {}
        self.entity_log: list = []
        self.attribute_log: list = []
        self.in_bundle = False
        self.vanished: set = set()
        self.left_behind: set = set()
        self.entity_id = own
        self.own_data: dict = {}
        self.own_attributes: dict = {}
        self.own_velocity = None
        self.pushes: list = []
        self.permission_level = 0

    apply = mc._apply_entity_packet


def _ordered(value):
    """...and those of the stacks in it: what is loaded, what a bundle holds."""
    if isinstance(value, dict):
        return sorted(((k, _ordered(v)) for k, v in value.items()), key=str)
    return type(value)(map(_ordered, value)) if isinstance(value, (list, tuple)) else value


def _data(data: dict) -> str:
    """Synchronized data as a row: index and value, a stack with its components in one order."""
    shown = []
    for index in sorted(data):
        ser, value = data[index]
        if ser == mc.SERIALIZER["kItemStack"]:
            value = _stack(value)
        shown.append(f"{index}: {value}")
    return "{" + ", ".join(shown) + "}"


def _flashes(rows: list) -> set:
    """The items that came and went within a step and that nobody took: what falls of a mob that the console kills, whose next line kills that
    too. Vanilla shows one that lives for no tick (ChunkMap.addEntity) and takes it away; ours shows nobody what is gone by the tick's end."""
    came, gone, taken = set(), set(), set()
    for name, h in rows:
        r = mc.Reader(bytes.fromhex(h))
        if name == "add_entity":
            eid = r.varint()
            r.take(16)
            if KINDS.get(r.varint()) == "item":
                came.add(eid)
        elif name == "remove_entities":
            gone |= {r.varint() for _ in range(r.varint())}
        elif name == "take_item_entity":
            taken.add(r.varint())
    return came & gone - taken


def _normalise(rec: dict, who: str) -> dict[str, list]:
    own = rec["ids"][who]
    names = {rec["ids"]["A"]: "A", rec["ids"]["B"]: "B"}
    hx, hy, hz = rec["home"]
    sounds = _sound_names()
    seen = Seen(own)
    counts: dict = {}
    out = {}

    def rel(pos) -> str:
        return f"({pos[0] - hx!r}, {pos[1] - hy!r}, {pos[2] - hz!r})"

    def told_at(pos) -> str:
        """Where an entity was last said to be, as near as a move says it: in 4096ths of a block (VecDeltaCodec) -
        which of the two packets said it, the one that is exact or the one that is not, is the tracker's timing."""
        return rel(tuple(mc.java_round(v * 4096.0) / 4096.0 for v in pos))

    def turned(yaw: float, pitch: float) -> str:
        """...and how it was last said to be turned, as near as a move says that: in 256ths of a turn (Mth.packDegrees: a floor).
        Of what went further than eight blocks between two updates the exact packet says it, and where an update falls in a
        flight goes by how many loops the server has had since it was shown."""
        return " ".join(f"{(math.floor(v * 256.0 / 360.0) & 255) * 360 / 256:g}" for v in (yaw, pitch))

    def near(x: float, z: float) -> bool:
        return abs(x - hx) <= 48 and abs(z - hz) <= 48

    for st in rec["steps"]:
        appeared, happened, touched, gone = [], [], set(), []
        drawn = st["drawn"]
        flashes = _flashes(st.get(who, []))
        for name, h in st.get(who, []):
            r = mc.Reader(bytes.fromhex(h))
            if name == "add_entity":
                eid = r.varint()
                r.take(16)
                kind = r.varint()
                x, _, z = r.f64(), r.f64(), r.f64()
                if eid in flashes and KINDS.get(kind) == "item":
                    continue
                if kind not in KINDS or not (near(x, z) or eid in names):     # (a bot joins at the spawn, far from here)
                    continue
                if eid not in names:
                    counts[kind] = counts.get(kind, 0) + 1
                    names[eid] = f"{KINDS[kind]}{counts[kind]}"
                seen.apply(name, mc.Reader(bytes.fromhex(h)))
                e = seen.entities[eid]
                if KINDS[kind] in ("player", "item"):
                    continue
                owner = names.get(e.object_data, e.object_data)
                # (What a dispenser shoots, and the TNT an arrow primes: made at a place that is not drawn, and off
                # by what is.)
                appeared.append(("add_entity", f"{names[eid]} of {owner}" + (
                    " (drawn)" if drawn and e.object_data else f" at {rel(e.pos)}" if drawn and st["part"] in ("dispense", "blocks")
                    else f" at {rel(e.pos)} moving {e.velocity!r} turned {e.yaw:g} {e.pitch:g}")))
                touched.add(eid)
            elif name == "remove_entities":
                for eid in [r.varint() for _ in range(r.varint())]:
                    if eid in seen.entities:
                        del seen.entities[eid]
                        if not names[eid].startswith(("player", "item")):
                            gone.append(("remove_entities", names[eid]))
                        touched.discard(eid)
                        names.pop(eid)
            elif name == "add_entity_motion":   # (what an explosion throws whom it is told by: itself, or what it steers. One of ENTITY_PACKETS)
                eid, push = r.varint(), mc.read_lp_vec3(r)
                if st["part"] == "wind":
                    happened.append((name, f"{names.get(eid, 'another')} thrown by {push!r}"))
            elif name in mc.ENTITY_PACKETS:
                eid = r.i32() if name == "entity_event" else r.varint()
                if eid not in seen.entities and eid != own:
                    continue
                if name == "set_entity_data" and (eid == own or names.get(eid, "").startswith(("player", "item"))):
                    continue        # (who throws: its flags are swing_probe's business)
                was = (tuple(seen.entities[eid].pos), turned(seen.entities[eid].yaw, seen.entities[eid].pitch)) if eid in seen.entities else None
                seen.apply(name, mc.Reader(bytes.fromhex(h)))
                # (...and so is where anything is that hangs in the air: a move that takes it nowhere says nothing.)
                if eid != own and name.startswith(("move_entity", "entity_position_sync")) and (
                        tuple(seen.entities[eid].pos), turned(seen.entities[eid].yaw, seen.entities[eid].pitch)) == was:
                    continue
                # (Where a pig stands that has not moved is told again every sixty loops, in a game that stands too: in which step
                # that falls is each server's own.)
                # (...and so is where a rocket is that hangs there: what it shows is told once, and once more as it is changed.)
                if eid != own and not (name.startswith("move_entity") and names[eid].rstrip("0123456789") in LIVE) and not (
                        drawn and names[eid].startswith(("rocket", "trident")) and name != "set_entity_data"):
                    touched.add(eid)
                if name == "entity_event":
                    happened.append((name, f"{names.get(eid, eid)} {seen.entity_log[-1][2]}"))
                elif st["part"] == "trident" and names[eid] == "B" and name == "set_entity_motion":
                    happened.append((name, f"B {seen.entity_log[-1][2]}"))
                elif st["part"] == "trident" and names[eid].startswith("trident") and name == "set_entity_data":
                    # (How hard it is drawn back and that it shines: with it as it appears, and again as news.)
                    told = {k: v for k, v in seen.entity_log[-1][2].items() if k in mc.TRIDENT_DATA.values()}
                    if told:        # (...in front of what is heard of it or behind that, by when each server tells its sounds)
                        appeared.append((name, f"{names[eid]} {_data(told)}"))
                elif st["part"] == "trident" and names[eid] == "B" and name == "set_entity_data":     # (it holds one up; it spins)
                    told = {k: v for k, v in seen.entity_log[-1][2].items() if k in (mc.DATA["kLivingEntityFlags"], mc.DATA["kPose"])}
                    if told:
                        happened.append((name, f"B {_data(told)}"))
                elif name == "take_item_entity":
                    collector = seen.entity_log[-1][2][0]
                    # (Which of the items it is goes by what the pigs before it left, and that is drawn.)
                    what = "item" if st["part"] == "trident" and names[eid].startswith("item") else names[eid]
                    happened.append((name, f"{what} -> {names.get(collector, collector)}"))
                elif name == "swing_animation":
                    row = (name, f"{names.get(eid, eid)} {seen.entity_log[-1][2]}")
                    # (A use on a block swings twice on a vanilla server - handleUseItemOn has the branch twice - and ours
                    # says the second, which nobody sees, to nobody: Game::swing. What a rocket's says may come between.)
                    if row not in (happened if st["part"] == "rocket" else happened[-1:]):
                        happened.append(row)
            elif name == "sound":
                holder, source = r.varint(), r.varint()
                x, _, z = r.i32() / 8.0, r.i32() / 8.0, r.i32() / 8.0
                event = sounds.get(holder - 1, str(holder - 1))
                # (What flies, who throws, what is hit and what a dispenser says; not what an animal says by itself - nor a dragon
                # that the console takes away.)
                if event == "entity.generic.death":
                    continue
                if not near(x, z) or not event.startswith(("entity.arrow", "entity.snowball", "entity.egg", "entity.ender_pearl",
                                                           "entity.player.teleport", "entity.player.hurt", "entity.pig.hurt",
                                                           "entity.generic", "block.dispenser", "item.", "block.wooden_button",
                                                           "block.wooden_pressure_plate", "entity.item.pickup", "entity.tnt", "entity.firework_rocket", "entity.player.big_fall", "entity.player.small_fall",
                                                           "block.grass.step", "block.stone.step",
                                                           "block.amethyst", "block.candle", "block.chorus", "block.stone_button",
                                                           "entity.splash_potion", "entity.lingering_potion", "entity.ender_eye", "entity.fishing_bobber",
                                                           "entity.experience_bottle", "entity.wind_charge", "entity.breeze",
                                                           "entity.player.attack.nodamage")):
                    continue
                # (Where B's body goes by itself after a riptide goes by its own ticks, one a loop: what it is heard to walk on, too.)
                if st["part"] == "trident" and event == "block.grass.step":
                    continue
                volume, pitch = r.f32(), r.f32()
                # (A hook goes into the water as fast as it was cast, and that is drawn: near enough one volume. Then it bobs, and is
                # out of the water for a tick and in it again now and then: how often, and how loud that is, is drawn as well.)
                if st["part"] == "hook" and event == "entity.generic.splash":
                    if any(row[0] == "add_entity" and row[1].startswith("hook") for row in appeared) and volume > 0.02:
                        happened.append((name, f"{event} source {source} volume {volume:.2f}"))
                    continue
                fixed = event in ("entity.player.teleport",) or (
                    event.startswith(("block.", "entity.item.pickup", "entity.tnt", "item.crossbow.loading_start",
                                      "item.crossbow.loading_middle", "item.crossbow.quick")) and not event.startswith("block.amethyst")
                    and not (st["part"] == "trident" and event == "entity.item.pickup"))     # (/give says it, at a pitch that is drawn)
                happened.append((name, f"{event} source {source} volume {volume:g}" + (f" pitch {pitch:g}" if fixed else "")))
            elif name == "sound_entity":     # (what is thrown is heard where it is by now: Level.playSound(null, entity, ...))
                holder, source, eid = r.varint(), r.varint(), r.varint()
                if eid in names:
                    (appeared if st["part"] == "trident" else happened).append((
                        name, f"{sounds.get(holder - 1, str(holder - 1))} of {names[eid]} source {source} volume {r.f32():g} pitch {r.f32():g}"))
            elif name == "damage_event":
                eid, kind, cause, direct = r.varint(), r.varint(), r.varint() - 1, r.varint() - 1
                if eid in names:
                    by = lambda i: "nobody" if i < 0 else names.get(i, "another")      # noqa: E731
                    happened.append((name, f"{names[eid]} type {kind} by {by(cause)} with {by(direct)}"))
            elif name == "hurt_animation":
                eid = r.varint()
                if eid in names:
                    happened.append((name, f"{names[eid]}" + ("" if drawn else f" {r.f32():g}")))
            elif name == "cooldown":
                happened.append((name, f"{r.str()} for {r.varint()}"))
            elif name in ("set_health", "update_mob_effect", "remove_mob_effect") and st["part"] in ("rocket", "hook"):
                pass        # (a player's body ticks once a loop, in a game that stands too: how much it has healed since goes by those)
            elif name == "set_health":
                happened.append((name, f"health {r.f32():g} food {r.varint()}"))
            elif name == "player_position":
                r.varint()
                pos, delta, rot = (r.f64(), r.f64(), r.f64()), (r.f64(), r.f64(), r.f64()), (r.f32(), r.f32())
                happened.append((name, ("somewhere" if drawn else rel(pos)) + f" moving {delta} turned {rot} relative {r.i32():#x}"))
            elif name == "level_event":
                kind = r.i32()
                pos = mc.unpack_block_pos(r.u64())
                if near(pos[0], pos[2]):
                    # (Where a bottle that was thrown breaks is drawn as its flight is.)
                    where = "somewhere" if drawn and kind in (1053, 1054, 2002, 2007) else rel(pos)
                    data = r.i32()
                    if kind == 3002 and data == -1:     # (a bolt goes over the copper about where it struck: which of it, and how often, is drawn)
                        continue
                    happened.append((name, f"{kind} at {where} data " + ("(drawn)" if kind == 2018 else f"{data}")))    # (2018: to where an enderman went)
            elif name == "level_particles":     # (what of them is not drawn: which, and how many)
                kind = r.varint()
                if kind == mc.PARTICLE["kSplash"] and st["part"] != "hook":     # (how often it splashes about a hook is drawn)
                    happened.append((name, f"{kind}"))
            elif name == "explode":     # (how many blocks its rays reached is drawn; whom else's part has one says nothing of it)
                e = mc.read_explosion(r)
                centre = e["center"]
                if st["part"] == "wind" and near(centre[0], centre[2]):
                    happened.append((name, f"{e['radius']:g} at {rel(centre)} particle {e['particle']} {sounds.get(e['sound'], e['sound'])} "
                                           f"{len(e['block_particles'])} kinds of blocks' particles"))
            elif name == "game_event":
                event = r.u8()
                if event == 6:      # PLAY_ARROW_HIT_SOUND: its arrow hit a player
                    happened.append((name, f"{event} {r.f32():g}"))
            elif name == "container_set_slot":
                r.varint(), r.varint()
                slot, held = r.i16(), mc.read_item(r)
                if st["part"] == "rocket" and slot == 6:    # (its wings wear by its own ticks, likewise)
                    continue
                if st["part"] == "hook" and slot not in RODS:   # (what is caught is drawn)
                    continue
                happened.append((name, f"slot {slot}: {_ordered(_stack(held))}"))
            elif name == "container_set_content":
                r.varint(), r.varint()
                stacks = [mc.read_item(r) for _ in range(r.varint())]
                held = {i: _ordered(_stack(s)) for i, s in enumerate(stacks) if s is not None and (st["part"] != "rocket" or i != 6)
                        and (st["part"] != "hook" or i in RODS)}
                happened.append((name, f"{held}"))
            elif name in ("update_mob_effect", "remove_mob_effect"):
                eid, effect = r.varint(), r.varint()
                happened.append((name, f"{names.get(eid, eid)} effect {effect}" + ("" if name[0] == "r" else f" {r.varint()} for {r.svarint()}")))
            elif name == "block_update":
                pos = mc.unpack_block_pos(r.u64())
                # (What changes A is told too; B alone is told what it stands on where its body went by itself - after a riptide -, by
                # that body's own ticks: forceSendPlayerSupportBlocks.)
                if st["part"] == "trident" and who == "B":
                    continue
                # (Where B throws no block changes: what a vanilla server sends there is the blocks about a player
                # whose client stands where the server's own body of it does not.)
                # (Nor what a dispensed fire charge lights far from the dispenser: where that is is drawn, and when it goes out.)
                if st["part"] == "dispense" and pos[2] - hz > 6:
                    continue
                # (Nor the ground: grass under a block that was put on it is dirt after a random tick, some time.)
                if near(pos[0], pos[2]) and st["part"] not in ("throw", "bow", "crossbow", "rocket", "hook") and pos[1] >= math.floor(hy):
                    happened.append((name, f"{rel(pos)} state {r.varint()}"))
            elif name == "disconnect":
                happened.append((name, h[:40]))
        if st["part"] == "trident":     # (what is heard of one, behind what is said of it: when each server says it is above)
            appeared.sort(key=lambda row: row[0] == "sound_entity")
        last = []
        for eid in sorted(touched, key=lambda i: names[i]):
            e = seen.entities[eid]
            if names[eid] in ("A", "B") or names[eid].startswith(("player", "item", "tnt")):
                continue
            kind = names[eid].rstrip("0123456789")
            if kind in LIVE:       # (what is hit: how it is thrown is the damage section's business)
                # (A mob as it appears: vanilla says how healthy it is, ours where that is not its kind's.)
                health = e.data.get(mc.DATA["kHealth"], (None, LIVE[kind]))[1]
                if health <= 0:     # (the console killed it: in which step that is told is not this probe's business)
                    continue
                last.append(("told", f"{names[eid]} health " + ("(drawn)" if drawn else f"{health:g}")))
                continue
            if kind == "hook":      # (how it flew is drawn: where it is, is said of one that is in somebody)
                whom = e.data.get(mc.HOOK_DATA["kHookedEntity"], (None, 0))[1]
                bites = e.data.get(mc.HOOK_DATA["kBiting"], (None, False))[1]
                last.append(("told", f"{names[eid]} is in {names.get(whom - 1, whom - 1) if whom else 'nobody'}, "
                                     f"{'something' if bites else 'nothing'} bites" + (f", at {told_at(e.pos)}" if whom and not drawn else "")))
                continue
            where = "" if drawn else f" at {told_at(e.pos)} turned {turned(e.yaw, e.pitch)} moving {e.velocity!r}"
            if e.power is not None:     # (a fireball's: ClientboundProjectilePowerPacket, bundled with its velocity)
                where += f" power {e.power!r}"
            # (How wide a cloud is by now goes by when the bottle broke that left it, and that is drawn as its flight is.)
            data = {k: v for k, v in e.data.items() if not (drawn and kind == "cloud" and k == mc.CLOUD_DATA["kRadius"])}
            last.append(("told", f"{names[eid]}{where} data {_data(data)}"))
        if drawn:
            # Of two things in the air, which lands first is drawn: their entity events in one order.
            events = sorted(row for row in happened if row[0] == "entity_event")
            happened = [events.pop(0) if row[0] == "entity_event" else row for row in happened]
        out[st["step"]] = appeared + happened + last + sorted(gone)
    return out


def diff(path_ref: str, path_ours: str) -> int:
    ref, ours = json.load(open(path_ref)), json.load(open(path_ours))
    different = 0
    for who in ("A", "B"):
        print(f"################ what {who} is told (left: {path_ref}, right: {path_ours})")
        left, right = _normalise(ref, who), _normalise(ours, who)
        for step in left:
            x, y = left[step], right.get(step, [])
            print(f"== {step}: {'same' if x == y else 'DIFFERENT'} ({len(x)} / {len(y)} rows)")
            if x == y:
                continue
            different += 1
            for i in range(max(len(x), len(y))):
                lhs = x[i] if i < len(x) else ("", "")
                rhs = y[i] if i < len(y) else ("", "")
                if lhs == rhs:
                    print(f"   {lhs[0]:19s}{lhs[1]}")
                else:
                    print(f" < {lhs[0]:19s}{lhs[1]}\n > {rhs[0]:19s}{rhs[1]}")
    print(f"{different} steps differ")
    return different


def main() -> int:
    if len(sys.argv) >= 4 and sys.argv[1] == "record":
        if len(sys.argv) < 7:
            raise SystemExit("record <port> <out.json> <name A> <name B> <console>: the console keeps the servers in step - compare.py has one")
        only = {w for arg in sys.argv[7:] if arg.startswith("--only=") for w in arg[len("--only="):].split(",") if w}
        record(int(sys.argv[2]), sys.argv[3], sys.argv[4], sys.argv[5], sys.argv[6], only)
        return 0
    if len(sys.argv) >= 4 and sys.argv[1] == "diff":    # (compare.py says --only= here too: the steps are the recording's)
        return 1 if diff(sys.argv[2], sys.argv[3]) else 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
