// SPDX-License-Identifier: GPL-3.0-or-later
#include "item/combat.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <iterator>

#include "item/codec.hpp"
#include "item/tool.hpp"
#include "nbt/nbt.hpp"
#include "proto/entity_codec.hpp"
#include "proto/wire.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_ITEMS_HPP

namespace item {

namespace component = proto::gen::component;
namespace damage = proto::gen::damage;

namespace {

// Whether a patch says something of the component - and what: a value, or that the stack has none. False: it is as its item's row
// has it.
ALWAYS_INLINE bool said(const ItemStack& stack, u32 type, Patches::Found& f) {
    if (LIKELY(!stack.has_patch())) return false;
    f = patches().find(stack.patch(), type);
    return f.state != Patches::State::kInherit;
}

constexpr std::string_view kDamageTypes = "minecraft:damage_type";

// Mth.clamp(float, float, float): "value < min ? min : Math.min(value, max)" - of no number, none.
float clamp(float v, float lo, float hi) { return v < lo ? lo : std::min(v, hi); }

// A requirement of the shape "the entity `who` is of a type in this set" (EntityTypePredicate).
bool asks(const combat::Value& v, const Hit& hit) {
    if (v.who == combat::kAnybody) return true;
    const u32 type = v.who == combat::kVictim ? hit.victim : v.who == combat::kDirect ? hit.direct : hit.attacker;
    if (type == kNoType) return false;  // LootContext: no such entity, no match
    return (combat::kTypeSets[v.types][type >> 6] >> (type & 63)) & 1;
}

// runIterationOnItem(stack, visitor) over one effect component: every enchantment of the stack, each
// row of its that matches - AddValue.process, "value + this.value.calculate(level)".
template <usize N>
float add_values(const combat::Value (&rows)[N], u32 count, const ItemStack& stack, const Hit& hit, float value) {
    if (LIKELY(!stack.enchanted())) return value;
    for (u32 i = 0; i < count; ++i) {
        const combat::Value& v = rows[i];
        const u32 level = stack.enchantment_level(v.enchantment);
        if (level && asks(v, hit)) value = value + level_value(v.value, static_cast<i32>(level));
    }
    return value;
}

}  // namespace

float level_value(const combat::Level& v, i32 level) {
    const float lv = static_cast<float>(level - 1);
    switch (v.kind) {
        case 1: return static_cast<float>(level * level) + v.a;  // LevelsSquared
        case 2: {                                                // Fraction
            const float denominator = v.c + v.d * lv;
            return denominator == 0.0f ? 0.0f : (v.a + v.b * lv) / denominator;
        }
        default: return v.a + v.b * lv;  // Linear
    }
}

const combat::Item& combat_row(const ItemStack& stack) {
    return combat::kItems[stack.empty() ? 0 : combat::kItemOf[stack.item()]];
}

namespace {

// ItemAttributeModifiers.forEach(slot, consumer), of what the stack has: its item's, or those a patch says. fn(attribute, id,
// amount, operation).
template <class F>
void each_modifier(const ItemStack& stack, u32 slot, F&& fn) {
    if (UNLIKELY(stack.has_patch())) {
        const Patches::Found f = patches().find(stack.patch(), component::kAttributeModifiers);
        if (f.state == Patches::State::kRemoved) return;
        if (f.state == Patches::State::kSet) {
            proto::Reader in(f.value.first(std::min<usize>(f.value.size(), kMostModifierBytes)));
            for (u32 n = in.varint(); n > 0 && in.ok; --n) {
                const u32 attribute = in.varint();
                const std::string_view id = in.str(32767 * 3);
                const double amount = in.f64();
                const u32 operation = in.varint(), group = in.varint();
                if (in.varint() == 2) {  // Display.OverrideText: how a client writes it
                    const std::span<const u8> rest{in.p, in.remaining()};
                    nbt::Doc shown;
                    if (shown.parse(rest, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return;
                    in.bytes(shown.size());
                }
                if (in.ok && (slots_of_group(group) >> slot & 1)) fn(attribute, id, amount, static_cast<u8>(operation));
            }
            return;
        }
    }
    const combat::Item& row = combat_row(stack);
    for (u32 i = 0; i < row.modifiers; ++i) {
        const combat::Modifier& m = combat::kModifiers[row.first_modifier + i];
        if ((m.slots >> slot) & 1) fn(m.attribute, std::string_view(m.id), m.amount, static_cast<u8>(m.operation));
    }
}

}  // namespace

void item_modifiers(const ItemStack& stack, u32 slot, std::vector<Given>& out) {
    each_modifier(stack, slot, [&](u32 attribute, std::string_view id, double amount, u8 operation) {
        out.push_back({static_cast<decltype(Given::attribute)>(attribute), std::string(id), amount, operation});
    });
}

double attribute_with(const ItemStack& stack, u32 attribute, double base, u32 slot) {
    double value = base;
    each_modifier(stack, slot, [&](u32 of, std::string_view, double amount, u8 operation) {
        // ADD_VALUE, ADD_MULTIPLIED_BASE, ADD_MULTIPLIED_TOTAL - in the order they are listed, not by operation
        if (of == attribute) value += operation == 0 ? amount : amount * (operation == 1 ? base : value);
    });
    return value;
}

Weapon weapon_of(const ItemStack& stack) {
    if (Patches::Found f; said(stack, component::kWeapon, f)) {
        if (f.state == Patches::State::kRemoved) return {};
        proto::Reader in(f.value);
        const i32 wear = static_cast<i32>(in.varint());
        return {true, wear, in.f32()};
    }
    const combat::Item& row = combat_row(stack);
    if (!(row.flags & combat::kWeapon)) return {};
    return {true, row.wear_per_attack, row.disables_blocking};
}

u32 damage_type_of(const ItemStack& stack) {
    if (Patches::Found f; said(stack, component::kDamageType, f))
        return f.state == Patches::State::kRemoved ? kHoldersOwn : proto::Reader(f.value).varint();
    const combat::Item& row = combat_row(stack);
    return row.damage_type == combat::kNone ? kHoldersOwn : row.damage_type;
}

float minimum_attack_charge(const ItemStack& stack) {
    if (stack.empty()) return 0.0f;
    const Patches::Found f = effective(stack, component::kMinimumAttackCharge);
    if (f.state != Patches::State::kSet || f.value.size() != 4) return 0.0f;
    u32 bits = 0;
    std::memcpy(&bits, f.value.data(), 4);
    return std::bit_cast<float>(__builtin_bswap32(bits));
}

const combat::Range* attack_range_of(const ItemStack& stack, combat::Range& own) {
    if (Patches::Found f; said(stack, component::kAttackRange, f)) {
        if (f.state == Patches::State::kRemoved) return nullptr;
        proto::Reader in(f.value);
        for (float* const v : {&own.min_reach, &own.max_reach, &own.min_creative_reach, &own.max_creative_reach,
                               &own.hitbox_margin, &own.mob_factor})
            *v = in.f32();
        return &own;
    }
    const combat::Item& row = combat_row(stack);
    return row.range == combat::kNone ? nullptr : &combat::kRanges[row.range];
}

bool is_kinetic(const ItemStack& stack) {
    if (Patches::Found f; said(stack, component::kKineticWeapon, f)) return f.state == Patches::State::kSet;
    return combat_row(stack).kinetic != combat::kNone;
}

bool kinetic_of(const ItemStack& stack, Kinetic& out) {
    if (Patches::Found f; said(stack, component::kKineticWeapon, f)) {
        if (f.state == Patches::State::kRemoved) return false;
        proto::Reader in(f.value);
        out.contact_cooldown_ticks = static_cast<i32>(in.varint());
        out.delay_ticks = static_cast<i32>(in.varint());
        for (combat::Condition* const c : {&out.dismount, &out.knockback, &out.damage}) {
            *c = {-1, 0.0f, 0.0f};
            if (!in.u8v()) continue;
            c->max_duration_ticks = static_cast<i32>(in.varint());
            c->min_speed = in.f32();
            c->min_relative_speed = in.f32();
        }
        in.f32();  // forwardMovement
        out.damage_multiplier = in.f32();
        out.sound = read_optional_sound(in);
        return true;
    }
    const combat::Item& row = combat_row(stack);
    if (row.kinetic == combat::kNone) return false;
    const combat::Kinetic& k = combat::kKinetics[row.kinetic];
    out = {k.contact_cooldown_ticks, k.delay_ticks,         k.dismount, k.knockback, k.damage,
           k.damage_multiplier,      Sound::of_row(k.sound)};
    return true;
}

bool is_piercing(const ItemStack& stack) {
    if (Patches::Found f; said(stack, component::kPiercingWeapon, f)) return f.state == Patches::State::kSet;
    return combat_row(stack).piercing != combat::kNone;
}

bool piercing_of(const ItemStack& stack, Piercing& out) {
    if (Patches::Found f; said(stack, component::kPiercingWeapon, f)) {
        if (f.state == Patches::State::kRemoved) return false;
        proto::Reader in(f.value);
        out.deals_knockback = in.u8v() != 0;
        out.dismounts = in.u8v() != 0;
        out.sound = read_optional_sound(in);
        out.hit_sound = read_optional_sound(in);
        return true;
    }
    const combat::Item& row = combat_row(stack);
    if (row.piercing == combat::kNone) return false;
    const combat::Piercing& p = combat::kPiercings[row.piercing];
    out = {p.deals_knockback, p.dismounts, Sound::of_row(p.sound), Sound::of_row(p.hit_sound)};
    return true;
}

bool blocks_attacks(const ItemStack& stack) {
    if (Patches::Found f; said(stack, component::kBlocksAttacks, f)) return f.state == Patches::State::kSet;
    return combat_row(stack).blocks != combat::kNone;
}

bool blocks_of(const ItemStack& stack, Blocks& out) {
    if (Patches::Found f; said(stack, component::kBlocksAttacks, f)) {
        if (f.state == Patches::State::kRemoved) return false;
        proto::Reader in(f.value);
        out.row_ = nullptr;
        out.block_delay_seconds = in.f32();
        out.disable_cooldown_scale = in.f32();
        out.count_ = in.varint();
        const u8* const from = in.p;
        for (u32 i = 0; i < out.count_ && in.ok; ++i) {
            in.f32();
            bool typed;
            read_optional_holders(in, kDamageTypes, typed);
            in.bytes(8);
        }
        out.reductions_ = {from, static_cast<usize>(in.p - from)};
        out.threshold_ = in.f32(), out.base_ = in.f32(), out.factor_ = in.f32();
        out.bypass_ = read_optional_holders(in, kDamageTypes, out.some_bypass_);
        out.block_sound = read_optional_sound(in);
        out.disabled_sound = read_optional_sound(in);
        return true;
    }
    const combat::Item& row = combat_row(stack);
    if (row.blocks == combat::kNone) return false;
    const combat::Blocks& b = combat::kBlocks[row.blocks];
    out.row_ = &b;
    out.block_delay_seconds = b.block_delay_seconds, out.disable_cooldown_scale = b.disable_cooldown_scale;
    out.block_sound = Sound::of_row(b.block_sound), out.disabled_sound = Sound::of_row(b.disabled_sound);
    out.threshold_ = b.wear_threshold, out.base_ = b.wear_base, out.factor_ = b.wear_factor;
    return true;
}

bool Blocks::bypassed(u32 damage_type) const {
    if (row_) return (damage::kTypes[damage_type].tags & row_->bypassed_by) != 0;
    return some_bypass_ && bypass_.has(damage_type);
}

float Blocks::keeps_off(u32 damage_type, float damage, double angle) const {
    float kept = 0.0f;
    // DamageReduction.resolve
    const auto one = [&](float side, bool of_it, float base, float factor) {
        if (angle > static_cast<double>(0.017453292f * side) || !of_it) return;
        kept = kept + clamp(base + factor * damage, 0.0f, damage);
    };
    if (row_) {  // (a row's are of any damage: gen_combat.py)
        for (u32 i = 0; i < row_->reductions; ++i) {
            const combat::Reduction& r = combat::kReductions[row_->first_reduction + i];
            one(r.horizontal_blocking_angle, true, r.base, r.factor);
        }
    } else {
        proto::Reader in(reductions_);
        for (u32 i = 0; i < count_ && in.ok; ++i) {
            const float side = in.f32();
            bool typed;
            const Holders of = read_optional_holders(in, kDamageTypes, typed);
            const float base = in.f32(), factor = in.f32();
            one(side, !typed || of.has(damage_type), base, factor);
        }
    }
    return clamp(kept, 0.0f, damage);
}

i32 Blocks::worn_by(float damage) const {
    return damage >= threshold_ ? proto::floor_int(static_cast<double>(base_ + factor_ * damage)) : 0;
}

bool resists(const ItemStack& stack, u32 damage_type) {
    if (UNLIKELY(stack.has_patch())) {
        const Patches::Found f = patches().find(stack.patch(), component::kDamageResistant);
        if (f.state == Patches::State::kRemoved) return false;
        if (f.state == Patches::State::kSet) {
            proto::Reader in(f.value);
            return Holders(in, "minecraft:damage_type").has(damage_type);
        }
    }
    // Of an item's own it is a tag, and one of two (gen.py holds every item to them).
    constexpr u32 kEither = world::item_flag::kFireProof | world::item_flag::kExplosionProof;
    const u32 flags = stack.empty() ? 0 : stack.info().flags & kEither;
    if (LIKELY(flags == 0)) return false;
    const u64 tags = damage::kTypes[damage_type].tags;
    return ((flags & world::item_flag::kFireProof) && (tags & damage::kTagIsFire)) ||
           ((flags & world::item_flag::kExplosionProof) && (tags & damage::kTagIsExplosion));
}

bool can_glide_with(const ItemStack& stack, u32 slot) {
    if (LIKELY(stack.empty())) return false;
    bool glider = (combat_row(stack).flags & combat::kGlider) != 0;
    if (UNLIKELY(stack.has_patch()))
        if (const auto state = patches().find(stack.patch(), component::kGlider).state; state != Patches::State::kInherit)
            glider = state == Patches::State::kSet;
    return glider && stack.equip_slot() == slot && !next_damage_breaks(stack);
}

double seen_over(const ItemStack& stack, u32 slot, u32 by_type) {
    if (UNLIKELY(stack.has_patch())) {
        if (stack.equip_slot() != slot) return 1.0;
        if (const Patches::Found f = patches().find(stack.patch(), component::kMobVisibility);
            f.state == Patches::State::kRemoved) {
            return 1.0;
        } else if (f.state == Patches::State::kSet) {
            proto::Reader in(f.value);
            const Holders of(in, "minecraft:entity_type");
            const float visibility = in.f32();
            return of.has(by_type) ? static_cast<double>(visibility) : 1.0;
        }
    } else if (LIKELY(slot != equip::kHead)) {  // (all that say so of themselves are worn there: gen_combat.py)
        return 1.0;
    }
    for (const combat::Visibility& v : combat::kVisibilities)
        if (v.item == stack.item()) return (v.of[by_type >> 6] >> (by_type & 63)) & 1 ? static_cast<double>(v.visibility) : 1.0;
    return 1.0;
}

bool acts_where_it_goes(const ItemStack& stack) {
    if (LIKELY(stack.empty() || !stack.enchanted())) return false;
    const auto any = [&](const auto& rows) {
        return std::any_of(std::begin(rows), std::end(rows),
                           [&](const auto& row) { return stack.enchantment_level(row.enchantment) != 0; });
    };
    return any(combat::kDisks) || any(combat::kQuickens) || any(combat::kWalkWears) || any(combat::kWalkParticles) ||
           any(combat::kWalkSounds);
}

namespace {

// fn(number) for each enchantment of the stack that has the component.
template <class F>
void each_that(const ItemStack& stack, combat::Does which, F&& fn) {
    if (LIKELY(!stack.enchanted()) || stack.empty()) return;
    proto::Reader in(patches().find(stack.patch(), component::kEnchantments).value);
    for (u32 n = in.varint(); n > 0 && in.ok; --n) {
        const u32 number = in.varint();
        in.varint();  // its level
        if (number < combat::kDoes.size() && (combat::kDoes[number] >> which & 1)) fn(number);
    }
}

}  // namespace

bool enchantments_do(const ItemStack& stack, combat::Does which) {
    bool does = false;
    each_that(stack, which, [&](u32) { does = true; });
    return does;
}
u32 enchantments_that(const ItemStack& stack, combat::Does which, u32 slot) {
    u32 n = 0;
    each_that(stack, which, [&](u32 number) { n += enchantment_matches_slot(number, slot); });
    return n;
}

bool is_sword(const ItemStack& stack) {
    return !stack.empty() &&
           std::binary_search(std::begin(combat::kSwords), std::end(combat::kSwords), static_cast<u16>(stack.item()));
}

float enchanted_damage(const ItemStack& weapon, const Hit& hit, float value) {
    return add_values(combat::kDamage, combat::kDamageCount, weapon, hit, value);
}
float enchanted_knockback(const ItemStack& weapon, const Hit& hit, float value) {
    return add_values(combat::kKnockback, combat::kKnockbackCount, weapon, hit, value);
}
float shot_ignite_seconds(const ItemStack& weapon) {
    if (LIKELY(!weapon.enchanted())) return 0.0f;
    float seconds = 0.0f;
    for (u32 i = 0; i < combat::kShotIgnitesCount; ++i) {
        const u32 level = weapon.enchantment_level(combat::kShotIgnites[i].enchantment);
        if (level) seconds = std::max(seconds, level_value(combat::kShotIgnites[i].seconds, static_cast<i32>(level)));
    }
    return seconds;
}
i32 ammo_use(const ItemStack& weapon, const ItemStack& ammo, i32 count) {
    if (LIKELY(!weapon.enchanted())) return count;
    float value = static_cast<float>(count);
    for (u32 i = 0; i < combat::kAmmoUseCount; ++i) {
        const combat::AmmoUse& use = combat::kAmmoUse[i];
        if (ammo.item() != use.item) continue;  // (the requirement: match_tool, of what is shot)
        const u32 level = weapon.enchantment_level(use.enchantment);
        if (level) value = level_value(use.value, static_cast<i32>(level));  // SetValue.process
    }
    return static_cast<i32>(value);
}
float enchanted_smash(const ItemStack& weapon, const Hit& hit, float value) {
    return add_values(combat::kSmash, combat::kSmashCount, weapon, hit, value);
}
float enchanted_armor_effectiveness(const ItemStack& weapon, const Hit& hit, float value) {
    return add_values(combat::kArmorEffectiveness, combat::kArmorEffectivenessCount, weapon, hit, value);
}

float damage_protection(const ItemStack& piece, u32 slot, u64 tags, float value) {
    if (LIKELY(!piece.enchanted())) return value;
    for (u32 i = 0; i < combat::kProtectionCount; ++i) {
        const combat::Protection& p = combat::kProtection[i];
        if (!enchantment_for_slot(p.enchantment, slot) || (tags & p.needs) != p.needs || (tags & p.bars)) continue;
        const u32 level = piece.enchantment_level(p.enchantment);
        if (level) value = value + level_value(p.value, static_cast<i32>(level));
    }
    return value;
}

bool damage_immunity(const ItemStack& piece, u32 slot, u64 tags) {
    if (LIKELY(!piece.enchanted())) return false;
    for (u32 i = 0; i < combat::kImmunityCount; ++i) {
        const combat::Protection& p = combat::kImmunity[i];
        if (!enchantment_for_slot(p.enchantment, slot) || (tags & p.needs) != p.needs || (tags & p.bars)) continue;
        if (piece.enchantment_level(p.enchantment)) return true;
    }
    return false;
}

}  // namespace item
