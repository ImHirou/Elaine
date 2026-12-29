// SPDX-License-Identifier: GPL-3.0-or-later
// `dispense_behavior`: what a dispenser does with a stack (DispenseBehavior, 26.4) - behaviours that are tried one after another
// until one does something. An item names one of the registry's lists ("minecraft:spawn_egg"), and so may a stack; or it has a
// list of its own, written out. Here is what one of them is as data, the codec over a tag - a data pack's files are read by it
// too - and what a stack says; what each of them does is the dispenser's.
#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "base/types.hpp"
#include "item/patched.hpp"
#include "item/stack.hpp"
#include "nbt/nbt.hpp"

namespace item {

// minecraft:dispense_behavior_type, by its number (DispenseBehaviorTypes.bootstrap).
enum class Dispense : u8 {
    kBrushArmadillo,
    kChargeRespawnAnchor,
    kConvertToMud,
    kDropItem,
    kEmptyBucket,
    kEquip,
    kEquipChest,
    kEquipSulfurCube,
    kFillBottle,
    kFillBucket,
    kGrowPlant,
    kIgnite,
    kInsertIntoContainer,
    kPlaceArmorStand,
    kPlaceBoat,
    kPlaceMinecart,
    kPlaceBlock,
    kShear,
    kShootProjectile,
    kSpawnGolemFromCarvedPumpkin,
    kSpawnMob,
    kSpawnTnt,
    kSpawnWitherFromWitherSkeletonSkull,
    kTransformBlock,
};
inline constexpr u32 kDispenseTypes = 24;
std::string_view dispense_type_name(Dispense type);  // "minecraft:drop_item"

// FloatProvider, as it is said: its kind, and of a constant it, of kUniform min_inclusive and max_exclusive, of kClampedNormal
// mean, deviation, min and max, of kTrapezoid min, max and plateau. (Whoever draws one: server/packs/float_provider.hpp, which
// has the same.)
struct DrawnFloat {
    enum Kind : u8 { kConstant, kUniform, kClampedNormal, kTrapezoid };
    Kind kind = kConstant;
    float v[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    bool operator==(const DrawnFloat&) const = default;
};

struct DispenseBehavior {
    Dispense type = Dispense::kDropItem;
    // ---- of shoot_projectile
    double offset[3] = {0.0, 0.0, 0.0}, scale = 0.0;
    float uncertainty = 0.0f, power = 0.0f;
    std::vector<u8> heard;  // SoundEvent.STREAM_CODEC of its `sound`; empty: it says none, and is heard as a dispenser is
    DrawnFloat volume, pitch;
    // ---- of transform_block: a number in minecraft:block_transformer
    u32 transformer = 0;

    bool has_sound() const { return !heard.empty(); }
    Sound sound() const {  // (good for as long as this is)
        proto::Reader in(heard);
        return heard.empty() ? Sound{} : read_sound(in);
    }
    bool operator==(const DispenseBehavior&) const = default;
};

// DispenseBehavior.LIST_CODEC over a tag: a list of them, each {type, ...}. False, and `why`: it is none. (`partial`: of a kept
// tag those that are right - codec.hpp, value_from_nbt.)
bool read_dispense_behaviors(nbt::Tag tag, std::vector<DispenseBehavior>& out, std::string& why, bool partial = false);
// ...and back: the elements of a list of `all.size()` compounds, which is open.
void write_dispense_behaviors(std::span<const DispenseBehavior> all, nbt::Writer& w);

// So many behaviours a stack may list of its own, in so many bytes: more are no component here. A dispenser goes through all of
// them each time it fires. (Vanilla has no end to it. There are twenty-four kinds, and all that one does twice in vain it does
// as well once.)
inline constexpr u32 kMostDispenseBehaviors = 256, kMostDispenseBytes = 16u << 10;

// "itemStack.get(DataComponents.DISPENSE_BEHAVIOR)"
struct DispensedBy {
    enum : u8 { kNone, kEntry, kList } state = kNone;
    u32 entry = 0;                  // kEntry: its number in minecraft:dispense_behavior
    std::span<const u8> list = {};  // kList: the tag - its type and its payload -, which lies in the patch: `behaviors` reads it
    bool behaviors(std::vector<DispenseBehavior>& out) const;
};
DispensedBy dispense_behavior_of(const ItemStack& stack);

}  // namespace item
