// SPDX-License-Identifier: GPL-3.0-or-later
// Fishing: how a hook is cast and floats, what bites and when, what open water is, and what is drawn out of it. The numbers are
// worked out by hand from the jar's FishingHook and from data/minecraft/loot_table/gameplay/fishing - not asked of the code
// under test; the draws are written down.
#include <gtest/gtest.h>

#include <deque>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

#include "item/ammo.hpp"
#include "item/components.hpp"
#include "item/stack.hpp"
#include "phys/physics.hpp"
#include "proto/varint.hpp"
#include "server/entities/fishing.hpp"
#include "server/items/loot.hpp"
#include "states.hpp"
#include "world/block.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_LOOT_HPP
#include PROTO_GEN_STATIC_IDS_HPP

using item::ItemStack;
using server::FishingHook;
using server::OpenWater;
namespace it = proto::gen::item;
namespace comp = proto::gen::component;
namespace ench = proto::gen::reg::enchantment;

namespace {

ItemStack enchanted(u32 item, std::initializer_list<std::pair<u32, u32>> levels) {
    u8 buf[64];
    u8* p = proto::put_varint(buf, static_cast<u32>(levels.size()));
    for (const auto& [id, level] : levels) p = proto::put_varint(proto::put_varint(p, id), level);
    item::PatchBuilder b;
    b.set(comp::kEnchantments, {buf, static_cast<usize>(p - buf)});
    item::PatchId id = 0;
    EXPECT_EQ(b.build(id), item::Verdict::kOk);
    return ItemStack(item, 1, id);
}

// What catch_fish asks of its level: draws in the order they are written down, and what it does about them.
struct Water {
    std::deque<float> floats = {};
    std::deque<double> doubles = {};
    std::deque<u32> ints = {};
    bool rain = false, sky = true, wet = true;
    struct Shown {
        char what;  // b(ubble), w(ake), s(plash)
        double x, y, z;
        i32 count;
        double xd, yd, zd, speed;
    };
    std::vector<Shown> shown = {};
    std::vector<float> sounds = {};
    std::vector<bool> biting = {};
    std::vector<u32> bounds = {};

    template <class T>
    static T take(std::deque<T>& from, const char* what) {
        if (from.empty()) {
            ADD_FAILURE() << "a draw of " << what << " that nobody expected";
            return {};
        }
        const T v = from.front();
        from.pop_front();
        return v;
    }
    float next_float() { return take(floats, "a float"); }
    double next_double() { return take(doubles, "a double"); }
    u32 next_int(u32 bound) {
        bounds.push_back(bound);
        const u32 v = take(ints, "an int");
        EXPECT_LT(v, bound);
        return v;
    }
    bool rains() const { return rain; }
    bool sees_sky() const { return sky; }
    bool is_water(double, double y, double) const {
        EXPECT_EQ(y, 63.0) << "the block under the surface over the hook's";
        return wet;
    }
    void bubble(double x, double y, double z, i32 n, double a, double b, double c, double s) {
        shown.push_back({'b', x, y, z, n, a, b, c, s});
    }
    void wake(double x, double y, double z, i32 n, double a, double b, double c, double s) {
        shown.push_back({'w', x, y, z, n, a, b, c, s});
    }
    void splash(double x, double y, double z, i32 n, double a, double b, double c, double s) {
        shown.push_back({'s', x, y, z, n, a, b, c, s});
    }
    void heard(float pitch) { sounds.push_back(pitch); }
    void bites(bool on) { biting.push_back(on); }
};

constexpr double kAt[3] = {10.5, 63.75, -4.5};

// One tick of `h`, whose draws are all made and no more.
Water tick(FishingHook& h, Water w) {
    server::catch_fish(h, kAt, w);
    EXPECT_TRUE(w.floats.empty() && w.doubles.empty() && w.ints.empty()) << "draws that were not made";
    return w;
}

struct Draws {
    std::vector<u32> ints;
    std::vector<float> floats = {};
    usize at = 0, float_at = 0;
    std::vector<u32> bounds = {};
};

using Drops = std::vector<std::pair<u32, i32>>;

// What the table of what is fished gives; `bounds`: what each int was drawn below.
Drops fished(float luck, bool open_water, Draws d, std::vector<u32> bounds, i32 biome = -1) {
    static const ItemStack rod(it::kFishingRod, 1);
    server::loot::Context ctx{world::kAir,
                              &rod,
                              true,
                              &d,
                              [](void*, i32) -> world::BlockState { return world::kAir; },
                              [](void* user) {
                                  Draws& w = *static_cast<Draws*>(user);
                                  EXPECT_LT(w.float_at, w.floats.size()) << "a float draw nobody expected";
                                  return w.float_at < w.floats.size() ? w.floats[w.float_at++] : 0.0f;
                              },
                              [](void* user, u32 bound) -> u32 {
                                  Draws& w = *static_cast<Draws*>(user);
                                  w.bounds.push_back(bound);
                                  EXPECT_LT(w.at, w.ints.size()) << "an int draw nobody expected, below " << bound;
                                  return w.at < w.ints.size() ? w.ints[w.at++] : 0;
                              }};
    ctx.luck = luck;
    ctx.biome = biome;
    server::loot::Who hook;
    hook.type = proto::gen::entity_type::kFishingBobber;
    hook.open_water = open_water ? 1 : 0;
    ctx.who[0] = &hook;
    server::loot::Drop out[server::loot::kMaxDrops];
    const u32 n = server::loot::table_loot(ctx, proto::gen::loot::kFishing, out);
    Drops drops;
    for (u32 i = 0; i < n; ++i)
        if (out[i].count > 0) drops.emplace_back(out[i].item, out[i].count);
    EXPECT_EQ(d.bounds, bounds);
    EXPECT_EQ(d.at, d.ints.size()) << "int draws that were not made";
    EXPECT_EQ(d.float_at, d.floats.size()) << "float draws that were not made";
    return drops;
}

}  // namespace

// FishingHook(player, ...): three tenths of a block before the eyes, and off as fast as the way it looks makes it - "0.6 / dist +
// triangle(0.5, 0.0103365)" of that. (The numbers: the same arithmetic in floats and doubles, over a table of sines of its own.)
TEST(Fishing, AHookIsCastTheWayItsPlayerLooks) {
    const double level[6] = {0.5, 0.5, 0.5, 0.5, 0.5, 0.5};
    phys::Motion m{};
    float rot[2];
    const double eyes[3] = {0.5, 65.62, 0.5};
    phys::hook_cast(m, rot, eyes, 0.0f, 0.0f, level);
    EXPECT_EQ(m.pos[0], 0.49999999999999994);
    EXPECT_EQ(m.pos[1], 65.62);
    EXPECT_EQ(m.pos[2], 0.8);
    EXPECT_EQ(m.vel[0], -1.3471115378436846e-16);
    EXPECT_EQ(m.vel[1], 0.0);
    EXPECT_EQ(m.vel[2], 1.1);
    EXPECT_NEAR(rot[0], 0.0f, 1e-4f);
    EXPECT_NEAR(rot[1], 0.0f, 1e-4f);

    const double drawn[6] = {0.25, 0.75, 0.5, 0.125, 1.0 / 3.0, 0.9};
    const double there[3] = {10.0, 70.0, -3.0};
    phys::hook_cast(m, rot, there, -12.25f, 37.5f, drawn);
    EXPECT_EQ(m.pos[0], 9.817386788129806);
    EXPECT_EQ(m.pos[1], 70.0);
    EXPECT_EQ(m.pos[2], -2.7619823276996613);
    EXPECT_EQ(m.vel[0], -0.6581203414472742);
    EXPECT_EQ(m.vel[1], 0.23670409886462998);
    EXPECT_EQ(m.vel[2], 0.8572459279498783);
    EXPECT_NEAR(rot[0], -37.513981f, 1e-3f);
    EXPECT_NEAR(rot[1], 12.353902f, 1e-3f);

    // Straight down and straight up: no steeper than five to one ("Mth.clamp(-(xSin / xCos), -5.0F, 5.0F)").
    phys::hook_cast(m, rot, eyes, 90.0f, 0.0f, level);
    EXPECT_DOUBLE_EQ(m.vel[1] / m.vel[2], -5.0);
    phys::hook_cast(m, rot, eyes, -90.0f, 0.0f, level);
    EXPECT_DOUBLE_EQ(m.vel[1] / m.vel[2], 5.0);
}

TEST(Fishing, AHookStopsShortOfABlockAndFloats) {
    // onHitBlock: "normalize().scale(hitResult.distanceTo(this))", and that distance is a square: half a block off, a quarter.
    phys::Motion m{{1.0, 2.0, 3.0}, {0.0, 0.0, 2.0}};
    const double wall[3] = {1.0, 2.0, 3.5};
    phys::hook_stops_short(m, wall);
    EXPECT_EQ(m.vel[2], 0.25);
    EXPECT_EQ(m.vel[0], 0.0);
    // BOBBING: "force" is taken off what it goes up by, times a draw and a fifth; a tenth of the rest of its way is lost.
    m.vel[0] = 1.0, m.vel[1] = 0.5, m.vel[2] = -2.0;
    phys::hook_bobs(m, 0.25, 0.5f);
    EXPECT_EQ(m.vel[0], 0.9);
    EXPECT_EQ(m.vel[1], 0.5 - 0.25 * 0.5 * 0.2);
    EXPECT_EQ(m.vel[2], -1.8);
    // ...one that is all but there is pushed on by a tenth, either way; one that is there is not.
    for (const auto& [over, force] : {std::pair{0.005, 0.105}, {-0.005, -0.105}, {0.0, 0.0}, {0.01, 0.01}}) {
        m.vel[1] = 0.0;
        phys::hook_bobs(m, over, 1.0f);
        EXPECT_DOUBLE_EQ(m.vel[1], -(force * 0.2)) << over;
    }
}

TEST(Fishing, SomethingIsLuredTheSoonerTheBetterTheRod) {
    // Nothing is on its way: a hundred to six hundred ticks are drawn, less what the lure takes off.
    FishingHook h;
    EXPECT_EQ(tick(h, {{0.9f, 0.9f}, {}, {250}}).bounds, std::vector<u32>{501});
    EXPECT_EQ(h.until_lured, 350);
    // It is nearer by one a tick; in the rain, one time in four, by two; where the sky is not seen, every other time by none.
    // (The next draw: whether something splashes, at 0.15 while it is far.)
    tick(h, {{0.25f, 0.5f, 0.15f}, {}, {}, true, false});
    EXPECT_EQ(h.until_lured, 349);
    tick(h, {{0.24f, 0.5f, 0.15f}, {}, {}, true, false});
    EXPECT_EQ(h.until_lured, 347);
    tick(h, {{0.25f, 0.49f, 0.15f}, {}, {}, true, false});
    EXPECT_EQ(h.until_lured, 347);
    tick(h, {{0.24f, 0.49f, 0.15f}, {}, {}, false, true});
    EXPECT_EQ(h.until_lured, 346);
    // Lure: five seconds a level. A time that is over before it began is drawn again in the next tick.
    h = {};
    h.lure = 300;
    tick(h, {{0.9f, 0.9f}, {}, {500}});
    EXPECT_EQ(h.until_lured, 300);
    h.until_lured = 0;
    tick(h, {{0.9f, 0.9f}, {}, {20}});
    EXPECT_EQ(h.until_lured, -180);
    tick(h, {{0.9f, 0.9f}, {}, {201}});
    EXPECT_EQ(h.until_lured, 1);
    EXPECT_EQ(h.until_hooked, 0);

    // The last tick of it: it splashes for sure (0.15 + 20 * 0.05), two and a half to six blocks off - a quarter of a turn, 2.5
    // -; then which way it comes from and how long that takes are drawn.
    const Water last = tick(h, {{0.9f, 0.9f, 0.99f, 0.25f, 0.0f, 0.5f}, {}, {1, 10}});
    EXPECT_EQ(last.bounds, (std::vector<u32>{2, 61}));
    ASSERT_EQ(last.shown.size(), 1u);
    EXPECT_EQ(last.shown[0].what, 's');
    EXPECT_NEAR(last.shown[0].x, kAt[0] + 2.5, 1e-6);
    EXPECT_EQ(last.shown[0].y, 64.0);
    EXPECT_NEAR(last.shown[0].z, kAt[2], 1e-3);
    EXPECT_EQ(last.shown[0].count, 3);
    EXPECT_EQ(last.shown[0].xd, 0.10000000149011612);
    EXPECT_EQ(h.until_lured, 0);
    EXPECT_EQ(h.until_hooked, 30);
    EXPECT_EQ(h.fish_angle, 180.0f);

    // The chance of a splash, by how near it is: 0.15, and more under 60, under 40 and under 20 ticks.
    for (const auto& [left, chance] : {std::pair{61, 0.15f}, {51, 0.25f}, {31, 0.35f}, {11, 0.65f}}) {
        FishingHook near;
        near.until_lured = left;
        tick(near, {{0.9f, 0.9f, chance + 0.001f}});
        near.until_lured = left;
        EXPECT_EQ(tick(near, {{0.9f, 0.9f, chance - 0.001f, 0.0f, 0.0f}, {}, {0}}).shown.at(0).count, 2) << left;
        // ...on land nothing does, and it is not drawn how much.
        near.until_lured = left;
        EXPECT_TRUE(tick(near, {{0.9f, 0.9f, chance - 0.001f, 0.0f, 0.0f}, {}, {}, false, true, false}).shown.empty());
    }
}

TEST(Fishing, WhatComesLeavesAWakeAndBites) {
    FishingHook h;
    h.until_hooked = 50, h.fish_angle = 90.0f;
    // Its way wanders by a triangle of 9.188 degrees; it is a tenth of a block off for each tick that is left. One tick in seven
    // bubbles, and the wake is two particles that go to either side.
    const Water w = tick(h, {{0.9f, 0.9f, 0.14f}, {0.5, 0.5}});
    EXPECT_EQ(h.until_hooked, 49);
    EXPECT_EQ(h.fish_angle, 90.0f);
    ASSERT_EQ(w.shown.size(), 3u);
    EXPECT_EQ(std::string({w.shown[0].what, w.shown[1].what, w.shown[2].what}), "bww");
    for (const Water::Shown& s : w.shown) {
        EXPECT_NEAR(s.x, kAt[0] + 4.9, 1e-5);
        EXPECT_NEAR(s.z, kAt[2], 1e-3);
    }
    EXPECT_EQ(w.shown[0].y, 64.0 - 0.10000000149011612);
    EXPECT_EQ(w.shown[0].count, 1);
    EXPECT_EQ(w.shown[1].y, 64.0);
    EXPECT_EQ(w.shown[1].count, 0);
    EXPECT_NEAR(w.shown[1].zd, -0.04, 1e-6);
    EXPECT_NEAR(w.shown[2].zd, 0.04, 1e-6);
    EXPECT_EQ(w.shown[1].speed, 1.0);
    tick(h, {{0.9f, 0.9f, 0.15f}, {0.75, 0.25}});
    EXPECT_FLOAT_EQ(h.fish_angle, 90.0f + 4.594f);
    // (Over land: no wake, and nothing drawn for it.)
    EXPECT_TRUE(tick(h, {{0.9f, 0.9f}, {0.5, 0.5}, {}, false, true, false}).shown.empty());

    // It bites, for twenty to forty ticks: heard, and seen where the hook is.
    h.until_hooked = 1;
    const Water bite = tick(h, {{0.9f, 0.9f, 0.75f, 0.25f}, {}, {20}});
    EXPECT_EQ(bite.bounds, std::vector<u32>{21});
    EXPECT_EQ(h.nibble, 40);
    ASSERT_EQ(bite.sounds.size(), 1u);
    EXPECT_FLOAT_EQ(bite.sounds[0], 1.2f);
    EXPECT_EQ(bite.biting, std::vector<bool>{true});
    ASSERT_EQ(bite.shown.size(), 2u);
    for (const Water::Shown& s : bite.shown) {
        EXPECT_EQ(s.y, kAt[1] + 0.5);
        EXPECT_EQ(s.count, 6);
        EXPECT_EQ(s.xd, 0.25);
        EXPECT_EQ(s.speed, 0.20000000298023224);
    }
    // ...and is gone again: everything begins anew.
    h.nibble = 2, h.until_lured = 7, h.until_hooked = -1;
    EXPECT_TRUE(tick(h, {{0.9f, 0.9f}}).biting.empty());
    EXPECT_EQ(h.until_hooked, -1);
    EXPECT_EQ(tick(h, {{0.9f, 0.9f}}).biting, std::vector<bool>{false});
    EXPECT_EQ(h.nibble, 0);
    EXPECT_EQ(h.until_lured, 0);
    EXPECT_EQ(h.until_hooked, 0);
}

TEST(Fishing, OpenWaterIsWaterUnderAirAllAbout) {
    constexpr OpenWater kAbove = OpenWater::kAbove, kInside = OpenWater::kInside, kInvalid = OpenWater::kInvalid;
    using Layers = std::initializer_list<OpenWater>;
    const auto open = [](Layers layers) {
        return server::in_open_water([&](i32 dx, i32 y, i32 dz) {
            EXPECT_TRUE(dx >= -2 && dx <= 2 && dz >= -2 && dz <= 2 && y >= -1 && y <= 2);
            return layers.begin()[y + 1];
        });
    };
    EXPECT_TRUE(open({kInside, kInside, kAbove, kAbove}));
    EXPECT_TRUE(open({kInside, kAbove, kAbove, kAbove}));  // (the hook on top of the water)
    EXPECT_TRUE(open({kInside, kInside, kInside, kInside}));
    EXPECT_FALSE(open({kAbove, kAbove, kAbove, kAbove}));     // nothing but air
    EXPECT_FALSE(open({kAbove, kInside, kAbove, kAbove}));    // water on air
    EXPECT_FALSE(open({kInside, kAbove, kInside, kAbove}));   // ...or over it
    EXPECT_FALSE(open({kInvalid, kInside, kAbove, kAbove}));  // a pond one deep
    EXPECT_FALSE(open({kInside, kInside, kAbove, kInvalid}));
    // One block of the hundred is something else, wherever that is.
    for (i32 y = -1; y <= 2; ++y)
        for (i32 z = -2; z <= 2; ++z)
            for (i32 x = -2; x <= 2; ++x)
                for (const OpenWater odd : {kInvalid, y <= 0 ? kAbove : kInside})
                    EXPECT_FALSE(server::in_open_water([&](i32 dx, i32 dy, i32 dz) {
                        return dx == x && dy == y && dz == z ? odd : dy <= 0 ? kInside : kAbove;
                    })) << x
                        << ' ' << y << ' ' << z;
}

// getOpenWaterTypeForBlock: air and a lily pad are above it; in it is a source of water with nothing to run into.
TEST(Fishing, WhatIsInTheWayOfOpenWater) {
    for (const char* above : {"minecraft:air", "minecraft:cave_air", "minecraft:lily_pad"})
        EXPECT_EQ(server::open_water_of(state_of(above)), OpenWater::kAbove) << above;
    for (const char* inside : {"minecraft:water", "minecraft:seagrass", "minecraft:kelp", "minecraft:bubble_column"})
        EXPECT_EQ(server::open_water_of(state_of(inside)), OpenWater::kInside) << inside;
    for (const char* odd : {"minecraft:water[level=1]", "minecraft:stone", "minecraft:lava", "minecraft:short_grass",
                            "minecraft:oak_slab[waterlogged=true]",
                            // (these two have a shape that their place moves: no table has it)
                            "minecraft:pointed_dripstone[waterlogged=true]", "minecraft:sulfur_spike[waterlogged=true]"})
        EXPECT_EQ(server::open_water_of(state_of(odd)), OpenWater::kInvalid) << odd;
}

TEST(Fishing, WhatIsCaughtGoesByLuckAndOpenWater) {
    // gameplay/fishing: junk 10 (two less for a point of luck), treasure 5 (two more; in open water alone), fish 85 (one less).
    EXPECT_EQ(fished(0, true, {{9, 0}}, {100, 100}), (Drops{{it::kLilyPad, 1}}));
    EXPECT_EQ(fished(0, true, {{10, 0}}, {100, 6}), (Drops{{it::kNameTag, 1}}));
    EXPECT_EQ(fished(0, true, {{14, 5}}, {100, 6}), (Drops{{it::kNautilusShell, 1}}));
    EXPECT_EQ(fished(0, true, {{15, 59}}, {100, 100}), (Drops{{it::kCod, 1}}));
    EXPECT_EQ(fished(0, true, {{99, 60}}, {100, 100}), (Drops{{it::kSalmon, 1}}));
    EXPECT_EQ(fished(0, false, {{10, 85}}, {95, 100}), (Drops{{it::kTropicalFish, 1}}));
    EXPECT_EQ(fished(0, false, {{94, 87}}, {95, 100}), (Drops{{it::kPufferfish, 1}}));
    // Three points of luck: 4, 11 and 82. Half of one: "Mth.floor(10 - 1)", 5 + 1, and floor(84.5).
    EXPECT_EQ(fished(3, true, {{3, 79}}, {97, 100}), (Drops{{it::kInkSac, 10}}));
    EXPECT_EQ(fished(3, true, {{4, 1}}, {97, 6}), (Drops{{it::kSaddle, 1}}));
    EXPECT_EQ(fished(3, true, {{15, 0}}, {97, 100}), (Drops{{it::kCod, 1}}));
    EXPECT_EQ(fished(0.5f, true, {{98, 0}}, {99, 100}), (Drops{{it::kCod, 1}}));
    // Bad luck: more junk, and - from minus three points on - no treasure at all.
    EXPECT_EQ(fished(-3, true, {{16, 0}}, {104, 100}), (Drops{{it::kCod, 1}}));
    // What weighs nothing is not there: with this much luck treasure alone is, and nothing is drawn to find it - and where the
    // water is not open, nothing is caught.
    EXPECT_EQ(fished(100, true, {{0}}, {6}), (Drops{{it::kNameTag, 1}}));
    EXPECT_EQ(fished(100, false, {{}}, {}), Drops{});

    // Junk, by what it weighs: seventeen, seven times ten, five, two, five and one; in a jungle bamboo besides.
    const std::pair<u32, u32> junk[] = {{17, it::kLeatherBoots}, {27, it::kLeather},     {37, it::kBone},       {47, it::kPotion},
                                        {57, it::kString},       {62, it::kFishingRod},  {64, it::kBowl},       {74, it::kStick},
                                        {80, it::kTripwireHook}, {90, it::kRottenFlesh}, {99, it::kRottenFlesh}};
    for (const auto& [at, item] : junk) {
        const bool worn = item == it::kLeatherBoots || item == it::kFishingRod;  // set_damage: how much of it is left
        EXPECT_EQ(fished(0, false, {{0, at}, worn ? std::vector<float>{0.5f} : std::vector<float>{}}, {95, 100}),
                  (Drops{{item, 1}}))
            << at;
    }
    namespace biome = proto::gen::reg::worldgen_biome;
    for (const u32 jungle : {biome::kJungle, biome::kSparseJungle, biome::kBambooJungle})
        EXPECT_EQ(fished(0, false, {{0, 100}}, {95, 110}, static_cast<i32>(jungle)), (Drops{{it::kBamboo, 1}}));
    EXPECT_EQ(fished(0, false, {{0, 0}}, {95, 100}, static_cast<i32>(biome::kPlains)), (Drops{{it::kLilyPad, 1}}));
}

// EnchantmentHelper.getFishingTimeReduction (lure: five seconds a level), getFishingLuckBonus (luck of the sea: a point a level).
TEST(Fishing, WhatARodIsEnchantedWith) {
    const ItemStack plain(it::kFishingRod, 1);
    EXPECT_EQ(item::fishing_lure_ticks(plain), 0);
    EXPECT_EQ(item::fishing_luck(plain), 0);
    const ItemStack rod = enchanted(it::kFishingRod, {{ench::kLuckOfTheSea, 2}, {ench::kLure, 3}});
    EXPECT_EQ(item::fishing_lure_ticks(rod), 300);
    EXPECT_EQ(item::fishing_luck(rod), 2);
    EXPECT_EQ(item::fishing_lure_ticks(enchanted(it::kFishingRod, {{ench::kLure, 1}})), 100);
    EXPECT_EQ(item::fishing_luck(enchanted(it::kFishingRod, {{ench::kLure, 1}})), 0);
}
