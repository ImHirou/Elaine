// SPDX-License-Identifier: GPL-3.0-or-later
// Who comes on whom, as far as it is arithmetic (server/mobs/jockeys.cpp; docs/conventions/riding.md, "Who comes on whom").
#pragma once

#include "ai/mind.hpp"
#include "base/types.hpp"
#include "server/mobs/spawning.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server::jockeys {

// The section an entity is in: the block it stands in, sixteen to a side (EntitySection).
struct Section {
    i32 x, y, z;
};

// Level.getEntitiesOfClass goes through the sections a box touches in this order: "for (x = minX; x <= maxX; ++x)" over
// "sectionIds.subSet(SectionPos.asLong(x, 0, 0), SectionPos.asLong(x, -1, -1) + 1)" (EntitySectionStorage.
// forEachAccessibleNonEmptySection) - by x, and of one x by z and then y as the bits of a SectionPos have them: what is below
// nought comes behind what is not. Which of two is looked into first; of one section, neither.
constexpr bool before(Section a, Section b) {
    if (a.x != b.x) return a.x < b.x;
    const u32 az = static_cast<u32>(a.z) & 0x3FFFFF, bz = static_cast<u32>(b.z) & 0x3FFFFF;
    if (az != bz) return az < bz;
    return (static_cast<u32>(a.y) & 0xFFFFF) < (static_cast<u32>(b.y) & 0xFFFFF);
}

// Zombie.finalizeSpawn, of a baby: which chicken it is to ride. `may`: ZombieGroupData.canSpawnJockey - who may not draws
// nothing.
enum class Chicken : u8 { kNone, kNear, kNew };
template <class Float>
Chicken chicken_of(bool may, Float&& next_float) {
    if (!may) return Chicken::kNone;
    if (static_cast<double>(next_float()) < 0.05) return Chicken::kNear;  // "level.getEntitiesOfClass(...)": or none, if none is
    return static_cast<double>(next_float()) < 0.05 ? Chicken::kNew : Chicken::kNone;
}

// Drowned.finalizeSpawn: "getMainHandItem().is(TRIDENT) && random.nextFloat() < 0.5f && !isBaby() && !level.getBiome(
// blockPosition()).is(MORE_FREQUENT_DROWNED_SPAWNS)" - the draw before the last two, whatever they are.
template <class Float>
bool on_nautilus(bool trident, bool baby, bool many_drowned, Float&& next_float) {
    return trident && next_float() < 0.5f && !baby && !many_drowned;
}

// ZombieHorse.finalizeSpawn: "if (spawnReason == EntitySpawnReason.NATURAL)" a zombie sits on it. Nobody else's asks for that.
constexpr bool carries_zombie(u32 type, SpawnReason reason) {
    return type == proto::gen::entity_type::kZombieHorse && reason == SpawnReason::kNatural;
}

// Mob.updateControlFlags: what a mob's goals may not do - `steered`: "getControllingPassenger() instanceof Mob", `in_boat`:
// "getVehicle() instanceof AbstractBoat".
constexpr u8 flags_denied(bool steered, bool in_boat) {
    return static_cast<u8>((steered ? ai::kFlagMove | ai::kFlagLook | ai::kFlagJump : 0) | (in_boat ? ai::kFlagJump : 0));
}

}  // namespace server::jockeys
