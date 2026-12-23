# SPDX-License-Identifier: GPL-3.0-or-later
# What a mob's tag says is any number: every key its class keeps (OWN_KEYS in run.py), with each of its numbers at the ends of its kind.

EXTREME_NUMBER = re.compile(r'(?<![\w.:"])-?\d+(?:\.\d+)?([bsLfd]?)(?![\w.:"])')
EXTREMES = {"b": ("-128b", "127b"), "s": ("-32768s", "32767s"), "": ("-2147483648", "2147483647"),
            "L": ("-9223372036854775808L", "9223372036854775807L"),
            "f": ("-3.4028235e38f", "3.4028235e38f"), "d": ("-1.7976931348623157e308d", "1.7976931348623157e308d")}
# What any mob keeps, of LivingEntity and Entity, Mob and AgeableMob: two of them to each type, another two to the next.
EXTREMES_OF_ALL = {"Health": "1f", "Air": "1s", "Fire": "1s", "fall_distance": "1.0d", "HurtTime": "1s", "PortalCooldown": "1", "AbsorptionAmount": "1f",
                   "TicksFrozen": "1", "Age": "1", "ForcedAge": "1", "InLove": "1", "DeathTime": "1s", "Motion": "[1.0d, 1.0d, 1.0d]",
                   "Rotation": "[1f, 1f]", "HurtByTimestamp": "1", "home_pos": "[I; 1, 1, 1]", "home_radius": "1",
                   "active_effects": '[{id: "minecraft:slowness", amplifier: 1b, duration: 1}]',
                   "attributes": '[{id: "minecraft:follow_range", base: 1.0d}, {id: "minecraft:movement_speed", base: 1.0d}]'}


def _extremes(value: str) -> list:
    """The value of a key with all its numbers at the lowest, at the highest, at the two by turns, and with less than nothing for each."""
    out = []
    for pick in (lambda i: 0, lambda i: 1, lambda i: i % 2, None):
        n = iter(range(1000))
        out.append(EXTREME_NUMBER.sub(lambda m: "-1" + m[1] if pick is None else EXTREMES[m[1]][pick(next(n))], value))
    return list(dict.fromkeys(out))


def _extremes_live(a: Client, ja: dict, tags: list) -> None:
    """A mob of each of these (type, tag), all about one place: they tick, are asked for all they are, leave the world with their chunks and
    come back, tick again, and are dismissed. Whoever dies of what it was told has died; the server answers every time."""
    x, y, z = SPAWN
    said = _ask_all(a, [f"summon {kind} {x + 3 + 1.5 * (i % 18)} {y} {z + 3 + 1.5 * (i // 18)} {{{tag}}}" for i, (kind, tag) in enumerate(tags)])
    odd = [(tags[i], m) for i, m in enumerate(said) if m["translate"] not in ("commands.summon.success", "commands.summon.failed")]
    assert not odd, odd[:3]
    for _ in range(3):
        a.send("chat_command", mc.mc_str("tick step 20"))
        _hears(a, 24)
    ids = [_dashed(e) for e in a.entities.values()]
    told = _ask_all(a, [f"data get entity {uuid}" for uuid in ids]) if ids else []
    odd = [m for m in told if m.get("translate") != "commands.data.entity.query" and m != failure(tr("argument.entity.notfound.entity"))]
    assert not odd, odd[:3]
    walk_to_chunk(a, ja, 16 * 40 + 8.5, 8.5, 2)
    nobody = [failure(tr("argument.entity.notfound.entity"))]
    for asked in range(1000):
        if reaches(a, "data get entity @e[type=!player,limit=1] UUID") == nobody:
            break
        if asked % 100 == 99:       # (whoever its own speed has thrown past all that is loaded is kept by a chunk which its next tick asks for)
            a.send("chat_command", mc.mc_str("tick step 1"))
            _hears(a, 4)
    else:
        raise AssertionError(f"somebody is there still: {reaches(a, 'data get entity @e[type=!player,limit=1]')}")
    walk_to_chunk(a, ja, 8.5, 8.5, 2)
    a.send("chat_command", mc.mc_str("tick step 20"))
    _hears(a, 24)
    reaches(a, "kill @e[type=!player]")
    a.send("chat_command", mc.mc_str("tick step 30"))
    _hears(a, 34)
    reaches(a, "kill @e[type=!player]")


def _extremes_of(part: int, parts: int) -> list:
    kinds = [re.sub(r"(?<=[a-z])(?=[A-Z])", "_", name[1:]).lower() for name in mc.MINDS]
    tags = []
    for i, kind in enumerate(kinds):
        if i % parts != part:
            continue
        of_all = list(EXTREMES_OF_ALL.items())
        for key, value in [*OWN_KEYS.get(kind, {}).items(), *(of_all[(2 * i + n) % len(of_all)] for n in range(2))]:
            tags += [(kind, f"{key}:{said}") for said in _extremes(value)] if EXTREME_NUMBER.search(value) else []
    return tags


def _mobs_are_told_anything(srv: Server, part: int, parts: int) -> None:
    a = srv.client()
    ja = join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    for line in ("tick freeze", "difficulty normal", "time set 18000", "gamerule mob_griefing false"):
        run_command(a, line)
    tags = _extremes_of(part, parts)
    for i in range(0, len(tags), 180):
        _extremes_live(a, ja, tags[i:i + 180])


@test(chunk_unload_seconds=1)
def mobs_are_told_anything_one(srv: Server):
    """A tag gives every key of every mob's class every number there is, and the server ticks on, tells of them and keeps them - under the
    `dev` build without one overflow, and without a tick that counts to two thousand millions. A third of the types; the others:"""
    _mobs_are_told_anything(srv, 0, 3)


@test(chunk_unload_seconds=1)
def mobs_are_told_anything_two(srv: Server):
    """...the second third of them."""
    _mobs_are_told_anything(srv, 1, 3)


@test(chunk_unload_seconds=1)
def mobs_are_told_anything_three(srv: Server):
    """...and the last."""
    _mobs_are_told_anything(srv, 2, 3)
