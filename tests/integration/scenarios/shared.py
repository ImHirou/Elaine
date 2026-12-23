# SPDX-License-Identifier: GPL-3.0-or-later
# What any mob does with what it holds (server/mobs/item_use.cpp: LivingEntity.startUsingItem, stopUsingItem), on one that everybody has:
# a skeleton and its bow. (A crossbow, a spear, a drink: the scenarios of who uses them.)


@test()
def test_shared_what_a_mob_uses_is_shown_as_it_begins(srv: Server):
    """LivingEntity.startUsingItem sends whoever sees it what its hand holds once more (updatePlayersWithNewEquipment), and then the flag that
    it is in use: a client takes the item from that hand. A skeleton that is hurt by Alice begins to draw its bow, lets go in the
    twentieth tick - RangedBowAttackGoal - and its arrow flies; when she may not be attacked any more it puts the bow down."""
    a = monster_start(srv)
    x, y, z = SPAWN
    change_mode(a, "gamemode survival")
    bow = 'equipment:{mainhand:{id:"minecraft:bow"}}'
    skeleton = _mob(a, "kSkeleton", f"summon skeleton {x + 7} {y} {z} {{{NO_SPEED},{bow},{_hurt_by('Alice')}}}")
    uses = lambda: skeleton.data.get(mc.DATA["kLivingEntityFlags"], (0, 0))[1]      # noqa: E731
    assert MAINHAND in skeleton.equipment and uses() == 0, (skeleton.equipment, skeleton.data)
    told = len(a.entity_log)
    assert _until(a, lambda: uses() == 1, 80) is not None, (skeleton.data, _running(a, skeleton))
    order = [name for name, eid, _ in (e[:3] for e in a.entity_log[told:]) if eid == skeleton.id and name in ("set_equipment", "set_entity_data")]
    assert order.count("set_equipment") == 1, order
    assert "set_entity_data" in order[order.index("set_equipment") + 1:], order
    drawn = _until(a, lambda: of_type(a, "kArrow"), 40)
    # (It looks in every second tick, and which of two that is goes by its id.)
    assert drawn is not None and 19 <= drawn <= 22 and uses() == 0, (drawn, skeleton.data)
    assert _until(a, lambda: uses() == 1, 100) is not None, skeleton.data
    change_mode(a, "gamemode creative")
    assert _until(a, lambda: uses() == 0, 6) is not None, (skeleton.data, _running(a, skeleton))
