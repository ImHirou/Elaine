// SPDX-License-Identifier: GPL-3.0-or-later
// What of a nautilus and a zombie nautilus is tables and counting: how long one dashes and waits for the next, what it is fed and
// what that is worth, what it is at by what it remembers, how it is made, where it comes by itself - each beside what the 26.3
// jar says, written out here by hand. What they do in a game is tests/integration/scenarios/nautiluses.py's, what a vanilla
// server shows of the same tools/vanilla/mob_steps/nautiluses.py's; how they move in water swim_test.cpp's.
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <vector>

#include "ai/brain.hpp"
#include "item/components.hpp"
#include "item/food.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/mobs/own_states.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_LEASHES_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_SPAWNING_HPP

namespace {

namespace et = proto::gen::entity_type;
namespace it = proto::gen::item;
namespace mobs = proto::gen::mobs;
using server::NautilusOwn;

const mobs::Mob& mob_of(u32 type) { return mobs::kMobs[mobs::kMobOf[type]]; }

template <class List>
std::vector<u32> all_of(const List& list) {
    return {std::begin(list), std::end(list)};
}
std::vector<u32> sorted(std::vector<u32> list) {
    std::sort(list.begin(), list.end());
    return list;
}

// AbstractNautilus.tick's own part, of one whose DASH is `n.dashing`: true, it is heard to be ready again.
bool tick(NautilusOwn& n) {
    if (n.dash_over()) n.dashing = false, n.changed();
    return n.ready_again();
}

struct Draws {
    u32 next_int(u32) { return 0; }
};

// Its brain as server/mobs/brains.cpp lays one out, with sixty-four bytes for each row's state.
struct NautilusBrain {
    static constexpr usize kState = 64;
    const mobs::Brain& type;
    ai::BrainDef def{};
    std::vector<u16> row_state;
    std::vector<u64> storage;
    explicit NautilusBrain(u32 of) : type(mobs::kBrains[mob_of(of).brain]) {
        def.type = &type;
        def.rows = {mobs::kBehaviorRows + type.rows, type.row_count};
        def.sensors = {mobs::kSensorRows + type.sensors, type.sensor_count};
        def.activities = {mobs::kActivityRows + type.activities, type.activity_count};
        def.conditions = mobs::kConditions, def.memory_lists = mobs::kMemoryLists;
        usize at = (sizeof(ai::Brain) + 7u) & ~usize{7};
        def.sensors_at = static_cast<u16>(at);
        at = (at + type.sensor_count * sizeof(i16) + 7u) & ~usize{7};
        def.memories_at = static_cast<u16>(at);
        at += type.memory_count * sizeof(ai::Memory);
        for (u32 r = 0; r < type.row_count; ++r) row_state.push_back(static_cast<u16>(at)), at += kState;
        def.row_state = row_state.data();
        def.size = static_cast<u16>(at);
        storage.resize(at / 8 + 1);
        Draws draws;
        ai::brain_init(brain(), def, 0, draws);
    }
    ai::Brain& brain() { return *reinterpret_cast<ai::Brain*>(storage.data()); }
    // updateActivity: "setActiveActivityToFirstValid(ImmutableList.of(Activity.FIGHT, Activity.IDLE))", and what it is at then.
    u32 at() {
        ai::set_active_to_first_valid(brain(), def, {type.update, type.update_count});
        return ai::active_non_core(brain());
    }
};

}  // namespace

// onSyncedDataUpdated(DASH): "dashCooldown = dashCooldown == 0 ? 40 : dashCooldown"; tick: "if (isDashing() && dashCooldown < 35)
// setDashing(false); if (dashCooldown > 0) { --dashCooldown; if (dashCooldown == 0) makeSound(getDashReadySound()) }". So six
// ticks find it at 40 .. 35, and the seventh ends it - which starts nothing anew -, and the fortieth says that it is ready.
TEST(Nautiluses, ADashIsSeenForSixTicksAndWaitedForForty) {
    NautilusOwn n{};
    n.dashing = true, n.changed();
    EXPECT_EQ(n.dash_cooldown, 40);
    i32 ticks = 0, seen = 0;
    for (bool ready = false; !ready; ++ticks) {
        ASSERT_LT(ticks, 100);
        ready = tick(n);
        seen += n.dashing;
    }
    EXPECT_EQ(ticks, 40);
    EXPECT_EQ(seen, 6);
    EXPECT_EQ(n.dash_cooldown, 0);
    EXPECT_FALSE(tick(n));  // (heard once)

    // A client that asks for another before that: it is seen, for as long as there is of the first six ticks, and nothing waits
    // any longer for it.
    n.dashing = true, n.changed();
    for (i32 i = 0; i < 10; ++i) tick(n);
    EXPECT_FALSE(n.dashing);
    n.dashing = true, n.changed();
    EXPECT_EQ(n.dash_cooldown, 30);
    EXPECT_FALSE(tick(n));
    EXPECT_FALSE(n.dashing);
    EXPECT_EQ(n.dash_cooldown, 29);

    // One that dashed before its first tick has no cooldown ("!firstTick"), and ends it at once - which starts one.
    NautilusOwn fresh{};
    fresh.dashing = true;
    EXPECT_FALSE(tick(fresh));
    EXPECT_FALSE(fresh.dashing);
    EXPECT_EQ(fresh.dash_cooldown, 39);
}

// data/minecraft/tags/item/nautilus_food.json (#fishes, #nautilus_bucket_food), nautilus_taming_items.json,
// nautilus_bucket_food.json, and tags/entity_type/nautilus_hostiles.json;
// tags/worldgen/biome/spawns_coral_variant_zombie_nautilus.json.
TEST(Nautiluses, WhatTheTagsName) {
    for (const u32 type : {et::kNautilus, et::kZombieNautilus}) {
        const mobs::Mob& m = mob_of(type);
        EXPECT_EQ(sorted({mobs::kItems + m.food, mobs::kItems + m.food + m.food_count}),
                  sorted({it::kCod, it::kCookedCod, it::kSalmon, it::kCookedSalmon, it::kPufferfish, it::kTropicalFish,
                          it::kPufferfishBucket, it::kCodBucket, it::kSalmonBucket, it::kTropicalFishBucket}));
    }
    EXPECT_EQ(all_of(mobs::nautiluses::kTames), sorted({it::kPufferfishBucket, it::kPufferfish}));
    EXPECT_EQ(all_of(mobs::nautiluses::kBucketFood),
              sorted({it::kPufferfishBucket, it::kCodBucket, it::kSalmonBucket, it::kTropicalFishBucket}));
    EXPECT_EQ(all_of(mobs::nautiluses::kHostiles), (std::vector<u32>{et::kPufferfish}));
    EXPECT_EQ(all_of(mobs::nautiluses::kCoralBiomes), (std::vector<u32>{proto::reg::worldgen_biome::kWarmOcean}));
}

// TamableAnimal.feed: "itemStack.get(DataComponents.FOOD)" - of everything it eats, a fish in a bucket too, which nobody
// consumes.
TEST(Nautiluses, WhatItsFoodIsWorth) {
    struct Case {
        u32 item, nutrition;
        bool consumed;
    };
    for (const Case& c :
         {Case{it::kCod, 2, true}, Case{it::kCookedCod, 5, true}, Case{it::kSalmon, 2, true}, Case{it::kCookedSalmon, 6, true},
          Case{it::kPufferfish, 1, true}, Case{it::kTropicalFish, 1, true}, Case{it::kCodBucket, 2, false},
          Case{it::kSalmonBucket, 2, false}, Case{it::kTropicalFishBucket, 1, false}, Case{it::kPufferfishBucket, 1, false}}) {
        const item::ItemStack stack(c.item, 1);
        i32 nutrition = 77;
        EXPECT_TRUE(item::food_of(stack, nutrition)) << c.item;
        EXPECT_EQ(nutrition, i32(c.nutrition)) << c.item;
        EXPECT_EQ(item::edible_of(stack).consumed(), c.consumed) << c.item;
    }
    i32 nutrition = 77;
    // No food: what has none (an axolotl in its bucket, a potion, which is drunk), and what a stack says it has not.
    for (const u32 item : {it::kStone, it::kAxolotlBucket, it::kWaterBucket, it::kPotion, it::kMilkBucket})
        EXPECT_FALSE(item::food_of(item::ItemStack(item, 1), nutrition)) << item;
    EXPECT_FALSE(item::food_of(item::ItemStack(), nutrition));
    for (const u32 item : {it::kCod, it::kCodBucket}) {
        item::PatchBuilder none;
        none.remove(proto::gen::component::kFood);
        item::PatchId id = 0;
        ASSERT_EQ(none.build(id), item::Verdict::kOk);
        EXPECT_FALSE(item::food_of(item::ItemStack(item, 1, id), nutrition)) << item;
    }
    EXPECT_EQ(nutrition, 77);
}

// initFightActivity: "ActivityData.create(Activity.FIGHT, .., ImmutableSet.of(Pair.of(ATTACK_TARGET, VALUE_PRESENT),
// Pair.of(TEMPTING_PLAYER, VALUE_ABSENT), Pair.of(BREED_TARGET, VALUE_ABSENT), Pair.of(CHARGE_COOLDOWN_TICKS, VALUE_ABSENT)))".
TEST(Nautiluses, FightWhoTheyAreAfterButForAFishInAHandLoveAndTheLastCharge) {
    for (const u32 type : {et::kNautilus, et::kZombieNautilus}) {
        NautilusBrain n(type);
        ai::Brain& b = n.brain();
        const ai::BrainDef& d = n.def;
        EXPECT_EQ(n.at(), mobs::kActivityIdle);
        ai::set_entity(b, d, mobs::kMemoryAttackTarget, 7);
        EXPECT_EQ(n.at(), mobs::kActivityFight);
        ai::set_entity(b, d, mobs::kMemoryTemptingPlayer, 9);
        EXPECT_EQ(n.at(), mobs::kActivityIdle);
        ai::erase_memory(b, d, mobs::kMemoryTemptingPlayer);
        EXPECT_EQ(n.at(), mobs::kActivityFight);
        ai::set_number(b, d, mobs::kMemoryChargeCooldownTicks, 80);
        EXPECT_EQ(n.at(), mobs::kActivityIdle);
        // (Whom it is after it goes on being after: the activity erases nothing as it stops.)
        EXPECT_TRUE(ai::has_memory(b, d, mobs::kMemoryAttackTarget));
        ai::erase_memory(b, d, mobs::kMemoryChargeCooldownTicks);
        ai::set_entity(b, d, mobs::kMemoryBreedTarget, 11);
        EXPECT_EQ(n.at(), mobs::kActivityIdle);
    }
}

// "new ChargeAttack(80, ATTACK_TARGET_CONDITIONS, 0.6f, 2.0f, 12.0, 11.0, SoundEvents.NAUTILUS_DASH)", 0.5f of the zombie's;
// "super(ImmutableMap.of(..))": Behavior's sixty ticks. And who panics: the living one ("new AnimalPanic<>(1.6f)").
TEST(Nautiluses, ChargeAsFarAsTheirConstructorsSay) {
    for (const u32 type : {et::kNautilus, et::kZombieNautilus}) {
        const mobs::Brain& brain = mobs::kBrains[mob_of(type).brain];
        u32 charges = 0, panics = 0, loves = 0;
        for (u32 r = 0; r < brain.row_count; ++r) {
            const mobs::BehaviorRow& row = mobs::kBehaviorRows[brain.rows + r];
            panics += row.kind == mobs::kBehaviorAnimalPanic, loves += row.kind == mobs::kBehaviorAnimalMakeLove;
            if (row.kind != mobs::kBehaviorChargeAttack) continue;
            ++charges;
            EXPECT_EQ(row.f[0], type == et::kNautilus ? 0.6f : 0.5f);
            EXPECT_EQ(row.f[1], 2.0f);
            EXPECT_EQ((std::vector<i32>{row.n[0], row.n[1], row.n[2]}), (std::vector<i32>{80, 12, 11}));
            EXPECT_EQ(row.min_duration, 60);
            EXPECT_EQ(row.max_duration, 60);
            EXPECT_EQ(row.activity, mobs::kActivityFight);
        }
        EXPECT_EQ(charges, 1u);
        EXPECT_EQ(panics, type == et::kNautilus ? 1u : 0u);
        EXPECT_EQ(loves, type == et::kNautilus ? 1u : 0u);
    }
}

// "super(this, 85, 10, 0.011f, 0.0f, true)", "super(this, 10)" of its two controls; BABY_DIMENSIONS
// "EntityTypes.NAUTILUS.getDimensions().scale(0.5f)"; ZombieNautilus.getBreedOffspring "return null"; "removeWhenFarAway(..) {
// return true; }"; canBeLeashed goes by what it is at.
TEST(Nautiluses, AreMadeAsTheirClassSays) {
    namespace leashes = proto::gen::leashes;
    for (const u32 type : {et::kNautilus, et::kZombieNautilus}) {
        const mobs::Mob& m = mob_of(type);
        EXPECT_EQ(m.smooth.max_turn_x, 85);
        EXPECT_EQ(m.smooth.max_turn_y, 10);
        EXPECT_EQ(m.smooth.in_water, 0.011f);
        EXPECT_EQ(m.smooth.outside_water, 0.0f);
        EXPECT_TRUE(m.smooth.gravity);
        EXPECT_EQ(m.smooth_look, 10);
        EXPECT_EQ(m.nav, mobs::kNavWaterBound);
        EXPECT_FALSE(m.stays);
        EXPECT_EQ(leashes::kRows[type].can, leashes::kCanUnlessAngry);
    }
    const mobs::Mob& living = mob_of(et::kNautilus);
    const et::Info& info = et::kInfo[et::kNautilus];
    EXPECT_EQ(living.offspring, et::kNautilus);
    EXPECT_EQ(living.baby[0], info.width * 0.5f);
    EXPECT_EQ(living.baby[1], info.height * 0.5f);
    EXPECT_EQ(living.baby[2], info.eye_height * 0.5f);
    EXPECT_EQ(mob_of(et::kZombieNautilus).offspring, mobs::kNoOffspring);
    EXPECT_FALSE(living.burns);
    EXPECT_TRUE(mob_of(et::kZombieNautilus).burns);  // #burn_in_daylight
}

// What AbstractNautilus overrides both have of it, what each has of its own is not the other's; and nobody has half of what a
// jump asks (ClassHooks::can_jump, jump) - a horse and a camel have none of it, and go by what they had.
TEST(Nautiluses, AreAskedByTheirClasses) {
    const server::ClassHooks &one = server::hooks_of(et::kNautilus), &zombie = server::hooks_of(et::kZombieNautilus);
    EXPECT_NE(one.ridden, nullptr);
    EXPECT_EQ(one.ridden, zombie.ridden);
    EXPECT_NE(one.open_screen, nullptr);
    EXPECT_EQ(one.open_screen, zombie.open_screen);
    EXPECT_NE(one.can_use_slot, nullptr);
    EXPECT_EQ(one.can_use_slot, zombie.can_use_slot);
    EXPECT_NE(one.finalize, zombie.finalize);  // (its variant)
    EXPECT_NE(one.can_be_leashed, nullptr);
    EXPECT_NE(one.can_be_leashed, zombie.can_be_leashed);
    for (u32 type = 0; type < et::kCount; ++type)
        EXPECT_EQ(server::hooks_of(type).jump != nullptr, server::hooks_of(type).can_jump != nullptr) << type;
    for (const u32 type : {et::kHorse, et::kCamel, et::kPig}) {
        EXPECT_EQ(server::hooks_of(type).ridden, nullptr) << type;
        EXPECT_EQ(server::hooks_of(type).open_screen, nullptr) << type;
        EXPECT_EQ(server::hooks_of(type).can_use_slot, nullptr) << type;
    }
}

// The biomes' own lists (data/minecraft/worldgen/biome/*ocean.json): a nautilus in each of the nine oceans, by itself, five to
// the fish's weights - two where it is cold -; a zombie nautilus in none: it is a drowned's mount, or an egg's.
TEST(Nautiluses, ComeInEveryOcean) {
    namespace sp = proto::gen::spawning;
    namespace biome = proto::reg::worldgen_biome;
    std::vector<u32> where;
    for (u32 b = 0; b < biome::kCount; ++b)
        for (const sp::List& list : sp::kSpawns[b])
            for (u32 i = 0; i < list.count; ++i) {
                const sp::Entry& e = sp::kEntries[list.first + i];
                EXPECT_NE(e.type, et::kZombieNautilus) << biome::kNames[b];
                if (e.type != et::kNautilus) continue;
                where.push_back(b);
                const bool cold = b == biome::kColdOcean || b == biome::kDeepColdOcean || b == biome::kFrozenOcean ||
                                  b == biome::kDeepFrozenOcean;
                EXPECT_EQ(e.weight, cold ? 2 : 5) << biome::kNames[b];
                EXPECT_EQ(e.min, 1) << biome::kNames[b];
                EXPECT_EQ(e.max, 1) << biome::kNames[b];
            }
    EXPECT_EQ(sorted(where),
              sorted({biome::kOcean, biome::kDeepOcean, biome::kColdOcean, biome::kDeepColdOcean, biome::kFrozenOcean,
                      biome::kDeepFrozenOcean, biome::kLukewarmOcean, biome::kDeepLukewarmOcean, biome::kWarmOcean}));
    EXPECT_TRUE(sp::kTypes[et::kNautilus].flags & sp::kNatural);
    EXPECT_EQ(sp::kTypes[et::kNautilus].placement, sp::kInWater);
}
