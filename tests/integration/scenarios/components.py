# SPDX-License-Identifier: GPL-3.0-or-later
# What a stack does because it says so itself, whatever its item is (item/patched.hpp): eaten, worn, mined with. What a client may
# send of each component and what comes back is tests/unit/patched_test.cpp's, and tools/vanilla/component_probe.py's; the same
# steps are compared with a vanilla server by tools/vanilla/record_steps/components.py.


def _bob_gets(a: Client, b: Client, what: str, slot: int = 0) -> tuple:
    """`/item replace` puts it into that slot of Bob's hotbar, which he then has in his hand: the stack as his client has it."""
    b.send("set_carried_item", struct.pack(">h", slot))
    run_command(a, f"item replace entity Bob hotbar.{slot} with {what}")
    settle(a, b)
    assert b.slots[36 + slot], what
    return b.slots[36 + slot]


def _meals(c: Client, eid: int, since: int = 0) -> int:
    """How often it was told that it is done using something (entity event 9)."""
    return log_of(c, eid, since).count(("entity_event", 9))


@test(gamemode="survival")
def components_a_stone_is_eaten(srv: Server):
    """`consumable`, `food` and `use_remainder` of a stack's own. In no time: a stone that takes none is gone as it is clicked with -
    Bob is fed, heard with a sound that nobody has registered and as far as that says, has the effects in their order, and is not
    told that he finished anything; there is a bowl for each, beside the rest of the stones or where the last was. Over time: a
    diamond that takes ten ticks is drunk (heard as a draught is), and by who is full only if it may always be. A stone that is
    clicked against a block is placed. What throws itself is thrown, whatever it says of being eaten."""
    a, b, ida, idb = hurt_start(srv)
    a.ignore = b.ignore = {"block_changed_ack", "block_update", "section_blocks_update", "light_update"}
    BURP, EAT = mc.SOUND["kEntityPlayerBurp"], mc.SOUND["kEntityGenericEat"]
    run_command(a, "effect give Bob hunger 30 255")
    for _ in range(300):
        if b.food is not None and b.food <= 10:
            break
        settle(a, b, ticks=2)
    run_command(a, "effect clear Bob")
    settle(a, b)
    hungry = b.food
    held = _bob_gets(a, b, "stone[consumable={consume_seconds:0,sound:{sound_id:'my:gulp',range:8},on_consume_effects:[{type:apply_effects,"
                           "effects:[{id:speed,duration:200},{id:poison,duration:200}]},{type:remove_effects,effects:poison},"
                           "{type:play_sound,sound:'entity.pig.ambient'}]},food={nutrition:3,saturation:0.5},use_remainder={id:bowl}] 2")
    assert held[2]["kFood"] == (3, 0.5, False) and held[2]["kUseRemainder"] == (I["kBowl"], 1, {}), held
    assert held[2]["kConsumable"][2] == ("my:gulp", 8.0) and [e[0] for e in held[2]["kConsumable"][4]] == [
        "apply_effects", "remove_effects", "play_sound"], held
    mark, heard_a, heard_b = len(b.entity_log), len(a.sounds), len(b.sounds)
    use(b, 1, 0.0, 0.0)
    settle(a, b)
    assert b.food == hungry + 3 and _meals(b, idb, mark) == 0, (hungry, b.food)
    assert b.slots[36] == (held[0], 1, held[2]) and [s for s in b.slots if s and s[0] == I["kBowl"]] == [plain("kBowl")], b.slots
    # The others hear his last bite and the one that food is; he the second alone. Behind it the burp, and the effect's sound.
    gulp = ("my:gulp", 8.0)
    assert [s[:2] for s in a.sounds[heard_a:]] == [(gulp, 7), (gulp, 6), (BURP, 7)] and a.ambient_sounds, a.sounds[heard_a:]
    assert [s[:2] for s in b.sounds[heard_b:]] == [(gulp, 6), (BURP, 7)], b.sounds[heard_b:]
    active = said_one(a, "data get entity Bob active_effects")["with"][1]
    assert "minecraft:speed" in str(active) and "minecraft:poison" not in str(active), active
    use(b, 2, 0.0, 0.0)                                     # the last: its bowl is where it was
    settle(a, b)
    assert b.slots[36] == plain("kBowl") and server_menu(b)[36] == plain("kBowl"), b.slots[36]
    # ---- over time, and by who is full
    run_command(a, "effect give Bob saturation 1 10")
    settle(a, b, ticks=8)
    assert b.food == 20
    for always, eaten in ((False, 0), (True, 1)):
        _bob_gets(a, b, f"diamond[consumable={{consume_seconds:0.5,animation:drink}},food={{nutrition:1,saturation:1,can_always_eat:{str(always).lower()}}}]")
        mark, heard = len(b.entity_log), len(a.sounds)
        use(b, 3, 0.0, 0.0)
        settle(a, b, ticks=20)
        assert _meals(b, idb, mark) == eaten and (b.slots[36] is None) == bool(eaten), (always, b.slots[36])
        # (Heard four ticks from its end and at the end, half as loud as a bite, and once more as food.)
        assert [(s[0], s[3]) for s in a.sounds[heard:] if s[0] == EAT] == ([(EAT, 0.5)] * 2 + [(EAT, 1.0)]) * eaten or not eaten, a.sounds[heard:]
    # ---- a block is placed where it can be, and eaten where there is none
    _bob_gets(a, b, "stone[consumable={consume_seconds:0}] 2")
    x, y, z = int(SPAWN[0]) + 3, int(SPAWN[1]), int(SPAWN[2])
    click(b, (x, y - 1, z), 1, seq=4)
    settle(a, b)
    assert said_one(a, f"execute if block {x} {y} {z} stone") == tr("commands.execute.conditional.pass"), "it is placed"
    assert b.slots[36][1] == 1
    # ---- a snowball is thrown
    _bob_gets(a, b, "snowball[consumable={consume_seconds:0}] 2")
    before = set(a.entities)
    use(b, 5, 0.0, 0.0)
    settle(a, b, ticks=1)
    assert [a.entities[e].type for e in set(a.entities) - before] == [mc.ENTITY_TYPE["kSnowball"]], a.entities
    settle(a, b)
    assert b.slots[36][:2] == (I["kSnowball"], 1), b.slots[36]
