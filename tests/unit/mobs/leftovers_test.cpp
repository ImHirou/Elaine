// SPDX-License-Identifier: GPL-3.0-or-later
// What the mobs that were there first had left open, as far as it needs no server: the flowers a brown mooshroom is fed (read off
// Blocks.<clinit>, 26.3) and the stew they make, and what a blaze that is charged does to the block it is in.
#include <gtest/gtest.h>

#include <algorithm>
#include <vector>

#include "../states.hpp"
#include "item/food.hpp"
#include "phys/physics.hpp"
#include "proto/frame.hpp"
#include "world/dimension.hpp"
#include "world/generator.hpp"

#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace fx = proto::gen::effect;
namespace it = proto::gen::item;
namespace mobs = proto::gen::mobs;

namespace {
const mobs::StewFlower* flower(u32 item) {
    for (const mobs::StewFlower& f : mobs::kStewFlowers)
        if (f.item == item) return &f;
    return nullptr;
}
}  // namespace

// "new FlowerBlock(MobEffects.X, seconds, p)": Mth.floor(seconds * 20.0f) ticks - of 0.35f seven.
TEST(Mooshroom, AStewDoesWhatItsFlowerDoes) {
    const struct {
        u32 item, effect, ticks;
    } kSome[] = {{it::kAllium, fx::kFireResistance, 60},
                 {it::kBlueOrchid, fx::kSaturation, 7},
                 {it::kWitherRose, fx::kWither, 140},
                 {it::kLilyOfTheValley, fx::kPoison, 220},
                 {it::kTorchflower, fx::kNightVision, 100}};
    for (const auto& want : kSome) {
        const mobs::StewFlower* const f = flower(want.item);
        ASSERT_NE(f, nullptr) << want.item;
        EXPECT_EQ(f->effect, want.effect) << want.item;
        EXPECT_EQ(f->duration, want.ticks) << want.item;
    }
    // (TallFlowerBlock, CactusFlowerBlock: no SuspiciousEffectHolder.)
    for (const u32 none : {it::kSunflower, it::kRoseBush, it::kCactusFlower, it::kBowl, it::kShears})
        EXPECT_EQ(flower(none), nullptr);

    const u8 value[] = {2, static_cast<u8>(fx::kFireResistance), 60, static_cast<u8>(fx::kWither), 0x8C, 0x01};  // (140)
    std::vector<item::EffectInstance> given;
    item::stew_effects(item::suspicious_stew(value), given);
    ASSERT_EQ(given.size(), 2u);
    EXPECT_EQ(given[0].effect, fx::kFireResistance);
    EXPECT_EQ(given[0].duration, 60);
    EXPECT_EQ(given[1].effect, fx::kWither);
    EXPECT_EQ(given[1].duration, 140);
}

// Blaze.isOnFire: "isCharged()" - which powder snow and a cauldron ask of who is in them, of one that no fire burns as well.
TEST(Blaze, IsOnFireWhileItIsCharged) {
    for (const char* const block : {"minecraft:powder_snow", "minecraft:water_cauldron[level=3]", "minecraft:air"}) {
        for (const bool charged : {false, true}) {
            world::FlatGenerator gen(-64, 24, world::FlatGenerator::default_layers(), 39);
            world::Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
            dim.ticking(0, 0);
            dim.set_block(8, -60, 8, state_of(block));
            phys::Scratch scratch;
            phys::World w{dim, scratch};
            phys::Motion m{{8.5, -59.75, 8.5}, {0, 0, 0}};
            phys::Body b;
            b.fire_immune = true;
            b.charged = charged;
            phys::living_tick(w, phys::living_kind(proto::gen::entity_type::kBlaze), m, b);
            EXPECT_EQ(b.melted, charged && state_of(block) != world::kAir ? 1 : 0) << block << charged;
            if (b.melted) {
                EXPECT_TRUE(b.melt_at[0][0] == 8 && b.melt_at[0][1] == -60 && b.melt_at[0][2] == 8) << block;
            }
            EXPECT_FALSE(b.extinguished) << block << charged;  // (what it is out of the block, it is still)
        }
    }
}

// "effectApplier.runBefore(InsideBlockEffectType.EXTINGUISH, ...)", once a cell: all that it is in goes before its fire is out -
// of a horse more than the four a Body has room for -, and nothing where it does not burn.
TEST(PowderSnow, AllOfItThatSomethingBurnsInGoes) {
    for (const u32 type : {proto::gen::entity_type::kZombie, proto::gen::entity_type::kHorse}) {
        for (const bool burns : {false, true}) {
            world::FlatGenerator gen(-64, 24, world::FlatGenerator::default_layers(), 39);
            world::Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
            dim.ticking(0, 0);
            for (i32 x = 6; x <= 10; ++x)
                for (i32 z = 6; z <= 10; ++z)
                    for (i32 y = -60; y <= -57; ++y) dim.set_block(x, y, z, state_of("minecraft:powder_snow"));
            phys::Scratch scratch;
            phys::World w{dim, scratch};
            phys::Motion m{{8.5, -60.0, 8.5}, {0, 0, 0}};
            phys::Body b;
            b.fire_ticks = burns ? 100 : 0;
            const phys::Kind& kind = phys::living_kind(type);
            phys::living_tick(w, kind, m, b);
            const u32 across = kind.width > 1.0f ? 3 : 1;  // (1.4 blocks wide, in the middle of one)
            const u32 cells = across * across * 2;         // (1.95 and 1.6 high)
            EXPECT_EQ(b.melted, burns ? cells : 0u) << type;
            EXPECT_LE(b.fire_ticks, 0) << type;
            if (burns && cells > phys::Body::kMaxMelts) {
                EXPECT_EQ(scratch.melts_of, &b);
                EXPECT_EQ(scratch.melt_past.size(), cells - phys::Body::kMaxMelts);
            }
        }
    }
}
