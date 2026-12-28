// SPDX-License-Identifier: GPL-3.0-or-later
// What a sulfur cube keeps (server/mobs/mob_sulfur_cube.cpp). The block in it is what it has on its body (EquipmentSlot.BODY);
// how long its fuse was as it was lit is shown, and is the entity's (entity::Store::shown, MAX_FUSE).
#pragma once

namespace server {

struct SulfurCubeOwn {        // SulfurCube
    i32 pickup_timer;         // pickupTimer: the ticks in which it takes nothing up
    i32 push_sound_cooldown;  // pushSoundCooldown
    i32 fuse;                 // fuse: what is left of it - below nought: it is not lit
    // explosionData, knockbackModifier, soundSettings, floatsInLiquids, contactDamages: what the block in it makes of it, which
    // is a row of gen::mobs::sulfur_cube::kArchetypes. Its tick looks what block that is behind its fuse
    // (collectEquipmentChanges): `next` is what it goes by from then on.
    u16 archetype, next;
    // What that block does where the cube goes (location_based_effects): the block it was in with its last tick
    // (LivingEntity.lastPos; `placed`: there is one), and whether what it has in it has changed since - `had`: from what, a row
    // as well.
    i32 at[3];
    u16 had;
    bool placed, changed;
    // What the MoveControl of one with a block in it was told last (ai::Mind::move_op): nothing asks that until it is out.
    u8 wanted;
};
MOBS_OWN(SulfurCube, SulfurCubeOwn)

}  // namespace server
