// SPDX-License-Identifier: GPL-3.0-or-later
#include "item/ammo.hpp"

#include <algorithm>

#include "item/codec.hpp"
#include "proto/varint.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace item {

namespace component = proto::gen::component;

namespace {

constexpr usize kMostCharged = 1024;  // ChargedProjectiles.MAX_SIZE

// EnchantmentHelper.runIterationOnItem over a component whose effects are each an AddValue: "value +
// this.value.calculate(level)".
template <usize N>
float add(const combat::ShotAdd (&rows)[N], u32 count, const ItemStack& weapon, float value) {
    if (LIKELY(!weapon.enchanted())) return value;
    for (u32 i = 0; i < count; ++i)
        if (const u32 level = weapon.enchantment_level(rows[i].enchantment))
            value = value + level_value(rows[i].value, static_cast<i32>(level));
    return value;
}

// The stack with `patch` in the place of its own. False: there is no such patch (it would be too large).
bool rebuild(ItemStack& stack, PatchBuilder& patch) {
    PatchId id = 0;
    if (patch.build(id) != Verdict::kOk) return false;
    stack = ItemStack(stack.item(), stack.count(), id);
    return true;
}

}  // namespace

bool intangible(const ItemStack& stack) {
    if (LIKELY(!stack.patch())) return false;  // (no item has it by itself)
    return effective(stack, component::kIntangibleProjectile).state == Patches::State::kSet;
}

ItemStack with_intangible(const ItemStack& stack) {
    static constexpr u8 kUnit[] = {10, 0};  // Unit.CODEC as a tag: {}
    ItemStack made = stack;
    if (stack.empty()) return made;
    PatchBuilder patch(stack.patch());
    patch.set(component::kIntangibleProjectile, kUnit);
    return rebuild(made, patch) ? made : ItemStack{};
}

ItemStack without_intangible(const ItemStack& stack) {
    ItemStack made = stack;
    if (!intangible(stack)) return made;
    PatchBuilder patch(stack.patch());
    patch.erase(component::kIntangibleProjectile);  // (no item has it by itself)
    rebuild(made, patch);                           // (which is less than it was)
    return made;
}

ItemStack with_damage(const ItemStack& stack, i32 damage) {
    ItemStack made = stack;
    if (stack.empty()) return made;
    u8 bytes[8];  // (put_varint stores eight bytes, whatever the number's length)
    PatchBuilder patch(stack.patch());
    patch.set(component::kDamage, {bytes, static_cast<usize>(proto::put_varint(bytes, static_cast<u32>(damage)) - bytes)});
    rebuild(made, patch);  // (one that has no room for it stays as worn as it was: as Game::set_damage has it)
    return made;
}

ItemStack fired_from(const ItemStack& weapon, usize arrows) {
    if (LIKELY(static_cast<u64>(patch_bytes(weapon)) * arrows <= kFiredBytes)) return weapon;
    PatchBuilder patch;
    for (const u32 type : {u32{component::kEnchantments}, u32{component::kDamage}}) {
        const Patches::Found f = patches().find(weapon.patch(), type);
        if (f.state == Patches::State::kSet) patch.set(type, f.value);
        if (f.state == Patches::State::kRemoved) patch.remove(type);
    }
    ItemStack made(weapon.item(), weapon.count());
    rebuild(made, patch);
    return made;
}

bool charged(const ItemStack& crossbow) {
    if (LIKELY(!crossbow.patch())) return false;  // (a crossbow is made with none, and nothing else has the component)
    const Patches::Found f = effective(crossbow, component::kChargedProjectiles);
    return f.state == Patches::State::kSet && !f.value.empty() && f.value[0] != 0;  // (the value begins with how many there are)
}

void charged_projectiles(const ItemStack& crossbow, std::vector<ItemStack>& out) {
    if (!charged(crossbow)) return;
    std::vector<Contained> held;
    contained(component::kChargedProjectiles, effective(crossbow, component::kChargedProjectiles).value, held);
    for (const Contained& c : held)
        if (ItemStack stack = stack_of(c); !stack.empty()) out.push_back(std::move(stack));
}

bool charged_with(const ItemStack& crossbow, u32 item) {
    if (!charged(crossbow)) return false;
    std::vector<Contained> held;
    contained(component::kChargedProjectiles, effective(crossbow, component::kChargedProjectiles).value, held);
    return std::any_of(held.begin(), held.end(), [&](const Contained& c) { return c.item == item; });
}

Fireworks fireworks_of(const ItemStack& stack) {
    if (stack.empty()) return {};
    const Patches::Found f = effective(stack, component::kFireworks);
    if (f.state != Patches::State::kSet) return {};
    proto::Reader r(f.value);  // Fireworks.STREAM_CODEC: a VarInt, and the list of the stars
    const i32 flight = r.varint();
    const u32 stars = static_cast<u32>(r.varint());
    return r.ok ? Fireworks{flight, stars} : Fireworks{};
}

bool load(ItemStack& crossbow, std::span<const ItemStack> projectiles) {
    base::ByteBuf value;
    u32 n = 0;
    for (const ItemStack& s : projectiles) n += !s.empty() && n < kMostCharged;
    value.commit(proto::put_varint(value.reserve(proto::kVarIntMaxBytes), n));
    // ItemStackTemplate.STREAM_CODEC: the item, how many, and its patch as a stack's own is written.
    for (const ItemStack& s : projectiles) {
        if (s.empty()) continue;
        if (n-- == 0) break;
        const std::span<const u8> patch = s.patch() ? patches().wire(s.patch()) : std::span<const u8>{};
        u8* p = value.reserve(4 * proto::kVarIntMaxBytes + patch.size());
        p = proto::put_varint(proto::put_varint(p, s.item()), s.count());
        p = patch.empty() ? proto::put_varint(proto::put_varint(p, 0), 0) : proto::put_bytes(p, patch.data(), patch.size());
        value.commit(p);
    }
    // Read once as a file's would be: what lies in too many others here could be kept, and never be read again.
    base::ByteBuf checked;
    if (check_value(component::kChargedProjectiles, {value.data, value.len}, checked, Known::kAll) != Verdict::kOk) return false;
    PatchBuilder patch(crossbow.patch());
    patch.set(component::kChargedProjectiles, {value.data, value.len});
    return rebuild(crossbow, patch);
}

void unload(ItemStack& crossbow) {
    PatchBuilder patch(crossbow.patch());
    patch.erase(component::kChargedProjectiles);
    rebuild(crossbow, patch);  // (less than it had: it fits)
}

i32 projectile_count(const ItemStack& weapon, i32 count) {
    // "Math.max(0, modifiedCount.intValue())"
    return std::max(0, static_cast<i32>(add(combat::kShotCounts, combat::kShotCountsCount, weapon, static_cast<float>(count))));
}

float projectile_spread(const ItemStack& weapon, float angle) {
    return std::max(0.0f, add(combat::kShotSpreads, combat::kShotSpreadsCount, weapon, angle));
}

i32 piercing_count(const ItemStack& weapon) {
    return std::max(0, static_cast<i32>(add(combat::kShotPierces, combat::kShotPiercesCount, weapon, 0.0f)));
}

i32 fishing_lure_ticks(const ItemStack& rod) {
    // (A level is 255 at the most: five seconds each.)
    return static_cast<i32>(std::max(0.0f, add(combat::kFishingTimes, combat::kFishingTimesCount, rod, 0.0f)) * 20.0f);
}
i32 fishing_luck(const ItemStack& rod) {
    return std::max(0, static_cast<i32>(add(combat::kFishingLuck, combat::kFishingLuckCount, rod, 0.0f)));
}

i32 crossbow_charge_ticks(const ItemStack& crossbow) {
    // "Mth.floor(EnchantmentHelper.modifyCrossbowChargingTime(crossbow, user, 1.25f) * 20.0f)", of what is no less than nought
    const float seconds = std::max(0.0f, add(combat::kChargeTimes, combat::kChargeTimesCount, crossbow, 1.25f));
    return static_cast<i32>(seconds * 20.0f);
}

ChargingSounds crossbow_charging_sounds(const ItemStack& crossbow) {
    namespace snd = proto::gen::sound;
    if (UNLIKELY(crossbow.enchanted())) {
        // EnchantmentHelper.pickHighestLevel: "list.get(Math.min(level, list.size()) - 1)" - a row a level here, the lowest
        // first.
        const combat::ChargeSounds* found = nullptr;
        for (u32 i = 0; i < combat::kChargeSoundsCount; ++i) {
            const combat::ChargeSounds& row = combat::kChargeSounds[i];
            if (crossbow.enchantment_level(row.enchantment) >= row.level) found = &row;
        }
        if (found) return {found->start, found->mid, found->end};
    }
    return {snd::kItemCrossbowLoadingStart, snd::kItemCrossbowLoadingMiddle, snd::kItemCrossbowLoadingEnd};
}

i32 trident_loyalty(const ItemStack& trident) {
    // "(byte) Math.clamp(Math.max(0, modifiedAcceleration.intValue()), 0, 127)"
    return std::clamp(static_cast<i32>(add(combat::kTridentReturns, combat::kTridentReturnsCount, trident, 0.0f)), 0, 127);
}

float trident_spin_strength(const ItemStack& trident) {
    return add(combat::kTridentSpins, combat::kTridentSpinsCount, trident, 0.0f);
}

u32 trident_sound(const ItemStack& trident) {
    u32 found = proto::gen::sound::kItemTridentThrow;
    if (LIKELY(!trident.enchanted())) return found;
    for (u32 i = 0; i < combat::kTridentSoundsCount; ++i) {  // (as crossbow_charging_sounds: a row a level, the lowest first)
        const combat::TridentSound& row = combat::kTridentSounds[i];
        if (trident.enchantment_level(row.enchantment) >= row.level) found = row.sound;
    }
    return found;
}

bool shines(const ItemStack& stack) {
    if (stack.empty()) return false;
    const Patches::Found says = effective(stack, component::kEnchantmentGlintOverride);
    if (says.state == Patches::State::kSet && !says.value.empty()) return says.value[0] != 0;
    return stack.enchanted();
}

}  // namespace item
