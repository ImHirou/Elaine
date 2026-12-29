// SPDX-License-Identifier: GPL-3.0-or-later
// What enchantments do, as their files say it: `effects` of Enchantment.DIRECT_CODEC, the thirty-one components of
// EnchantmentEffectComponents (26.3) - values that a hook puts together, effects on somebody, on a place -, each with what it
// asks first. docs/conventions/data-packs.md, "What an enchantment does".
//
// **The jar's own are rows of the program** (gen::combat, gen::mining), and while no pack says anything of enchantments there is
// none of this. Where one does, all there are are here, the jar's too, and `components` has a bit for each component that one of
// a pack's has, or one of the jar's that a pack has put another in the place of or taken away. A hook whose bit is set asks here,
// of every enchantment, and not the rows (Game::beside); a hook whose bit is not set asks the rows.
//
// They are read once, as the server starts; what a tag they name holds is of the last `/reload` (with_tags).
#pragma once

#include <array>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/types.hpp"
#include "item/combat.hpp"
#include "proto/gen/current.hpp"
#include "server/items/loot_context.hpp"
#include "server/packs/float_provider.hpp"
#include "server/packs/int_provider.hpp"
#include "server/packs/state_provider.hpp"

#include PROTO_GEN_COMBAT_HPP

namespace server::packs {

using Does = proto::gen::combat::Does;
inline constexpr u32 kDoesCount = std::size(proto::gen::combat::kDoesNames);
constexpr u32 does_bit(Does which) { return 1u << which; }

// EnchantmentValueEffect: what becomes of a value.
struct ValueEffect {
    enum Kind : u8 { kAdd, kAllOf, kMultiply, kRemoveBinomial, kExponential, kSet };
    Kind kind = kAdd;
    LevelValue by, exponent;  // (`exponent`, of kExponential, whose `base` is `by`)
    std::vector<ValueEffect> terms;
    u32 nodes = 1;  // how many it is, with the values of a level in it: what asking it costs

    // process(level, random, value). A draw is made where vanilla makes it. With nothing left to pay with the value is what it
    // was.
    float process(i32 level, const Draws& draws, float value, LootWork& work) const;
};

// What is kept of a condition, by what it is written in, and of what a tag held as it was read (Allowance::keep).
inline constexpr usize kOfAByte = 16, kOfAMember = 2 * sizeof(u32);
// `requirements` (LootItemCondition), of whatever has them.
struct Requirements {
    std::vector<LootCondition> condition;  // the one; none: it always is so
    // Where it names tags: which, what they held when it was read, and what it was read from.
    std::vector<TagRead> tags;
    std::vector<u8> said;

    bool hold(LootContext& ctx) const { return condition.empty() || (holds(condition.front(), ctx) && !ctx.spent()); }
    bool other_with(const proto::Tags& tags) const;
    void read_again(Allowance* may);  // by the thread's tags
};

// EnchantmentTarget: whose stack runs an effect (`enchanted`), and to whom it is done (`affected`).
enum class Target : u8 { kAttacker, kDamagingEntity, kVictim };

struct ConditionalValue {
    ValueEffect effect;
    Requirements needs;
    Target enchanted = Target::kAttacker;  // kDoesEquipmentDrops
};

// ExplodeEffect
struct Explosion {
    bool attribute_to_user = false, create_fire = false, has_immune = false;
    u32 damage_type = Numbers::kNone;   // kNone: it hurts nobody
    std::vector<LevelValue> knockback;  // knockback_multiplier: the one; none: 1
    NamedSet immune;                    // immune_blocks
    double offset[3] = {0, 0, 0};
    LevelValue radius;
    enum Interaction : u8 { kNone, kBlock, kMob, kTnt, kTrigger } blocks = kNone;
    std::vector<u8> small_particle, large_particle;  // in the wire form; empty: it shows none
    struct Cloud {                                   // Weighted<ExplosionParticleInfo>
        std::vector<u8> particle;
        float scaling, speed;
        u32 weight;
    };
    std::vector<Cloud> clouds;  // block_particles
    // (proto/sounds.hpp: of the registry, or one that a pack has written out.) combat::kNoSound: nobody hears it.
    u16 sound = 0xFFFF;
};
// SpawnParticlesEffect
struct Particles {
    struct Place {  // PositionSource
        bool in_box = false;
        float offset = 0.0f, scale = 1.0f;
    };
    struct Speed {  // VelocitySource
        float movement_scale = 0.0f;
        FloatProvider base;
    };
    std::vector<u8> particle;  // in the wire form
    Place across, up;
    Speed along, rising;
    FloatProvider speed;
};
// ReplaceBlock, ReplaceDisk
struct Replaces {
    LevelValue radius, height;              // (of a disk)
    std::vector<BlockPredicate> predicate;  // the one, or none
    StateProvider state;
};

// EnchantmentLocationBasedEffect, and EnchantmentEntityEffect, which are all of those but `attribute`.
struct EntityEffect {
    enum Kind : u8 {
        kAllOf,
        kApplyMobEffect,
        kAttribute,
        kChangeItemDamage,
        kDamageEntity,
        kExplode,
        kIgnite,
        kApplyImpulse,
        kApplyExhaustion,
        kPlaySound,
        kReplaceBlock,
        kReplaceDisk,
        kRunFunction,
        kSetBlockProperties,
        kSpawnParticles,
        kSummonEntity,
    };
    Kind kind = kAllOf;
    bool join_team = false;           // kSummonEntity
    u8 operation = 0;                 // kAttribute
    u16 attribute = 0;                // ...
    i32 event = -1;                   // trigger_game_event: a game event's number; less: none
    u32 damage_type = 0;              // kDamageEntity
    u32 function = 0;                 // kRunFunction: its place in EnchantmentEffects::functions
    std::vector<EntityEffect> terms;  // kAllOf
    // kApplyMobEffect: min_duration, max_duration, min_amplifier, max_amplifier. kDamageEntity: min_damage, max_damage.
    // kApplyImpulse: magnitude. Of all others the one they have (amount, duration).
    std::vector<LevelValue> values;
    NamedSet set;                                                 // kApplyMobEffect: to_apply; kSummonEntity: entity
    std::string id;                                               // kAttribute
    i32 offset[3] = {0, 0, 0};                                    // of a block
    double direction[3] = {0, 0, 0}, scale[3] = {0, 0, 0};        // kApplyImpulse
    std::vector<u16> sounds;                                      // kPlaySound, by level
    FloatProvider volume, pitch;                                  // ...
    std::vector<std::pair<std::string, std::string>> properties;  // kSetBlockProperties
    // (Large, and rare: a thing of its own each. Nobody writes it once it is read, but with_tags, which makes another.)
    std::shared_ptr<const Explosion> explosion;
    std::shared_ptr<const Particles> particles;
    std::shared_ptr<const Replaces> replaces;
};
struct ConditionalEffect {
    EntityEffect effect;
    Requirements needs;
    Target enchanted = Target::kAttacker, affected = Target::kAttacker;  // kDoesPostAttack
    // The first of its list that is written as this one is. What is at work of an enchantment is a set of effects that are told
    // apart by what they say (LivingEntity.activeLocationDependentEnchantments: records, in an ObjectArraySet).
    u16 same_as = 0;
};
// EnchantmentAttributeEffect, of the component `attributes`, which asks nothing
struct GivenAttribute {
    std::string id;
    u8 attribute = 0, operation = 0;
    LevelValue amount;
};
struct ChargingSounds {  // CrossbowItem.ChargingSounds: combat::kNoSound, of one that is not said
    u16 start = 0, mid = 0, end = 0;
};

struct EnchantmentDoes {
    bool of_the_jar = false;  // as the jar has it: no pack's, and nobody pays for what it does (Game::Enchants::Purse)
    u32 has = 0;              // does_bit, of each component it has - with nothing in it, too
    std::vector<std::pair<Does, std::vector<ConditionalValue>>> values;
    std::vector<std::pair<Does, std::vector<ConditionalEffect>>> effects;
    std::vector<GivenAttribute> attributes;
    std::vector<ChargingSounds> charging;  // by level
    std::vector<u16> trident;              // ...

    const std::vector<ConditionalValue>& values_of(Does which) const {
        static const std::vector<ConditionalValue> kNone;
        for (const auto& [does, list] : values)
            if (does == which) return list;
        return kNone;
    }
    const std::vector<ConditionalEffect>& effects_of(Does which) const {
        static const std::vector<ConditionalEffect> kNone;
        for (const auto& [does, list] : effects)
            if (does == which) return list;
        return kNone;
    }
};

struct EnchantmentEffects {
    u32 components = 0;                                       // the hooks that ask here
    std::vector<std::shared_ptr<const EnchantmentDoes>> all;  // by number; null: it does nothing
    // What a block does where the sulfur cube goes that has it in it (SulfurCubeArchetype.locationBasedEffects, as
    // `location_changed` of level one), by the number of its archetype; null: nothing. Empty where no pack says anything of one:
    // then the program's rows (gen::mobs::sulfur_cube::kPlaces) know it all.
    std::vector<std::shared_ptr<const EnchantmentDoes>> cubes;
    // The functions that run_function names, each once: a game looks them up when it takes a library over, and no hit asks for a
    // name. They are the same for as long as the server runs.
    std::vector<std::string> functions;

    const EnchantmentDoes* of(u32 enchantment) const { return enchantment < all.size() ? all[enchantment].get() : nullptr; }
};

// The same with these tags: itself, where none that it names holds anything else. A tag that is there no more is as it was.
std::shared_ptr<const EnchantmentEffects> with_tags(std::shared_ptr<const EnchantmentEffects> effects, const proto::Tags& tags,
                                                    Allowance* may);

// ---- a stack's enchantments, asked (EnchantmentHelper.runIterationOnItem): fn(what it does, its level) of each that has the
// component - in slot `slot` if one is given, of those that are for it. In the order the stack has them, which is by number;
// vanilla's is that of a map by identity.
inline constexpr u32 kAnySlot = ~0u;
template <class F>
void each_that_does(const EnchantmentEffects& all, const item::ItemStack& stack, Does which, u32 slot, F&& fn) {
    if (!stack.enchanted() || stack.empty()) return;
    const auto its = item::patches().find(stack.patch(), item::component::kEnchantments);
    proto::Reader in(its.value);
    for (u32 n = in.varint(); n > 0 && in.ok; --n) {
        const u32 number = in.varint();
        const i32 level = static_cast<i32>(in.varint());
        const EnchantmentDoes* const does = all.of(number);
        if (!does || !(does->has & does_bit(which)) || !in.ok) continue;
        if (slot != kAnySlot && !item::enchantment_matches_slot(number, slot)) continue;
        if constexpr (requires { fn(*does, level, number); })
            fn(*does, level, number);
        else
            fn(*does, level);
    }
}

// Enchantment.applyEffects over a value: each effect of `which` whose requirements hold in a context of its level.
void modify(const EnchantmentDoes& does, Does which, i32 level, LootContext& ctx, const Draws& draws, float& value);

}  // namespace server::packs
