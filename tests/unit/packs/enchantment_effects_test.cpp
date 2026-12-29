// SPDX-License-Identifier: GPL-3.0-or-later
// What an enchantment does, read out of its file (server/packs/read/enchantment_effects.cpp) and put together by the hook that
// asks (server/packs/enchantment_effects.cpp), and the damage types (read/damage_types.cpp).
//
// The oracle asks twice, and the second question is the harder one: of the jar's forty-three the general evaluator has to say, at
// every level, what the rows say that a hit walks without a pack - and those were made by another program from the same files.
//
// What no file of the jar's says, with a pack for each below: `exponential`, `all_of` over values, `equipment_drops` for a
// victim, `mob_experience`; `replace_block`, `set_block_properties`, `run_function`; `explode` with a damage type, an offset, a
// set of blocks by its names; `clamped`, `exponent` and `lookup` within one another; an effect that is written twice.
#include <gtest/gtest.h>

#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include "../loot_world.hpp"
#include "item/ammo.hpp"
#include "item/combat.hpp"
#include "item/tool.hpp"
#include "numbers.hpp"
#include "oracle.hpp"
#include "proto/varint.hpp"
#include "server/packs/enchantment_effects.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/readers.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_MINING_HPP

namespace {

namespace gen = proto::gen;
namespace combat = proto::gen::combat;
namespace damage = proto::gen::damage;
namespace reg = proto::reg;
namespace packs = server::packs;
using item::ItemStack;
using pack_numbers::PackNumbers;
using pack_numbers::Strings;
using packs::EntityEffect;

constexpr i32 kLevels[] = {1, 2, 3, 4, 5, 9, 255};

ItemStack enchanted(u32 item, std::initializer_list<std::pair<u32, i32>> all) {
    u8 value[64];
    u8* p = proto::put_varint(value, static_cast<u32>(all.size()));
    for (const auto& [enchantment, level] : all)
        p = proto::put_varint(proto::put_varint(p, enchantment), static_cast<u32>(level));
    item::PatchBuilder patch;
    patch.set(item::component::kEnchantments, {value, static_cast<usize>(p - value)});
    item::PatchId id = 0;
    EXPECT_EQ(patch.build(id), item::Verdict::kOk);
    return ItemStack(item, 1, id);
}

// Floats that a list says, and what it draws of them (packs::Draws).
struct Drawn {
    std::vector<float> floats;
    usize at = 0;
    float next() { return floats.empty() ? 0.5f : floats[at++ % floats.size()]; }
    packs::Draws draws() {
        return {this, [](void*, i32) { return 0; }, [](void* d) { return static_cast<Drawn*>(d)->next(); },
                [](void*) { return 0.0; }};
    }
};

// What is read of the jar's files.
struct OfTheJar : testing::Test {
    oracle::Jar jar;
    packs::Once made;
    std::shared_ptr<const packs::EnchantmentEffects> effects;
    void SetUp() override {
        packs::read_enchantments(jar.reading(), made);
        effects = made.start.effects;
        ASSERT_TRUE(effects);
        ASSERT_EQ(effects->all.size(), reg::enchantment::kCount);
    }
};

// The hook of `which`, as the game puts it together: every enchantment of the stack that has it, each in a context of its level.
float hook(const packs::EnchantmentEffects& all, const ItemStack& stack, packs::Does which, server::LootContext& ctx,
           Drawn& drawn, float value, u32 slot = packs::kAnySlot) {
    const packs::Draws draws = drawn.draws();
    packs::each_that_does(all, stack, which, slot, [&](const packs::EnchantmentDoes& does, i32 level) {
        ctx.enchantment_level = level;
        packs::modify(does, which, level, ctx, draws, value);
    });
    return value;
}

// A victim, whoever hit it, and what did.
struct Fight {
    LootWorld world;
    Script script;
    server::LootContext ctx{world, script.draws()};
    entity::DamageSource source;
    Fight(u32 victim, u32 attacker, u32 direct, u32 type = damage::kPlayerAttack) {
        world.all[1].type = victim, world.all[1].flags.living = true;
        world.all[2].type = attacker, world.all[2].flags.living = true;
        world.all[3].type = direct;
        source.type = type, source.cause = 2, source.direct = 3;
        ctx.of(server::LootTarget::kThis) = 1, ctx.of(server::LootTarget::kAttacker) = 2;
        ctx.of(server::LootTarget::kDirectAttacker) = 3;
        ctx.has_origin = true, ctx.damage = &source;
    }
};

}  // namespace

// ---------------------------------------------------------------------------- the oracle

TEST_F(OfTheJar, WhatEachHasIsTheProgramsRow) {
    EXPECT_TRUE(oracle::same_rows(made.rows.made_for(combat::kDoes), std::span(combat::jar::kDoes), reg::enchantment::kNames));
    for (u32 e = 0; e < reg::enchantment::kCount; ++e)
        EXPECT_EQ(effects->all[e] ? effects->all[e]->has : 0, combat::jar::kDoes[e]) << reg::enchantment::kNames[e];
    EXPECT_EQ(effects->components, 0u);  // (none of them is a pack's: every hook asks the rows)
}

TEST_F(OfTheJar, AHitIsWorthWhatTheRowsSay) {
    namespace type = gen::entity_type;
    for (const u32 victim : {type::kPig, type::kZombie, type::kSpider, type::kCod, type::kPlayer}) {
        for (const u32 direct : {type::kPlayer, type::kArrow, type::kTrident}) {
            const item::Hit who{victim, type::kPlayer, direct};
            for (u32 e = 0; e < reg::enchantment::kCount; ++e) {
                for (const i32 level : kLevels) {
                    const ItemStack stack = enchanted(gen::item::kDiamondSword, {{e, level}});
                    Fight f(victim, type::kPlayer, direct);
                    Drawn drawn;
                    const auto same = [&](packs::Does which, float rows, float begin) {
                        EXPECT_EQ(hook(*effects, stack, which, f.ctx, drawn, begin), rows)
                            << reg::enchantment::kNames[e] << " " << level << ", " << combat::kDoesNames[which];
                    };
                    same(combat::kDoesDamage, item::enchanted_damage(stack, who, 7.0f), 7.0f);
                    same(combat::kDoesKnockback, item::enchanted_knockback(stack, who, 0.5f), 0.5f);
                    same(combat::kDoesSmashDamagePerFallenBlock, item::enchanted_smash(stack, who, 0.0f), 0.0f);
                    same(combat::kDoesArmorEffectiveness, item::enchanted_armor_effectiveness(stack, who, 0.75f), 0.75f);
                }
            }
        }
    }
}

TEST_F(OfTheJar, ArmorKeepsOffWhatTheRowsSay) {
    for (u32 type = 0; type < damage::kCount; ++type) {
        const u64 tags = damage::jar::kTypes[type].tags;
        for (u32 e = 0; e < reg::enchantment::kCount; ++e)
            for (const i32 at : kLevels) {
                const ItemStack piece = enchanted(gen::item::kDiamondBoots, {{e, at}});
                Fight f(gen::entity_type::kPig, gen::entity_type::kPlayer, gen::entity_type::kPlayer, type);
                Drawn drawn;
                for (u32 slot = 0; slot < item::equip::kCount; ++slot) {
                    EXPECT_EQ(hook(*effects, piece, combat::kDoesDamageProtection, f.ctx, drawn, 0.0f, slot),
                              item::damage_protection(piece, slot, tags, 0.0f))
                        << reg::enchantment::kNames[e] << " against " << damage::jar::kTypes[type].name << " in " << slot;
                    bool immune = false;
                    packs::each_that_does(*effects, piece, combat::kDoesDamageImmunity, slot,
                                          [&](const packs::EnchantmentDoes& does, i32 level) {
                                              f.ctx.enchantment_level = level;
                                              for (const auto& v : does.values_of(combat::kDoesDamageImmunity))
                                                  immune |= v.needs.hold(f.ctx);
                                          });
                    EXPECT_EQ(immune, item::damage_immunity(piece, slot, tags)) << reg::enchantment::kNames[e];
                }
            }
    }
}

TEST_F(OfTheJar, AWeaponShootsAsTheRowsSay) {
    for (u32 e = 0; e < reg::enchantment::kCount; ++e) {
        for (const i32 level : kLevels) {
            const ItemStack bow = enchanted(gen::item::kBow, {{e, level}});
            Fight f(gen::entity_type::kPlayer, gen::entity_type::kPlayer, gen::entity_type::kPlayer);
            Drawn drawn;
            const auto of = [&](packs::Does which, float begin) { return hook(*effects, bow, which, f.ctx, drawn, begin); };
            const std::string name = std::string(reg::enchantment::kNames[e]) + " " + std::to_string(level);
            EXPECT_EQ(std::max(0, static_cast<i32>(of(combat::kDoesProjectileCount, 1.0f))), item::projectile_count(bow, 1))
                << name;
            EXPECT_EQ(std::max(0.0f, of(combat::kDoesProjectileSpread, 0.0f)), item::projectile_spread(bow, 0.0f)) << name;
            EXPECT_EQ(static_cast<i32>(of(combat::kDoesProjectilePiercing, 0.0f)), item::piercing_count(bow)) << name;
            EXPECT_EQ(static_cast<i32>(std::max(0.0f, of(combat::kDoesCrossbowChargeTime, 1.25f)) * 20.0f),
                      item::crossbow_charge_ticks(bow))
                << name;
            EXPECT_EQ(std::clamp(static_cast<i32>(of(combat::kDoesTridentReturnAcceleration, 0.0f)), 0, 127),
                      item::trident_loyalty(bow))
                << name;
            EXPECT_EQ(of(combat::kDoesTridentSpinAttackStrength, 0.0f), item::trident_spin_strength(bow)) << name;
            EXPECT_EQ(static_cast<i32>(of(combat::kDoesFishingTimeReduction, 0.0f) * 20.0f), item::fishing_lure_ticks(bow))
                << name;
            EXPECT_EQ(static_cast<i32>(of(combat::kDoesFishingLuckBonus, 0.0f)), item::fishing_luck(bow)) << name;
            for (const u32 ammo : {gen::item::kArrow, gen::item::kTippedArrow}) {
                const ItemStack shot(ammo, 1);
                f.ctx.tool = &shot;
                EXPECT_EQ(static_cast<i32>(of(combat::kDoesAmmoUse, 1.0f)), item::ammo_use(bow, shot, 1)) << name;
            }
        }
    }
}

// What wears, of a tool and of armor, by the same draws; what a block and an orb are worth to it.
TEST_F(OfTheJar, AToolWearsAsTheRowsSay) {
    for (const u32 what : {gen::item::kDiamondPickaxe, gen::item::kDiamondChestplate, gen::item::kElytra}) {
        for (u32 e = 0; e < reg::enchantment::kCount; ++e) {
            for (const i32 level : kLevels) {
                const ItemStack tool = enchanted(what, {{e, level}});
                Fight f(gen::entity_type::kPlayer, gen::entity_type::kPlayer, gen::entity_type::kPlayer);
                f.ctx.tool = &tool;
                Drawn one{{0.1f, 0.6f, 0.9f, 0.45f, 0.3f}}, other = one;
                EXPECT_EQ(static_cast<i32>(hook(*effects, tool, combat::kDoesItemDamage, f.ctx, one, 40.0f)),
                          item::wear_after_enchantments(
                              tool, 40, [](void* d) { return static_cast<Drawn*>(d)->next(); }, &other))
                    << reg::enchantment::kNames[e] << " " << level << " on " << what;
                EXPECT_EQ(one.at, other.at) << "as many draws";
                EXPECT_EQ(static_cast<i32>(hook(*effects, tool, combat::kDoesBlockExperience, f.ctx, one, 7.0f)),
                          item::block_experience(tool, 7));
                EXPECT_EQ(static_cast<i32>(hook(*effects, tool, combat::kDoesRepairWithXp, f.ctx, one, 7.0f)),
                          item::durability_from_xp(tool, 7));
            }
        }
    }
}

TEST_F(OfTheJar, GivesTheAttributesOfTheRows) {
    for (u32 e = 0; e < reg::enchantment::kCount; ++e) {
        for (const i32 level : kLevels) {
            const ItemStack stack = enchanted(gen::item::kDiamondBoots, {{e, level}});
            for (u32 slot = 0; slot < item::equip::kCount; ++slot) {
                std::vector<item::Given> rows;
                item::enchantment_modifiers(stack, slot, rows);
                usize n = 0;
                packs::each_that_does(*effects, stack, combat::kDoesAttributes, slot,
                                      [&](const packs::EnchantmentDoes& does, i32 lv) {
                                          for (const packs::GivenAttribute& a : does.attributes) {
                                              ASSERT_LT(n, rows.size()) << reg::enchantment::kNames[e];
                                              EXPECT_EQ(a.id + "/" + std::string(gen::mining::kSlotNames[slot]), rows[n].id);
                                              EXPECT_EQ(a.attribute, rows[n].attribute);
                                              EXPECT_EQ(static_cast<double>(a.amount.at(lv)), rows[n].amount);
                                              EXPECT_EQ(a.operation, rows[n].operation);
                                              ++n;
                                          }
                                      });
                EXPECT_EQ(n, rows.size()) << reg::enchantment::kNames[e] << " in " << slot;
            }
        }
    }
}

// The effects themselves, as they are read: of each of the jar's that has one, what it is.
TEST_F(OfTheJar, TheEffectsAreWhatTheFilesSay) {
    const auto only = [&](u32 enchantment, packs::Does which) -> const packs::ConditionalEffect& {
        const auto& list = effects->all[enchantment]->effects_of(which);
        EXPECT_EQ(list.size(), 1u);
        return list.front();
    };
    namespace en = reg::enchantment;
    const packs::ConditionalEffect& thorns = only(en::kThorns, combat::kDoesPostAttack);
    EXPECT_EQ(thorns.enchanted, packs::Target::kVictim);
    EXPECT_EQ(thorns.affected, packs::Target::kAttacker);
    ASSERT_EQ(thorns.effect.kind, EntityEffect::kAllOf);
    ASSERT_EQ(thorns.effect.terms.size(), 2u);
    EXPECT_EQ(thorns.effect.terms[0].kind, EntityEffect::kDamageEntity);
    EXPECT_EQ(thorns.effect.terms[0].damage_type, u32{damage::kThorns});
    EXPECT_EQ(thorns.effect.terms[0].values[1].at(9), 5.0f);
    EXPECT_EQ(thorns.effect.terms[1].kind, EntityEffect::kChangeItemDamage);
    // Its chance is a number by the level of the enchantment: fifteen hundredths a level.
    for (const auto& [level, draw, holds] :
         {std::tuple{1, 0.14f, true}, {1, 0.16f, false}, {3, 0.44f, true}, {3, 0.46f, false}}) {
        LootWorld world;
        Script script{{}, {draw}};
        server::LootContext ctx{world, script.draws()};
        ctx.enchantment_level = level;
        EXPECT_EQ(thorns.needs.hold(ctx), holds) << level << " at " << draw;
    }
    const packs::ConditionalEffect& burst = only(en::kWindBurst, combat::kDoesPostAttack);
    ASSERT_EQ(burst.effect.kind, EntityEffect::kExplode);
    const packs::Explosion& wind = *burst.effect.explosion;
    EXPECT_EQ(wind.blocks, packs::Explosion::kTrigger);
    EXPECT_EQ(wind.damage_type, packs::Numbers::kNone);
    EXPECT_TRUE(wind.has_immune);
    EXPECT_EQ(wind.radius.at(1), 3.5f);
    for (const i32 level : {1, 2, 3, 4, 9})
        EXPECT_EQ(wind.knockback.front().at(level), level <= 3 ? combat::kExplodes[0].knockback[level - 1]
                                                               : item::level_value(combat::kExplodes[0].knockback_else, level));
    const packs::ConditionalEffect& lunge = only(en::kLunge, combat::kDoesPostPiercingAttack);
    ASSERT_EQ(lunge.effect.terms.size(), 4u);
    EXPECT_EQ(lunge.effect.terms[2].kind, EntityEffect::kApplyImpulse);
    EXPECT_EQ(lunge.effect.terms[2].direction[2], 1.0);
    EXPECT_EQ(lunge.effect.terms[3].sounds.size(), 3u);
    const packs::ConditionalEffect& walker = only(en::kFrostWalker, combat::kDoesLocationChanged);
    ASSERT_EQ(walker.effect.kind, EntityEffect::kReplaceDisk);
    EXPECT_EQ(walker.effect.offset[1], -1);
    EXPECT_EQ(walker.effect.replaces->radius.at(255), 16.0f);
    EXPECT_EQ(walker.effect.event, static_cast<i32>(combat::kDisks[0].event));
    EXPECT_EQ(effects->all[en::kSoulSpeed]->effects_of(combat::kDoesLocationChanged).size(), 2u);
    EXPECT_EQ(effects->all[en::kSoulSpeed]->effects_of(combat::kDoesTick).size(), 2u);
    EXPECT_EQ(effects->all[en::kQuickCharge]->charging.size(), 3u);
    EXPECT_EQ(effects->all[en::kQuickCharge]->charging[1].start, combat::kChargeSounds[1].start);
    EXPECT_EQ(
        effects->all[en::kRiptide]->trident,
        (std::vector<u16>{combat::kTridentSounds[0].sound, combat::kTridentSounds[1].sound, combat::kTridentSounds[2].sound}));
}

TEST(PackDamageTypes, OfTheJarsFilesAreTheProgramsRows) {
    oracle::Jar jar;
    packs::Once made;
    packs::read_damage_types(jar.reading(), made);
    EXPECT_TRUE(oracle::same_rows(made.rows.made_for(damage::kTypes), std::span(damage::jar::kTypes), reg::damage_type::kNames));
}
TEST(PackDamageTypes, OfTheSameFilesInAPackAreTheSameRows) {
    oracle::Twice twice({"damage_type"});
    packs::Once made;
    packs::read_damage_types(twice.reading(), made);
    const std::span<const damage::Type> all = oracle::of_the_pack(made.rows.made_for(damage::kTypes));
    std::vector<damage::Type> rows(all.begin(), all.end());
    ASSERT_EQ(rows.size(), std::size(damage::jar::kTypes));
    for (usize i = 0; i < rows.size(); ++i) {
        EXPECT_EQ(rows[i].name, "x:" + std::string(damage::jar::kTypes[i].name.substr(10)));
        EXPECT_EQ(rows[i].tags, 0u);  // (what a tag says of it is a tag's to say)
        rows[i].name = damage::jar::kTypes[i].name, rows[i].tags = damage::jar::kTypes[i].tags;
    }
    EXPECT_TRUE(oracle::same_rows(std::span<const damage::Type>(rows), std::span(damage::jar::kTypes), reg::damage_type::kNames));
}

// ---------------------------------------------------------------------------- a pack's

namespace {

std::string enchantment(const std::string& effects) {
    return "{\"description\":\"E\",\"supported_items\":\"#swords\",\"weight\":1,\"max_level\":3,\"min_cost\":{\"base\":1,"
           "\"per_level_above_first\":0},\"max_cost\":{\"base\":1,\"per_level_above_first\":0},\"anvil_cost\":0,\"slots\":["
           "\"any\"],"
           "\"effects\":" +
           effects + "}";
}
std::string values(const std::string& which, const std::string& effect, const std::string& requirements = {}) {
    return enchantment("{\"" + which + "\":[{\"effect\":" + effect +
                       (requirements.empty() ? "" : ",\"requirements\":" + requirements) + "}]}");
}
std::string add(const std::string& by) { return "{\"type\":\"add\",\"value\":" + by + "}"; }

struct PackEffects : PackNumbers {
    std::unique_ptr<Run> now;
    std::unique_ptr<packs::Once> made;
    Strings wrong;
    std::string says;

    std::shared_ptr<const packs::EnchantmentEffects> read(const Strings& files, const std::string& filter = {}) {
        put("a", files, filter);
        now.reset();
        now = run({"a"});
        made = std::make_unique<packs::Once>();
        wrong.clear(), says.clear();
        const packs::Resources all = laid({"a"});
        const packs::Numbers numbers;
        packs::Problems problems(all);
        const packs::Compilation lines;
        const packs::Reading r{all, numbers, problems, lines};
        packs::read_damage_types(r, *made);
        packs::read_enchantments(r, *made);
        for (const auto& w : problems.all()) wrong.push_back(w.id), says += w.what + "\n";
        return made->start.effects;
    }
    // ...the one that they add to the jar's: x:e.
    std::shared_ptr<const packs::EnchantmentDoes> one(const std::string& what) {
        const auto all = read({"x/enchantment/e.json=" + what});
        EXPECT_EQ(wrong, Strings{}) << says;
        return all && all->all.size() > reg::enchantment::kCount ? all->all[reg::enchantment::kCount] : nullptr;
    }
    bool is_wrong(const std::string& what, const std::string& because) {
        read({"x/enchantment/e.json=" + what});
        return wrong == Strings{"x:e"} && says.find(because) != std::string::npos;
    }
};

}  // namespace

TEST_F(PackEffects, ItsHooksAreAskedAndNoOther) {
    const auto all =
        read({"x/enchantment/e.json=" + enchantment("{\"minecraft:damage\":[],\"tick\":[],\"prevent_armor_change\":{}}")});
    ASSERT_TRUE(all);
    EXPECT_EQ(all->components, packs::does_bit(combat::kDoesDamage) | packs::does_bit(combat::kDoesTick) |
                                   packs::does_bit(combat::kDoesPreventArmorChange));
    EXPECT_EQ(made->rows.made_for(combat::kDoes)[reg::enchantment::kCount], all->components);
    // One of the jar's in another's place: what the jar's had is asked as well, or its rows would go on.
    const auto other = read({"minecraft/enchantment/sharpness.json=" + values("knockback", add("2"))});
    EXPECT_EQ(other->components, packs::does_bit(combat::kDoesDamage) | packs::does_bit(combat::kDoesKnockback));
    EXPECT_EQ(made->rows.made_for(combat::kDoes)[reg::enchantment::kSharpness], packs::does_bit(combat::kDoesKnockback));
    // ...one that a filter has taken, and one whose file is wrong: they do nothing.
    const auto none = read({}, "enchantment/protection.json");
    EXPECT_EQ(none->components, packs::does_bit(combat::kDoesDamageProtection));
    EXPECT_FALSE(none->all[reg::enchantment::kProtection]);
    EXPECT_EQ(made->rows.made_for(combat::kDoes)[reg::enchantment::kProtection], 0u);
    const auto bad = read({"minecraft/enchantment/mending.json={}"});
    EXPECT_EQ(wrong, Strings{"minecraft:mending"});
    EXPECT_EQ(bad->components, packs::does_bit(combat::kDoesRepairWithXp));
}

TEST_F(PackEffects, EachKindOfValue) {
    const auto of = [&](const std::string& effect, i32 level, float value, std::vector<float> floats = {}) {
        const auto does = one(values("damage", effect));
        EXPECT_TRUE(does);
        LootWorld world;
        Script script;
        server::LootContext ctx{world, script.draws()};
        ctx.enchantment_level = level;
        Drawn drawn{std::move(floats)};
        if (does) packs::modify(*does, combat::kDoesDamage, level, ctx, drawn.draws(), value);
        return value;
    };
    EXPECT_EQ(of(add("2"), 3, 5.0f), 7.0f);
    EXPECT_EQ(of(add("{\"type\":\"linear\",\"base\":1,\"per_level_above_first\":0.5}"), 3, 5.0f), 7.0f);
    EXPECT_EQ(of("{\"type\":\"multiply\",\"factor\":{\"type\":\"levels_squared\",\"added\":1}}", 3, 5.0f), 50.0f);
    EXPECT_EQ(of("{\"type\":\"set\",\"value\":{\"type\":\"lookup\",\"values\":[4,8],\"fallback\":-1}}", 2, 5.0f), 8.0f);
    EXPECT_EQ(of("{\"type\":\"set\",\"value\":{\"type\":\"lookup\",\"values\":[4,8],\"fallback\":-1}}", 3, 5.0f), -1.0f);
    EXPECT_EQ(
        of("{\"type\":\"exponential\",\"base\":2,\"exponent\":{\"type\":\"linear\",\"base\":1,\"per_level_above_first\":1}}", 3,
           5.0f),
        40.0f);
    EXPECT_EQ(of("{\"type\":\"set\",\"value\":{\"type\":\"exponent\",\"base\":3,\"power\":2}}", 1, 5.0f), 9.0f);
    EXPECT_EQ(
        of("{\"type\":\"set\",\"value\":{\"type\":\"clamped\",\"value\":{\"type\":\"levels_squared\",\"added\":0},\"min\":2,"
           "\"max\":6}}",
           3, 5.0f),
        6.0f);
    EXPECT_EQ(of("{\"type\":\"set\",\"value\":{\"type\":\"fraction\",\"numerator\":1,\"denominator\":0}}", 1, 5.0f), 0.0f);
    EXPECT_EQ(of("{\"type\":\"all_of\",\"effects\":[" + add("1") + ",{\"type\":\"multiply\",\"factor\":2}," + add("-3") + "]}", 1,
                 5.0f),
              9.0f);
    // One draw a point: those under a quarter are let off.
    EXPECT_EQ(of("{\"type\":\"remove_binomial\",\"chance\":0.25}", 1, 4.0f, {0.2f, 0.3f, 0.1f, 0.25f}), 2.0f);
}

// A value that would be drawn for as long as an int is comes to an end, and what is no number does no harm on its way.
TEST_F(PackEffects, AValueHasAnEnd) {
    const auto does = one(values("item_damage", "{\"type\":\"remove_binomial\",\"chance\":0}"));
    ASSERT_TRUE(does);
    LootWorld world;
    world.own.left = 1000;
    Script script;
    server::LootContext ctx{world, script.draws()};
    Drawn drawn;
    float value = 2.0e9f;
    packs::modify(*does, combat::kDoesItemDamage, 1, ctx, drawn.draws(), value);
    EXPECT_EQ(value, 2.0e9f);
    EXPECT_TRUE(ctx.spent());
    EXPECT_LE(drawn.at, 2000u);
    const auto none = one(values("damage", "{\"type\":\"set\",\"value\":{\"type\":\"exponent\",\"base\":-1,\"power\":0.5}}"));
    LootWorld other;
    server::LootContext again{other, script.draws()};
    packs::modify(*none, combat::kDoesDamage, 1, again, drawn.draws(), value);
    EXPECT_TRUE(std::isnan(value));  // (what becomes of it is the hook's: Game::Enchants::of_damage)
}

TEST_F(PackEffects, EachKindOfEffect) {
    const std::string sound = "\"minecraft:entity.pig.ambient\"", particle = "{\"type\":\"minecraft:flame\"}";
    const std::string effects[] = {
        "{\"type\":\"apply_mob_effect\",\"to_apply\":[\"poison\",\"wither\"],\"min_duration\":1,\"max_duration\":2,\"min_"
        "amplifier\":0,"
        "\"max_amplifier\":3}",
        "{\"type\":\"change_item_damage\",\"amount\":2}",
        "{\"type\":\"damage_entity\",\"min_damage\":1,\"max_damage\":2,\"damage_type\":\"x:mine\"}",
        "{\"type\":\"explode\",\"attribute_to_user\":true,\"damage_type\":\"explosion\",\"knockback_multiplier\":2,\"immune_"
        "blocks\":"
        "[\"stone\"],\"offset\":[0,1.5,0],\"radius\":2,\"create_fire\":true,\"block_interaction\":\"block\",\"small_particle\":" +
            particle + ",\"large_particle\":" + particle + ",\"block_particles\":[{\"weight\":3,\"particle\":" + particle +
            ",\"speed\":0.5}],\"sound\":" + sound + "}",
        "{\"type\":\"ignite\",\"duration\":4}",
        "{\"type\":\"apply_impulse\",\"direction\":[0,0,1],\"coordinate_scale\":[1,0,1],\"magnitude\":2}",
        "{\"type\":\"apply_exhaustion\",\"amount\":4}",
        "{\"type\":\"play_sound\",\"sound\":[" + sound +
            ",{\"sound_id\":\"x:own\",\"range\":20}],\"volume\":1,\"pitch\":{\"type\":"
            "\"uniform\",\"min_inclusive\":0.5,\"max_exclusive\":1.5}}",
        "{\"type\":\"replace_block\",\"offset\":[0,-1,0],\"predicate\":{\"type\":\"matching_blocks\",\"blocks\":\"stone\"},"
        "\"block_state\":{\"type\":\"simple\",\"state\":{\"id\":\"dirt\"}},\"trigger_game_event\":\"block_place\"}",
        "{\"type\":\"replace_disk\",\"radius\":3,\"height\":1,\"block_state\":{\"type\":\"simple\",\"state\":{\"id\":\"dirt\"}}}",
        "{\"type\":\"run_function\",\"function\":\"x:f\"}",
        "{\"type\":\"set_block_properties\",\"properties\":{\"lit\":\"true\"},\"offset\":[1,0,0]}",
        "{\"type\":\"spawn_particles\",\"particle\":" + particle +
            ",\"horizontal_position\":{\"type\":\"in_bounding_box\",\"scale\":2},\"vertical_position\":{\"type\":\"entity_"
            "position\","
            "\"offset\":0.5},\"horizontal_velocity\":{\"movement_scale\":-0.5},\"vertical_velocity\":{\"base\":0.1},\"speed\":1}",
        "{\"type\":\"summon_entity\",\"entity\":\"pig\",\"join_team\":true}",
        "{\"type\":\"all_of\",\"effects\":[{\"type\":\"ignite\",\"duration\":1},{\"type\":\"run_function\",\"function\":\"x:f\"}]"
        "}",
    };
    std::string list,
        attribute = "{\"type\":\"attribute\",\"id\":\"x:a\",\"attribute\":\"armor\",\"amount\":2,\"operation\":\"add_value\"}";
    for (const std::string& e : effects) list += (list.empty() ? "" : ",") + ("{\"effect\":" + e + "}");
    const std::string damage_type =
        "x/damage_type/mine.json={\"message_id\":\"mine\",\"scaling\":\"never\",\"exhaustion\":0.5,"
        "\"effects\":\"freezing\",\"death_message_type\":\"fall_variants\"}";
    const auto all = read({"x/enchantment/e.json=" + enchantment("{\"tick\":[" + list + "],\"location_changed\":[" + list +
                                                                 ",{\"effect\":" + attribute + "}]}"),
                           damage_type});
    ASSERT_EQ(wrong, Strings{}) << says;
    const packs::EnchantmentDoes& does = *all->all[reg::enchantment::kCount];
    EXPECT_EQ(all->functions, Strings{"x:f"});
    using E = EntityEffect;
    constexpr E::Kind kKinds[] = {
        E::kApplyMobEffect, E::kChangeItemDamage,   E::kDamageEntity,   E::kExplode,      E::kIgnite,
        E::kApplyImpulse,   E::kApplyExhaustion,    E::kPlaySound,      E::kReplaceBlock, E::kReplaceDisk,
        E::kRunFunction,    E::kSetBlockProperties, E::kSpawnParticles, E::kSummonEntity, E::kAllOf};
    const auto& tick = does.effects_of(combat::kDoesTick);
    ASSERT_EQ(tick.size(), std::size(kKinds));
    for (usize i = 0; i < tick.size(); ++i) EXPECT_EQ(tick[i].effect.kind, kKinds[i]) << i;
    ASSERT_EQ(does.effects_of(combat::kDoesLocationChanged).size(), std::size(kKinds) + 1);
    const E& gives = does.effects_of(combat::kDoesLocationChanged).back().effect;
    EXPECT_EQ(gives.kind, E::kAttribute);
    EXPECT_EQ(gives.id, "x:a");
    EXPECT_EQ(tick[0].effect.set.members, (std::vector<u16>{gen::effect::kPoison, gen::effect::kWither}));
    EXPECT_EQ(tick[2].effect.damage_type, u32{damage::kCount});
    const packs::Explosion& blast = *tick[3].effect.explosion;
    EXPECT_TRUE(blast.attribute_to_user && blast.create_fire && blast.has_immune);
    EXPECT_EQ(blast.damage_type, u32{damage::kExplosion});
    EXPECT_EQ(blast.offset[1], 1.5);
    EXPECT_EQ(blast.clouds.size(), 1u);
    EXPECT_EQ(blast.clouds[0].weight, 3u);
    EXPECT_EQ(blast.clouds[0].speed, 0.5f);
    EXPECT_EQ(blast.clouds[0].scaling, 1.0f);
    EXPECT_FALSE(blast.small_particle.empty());
    EXPECT_EQ(tick[7].effect.sounds.size(), 2u);
    EXPECT_GE(tick[7].effect.sounds[1], proto::kFirstWrittenSound);
    EXPECT_EQ(tick[8].effect.offset[1], -1);
    EXPECT_GE(tick[8].effect.event, 0);
    EXPECT_LT(tick[9].effect.event, 0);
    EXPECT_EQ(tick[11].effect.properties, (std::vector<std::pair<std::string, std::string>>{{"lit", "true"}}));
    const packs::Particles& p = *tick[12].effect.particles;
    EXPECT_TRUE(p.across.in_box && !p.up.in_box);
    EXPECT_EQ(p.across.scale, 2.0f);
    EXPECT_EQ(p.along.movement_scale, -0.5f);
    EXPECT_EQ(p.rising.base.v[0], 0.1f);
    const damage::Type& mine = made->rows.made_for(damage::kTypes)[damage::kCount];
    EXPECT_EQ(mine.name, "x:mine");
    EXPECT_EQ(mine.message_id, "mine");
    EXPECT_EQ(mine.scaling, damage::kScalingNever);
    EXPECT_EQ(mine.effects, damage::kEffectFreezing);
    EXPECT_EQ(mine.death_message, damage::kMessageFallVariants);
    EXPECT_EQ(mine.exhaustion, 0.5f);
}

// Effects are told apart by what they say, where one of them is at work or not: the second of two that say the same is the first.
TEST_F(PackEffects, TwoThatSayTheSameAreOne) {
    const std::string a = "{\"effect\":{\"type\":\"ignite\",\"duration\":1}",
                      b = "{\"effect\":{\"type\":\"ignite\",\"duration\":2}";
    const std::string rain = ",\"requirements\":{\"type\":\"weather_check\",\"raining\":true}";
    const auto does = one(enchantment("{\"location_changed\":[" + a + "}," + b + "}," + a + rain + "}]}"));
    const auto& list = does->effects_of(combat::kDoesLocationChanged);
    ASSERT_EQ(list.size(), 3u);
    EXPECT_EQ(list[0].same_as, 0);
    EXPECT_EQ(list[1].same_as, 1);
    EXPECT_EQ(list[2].same_as, 0);
}

TEST_F(PackEffects, WhatIsWrong) {
    EXPECT_TRUE(is_wrong(enchantment("{\"minecraft:nonsense\":[]}"), "nonsense")) << says;
    EXPECT_TRUE(is_wrong(enchantment("{\"damage\":{}}"), "Not a json array")) << says;
    EXPECT_TRUE(is_wrong(enchantment("{\"damage\":[{}]}"), "effect")) << says;
    EXPECT_TRUE(is_wrong(values("damage", "{\"type\":\"halve\"}"), "enchantment_value_effect_type")) << says;
    EXPECT_TRUE(is_wrong(values("damage", "{\"type\":\"add\"}"), "value")) << says;
    EXPECT_TRUE(is_wrong(values("damage", add("\"5\"")), "level")) << says;
    EXPECT_TRUE(is_wrong(values("damage", add("{\"type\":\"clamped\",\"value\":1,\"min\":3,\"max\":3}")), "Max")) << says;
    // An attribute comes and goes with a place, and is no effect of a tick.
    const std::string attribute =
        "{\"type\":\"attribute\",\"id\":\"x:a\",\"attribute\":\"armor\",\"amount\":2,\"operation\":\"add_value\"}";
    EXPECT_TRUE(is_wrong(values("tick", attribute), "enchantment_entity_effect_type")) << says;
    // A predicate of a file is not there yet, and a context has what it has: a number that asks for more is wrong. (A condition
    // that does is only never so, as of 26.4: OneThatIsNeverSo.)
    EXPECT_TRUE(is_wrong(values("damage", add("1"), "\"x:mine\""), "Registry does not exist")) << says;
    EXPECT_TRUE(is_wrong(values("damage", add("1"),
                                "{\"type\":\"int_value_check\",\"value\":{\"type\":\"score\",\"target\":\"attacking_player\","
                                "\"score\":\"a\"},\"range\":1}"),
                         "last_damage_player"))
        << says;
    EXPECT_TRUE(is_wrong(values("damage", add("1"), "{\"type\":\"inverted\",\"term\":\"x:mine\"}"), "Registry does not exist"))
        << says;
    EXPECT_TRUE(is_wrong(enchantment("{\"equipment_drops\":[{\"enchanted\":\"damaging_entity\",\"effect\":" + add("1") + "}]}"),
                         "damaging_entity"))
        << says;
    EXPECT_TRUE(is_wrong(values("tick", "{\"type\":\"play_sound\",\"sound\":\"x:a\",\"volume\":11,\"pitch\":1}"), "x:a")) << says;
    EXPECT_TRUE(is_wrong(values("tick", "{\"type\":\"play_sound\",\"sound\":\"entity.pig.ambient\",\"volume\":11,\"pitch\":1}"),
                         "too high"))
        << says;
    EXPECT_TRUE(
        is_wrong(values("tick",
                        "{\"type\":\"spawn_particles\",\"particle\":{\"type\":\"flame\"},\"horizontal_position\":{\"type\":"
                        "\"entity_position\",\"scale\":2},\"vertical_position\":{\"type\":\"entity_position\"},"
                        "\"horizontal_velocity\":{},\"vertical_velocity\":{}}"),
                 "Cannot scale"))
        << says;
    std::string deep = "{\"type\":\"ignite\",\"duration\":1}";
    for (u32 i = 0; i < 80; ++i) deep = "{\"type\":\"all_of\",\"effects\":[" + deep + "]}";
    EXPECT_TRUE(is_wrong(values("tick", deep), "deeper")) << says;
    read({"x/damage_type/a.json={\"message_id\":\"a\",\"scaling\":\"sometimes\",\"exhaustion\":0}",
          "x/damage_type/b.json={\"scaling\":\"never\",\"exhaustion\":0}"});
    EXPECT_EQ(wrong, (Strings{"x:a", "x:b"}));
}

// Conditions that ask for what their context has not: read, and nobody's (LootItemCondition.ContextUser.constantValue).
TEST_F(PackEffects, OneThatIsNeverSo) {
    for (const auto& [which, effect, never] :
         {std::tuple{"item_damage", add("1"), "{\"type\":\"location_check\"}"},
          {"tick", std::string("{\"type\":\"ignite\",\"duration\":1}"), "{\"type\":\"match_tool\"}"},
          {"damage", add("1"), "{\"type\":\"killed_by_player\"}"},
          {"damage", add("1"), "{\"type\":\"enchantment_active_check\",\"active\":true}"}})
        EXPECT_NE(one(values(which, effect, never)), nullptr) << which << never << says;
    // ...and asked of a stack alone (ENCHANTED_ITEM: the tool and the level) each says no, and its contrary yes.
    const auto worth = [&](const std::string& condition) {
        const auto does = one(values("item_damage", add("1"), condition));
        EXPECT_TRUE(does) << condition << says;
        LootWorld world;
        Script script;
        server::LootContext ctx{world, script.draws()};
        const ItemStack sword(gen::item::kIronSword, 1);
        ctx.tool = &sword, ctx.enchantment_level = 1;
        Drawn drawn;
        float value = 5.0f;
        if (does) packs::modify(*does, combat::kDoesItemDamage, 1, ctx, drawn.draws(), value);
        return value;
    };
    EXPECT_EQ(worth("{\"type\":\"match_tool\"}"), 6.0f);
    for (const std::string never :
         {"{\"type\":\"location_check\"}", "{\"type\":\"killed_by_player\"}", "{\"type\":\"match_block\"}",
          "{\"type\":\"enchantment_active_check\",\"active\":true}", "{\"type\":\"enchantment_active_check\",\"active\":false}",
          "{\"type\":\"damage_source_properties\",\"predicate\":{}}",
          "{\"type\":\"entity_scores\",\"entity\":\"this\",\"scores\":{}}",
          "{\"type\":\"entity_properties\",\"entity\":\"attacker\",\"predicate\":{\"entity_type\":\"#minecraft:undead\"}}"}) {
        EXPECT_EQ(worth(never), 5.0f) << never;
        EXPECT_EQ(worth("{\"type\":\"inverted\",\"term\":" + never + "}"), 6.0f) << never;
    }
}

// What it asks follows the tags of a `/reload`; what no tag of its is about stays the same object.
TEST_F(PackEffects, ATagThatChangesIsFollowed) {
    const std::string undead =
        "{\"type\":\"entity_properties\",\"entity\":\"this\",\"predicate\":{\"entity_type\":\"#minecraft:undead\"}}";
    const auto all = read(
        {"x/enchantment/e.json=" + values("damage", add("1"), undead), "x/enchantment/f.json=" + values("damage", add("1"))});
    ASSERT_EQ(wrong, Strings{}) << says;
    EXPECT_EQ(packs::with_tags(all, proto::Tags::of_the_jar(), nullptr), all);
    const auto worth = [](const packs::EnchantmentEffects& e, u32 victim) {
        Fight f(victim, gen::entity_type::kPlayer, gen::entity_type::kPlayer);
        Drawn drawn;
        f.ctx.enchantment_level = 1;
        float value = 0.0f;
        packs::modify(*e.all[reg::enchantment::kCount], combat::kDoesDamage, 1, f.ctx, drawn.draws(), value);
        return value;
    };
    EXPECT_EQ(worth(*all, gen::entity_type::kZombie), 1.0f);
    EXPECT_EQ(worth(*all, gen::entity_type::kPig), 0.0f);
    std::vector<proto::Tags::Registry> with;
    for (const proto::Tags::Registry& r : proto::Tags::of_the_jar().all()) {
        with.push_back(r);
        if (r.key == "minecraft:entity_type")
            for (proto::Tags::Tag& t : with.back().tags)
                if (t.name == "minecraft:undead") t.members = {gen::entity_type::kPig};
    }
    const proto::Tags pigs(std::move(with));
    const auto of_pigs = packs::with_tags(all, pigs, nullptr);
    ASSERT_NE(of_pigs, all);
    EXPECT_EQ(worth(*of_pigs, gen::entity_type::kZombie), 0.0f);
    EXPECT_EQ(worth(*of_pigs, gen::entity_type::kPig), 1.0f);
    EXPECT_EQ(of_pigs->all[reg::enchantment::kCount + 1], all->all[reg::enchantment::kCount + 1]);
}
