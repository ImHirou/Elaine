// SPDX-License-Identifier: GPL-3.0-or-later
// What a hit takes (entity/damage.hpp), held to what a vanilla 26.3 server answered when it was
// asked (tools/vanilla/command_probe.py, section damage: `/damage` and `/data get ... Health`),
// and the generated tables it reads to the jar's data.
#include <gtest/gtest.h>

#include <cmath>
#include <limits>

#include "entity/damage.hpp"

#include PROTO_GEN_ENTITIES_HPP

using namespace entity;
namespace et = proto::gen::entity_type;

namespace {
// LivingEntity.baseTick, of the cooldown: one tick.
void tick(Vitals& v) {
    if (v.hurt_time > 0) --v.hurt_time;
    if (v.cooldown > 0) --v.cooldown;
}
}  // namespace

// A pig of ten: 3 off, then - a tick apart - 1, 2.5 and 2. The first of those is a hit; the
// second, within ten ticks of it, takes the 1.5 it is harder by and tells nobody; the third, no
// harder than the 2.5 before it, is none. The server said: 7, then 4.5.
TEST(Damage, WithinTenTicksAHitTakesWhatItAdds) {
    Vitals v;
    float health = 10.0f;
    const auto hit = [&](float damage) {
        const Taken t = take_hit(v, damage, false);
        if (t.hit != Hit::kNone) health -= t.amount;
        return t.hit;
    };
    EXPECT_EQ(hit(3.0f), Hit::kFull);
    EXPECT_EQ(v.cooldown, 20);
    EXPECT_EQ(v.hurt_time, 10);
    tick(v), tick(v);
    EXPECT_EQ(v.hurt_time, 8) << "what `/data get ... HurtTime` said two ticks on";
    EXPECT_EQ(health, 7.0f);
    for (int i = 0; i < 25; ++i) tick(v);
    EXPECT_TRUE(v.at_rest());

    EXPECT_EQ(hit(1.0f), Hit::kFull);
    tick(v);
    EXPECT_EQ(hit(2.5f), Hit::kPart);
    EXPECT_EQ(v.hurt_time, 9) << "what it adds makes nothing flinch again";
    tick(v);
    EXPECT_EQ(hit(2.0f), Hit::kNone);
    EXPECT_EQ(health, 4.5f);
    // ...and ten ticks after the hit the cooldown counts no more, though it runs on: 10 is not "> 10".
    for (int i = 0; i < 7; ++i) tick(v);
    EXPECT_EQ(v.cooldown, 11);
    EXPECT_EQ(hit(0.5f), Hit::kNone);
    tick(v);
    EXPECT_EQ(v.cooldown, 10);
    EXPECT_EQ(hit(0.5f), Hit::kFull);
    EXPECT_EQ(v.cooldown, 20);
    EXPECT_EQ(health, 4.0f);
    // A hit of nothing is a hit.
    for (int i = 0; i < 20; ++i) tick(v);
    EXPECT_EQ(hit(0.0f), Hit::kFull);
    // What gets by the cooldown is a hit whenever it comes: /kill's alone.
    EXPECT_EQ(take_hit(v, 0.0f, true).hit, Hit::kFull);
    for (u32 type = 0; type < std::size(dmg::kTypes); ++type)
        EXPECT_EQ((dmg::kTypes[type].tags & dmg::kTagBypassesCooldown) != 0, type == dmg::kGenericKill) << dmg::kTypes[type].name;
}

TEST(Damage, WhatIsNoNumberIsAllThereIs) {
    EXPECT_EQ(finite_damage(std::numeric_limits<float>::infinity()), std::numeric_limits<float>::max());
    EXPECT_EQ(finite_damage(std::numeric_limits<float>::quiet_NaN()), std::numeric_limits<float>::max());
    EXPECT_EQ(finite_damage(std::numeric_limits<float>::max()), std::numeric_limits<float>::max());
    EXPECT_EQ(finite_damage(2.5f), 2.5f);
}

// LivingEntity.calculateFallDamage with the attributes everything is made with: three blocks are
// safe, each block more is a point - and a millionth of a block counts (a fall of exactly four is 1).
TEST(Damage, AFallHurtsByTheBlocksPastThree) {
    EXPECT_EQ(fall_damage(3.0, 1.0f, 3.0, 1.0), 0);
    EXPECT_EQ(fall_damage(2.0, 1.0f, 3.0, 1.0), -1) << "less than nothing: the caller hurts only by more than 0";
    EXPECT_EQ(fall_damage(4.0, 1.0f, 3.0, 1.0), 1);
    EXPECT_EQ(fall_damage(3.999998, 1.0f, 3.0, 1.0), 0);
    EXPECT_EQ(fall_damage(23.0, 1.0f, 3.0, 1.0), 20);
    EXPECT_EQ(fall_damage(13.0, 0.2f, 3.0, 1.0), 2) << "onto hay: a fifth (0.2f is a little more than a fifth)";
    EXPECT_EQ(fall_damage(13.0, 1.0f, 3.0, 0.0), 0);
    EXPECT_EQ(fall_damage(13.0, 1.0f, 10.0, 2.0), 6);
}

// The tables are the jar's data: what a hit asks about a damage type and about a kind of entity.
TEST(Damage, TheTablesAreTheJars) {
    const auto is = [](u32 type, u64 tag) { return (dmg::kTypes[type].tags & tag) != 0; };
    EXPECT_EQ(dmg::kTypes[dmg::kFall].name, "minecraft:fall");
    EXPECT_EQ(dmg::kTypes[dmg::kFall].message_id, "fall");
    EXPECT_EQ(dmg::kTypes[dmg::kFall].death_message, dmg::kMessageFallVariants);
    EXPECT_TRUE(is(dmg::kFall, dmg::kTagIsFall) && is(dmg::kFall, dmg::kTagNoKnockback));
    EXPECT_FALSE(is(dmg::kFall, dmg::kTagNoImpact));
    EXPECT_TRUE(is(dmg::kDrown, dmg::kTagNoImpact) && is(dmg::kDrown, dmg::kTagIsDrowning));
    EXPECT_EQ(dmg::kTypes[dmg::kDrown].effects, dmg::kEffectDrowning);
    EXPECT_TRUE(is(dmg::kGenericKill, dmg::kTagBypassesInvulnerability));
    EXPECT_TRUE(is(dmg::kOutOfWorld, dmg::kTagBypassesInvulnerability) &&
                is(dmg::kOutOfWorld, dmg::kTagAlwaysMostSignificantFall));
    EXPECT_FALSE(is(dmg::kGeneric, dmg::kTagBypassesInvulnerability));
    EXPECT_TRUE(is(dmg::kLava, dmg::kTagIsFire) && is(dmg::kOnFire, dmg::kTagIsFire) && is(dmg::kHotFloor, dmg::kTagIsFire));
    EXPECT_FALSE(is(dmg::kMobAttack, dmg::kTagNoKnockback));
    EXPECT_TRUE(is(dmg::kExplosion, dmg::kTagIsExplosion));
    EXPECT_EQ(dmg::kTypes[dmg::kExplosion].scaling, dmg::kScalingAlways);
    EXPECT_EQ(dmg::kTypes[dmg::kBadRespawnPoint].death_message, dmg::kMessageIntentionalGameDesign);
    EXPECT_EQ(dmg::kTypes[dmg::kMobAttack].exhaustion, 0.1f);
    EXPECT_EQ(dmg::kTypes[dmg::kFreeze].effects, dmg::kEffectFreezing);
    EXPECT_NE(dmg::kEffectSound[dmg::kEffectHurt], dmg::kEffectSound[dmg::kEffectBurning]);

    const dmg::Entity& pig = dmg::kEntity[et::kPig];
    EXPECT_EQ(pig.max_air, 300);
    EXPECT_EQ(pig.volume, 1.0f);
    EXPECT_EQ(pig.flags, 0);
    EXPECT_EQ(pig.hurt, pig.hurt_wet);
    EXPECT_NE(pig.hurt, pig.death);
    EXPECT_EQ(dmg::kEntity[et::kAxolotl].max_air, 6000);
    EXPECT_TRUE(dmg::kEntity[et::kAxolotl].flags & dmg::kBreathesWater);
    EXPECT_TRUE(dmg::kEntity[et::kZombie].flags & dmg::kBreathesWater) << "#can_breathe_under_water has #undead in it";
    EXPECT_TRUE(dmg::kEntity[et::kZombie].flags & dmg::kUndead);
    // HappyGhast.canBreatheUnderwater: "if (isBaby()) return true; return super.canBreatheUnderwater()" - and of nobody else.
    EXPECT_FALSE(dmg::kEntity[et::kHappyGhast].flags & dmg::kBreathesWater);
    for (u32 type = 0; type < et::kCount; ++type) EXPECT_EQ(dmg::kEntity[type].young_breathe, type == et::kHappyGhast) << type;
    EXPECT_TRUE(dmg::kEntity[et::kChicken].flags & dmg::kFallImmune);
    EXPECT_TRUE(dmg::kEntity[et::kStray].flags & dmg::kFreezeImmune);
    EXPECT_TRUE(dmg::kEntity[et::kSkeleton].flags & dmg::kFreezeImmune) << "a skeleton's canFreeze is false: it turns";
    EXPECT_TRUE(dmg::kEntity[et::kBlaze].flags & dmg::kFreezeHurtsExtra);
    EXPECT_TRUE(dmg::kEntity[et::kEnderman].flags & dmg::kWaterSensitive);
    EXPECT_NE(dmg::kEntity[et::kDrowned].hurt, dmg::kEntity[et::kDrowned].hurt_wet);
    EXPECT_EQ(dmg::kEntity[et::kPlayer].pitch, dmg::kPitchOne);
    // getVoicePitch of a baby is "+ 1.5f" (LivingEntity) - and "+ 2.0f" of a ZombieVillager.
    EXPECT_EQ(dmg::kEntity[et::kZombie].pitch, dmg::kPitchVoice);
    EXPECT_EQ(dmg::kEntity[et::kZombieVillager].pitch, dmg::kPitchYoungTwo);
    EXPECT_EQ(dmg::kEntity[et::kBat].volume, 0.1f);
    EXPECT_EQ(dmg::kEntity[et::kItem].hurt, 0) << "what does not live has no row";
}

// DamageType.scaling of every type (Game::scales_with_difficulty asks it): four scale whoever is behind them, all the
// others where what lives and is no player is - and none of the jar's is "never".
TEST(Damage, WhichKindsScaleWithTheDifficulty) {
    u32 always = 0;
    for (const dmg::Type& type : dmg::kTypes) {
        const bool blast = type.name == "minecraft:explosion" || type.name == "minecraft:player_explosion" ||
                           type.name == "minecraft:bad_respawn_point" || type.name == "minecraft:sonic_boom";
        EXPECT_EQ(type.scaling, blast ? dmg::kScalingAlways : dmg::kScalingWhenCausedByLivingNonPlayer) << type.name;
        always += blast;
    }
    EXPECT_EQ(always, 4u);
}
