// SPDX-License-Identifier: GPL-3.0-or-later
// A sulfur cube (server/mobs/mob_sulfur_cube.cpp), with no game: what each block makes of it, how one with a block in it is
// kicked, pushed and borne by a fluid, and what it wants. The numbers of a kick and of a push were worked out from the jar's
// expressions (26.3), in float as it has them, by another program than the one under test. What a client sees of one is the
// scenarios' (tests/integration/scenarios/sulfur_cube.py).
#include "server/mobs/sulfur_cube.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <iterator>
#include <limits>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "../members.hpp"
#include "../states.hpp"
#include "phys/physics.hpp"
#include "world/block.hpp"
#include "world/dimension.hpp"

#include PROTO_GEN_ATTRIBUTES_HPP
#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

using namespace world;
namespace attr = proto::gen::attribute;
namespace ball = server::ball;
namespace dmg = proto::gen::damage;
namespace et = proto::gen::entity_type;
namespace it = proto::gen::item;
namespace mobs = proto::gen::mobs;
namespace snd = proto::gen::sound;
namespace tables = proto::gen::mobs::sulfur_cube;

namespace {

// What a block makes of it; the first row, of a block that is of no archetype.
const tables::Archetype& made_by(u32 item) {
    for (const tables::Swallowed& s : tables::kSwallowed)
        if (s.item == item) return tables::kArchetypes[s.archetype];
    return tables::kArchetypes[0];
}

struct Gift {
    double amount;
    u32 operation;
    bool operator==(const Gift&) const = default;
};
std::map<u32, Gift> gifts(const tables::Archetype& a) {
    std::map<u32, Gift> out;
    for (const tables::Given& g : std::span(tables::kGiven.data() + a.given, a.given_count))
        out[g.attribute] = {g.amount, g.operation};
    return out;
}

// A player at (8.5, -60, 5.5) - or over or under that - that looks south at a cube of size two, three blocks before it.
ball::Blow blow(float yaw, float pitch, double feet_y, float horizontal, float vertical, double resistance, float damage) {
    ball::Blow b{};
    b.feet[0] = b.eyes[0] = 8.5, b.feet[2] = b.eyes[2] = 5.5;
    b.feet[1] = feet_y, b.eyes[1] = feet_y + static_cast<double>(1.62f);
    // Entity.calculateViewVector
    const float x = pitch * 0.017453292f, y = -yaw * 0.017453292f;
    const float yc = phys::mth_cos(static_cast<double>(y)), ys = phys::mth_sin(static_cast<double>(y));
    const float xc = phys::mth_cos(static_cast<double>(x)), xs = phys::mth_sin(static_cast<double>(x));
    b.look[0] = static_cast<double>(ys * xc), b.look[1] = static_cast<double>(-xs), b.look[2] = static_cast<double>(yc * xc);
    b.at[0] = 8.5, b.at[1] = -60.0, b.at[2] = 8.5;
    b.height = 0.98f;
    const double top = -60.0 + static_cast<double>(0.98f);
    b.centre[0] = 8.5, b.centre[1] = -60.0 + 0.5 * (top - -60.0), b.centre[2] = 8.5;
    b.horizontal = horizontal, b.vertical = vertical;
    b.resistance = resistance;
    b.power = 0.4000000059604645, b.damage = damage;
    return b;
}
std::array<double, 3> kick(const ball::Blow& b, double xd = 0.0, double zd = -3.0, std::array<double, 3> had = {0, 0, 0}) {
    double vel[3] = {had[0], had[1], had[2]};
    ball::kicked(b, xd, zd, vel);
    return {vel[0], vel[1], vel[2]};
}
void near(const std::array<double, 3>& is, const std::array<double, 3>& wanted, const char* what) {
    for (u32 i = 0; i < 3; ++i) EXPECT_NEAR(is[i], wanted[i], 1e-6) << what << ", " << i;
}

}  // namespace

// #sulfur_cube_swallowable is what the archetypes' tags are together, each block in one of them - and by id, as it is searched.
TEST(SulfurCube, SwallowsWhatIsOfAnArchetype) {
    std::vector<u32> items;
    for (const tables::Swallowed& s : tables::kSwallowed) {
        items.push_back(s.item);
        EXPECT_TRUE(s.swallowed && s.archetype > 0 && s.archetype < std::size(tables::kArchetypes)) << s.item;
    }
    EXPECT_TRUE(std::is_sorted(items.begin(), items.end()));
    EXPECT_EQ(items, members_of(proto::gen::kSulfurCubeSwallowable));
}

// data/minecraft/sulfur_cube_archetype: explosive, hot, slow_bouncy, light - and DEFAULT_KNOCKBACK_MODIFIERS and
// DEFAULT_SOUND_SETTINGS, of what is in it and is of none.
TEST(SulfurCube, ItsBlockSaysWhatItIs) {
    const tables::Archetype &none = made_by(it::kDiamond), &tnt = made_by(it::kTnt), &magma = made_by(it::kMagmaBlock),
                            &stone = made_by(it::kStone), &wool = made_by(it::kWhiteWool);
    EXPECT_EQ(&none, &tables::kArchetypes[0]);
    EXPECT_EQ(none.given_count, 0);
    EXPECT_FALSE(none.buoyant || none.fuse || none.touch_count);
    EXPECT_EQ(none.horizontal_power, 0.33f);
    EXPECT_EQ(none.vertical_power, 0.06f);
    EXPECT_EQ(none.hit_sound, snd::kEntitySulfurCubeRegularHit);
    EXPECT_EQ(none.push_sound, snd::kEntitySulfurCubeRegularPush);
    EXPECT_EQ(none.push_sound_impulse_threshold, 0.2f);
    EXPECT_EQ(none.push_sound_cooldown, 0.5f);

    EXPECT_EQ(tnt.fuse, 120);
    EXPECT_EQ(tnt.power, 3);
    EXPECT_FALSE(tnt.causes_fire);
    EXPECT_TRUE(tnt.buoyant);
    EXPECT_EQ(tnt.horizontal_power, 0.4125f);
    EXPECT_EQ(tnt.vertical_power, 0.09f);
    EXPECT_EQ(tnt.hit_sound, snd::kEntitySulfurCubeExplosiveHit);
    EXPECT_EQ(tnt.push_sound_cooldown, 0.7f);

    ASSERT_EQ(magma.touch_count, 1);
    const tables::Touch& touch = tables::kTouches[magma.touch];
    EXPECT_EQ(touch.type, dmg::kSulfurCubeHot);
    EXPECT_EQ(touch.kind, tables::kAlways);
    EXPECT_EQ(touch.amount[0], 1.0f);
    EXPECT_FALSE(touch.by_the_cube);
    EXPECT_EQ(magma.fuse, 0);
    u32 hot = 0, explosive = 0;
    for (const tables::Archetype& a : tables::kArchetypes) hot += a.touch_count != 0, explosive += a.fuse != 0;
    EXPECT_EQ(hot, 1u);
    EXPECT_EQ(explosive, 1u);

    EXPECT_FALSE(stone.buoyant);
    EXPECT_EQ(stone.vertical_power, 0.24f);
    EXPECT_EQ(stone.push_sound, snd::kEntitySulfurCubeSlowBouncyPush);
    EXPECT_EQ(gifts(stone), (std::map<u32, Gift>{{attr::kKnockbackResistance, {0.4000000059604645, attr::kAddValue}},
                                                 {attr::kExplosionKnockbackResistance, {0.4000000059604645, attr::kAddValue}},
                                                 {attr::kBounciness, {0.6000000238418579, attr::kAddValue}},
                                                 {attr::kFrictionModifier, {-0.699999988079071, attr::kAddMultipliedTotal}},
                                                 {attr::kAirDragModifier, {-0.9499999992549419, attr::kAddMultipliedTotal}}}));
    EXPECT_EQ(gifts(wool).at(attr::kBounciness), (Gift{1.0, attr::kAddValue}));
    EXPECT_EQ(gifts(wool).at(attr::kAirDragModifier), (Gift{0.7999999523162842, attr::kAddMultipliedTotal}));
    EXPECT_EQ(std::string_view(tables::kGiven[wool.given].id), "minecraft:light_add_knockback_resistance");
}

// FloatProvider.sample of the four kinds there are, of what a data pack may say of a touch: worked out by hand from the jar's
// expressions. (The jar's own has a constant.)
TEST(SulfurCube, HurtsAsMuchAsIsDrawn) {
    struct Dice {
        std::vector<double> of;
        usize at = 0;
        float next_float() { return static_cast<float>(of.at(at++)); }
        double next_double() { return of.at(at++); }
    };
    const auto drawn = [](tables::Amount kind, std::array<float, 4> says, std::vector<double> dice) {
        Dice from{std::move(dice)};
        tables::Touch touch{0, false, kind, {}};
        std::ranges::copy(says, touch.amount);
        const float out = ball::sample(from, touch);
        EXPECT_EQ(from.at, from.of.size());  // (no draw more than vanilla makes)
        return out;
    };
    EXPECT_EQ(drawn(tables::kAlways, {2.5f}, {}), 2.5f);
    EXPECT_EQ(drawn(tables::kUniform, {2.0f, 6.0f}, {0.25}), 3.0f);  // "nextFloat() * (max - min) + min"
    // "min + nextFloat() * (range - (range - plateau) / 2) + nextFloat() * ((range - plateau) / 2)"
    EXPECT_EQ(drawn(tables::kTrapezoid, {1.0f, 9.0f, 4.0f}, {0.5, 0.25}), 1.0f + 0.5f * 6.0f + 0.25f * 2.0f);
    // x = 2 * 0.75 - 1 = 0.5, y = 0: x * sqrt(-2 ln(0.25) / 0.25) = 1.6651092223153954 deviations from the mean, within its ends
    EXPECT_NEAR(drawn(tables::kClampedNormal, {10.0f, 2.0f, 0.0f, 20.0f}, {0.75, 0.5}), 13.330218f, 1e-5f);
    EXPECT_EQ(drawn(tables::kClampedNormal, {10.0f, 2.0f, 0.0f, 12.0f}, {0.75, 0.5}), 12.0f);
    EXPECT_EQ(drawn(tables::kClampedNormal, {-10.0f, 2.0f, 3.0f, 12.0f}, {0.75, 0.5}), 3.0f);
}

// AbstractCubeMob.registerGoals with SulfurCube's addBehaviourGoals. (SulfurCubeTemptGoal: "setFlags(EnumSet.of(Goal.Flag.LOOK))"
// behind TemptGoal's own MOVE and LOOK - with MOVE too it would keep CubeMobKeepOnJumpingGoal from hopping to who tempts it.)
TEST(SulfurCube, WantsWhatACubeWantsAndABlock) {
    struct Goal {
        u32 kind, priority, flags, bits;
        bool operator==(const Goal&) const = default;
    };
    constexpr u32 kMove = 1, kLook = 2, kJump = 4, kEveryTick = 1;
    ASSERT_NE(mobs::kMobOf[et::kSulfurCube], mobs::kNoMob);
    const mobs::Mob& mob = mobs::kMobs[mobs::kMobOf[et::kSulfurCube]];
    std::vector<Goal> goals;
    for (const mobs::GoalRow& r : std::span(mobs::kRows + mob.goals, mob.goal_count))
        goals.push_back({r.kind, r.priority, r.flags, r.bits});
    EXPECT_EQ(goals, (std::vector<Goal>{{mobs::kGoalCubeMobFloat, 1, kMove | kJump, kEveryTick},
                                        {mobs::kGoalCubeMobRandomDirection, 4, kLook, 0},
                                        {mobs::kGoalCubeMobKeepOnJumping, 5, kMove | kJump, 0},
                                        {mobs::kGoalSulfurCubeTempt, 2, kLook, 0},
                                        {mobs::kGoalSulfurCubeSearchForItems, 3, kLook, 0}}));
    EXPECT_EQ(mob.target_count, 0);
    EXPECT_EQ(mob.max_head_x, 0);
    EXPECT_EQ(members_of(mob.food), std::vector<u32>{it::kSlimeBall});
    EXPECT_EQ(mob.offspring, et::kSulfurCube);
    // (How large a young one is its size says: here it is as large as its type.)
    EXPECT_EQ(mob.baby[0], et::kInfo[et::kSulfurCube].width);
    EXPECT_EQ(mob.baby[1], et::kInfo[et::kSulfurCube].height);
    EXPECT_FALSE(mob.in_part);
}

// (Worked out from SulfurCube.knockback as the jar has it, beside this code. "Mth.sin" takes the nearest of its table since 26.4,
// where it took the one below: a quarter of these are others by that.)
TEST(SulfurCube, IsKickedByWhatIsInItAndHowHardItWasHit) {
    // Stone, by a fist and a level look, which goes over it: half as far as it might, and half as high again.
    near(kick(blow(0.0f, 0.0f, -60.0, 0.4125f, 0.24f, 0.4000000059604645, 1.0f)), {0.0, 0.05760000050067901, 0.0989999994635582},
         "level");
    // TNT, by seven of a sword: at its middle; at its foot, which has it fly higher and less far - and what it had is kept.
    near(kick(blow(0.0f, 20.6f, -60.0, 0.4125f, 0.09f, -1.0, 7.0f)), {0.0, 0.5714822888374328, 0.8103266954421997}, "middle");
    near(kick(blow(0.0f, 28.0f, -60.0, 0.4125f, 0.09f, -1.0, 7.0f), 0.0, -3.0, {0.1, -0.0784, 0.2}),
         {0.1, 0.49308228883743277, 0.5078654408454895}, "foot");
    // Five degrees past it: it goes off eight more to that side.
    near(kick(blow(5.0f, 20.6f, -60.0, 0.4125f, 0.09f, -1.0, 7.0f)),
         {0.11274831410184645, 0.5714822888374328, 0.8024444971544555}, "aside");
    // From two blocks over it, and from under it (wool): down and up with who stands there.
    near(kick(blow(0.0f, 45.0f, -58.0, 0.4125f, 0.18f, -1.0, 7.0f)), {0.0, -0.29219831228256227, 0.8730978965759277},
         "from above");
    near(kick(blow(0.0f, -15.0f, -62.0, 0.4125f, 0.18f, -1.0, 7.0f)), {0.0, 1.1429645776748656, 0.2967299222946167},
         "from below");
}

// "powerMultiplier = Mth.sqrt(damage) * (comesFromEffect ? (float) power * 0.25f : 1.0f)": what sprinting and an enchantment add
// is an eighth of the blow here, and `power` is nothing to a blow itself.
TEST(SulfurCube, AnEffectKicksItAQuarterAsHard) {
    ball::Blow b = blow(0.0f, 20.6f, -60.0, 0.4125f, 0.09f, -1.0, 7.0f);
    b.power = 40.0;
    near(kick(b), {0.0, 0.5714822888374328, 0.8103266954421997}, "a blow");
    b.power = 0.5, b.from_effect = true;
    near(kick(b, 0.0, -1.0), {0.0, 0.0714352861046791, 0.10129083693027496}, "an effect");
}

// "Math.clamp(.., -128.0f, 128.0f)", and setDeltaMovement, which takes no velocity that is no number.
TEST(SulfurCube, NoBlowKicksItFurtherThanAClientIsTold) {
    near(kick(blow(0.0f, 20.6f, -60.0, 0.4125f, 0.105f, -2.0, 1.0e6f)), {0.0, 153.6, 128.0}, "a million");
    const std::array<double, 3> had = {0.25, -0.5, 0.75};
    for (const float damage : {std::numeric_limits<float>::quiet_NaN(), -1.0f})
        EXPECT_EQ(kick(blow(0.0f, 20.6f, -60.0, 0.4125f, 0.105f, -2.0, damage), 0.0, -3.0, had), had) << damage;
    // (From nowhere it is thrown up alone: "new Vec3(xd, 0.0, zd).normalize()" of nothing is nothing.)
    const std::array<double, 3> up = kick(blow(0.0f, 20.6f, -60.0, 0.4125f, 0.09f, -1.0, 7.0f), 0.0, 0.0);
    EXPECT_EQ(up[0], 0.0);
    EXPECT_EQ(up[2], 0.0);
    EXPECT_NEAR(up[1], 0.5714822888374328, 1e-6);
}

TEST(SulfurCube, IsPushedOnByWhoWalksIntoIt) {
    const auto shove = [](std::array<double, 3> by, float by_height, bool rides, double speed, bool on_ground,
                          double resistance) {
        ball::Shove s{};
        std::copy_n(by.begin(), 3, s.by);
        s.by_height = by_height, s.rides = rides, s.speed = speed;
        s.at[0] = 8.5, s.at[1] = -60.0, s.at[2] = 8.5;
        s.height = 0.98f, s.on_ground = on_ground, s.resistance = resistance;
        double add[3] = {9, 9, 9};
        return ball::shoved(s, add) ? std::vector<double>{add[0], add[1], add[2]} : std::vector<double>{};
    };
    const auto is = [](const std::vector<double>& v, std::array<double, 3> wanted, const char* what) {
        ASSERT_EQ(v.size(), 3u) << what;
        near({v[0], v[1], v[2]}, wanted, what);
    };
    is(shove({8.5, -60.0, 7.6}, 1.8f, false, 0.2158, true, -1.0), {0.0, 0.07768800617408765, 0.25896001029014587}, "walks");
    is(shove({8.2, -60.0, 7.6}, 1.8f, false, 0.2158, false, 0.4000000059604645), {0.024567103418472853, 0.0, 0.07370131025541841},
       "askew, in the air");
    is(shove({8.5, -60.0, 7.4}, 1.4f, true, 0.3, true, 0.0), {0.0, 0.02880000050067899, 0.09599999785423279}, "rides");
    is(shove({8.5, -60.0, 7.6}, 1.8f, false, 3.0, true, -2.0), {0.0, 0.45000001788139343, 1.5}, "no faster than half a block");
    is(shove({8.5, -60.0, 7.6}, 1.8f, false, 3.0, true, 1.0), {0.0, 0.0, 0.0}, "one that resists it all");
    // PUSH_DISTANCE_THRESHOLD; whoever is on it (and not over it), whoever is under it.
    EXPECT_TRUE(shove({8.5, -60.0, 7.2}, 1.8f, false, 0.2, true, 0.0).empty());
    EXPECT_FALSE(shove({8.5, -60.0 + static_cast<double>(0.98f), 8.0}, 1.8f, false, 0.2, true, 0.0).empty());
    EXPECT_TRUE(shove({8.5, -59.0, 8.0}, 1.8f, false, 0.2, true, 0.0).empty());
    EXPECT_TRUE(shove({8.5, -61.8, 8.0}, 1.7f, false, 0.2, true, 0.0).empty());
}

// Mth.wrapDegrees90: a yaw less this is a quarter of a turn, or none, or two...
TEST(SulfurCube, LiesOnOneOfItsSides) {
    for (const auto& [yaw, past] : {std::pair{0.0f, 0.0f},
                                    {44.0f, 44.0f},
                                    {45.0f, -45.0f},
                                    {90.0f, 0.0f},
                                    {100.0f, 10.0f},
                                    {135.0f, -45.0f},
                                    {-44.0f, -44.0f},
                                    {-45.0f, -45.0f},
                                    {-46.0f, 44.0f},
                                    {359.0f, -1.0f}})
        EXPECT_EQ(ball::past_quarter(yaw), past) << yaw;
}

// SulfurCube.travelInFluid, behind LivingEntity's: "immersion = (fluid height - getFluidJumpThreshold()) + (double) vibeAmount;
// if (immersion > 0.0) ...add(0.0, Math.min(1.0, immersion) * 0.03999999910593033, 0.0)".
TEST(SulfurCube, AFluidBearsWhatFloats) {
    FlatGenerator gen{-64, 24, FlatGenerator::default_layers(), 39};
    Dimension dim{proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression};
    phys::Scratch scratch;
    dim.ticking(0, 0);
    const auto falls = [&](std::string_view fluid, double y, bool buoyant, float bobs, double& deep) {
        for (i32 x = 5; x < 12; ++x)
            for (i32 z = 5; z < 12; ++z)
                for (i32 at = -60; at < -56; ++at) dim.set_block(x, at, z, state_of(fluid));
        dim.update_light();
        dim.end_tick();
        phys::World world{dim, scratch};
        phys::Kind kind = phys::living_kind(et::kSulfurCube);
        phys::resize(kind, 0.98f, 0.98f, 0.35f);
        kind.jump_threshold = static_cast<double>(0.98f) * 0.2;
        kind.buoyant = buoyant, kind.bobs = bobs;
        phys::Motion m{{8.5, y, 8.5}, {0, 0, 0}};
        phys::Body b;
        phys::Steer steer;
        EXPECT_EQ(phys::living_begin(world, kind, m, b), phys::Fate::kStays);
        phys::living_move(world, kind, m, b, steer, 0.0f);
        deep = b.in_water ? b.water_height : b.lava_height;
        return m.vel[1];
    };
    for (const std::string_view fluid : {"minecraft:water", "minecraft:lava"}) {
        double deep = 0.0, as_deep = 0.0;
        // (Four blocks deep, but for what the topmost lacks: at -58 it is under, at -56.5 a third of a block in.)
        const double sinks = falls(fluid, -58.0, false, 0.0f, deep), floats = falls(fluid, -58.0, true, 0.0f, as_deep);
        EXPECT_GT(deep, 0.9) << fluid;
        EXPECT_EQ(deep, as_deep);
        EXPECT_EQ(floats, sinks + std::min(1.0, (deep - static_cast<double>(0.98f) * 0.2) + 0.0) * 0.03999999910593033) << fluid;
        EXPECT_GT(floats, 0.0) << fluid;
        const double high = falls(fluid, -56.35, false, 0.0f, deep), bobbed = falls(fluid, -56.35, true, 0.2f, as_deep);
        ASSERT_TRUE(deep > 0.1 && deep < 0.4) << fluid << " " << deep;
        EXPECT_EQ(bobbed, high + ((deep - static_cast<double>(0.98f) * 0.2) + static_cast<double>(0.2f)) * 0.03999999910593033);
        EXPECT_EQ(falls(fluid, -56.35, true, -0.3f, as_deep), high) << fluid << ": not as deep as that";
    }
    double none = 0.0;
    EXPECT_EQ(falls("minecraft:air", -58.0, true, 0.2f, none), falls("minecraft:air", -58.0, false, 0.0f, none));
}
