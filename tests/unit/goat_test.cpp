// SPDX-License-Identifier: GPL-3.0-or-later
// What a goat does that is arithmetic and tables: which block a long jump tries next and the velocity it takes there
// (ai/long_jump.hpp: LongJumpToRandomPos, WeightedRandom, LongJumpUtil of the 26.3 jar), a body that nothing slows, the
// blocks its horns break on and the instrument one is, where it spawns. What it does in a game is the integration
// suite's (a_goat_rams and those behind it), and what a vanilla server shows of the same tools/vanilla/mob_probe.py's,
// part goat.
#include <gtest/gtest.h>

#include <algorithm>
#include <random>
#include <string>
#include <vector>

#include "ai/long_jump.hpp"
#include "entity/store.hpp"
#include "item/codec.hpp"
#include "item/components.hpp"
#include "item/stack.hpp"
#include "phys/physics.hpp"
#include "proto/frame.hpp"
#include "server/items/loot.hpp"
#include "world/block.hpp"
#include "world/collide.hpp"
#include "world/dimension.hpp"

#include "states.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_SPAWNING_HPP

using proto::BlockPos;
namespace comp = proto::gen::component;
namespace entity_type = proto::gen::entity_type;
namespace mobs = proto::gen::mobs;
namespace reg = proto::reg;

// UUID.hashCode: "(int) ((mostSigBits ^ leastSigBits) >> 32) ^ (int) (mostSigBits ^ leastSigBits)" - its four words, one
// against the other: 1 ^ 2 ^ 4 ^ 8, and the sign where the highest bit is set.
static_assert(java_hash(Uuid{0x0000000100000002ull, 0x0000000400000008ull}) == 15);
static_assert(java_hash(Uuid{0x8000000000000000ull, 0}) == -2147483647 - 1);
static_assert(java_hash(Uuid{0x123456789ABCDEF0ull, 0x123456789ABCDEF0ull}) == 0);

namespace {

struct Listed {
    BlockPos pos;
    i32 weight;
};

// "BlockPos.betweenClosedStream(x - width, y - height, z - width, x + width, y + height, z + width)": x runs fastest,
// then y, then z; "filter(pos -> !pos.equals(mobPos))"; "new PossibleJump(pos.immutable(), Mth.ceil(mobPos.distSqr(pos)))".
std::vector<Listed> listed(BlockPos mob, i32 height, i32 width) {
    std::vector<Listed> out;
    for (i32 dz = -width; dz <= width; ++dz)
        for (i32 dy = -height; dy <= height; ++dy)
            for (i32 dx = -width; dx <= width; ++dx)
                if (dx || dy || dz) out.push_back({{mob.x + dx, mob.y + dy, mob.z + dz}, dx * dx + dy * dy + dz * dz});
    return out;
}

// WeightedRandom.getRandomItem: "for (T item : items) { index -= item.weight; if (index < 0) return item }" - and
// "jumpCandidates.remove(jump)".
BlockPos take(std::vector<Listed>& list, i32 index) {
    for (usize i = 0; i < list.size(); ++i) {
        index -= list[i].weight;
        if (index >= 0) continue;
        const BlockPos pos = list[i].pos;
        list.erase(list.begin() + static_cast<isize>(i));
        return pos;
    }
    ADD_FAILURE() << "a draw past the end of the list";
    return {};
}

void drawn_as_listed(BlockPos mob, i32 height, i32 width, u32 seed) {
    std::vector<Listed> list = listed(mob, height, width);
    ai::JumpCandidates candidates(mob, height, width);
    std::mt19937 random(seed);
    for (usize n = 0; !list.empty(); ++n) {
        i32 total = 0;
        for (const Listed& one : list) total += one.weight;
        ASSERT_FALSE(candidates.empty());
        ASSERT_EQ(candidates.total(), total) << "after " << n;
        i32 index = -1;
        const BlockPos got = candidates.take([&](u32 bound) {
            EXPECT_EQ(bound, static_cast<u32>(total));
            index = static_cast<i32>(random() % bound);
            return static_cast<u32>(index);
        });
        ASSERT_EQ(got, take(list, index)) << "draw " << n << ": " << index << " of " << total;
    }
    EXPECT_TRUE(candidates.empty());
}

bool nothing_there(const world::Aabb&) { return true; }

// EntityDimensions of a goat in the middle of a jump: 0.9 x 1.3, by seven tenths (Goat.LONG_JUMPING_DIMENSIONS).
constexpr float kWidth = 0.63f, kHeight = 0.91f;
constexpr double kGravity = 0.08;
constexpr double kHere[3] = {0, 0, 0};

}  // namespace

// Every draw until nothing is left is the block vanilla's list hands out for it: a goat's box - five up and down and to
// every side: 1330 blocks -, one of a height and a width that differ, and about a place whose coordinates are less than
// nought.
TEST(LongJump, ABlockIsDrawnAsFromTheList) {
    EXPECT_EQ(listed({0, 0, 0}, 5, 5).size(), 1330u);
    drawn_as_listed({0, 0, 0}, 5, 5, 1);
    drawn_as_listed({-7, -60, 1000}, 5, 5, 2);
    drawn_as_listed({12, 70, -3}, 2, 4, 3);
}

// The first and the last of what may be drawn: nought is the corner the list begins with, the sum less one that it
// ends with (at five blocks of height and width: a weight of 75 each).
TEST(LongJump, TheEndsOfTheListAreItsCorners) {
    ai::JumpCandidates first({0, 0, 0}, 5, 5), last({0, 0, 0}, 5, 5);
    EXPECT_EQ(first.take([](u32) { return 0u; }), (BlockPos{-5, -5, -5}));
    EXPECT_EQ(last.take([](u32 bound) { return bound - 1; }), (BlockPos{5, 5, 5}));
    // Nought again: the corner is gone, and its neighbour is the first there is.
    EXPECT_EQ(first.take([](u32) { return 0u; }), (BlockPos{-4, -5, -5}));
}

// calculateJumpVectorForAngle, worked by hand. From nought to five blocks east it comes down half a block short: r = 4.5,
// y = 0. "v0sqr = r2 * g / (r * sin(2 * a) - 2 * y * cos(a)^2)": 20.25 * 0.08 / (4.5 * sin 130) = 0.469947 for 65 degrees,
// v0 = 0.685527 - along the ground v0 * cos 65 = 0.289716, up v0 * sin 65 = 0.621298, and of both nineteen twentieths.
TEST(LongJump, TheVelocityTakesItThere) {
    double v[3] = {};
    const double east[3] = {5, 0, 0};
    ASSERT_TRUE(ai::jump_vector(kHere, east, 1.5f, 65, kGravity, kWidth, kHeight, nothing_there, v));
    EXPECT_NEAR(v[0], 0.275230, 1e-5);
    EXPECT_NEAR(v[1], 0.590233, 1e-5);
    EXPECT_NEAR(v[2], 0.0, 1e-12);
    // Steeper is faster and higher: 1.620 / (4.5 * sin 160) = 1.052570, v0 = 1.025948.
    ASSERT_TRUE(ai::jump_vector(kHere, east, 1.5f, 80, kGravity, kWidth, kHeight, nothing_there, v));
    EXPECT_NEAR(v[0], 0.169246, 1e-5);
    EXPECT_NEAR(v[1], 0.959844, 1e-5);
    // Three and a half down, four west and three south of where it stands: the way there is five long - four and a half of
    // it -, and its two parts are to each other as four to three. 20.25 * 0.08 / (4.5 * sin 130 + 7 * cos(65)^2) = 0.344868.
    const double from[3] = {8.5, -56, 8.5}, down[3] = {4.5, -59.5, 11.5};
    ASSERT_TRUE(ai::jump_vector(from, down, 1.5f, 65, kGravity, kWidth, kHeight, nothing_there, v));
    EXPECT_NEAR(v[0], -0.188620, 1e-5);
    EXPECT_NEAR(v[1], 0.505622, 1e-5);
    EXPECT_NEAR(v[2], 0.141465, 1e-5);
}

// What it cannot reach: faster than it may jump ("v0 > (double) maxJumpVelocity"), so high that no speed at that angle
// takes it there ("v0sqr < 0.0"), and - this server's bound - what it would be in the air for longer than 256 ticks for.
TEST(LongJump, ThereIsNoVelocityForWhatIsOutOfReach) {
    double v[3] = {};
    const double east[3] = {5, 0, 0};
    EXPECT_TRUE(ai::jump_vector(kHere, east, 0.686f, 65, kGravity, kWidth, kHeight, nothing_there, v));
    EXPECT_FALSE(ai::jump_vector(kHere, east, 0.685f, 65, kGravity, kWidth, kHeight, nothing_there, v));
    // Two east and five and a half up: at 65 degrees 1.5 * sin 130 - 11 * cos(65)^2 = -0.82; at 80 it is 0.18.
    const double up[3] = {2, 5.5, 0};
    EXPECT_FALSE(ai::jump_vector(kHere, up, 1.5f, 65, kGravity, kWidth, kHeight, nothing_there, v));
    EXPECT_TRUE(ai::jump_vector(kHere, up, 1.5f, 80, kGravity, kWidth, kHeight, nothing_there, v));
    // With next to no gravity it is slow and long on the way: r / v0r = sqrt(r * sin 130 / g) / cos 65, 257 ticks and more
    // from g = 0.000292 down. (GRAVITY is an attribute: a tag may say it.)
    EXPECT_TRUE(ai::jump_vector(kHere, east, 1.5f, 65, 0.0003, kWidth, kHeight, nothing_there, v));
    EXPECT_FALSE(ai::jump_vector(kHere, east, 1.5f, 65, 0.00029, kWidth, kHeight, nothing_there, v));
    EXPECT_FALSE(ai::jump_vector(kHere, east, 1.5f, 65, 1e-300, kWidth, kHeight, nothing_there, v));
}

// The way there: "samples = Mth.ceil(r / v0r) * 2" - ceil(4.5 / 0.289716) = 16, twice - and from the second of them to the
// last but one ("i < samples - 1"), each asked for the box of who jumps. No step of this arc is as long as its least side,
// 0.63: a box each, the last of them 31 thirty-seconds of the way on.
TEST(LongJump, TheWayThereIsClear) {
    double v[3] = {};
    const double east[3] = {5, 0, 0};
    std::vector<world::Aabb> asked;
    ASSERT_TRUE(ai::jump_vector(
        kHere, east, 1.5f, 65, kGravity, kWidth, kHeight,
        [&](const world::Aabb& box) {
            asked.push_back(box);
            return true;
        },
        v));
    ASSERT_EQ(asked.size(), 30u);
    EXPECT_NEAR(asked.front().max[0] - asked.front().min[0], 0.63, 1e-6);
    EXPECT_NEAR(asked.front().max[1] - asked.front().min[1], 0.91, 1e-6);
    EXPECT_NEAR((asked.front().min[0] + asked.front().max[0]) / 2, 4.5 * 2 / 32, 1e-9);
    EXPECT_NEAR((asked.back().min[0] + asked.back().max[0]) / 2, 4.5 * 31 / 32, 1e-9);
    // A wall half way over: too high for an arc of 65 degrees - whose top is r * tan(65) / 4 = 2.41 up - and not for one of
    // 80, 6.38 up.
    const auto over = [](const world::Aabb& box) {
        const world::Aabb wall{{2, 0, -5}, {2.5, 3, 5}};
        return !world::intersects(box, wall);
    };
    EXPECT_FALSE(ai::jump_vector(kHere, east, 1.5f, 65, kGravity, kWidth, kHeight, over, v));
    EXPECT_TRUE(ai::jump_vector(kHere, east, 1.5f, 80, kGravity, kWidth, kHeight, over, v));
}

// LivingEntity.travelInAir: "if (shouldDiscardFriction()) setDeltaMovement(movement.x, movementY, movement.z)" - of a body in
// the middle of a long jump: the air takes nothing of its speed, gravity all of its own. Of any other, 0.91 of it is
// left along the ground and 0.98 of it up and down.
TEST(LongJump, NothingSlowsItInTheAir) {
    world::FlatGenerator gen(-64, 24, world::FlatGenerator::default_layers(), 39);
    world::Dimension dim(reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    dim.ticking(0, 0);
    phys::Scratch scratch;
    phys::World world{dim, scratch};
    const phys::Kind kind = phys::living_kind(entity_type::kGoat);
    const auto tick = [&](bool discards) {
        phys::Motion m{{8.5, -50.0, 8.5}, {0.25, 0.5, -0.125}};
        phys::Body b;
        b.discard_friction = discards;
        phys::Steer steer;
        EXPECT_EQ(phys::living_begin(world, kind, m, b), phys::Fate::kStays);
        phys::living_move(world, kind, m, b, steer, 0.0f);
        EXPECT_EQ(m.pos[0], 8.75);
        EXPECT_EQ(m.pos[1], -49.5);
        return m;
    };
    const phys::Motion jumps = tick(true), falls = tick(false);
    EXPECT_EQ(jumps.vel[0], 0.25);
    EXPECT_EQ(jumps.vel[1], 0.5 - 0.08);
    EXPECT_EQ(jumps.vel[2], -0.125);
    EXPECT_EQ(falls.vel[0], 0.25 * static_cast<double>(0.91f));
    EXPECT_EQ(falls.vel[1], (0.5 - 0.08) * static_cast<double>(0.98f));
    EXPECT_EQ(falls.vel[2], -0.125 * static_cast<double>(0.91f));
}

// data/minecraft/tags/block/snaps_goat_horn.json, as it stands in the jar - the logs by #overworld_natural_logs -, sorted by
// id: it is searched (Behaviors::ram_at_horn_breaker).
TEST(Goat, ItsHornsBreakOnTheBlocksOfTheTag) {
    std::vector<unsigned short> tag;
    for (const char* name :
         {"acacia_log", "birch_log", "oak_log", "jungle_log", "spruce_log", "dark_oak_log", "pale_oak_log", "mangrove_log",
          "cherry_log", "poplar_log", "stone", "packed_ice", "iron_ore", "coal_ore", "copper_ore", "emerald_ore"})
        tag.push_back(static_cast<unsigned short>(world::block_of(state_of(std::string("minecraft:") + name))));
    std::sort(tag.begin(), tag.end());
    EXPECT_EQ(std::vector<unsigned short>(std::begin(mobs::kSnapsGoatHorn), std::end(mobs::kSnapsGoatHorn)), tag);
}

// data/minecraft/tags/instrument/regular_goat_horns.json and screaming_goat_horns.json, in their order ("getRandomElement"
// draws a place in it); and the stack: one goat horn with INSTRUMENT, a Holder - on the wire its id and one.
TEST(Goat, AHornIsOneOfFourByItsVoice) {
    namespace horn = reg::instrument;
    EXPECT_EQ(std::vector<u32>(std::begin(mobs::kRegularGoatHorns), std::end(mobs::kRegularGoatHorns)),
              (std::vector<u32>{horn::kPonderGoatHorn, horn::kSingGoatHorn, horn::kSeekGoatHorn, horn::kFeelGoatHorn}));
    EXPECT_EQ(std::vector<u32>(std::begin(mobs::kScreamingGoatHorns), std::end(mobs::kScreamingGoatHorns)),
              (std::vector<u32>{horn::kAdmireGoatHorn, horn::kCallGoatHorn, horn::kYearnGoatHorn, horn::kDreamGoatHorn}));
    for (u32 instrument = 0; instrument < horn::kCount; ++instrument) {
        const item::ItemStack stack = server::loot::goat_horn(instrument);
        EXPECT_EQ(stack.item(), proto::gen::item::kGoatHorn);
        EXPECT_EQ(stack.count(), 1u);
        // (A horn's own is ponder_goat_horn: that one says nothing.)
        EXPECT_EQ(stack.patch() == 0, instrument == horn::kPonderGoatHorn);
        if (stack.patch() != 0) {
            EXPECT_EQ(item::patches().entries(stack.patch()).size(), 1u);
        }
        const item::Patches::Found found = item::effective(stack, comp::kInstrument);
        ASSERT_EQ(found.state, item::Patches::State::kSet);
        ASSERT_EQ(found.value.size(), 1u);
        EXPECT_EQ(found.value[0], instrument + 1);
    }
}

// Goat.checkGoatSpawnRules: "level.getBlockState(pos.below()).is(BlockTags.GOATS_SPAWNABLE_ON) && isBrightEnoughToSpawn(level,
// pos)" - six blocks: grass (#animals_spawnable_on), stone, snow, a snow block, packed ice, gravel. And who has goats among its
// creatures: snowy_slopes, jagged_peaks and frozen_peaks - weight 5, one to three of them.
TEST(Goat, ItSpawnsOnThePeaks) {
    namespace sp = proto::gen::spawning;
    namespace biome = reg::worldgen_biome;
    const sp::Type& goat = sp::kTypes[entity_type::kGoat];
    EXPECT_NE(mobs::kMobOf[entity_type::kGoat], mobs::kNoMob);  // it has a mind ...
    EXPECT_TRUE(goat.flags & sp::kNatural);                     // ... and its rule is entered: both make it spawn
    EXPECT_EQ(goat.category, sp::kCreature);
    EXPECT_EQ(goat.placement, sp::kOnGround);
    EXPECT_EQ(goat.rule, sp::kRuleBrightOn);
    EXPECT_EQ(goat.walk, sp::kWalkAnimal);
    std::vector<u32> on, tag;
    for (u32 i = 0; i < goat.on_count; ++i) on.push_back(sp::kBlocks[goat.on + i]);
    for (const char* name : {"grass_block", "stone", "snow", "snow_block", "packed_ice", "gravel"})
        tag.push_back(world::block_of(state_of(std::string("minecraft:") + name)));
    std::sort(on.begin(), on.end());
    std::sort(tag.begin(), tag.end());
    EXPECT_EQ(on, tag);
    u32 lists = 0;
    for (u32 b = 0; b < biome::kCount; ++b) {
        const sp::List& creatures = sp::kSpawns[b][sp::kCreature];
        for (u32 i = 0; i < creatures.count; ++i) {
            const sp::Entry& e = sp::kEntries[creatures.first + i];
            if (e.type != entity_type::kGoat) continue;
            ++lists;
            EXPECT_TRUE(b == biome::kSnowySlopes || b == biome::kJaggedPeaks || b == biome::kFrozenPeaks) << b;
            EXPECT_EQ(e.weight, 5);
            EXPECT_EQ(e.min, 1);
            EXPECT_EQ(e.max, 3);
        }
    }
    EXPECT_EQ(lists, 3u);
}
