// SPDX-License-Identifier: GPL-3.0-or-later
// Who sits on whom: the lists (entity/riding.hpp), the seats and the ways off (phys/riding.hpp) in numbers worked out by hand
// from the jar's expressions, what those who see it are told (entity/tracker.hpp), and the packets. What a game makes of it is
// tests/integration/run.py's, and what a vanilla server has of the same tools/vanilla/ride_probe.py's.
#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "entity/riding.hpp"
#include "entity/store.hpp"
#include "entity/tracker.hpp"
#include "phys/riding.hpp"
#include "proto/frame.hpp"
#include "proto/packets.hpp"
#include "world/block.hpp"

#include PROTO_GEN_RIDING_HPP
#include PROTO_GEN_STATIC_IDS_HPP

using namespace proto;
using entity::Riding;
namespace et = proto::gen::entity_type;
namespace gr = proto::gen::riding;
namespace attr = entity::attr;
namespace cbid = ids::play::cb;

namespace {

using Slots = std::vector<u32>;

Slots on(const Riding& r, u32 vehicle) {
    const std::span<const u32> all = r.passengers(vehicle);
    return {all.begin(), all.end()};
}

Slots under(const Riding& r, u32 slot) {
    Slots all;
    r.indirect(slot, all);
    return all;
}

struct Point {
    double at[3];
};
// (Mth.sin is a table of 65536 angles: a quarter turn of it is one to seven places, any other angle is off by half a step of it.)
void expect_at(const Point& p, double x, double y, double z) {
    EXPECT_NEAR(p.at[0], x, 1e-5);
    EXPECT_NEAR(p.at[1], y, 1e-5);
    EXPECT_NEAR(p.at[2], z, 1e-5);
}

Point seat_of(u32 type, i32 place, float yaw, bool young = false, float scale = 1.0f) {
    Point p;
    phys::passenger_point(young ? gr::kRows[type].young : gr::kRows[type].grown, place, scale, yaw, p.at);
    return p;
}

Point camel_seat(const phys::CamelBack& back, float yaw = 0.0f) {
    Point p;
    phys::camel_point(back, yaw, p.at);
    return p;
}

}  // namespace

// ---------------------------------------------------------------------------- the lists

TEST(Riding, APlayerGoesInFrontAndTheRestBehindEachOther) {
    Riding r;
    EXPECT_TRUE(r.none());
    EXPECT_EQ(r.vehicle(3), Riding::kNobody);
    EXPECT_EQ(r.first(3), Riding::kNobody);
    r.board(10, 3, false);
    r.board(11, 3, false);
    EXPECT_FALSE(r.none());
    EXPECT_EQ(on(r, 3), (Slots{10, 11}));
    r.board(1, 3, true);
    EXPECT_EQ(on(r, 3), (Slots{1, 10, 11}));
    EXPECT_EQ(r.first(3), 1u);
    EXPECT_EQ(r.place(3, 11), 2);
    EXPECT_EQ(r.place(3, 12), -1);
    EXPECT_EQ(r.place(12, 11), -1);
    EXPECT_EQ(r.vehicle(10), 3u);
    // Who leaves is missed by nobody: the others keep their order.
    r.leave(10);
    EXPECT_EQ(on(r, 3), (Slots{1, 11}));
    EXPECT_EQ(r.vehicle(10), Riding::kNobody);
    r.leave(10);
    EXPECT_EQ(on(r, 3), (Slots{1, 11}));
}

TEST(Riding, AStackHasOneRootAndIsWalkedFromTheBottomUp) {
    Riding r;
    // 1 carries 2 and 3; 2 carries 4, which carries 5; 3 carries 6.
    r.board(2, 1, false), r.board(3, 1, false), r.board(4, 2, false), r.board(5, 4, false), r.board(6, 3, false);
    for (const u32 slot : {1u, 2u, 3u, 4u, 5u, 6u}) EXPECT_EQ(r.root(slot), 1u) << slot;
    EXPECT_EQ(r.root(7), 7u);
    EXPECT_EQ(under(r, 1), (Slots{2, 4, 5, 3, 6}));  // each before those on it
    EXPECT_EQ(under(r, 2), (Slots{4, 5}));
    EXPECT_EQ(under(r, 5), Slots{});
    EXPECT_TRUE(r.carries(1, 5) && r.carries(2, 5) && r.carries(4, 5));
    EXPECT_FALSE(r.carries(3, 5) || r.carries(5, 1) || r.carries(5, 5));
    EXPECT_TRUE(r.same_vehicle(5, 6) && r.same_vehicle(1, 6) && r.same_vehicle(7, 7));
    EXPECT_FALSE(r.same_vehicle(5, 7) || r.same_vehicle(7, 8));
    // In the middle it comes apart into two.
    r.leave(4);
    EXPECT_EQ(r.root(5), 4u);
    EXPECT_FALSE(r.same_vehicle(5, 6));
    EXPECT_EQ(under(r, 1), (Slots{2, 3, 6}));
}

TEST(Riding, AChangeIsToldOnceAndOneThatIsTakenBackNever) {
    Riding r;
    EXPECT_FALSE(r.take_change(3));
    r.board(10, 3, false);
    EXPECT_TRUE(r.take_change(3));
    EXPECT_FALSE(r.take_change(3));
    EXPECT_FALSE(r.take_change(10));  // (who sits has no list of its own)
    r.leave(10);
    r.board(10, 3, false);
    EXPECT_FALSE(r.take_change(3));
    // The last that is told of one is that nobody is on it - and then there is nothing left of either.
    r.leave(10);
    EXPECT_FALSE(r.none());
    EXPECT_TRUE(r.take_change(3));
    EXPECT_TRUE(r.none());
    // On and off again before anybody was told.
    r.board(10, 3, false);
    r.leave(10);
    EXPECT_FALSE(r.take_change(3));
    EXPECT_TRUE(r.none());
}

TEST(Riding, WhoIsGoneLeavesNothingBehindOnEitherSide) {
    Riding r;
    r.board(2, 1, false), r.board(3, 2, false), r.board(4, 2, false);
    r.forget(2);
    for (const u32 slot : {1u, 2u, 3u, 4u}) {
        EXPECT_EQ(r.vehicle(slot), Riding::kNobody) << slot;
        EXPECT_EQ(on(r, slot), Slots{}) << slot;
    }
    EXPECT_TRUE(r.none());
}

// The flag of the two sides (flag::kMounted) is all that a walk over the table asks: it is on both while either is anything, and
// goes with the last of it. Rows move; who sits on whom is by slots, which do not.
TEST(Riding, TheTableSaysWhoIsAsked) {
    entity::Store s{4};
    entity::Store::Moves mv;
    const auto add = [&](u32 type, u64 id) { return s.handle(s.create(type, false, Uuid{1, id}, 0, 0, 0, 0, 0, mv)); };
    const entity::Handle cow = add(et::kCow, 1), pig = add(et::kPig, 2), hen = add(et::kChicken, 3), bat = add(et::kBat, 4);
    const auto mounted = [&](entity::Handle h) { return s.mounted(s.resolve(h)); };
    s.board(s.resolve(hen), s.resolve(pig), false);
    s.board(s.resolve(bat), s.resolve(hen), false);
    EXPECT_FALSE(mounted(cow));
    EXPECT_TRUE(mounted(pig) && mounted(hen) && mounted(bat));
    EXPECT_NE(s.dirty[s.resolve(pig)] & entity::kPassengersDirty, 0u);
    // The cow in front of them goes, and the last row takes its place.
    s.destroy(s.resolve(cow), mv);
    ASSERT_EQ(mv.n, 1u);
    EXPECT_EQ(s.by_slot(s.riding.vehicle(s.slot[s.resolve(bat)])), s.resolve(hen));
    EXPECT_EQ(s.by_slot(s.riding.vehicle(s.slot[s.resolve(hen)])), s.resolve(pig));
    s.get_off(s.resolve(bat));
    EXPECT_FALSE(mounted(bat));
    EXPECT_TRUE(mounted(hen));  // (it still sits on the pig)
    // What is removed with somebody on it (the game has let them off by then) names nobody's slot.
    s.destroy(s.resolve(pig), mv);
    EXPECT_FALSE(mounted(hen));
    EXPECT_EQ(s.riding.vehicle(s.slot[s.resolve(hen)]), Riding::kNobody);
}

// ---------------------------------------------------------------------------- the seats

// EntityTypes: PIG "passengerAttachments(0.86875f)", HORSE 1.44375f, COW 1.36875f, ZOMBIE 2.0125f and "ridingOffset(-0.7f)",
// CHICKEN "new Vec3(0, 0.7, -0.1)", RAVAGER "new Vec3(0, 2.2625, -0.0625)", LLAMA "new Vec3(0, 1.37, -0.3)"; a player's
// DEFAULT_VEHICLE_ATTACHMENT (0, 0.6, 0). A strider and a villager name none: on top of them.
TEST(RidingPoints, AreThoseOfTheJar) {
    expect_at(seat_of(et::kPig, 0, 0.0f), 0, 0.86875, 0);
    expect_at(seat_of(et::kHorse, 0, 0.0f), 0, 1.44375, 0);
    expect_at(seat_of(et::kCow, 0, 0.0f), 0, 1.36875, 0);
    expect_at(seat_of(et::kZombie, 0, 0.0f), 0, 2.0125, 0);
    expect_at(seat_of(et::kStrider, 0, 0.0f), 0, 1.7, 0);
    expect_at(seat_of(et::kVillager, 0, 0.0f), 0, 1.95, 0);
    // Behind it as it is turned: to the south, the west, the north, the east.
    expect_at(seat_of(et::kChicken, 0, 0.0f), 0, 0.7, -0.1);
    expect_at(seat_of(et::kChicken, 0, 90.0f), 0.1, 0.7, 0);
    expect_at(seat_of(et::kChicken, 0, 180.0f), 0, 0.7, 0.1);
    expect_at(seat_of(et::kChicken, 0, -90.0f), -0.1, 0.7, 0);
    expect_at(seat_of(et::kRavager, 0, 45.0f), 0.0625 * 0.70710678, 2.2625, -0.0625 * 0.70710678);
    // What is scaled has them where it ends (EntityAttachments.scale).
    expect_at(seat_of(et::kLlama, 0, 0.0f, false, 2.0f), 0, 2.74, -0.6);
    // A young one has seats of its own (Pig.BABY_DIMENSIONS: "attach(PASSENGER, 0, 0.5f, 0)").
    expect_at(seat_of(et::kPig, 0, 0.0f, true), 0, 0.5, 0);
}

// EntityAttachments.getClamped: whoever has no place of its own sits where the last one does.
TEST(RidingPoints, TheLastIsForWhoeverComesBehind) {
    constexpr u32 kGhast = et::kHappyGhast;
    expect_at(seat_of(kGhast, 0, 0.0f), 0, 4, 1.7);
    expect_at(seat_of(kGhast, 1, 0.0f), -1.7, 4, 0);
    expect_at(seat_of(kGhast, 2, 0.0f), 0, 4, -1.7);
    expect_at(seat_of(kGhast, 3, 0.0f), 1.7, 4, 0);
    expect_at(seat_of(kGhast, 7, 0.0f), 1.7, 4, 0);
    expect_at(seat_of(kGhast, -1, 0.0f), 0, 4, 1.7);
    expect_at(seat_of(kGhast, 0, 90.0f), -1.7, 4, 0);
}

// getVehicleAttachmentPoint: what is taken off that - by what each sits, on whatever it is.
TEST(RidingPoints, EachSitsByItsOwn) {
    const auto own = [](u32 type, bool young) {
        Point p;
        phys::vehicle_point(young ? gr::kRows[type].young : gr::kRows[type].grown, 1.0f, 90.0f, p.at);
        return p;
    };
    expect_at(own(et::kPlayer, false), 0, 0.6, 0);
    expect_at(own(et::kZombie, false), 0, 0.7, 0);  // "ridingOffset(-0.7f)": Vec3(0, 0.7, 0)
    expect_at(own(et::kSkeleton, false), 0, 0.7, 0);
    expect_at(own(et::kPig, false), 0, 0, 0);
    expect_at(own(et::kZombie, true), 0, 0.1875, 0);  // Zombie.BABY_DIMENSIONS: "attach(VEHICLE, 0, 0.1875f, 0)"
    // A player on a pig: 0.26875 over its feet.
    EXPECT_NEAR(seat_of(et::kPig, 0, 0.0f).at[1] - own(et::kPlayer, false).at[1], 0.26875, 1e-6);
}

// Camel.getPassengerAttachmentPoint: two metres up in front of its middle while it stands; behind the one in front if there are
// two, an animal a fifth further ahead in either place.
TEST(RidingPoints, ACamelCarriesTwoBehindEachOther) {
    phys::CamelBack back{.index = 0, .on = 1, .height = 2.375f, .scale = 1.0f};
    expect_at(camel_seat(back), 0, 2.0, 0.5);
    expect_at(camel_seat(back, 90.0f), -0.5, 2.0, 0);
    back.on = 2;
    expect_at(camel_seat(back), 0, 2.0, 0.5);
    back.index = 1;
    expect_at(camel_seat(back), 0, 2.0, -0.7);
    back.animal = true;
    expect_at(camel_seat(back), 0, 2.0, -0.5);
    back.index = 0;
    expect_at(camel_seat(back), 0, 2.0, 0.7);
    back.on = 1;  // (alone it sits where anybody would)
    expect_at(camel_seat(back), 0, 2.0, 0.5);
}

// getBodyAnchorAnimationYOffset: who sits there goes down with it and up again, and is nowhere at once - at the first tick where
// it was, at the last where it stays. Lying it is 0.945 high (SITTING_DIMENSIONS: less 1.43), its back 0.2 of a block over what
// the height alone would say.
TEST(RidingPoints, ACamelTakesThemAlongAsItLiesDownAndGetsUp) {
    const auto height = [](bool sits, i64 time, bool front, bool moves = true) {
        const phys::CamelBack back{.index = front ? 0 : 1,
                                   .on = 2,
                                   .sits = sits,
                                   .in_transition = moves,
                                   .height = sits ? 0.945f : 2.375f,
                                   .scale = 1.0f,
                                   .pose_time = time};
        return camel_seat(back).at[1];
    };
    constexpr double kUp = 2.0, kDown = 0.945 - 0.375 + 0.2;
    for (const bool front : {true, false}) {
        EXPECT_NEAR(height(true, 0, front), kUp, 1e-6);
        EXPECT_NEAR(height(true, 40, front), kDown, 1e-6);
        EXPECT_NEAR(height(true, 0, front, false), kDown, 1e-6);
        EXPECT_NEAR(height(false, 0, front), kDown, 1e-6);
        EXPECT_NEAR(height(false, 52, front), kUp, 1e-6);
        EXPECT_NEAR(height(false, 0, front, false), kUp, 1e-6);
        EXPECT_NEAR(height(true, 400, front), kDown, 1e-6);  // (no further than it goes)
        for (i64 t = 1; t <= 40; ++t) EXPECT_LE(height(true, t, front), height(true, t - 1, front) + 1e-6) << t;
        for (i64 t = 1; t <= 52; ++t) EXPECT_GE(height(false, t, front), height(false, t - 1, front) - 1e-6) << t;
    }
    // Its forelegs give way first: twenty-eight ticks on the one in front is half of the way down, the other a tenth.
    EXPECT_NEAR(height(true, 28, true), kUp - 0.5 * 1.23, 1e-6);
    EXPECT_NEAR(height(true, 28, false), kUp - 0.1 * 1.23, 1e-6);
}

// ---------------------------------------------------------------------------- the ways off

// Entity.getCollisionHorizontalEscapeVector: half of the two widths and a hair beside it - by the larger of the two parts of the
// direction, so that at a corner it is clear on both sides.
TEST(RidingPoints, ClearOfWhatItSatOn) {
    const auto escape = [](double collider, double colliding, float degrees) {
        Point p;
        phys::escape_vector(collider, colliding, degrees, p.at);
        return p;
    };
    const double clear = (0.9 + 0.6 + 1e-5) / 2.0;
    expect_at(escape(0.9, 0.6, 0.0f), 0, 0, clear);
    expect_at(escape(0.9, 0.6, 90.0f), -clear, 0, 0);
    expect_at(escape(0.9, 0.6, 180.0f), 0, 0, -clear);
    expect_at(escape(0.9, 0.6, 45.0f), -clear, 0, clear);
    expect_at(escape(1.3964844, 0.6, -90.0f), (1.3964844 + 0.6 + 1e-5) / 2.0, 0, 0);
}

// DismountHelper.offsetsForDirection: right, left, behind it to the right and to the left, ahead to the right and to the left,
// behind, ahead.
TEST(RidingPoints, TheEightBlocksAboutItAreAskedInOrder) {
    const auto offsets = [](u32 forward) {
        i32 out[8][2];
        phys::dismount_offsets(forward, out);
        std::vector<std::pair<i32, i32>> all;
        for (const auto& o : out) all.emplace_back(o[0], o[1]);
        return all;
    };
    using All = std::vector<std::pair<i32, i32>>;
    EXPECT_EQ(offsets(world::kNorth), (All{{1, 0}, {-1, 0}, {1, 1}, {-1, 1}, {1, -1}, {-1, -1}, {0, 1}, {0, -1}}));
    EXPECT_EQ(offsets(world::kEast), (All{{0, 1}, {0, -1}, {-1, 1}, {-1, -1}, {1, 1}, {1, -1}, {-1, 0}, {1, 0}}));
}

// ---------------------------------------------------------------------------- who may

TEST(RidingRows, WhatEachClassAndTagSays) {
    const auto row = [](u32 type) -> const gr::Row& { return gr::kRows[type]; };
    // canAddPassenger, getMaxPassengers, couldAcceptPassenger
    EXPECT_EQ(row(et::kPig).room, 1);
    EXPECT_EQ(row(et::kCamel).room, 3);
    EXPECT_EQ(row(et::kHappyGhast).room, 4);
    EXPECT_EQ(row(et::kOakBoat).room, 2);
    EXPECT_EQ(row(et::kOakChestBoat).room, 1);
    EXPECT_NE(row(et::kPlayer).flags & gr::kCarriesNobody, 0);  // (EntityType.canSerialize: a player's is none)
    EXPECT_NE(row(et::kMarker).flags & gr::kCarriesNobody, 0);
    EXPECT_EQ(row(et::kArmorStand).flags & gr::kCarriesNobody, 0);
    // canRide
    EXPECT_NE(row(et::kWarden).flags & gr::kNeverRides, 0);
    EXPECT_NE(row(et::kEnderDragon).flags & gr::kNeverRides, 0);
    // #dismounts_underwater, #non_controlling_rider, #cannot_be_dismounted_by_item_usage
    for (const u32 type : {et::kPig, et::kHorse, et::kCamel, et::kStrider, et::kChicken, et::kSpider})
        EXPECT_NE(row(type).flags & gr::kDismountsUnderwater, 0) << type;
    for (const u32 type : {et::kCow, et::kOakBoat, et::kMinecart, et::kZombie})
        EXPECT_EQ(row(type).flags & gr::kDismountsUnderwater, 0) << type;
    EXPECT_NE(row(et::kSlime).flags & gr::kSteersNothing, 0);
    EXPECT_NE(row(et::kInteraction).flags & gr::kHeldFast, 0);
    EXPECT_EQ(row(et::kZombie).flags & gr::kHeldFast, 0);
    // The classes that are asked for by the seats they have.
    EXPECT_TRUE(entity::is_boat(et::kBambooRaft) && entity::is_boat(et::kCherryChestBoat) && !entity::is_boat(et::kMinecart));
    EXPECT_TRUE(entity::is_cart(et::kTntMinecart) && entity::is_hull(et::kMinecart) && !entity::is_hull(et::kPig));
    EXPECT_TRUE(entity::is_horse(et::kCamel) && entity::is_horse(et::kTraderLlama) && !entity::is_horse(et::kStrider));
}

// ---------------------------------------------------------------------------- what is told

namespace {

struct Packet {
    u32 id;
    std::vector<u8> body;
    Reader read() const { return Reader(body.data(), body.size()); }
    bool operator==(const Packet&) const = default;
};

// A table, its tracker and players who see each other: what each is told with a tick, packet by packet.
struct Field {
    entity::Store s{8};
    entity::Tracker t{s, kNoCompression, 100};
    std::vector<std::unique_ptr<base::ByteBuf>> bufs;
    std::vector<base::ByteBuf*> outs;
    std::vector<u32> cameras;
    u64 ids = 0;

    u32 player(double x) {
        entity::Store::Moves mv;
        const u32 p = t.spawn(et::kPlayer, true, Uuid{1, ++ids}, x, 64, 0.5, 0, 0, mv, static_cast<u32>(bufs.size()));
        bufs.push_back(std::make_unique<base::ByteBuf>(1024));
        outs.push_back(bufs.back().get());
        t.set_view_distance(p, 10);
        return p;
    }
    entity::Handle add(u32 type, double x) {
        entity::Store::Moves mv;
        return s.handle(t.spawn(type, false, Uuid{2, ++ids}, x, 64, 0.5, 0, 0, mv));
    }
    u32 row(entity::Handle h) const { return s.resolve(h); }
    i32 id(entity::Handle h) const { return s.net_id(s.resolve(h)); }

    std::vector<Packet> tick(u32 of) {
        // As Game::prepare_tracker: whose own client a player's is, beside its own.
        cameras.assign(s.players(), entity::kNone);
        bool any = false;
        for (u32 p = 0; p < s.players(); ++p)
            if (const u32 on = s.riding.vehicle(s.slot[p]); on != Riding::kNobody) cameras[p] = s.by_slot(on), any = true;
        t.set_cameras(any ? cameras.data() : nullptr, false);
        t.tick(outs.data());
        t.purses().settle([&](entity::Purses::Debt& d, i64 most) { return t.tell_owed(d, most, outs.data()); });
        t.purses().next_tick();
        std::vector<Packet> got;
        for (u32 p = 0; p < bufs.size(); ++p) {
            Reader r(bufs[p]->data, bufs[p]->len);
            while (r.remaining() && r.ok) {
                const std::span<const u8> frame = r.bytes(r.varint());
                Reader body(frame.data(), frame.size());
                const u32 id = body.varint();
                const std::span<const u8> rest = body.bytes(body.remaining());
                if (p == of) got.push_back({id, {rest.begin(), rest.end()}});
            }
            EXPECT_TRUE(r.ok);
            bufs[p]->clear();
        }
        return got;
    }
};

Packet passengers(i32 vehicle, std::vector<i32> who) {
    u8 buf[256];
    u8* const end = cb::SetPassengers{vehicle, who}.encode(buf);
    return {cbid::kSetPassengers, {buf, end}};
}

usize index_of(const std::vector<Packet>& all, const Packet& p) {
    return static_cast<usize>(std::find(all.begin(), all.end(), p) - all.begin());
}
usize count(const std::vector<Packet>& all, u32 id) {
    return static_cast<usize>(std::count_if(all.begin(), all.end(), [&](const Packet& p) { return p.id == id; }));
}

}  // namespace

TEST(RidingTold, WhoSitsWhereIsSaidOnceToThoseWhoSeeItAndWithItToWhoComes) {
    Field f;
    const u32 a = f.player(0.5);
    const entity::Handle pig = f.add(et::kPig, 4.5), hen = f.add(et::kChicken, 5.5), bat = f.add(et::kBat, 6.5);
    f.tick(a);
    f.s.board(f.row(hen), f.row(pig), false);
    f.t.passengers_changed(f.row(pig));
    std::vector<Packet> got = f.tick(a);
    EXPECT_EQ(index_of(got, passengers(f.id(pig), {f.id(hen)})), 0u) << "ahead of whatever else is said of it";
    EXPECT_EQ(count(got, cbid::kSetPassengers), 1u);
    EXPECT_EQ(count(f.tick(a), cbid::kSetPassengers), 0u);

    f.s.board(f.row(bat), f.row(hen), false);
    f.t.passengers_changed(f.row(hen));
    f.tick(a);
    // Who comes later is told of each as it is shown to it (ServerEntity.sendPairingData: who sits on it, and whoever it sits
    // on): the last of a stack that comes brings its two ends together, in whichever order they are.
    const u32 b = f.player(1.5);
    got = f.tick(b);
    const usize on_pig = index_of(got, passengers(f.id(pig), {f.id(hen)})),
                on_hen = index_of(got, passengers(f.id(hen), {f.id(bat)}));
    ASSERT_LT(on_pig, got.size());
    ASSERT_LT(on_hen, got.size());
    const auto last_said = [&](const Packet& p) {
        usize last = 0;
        for (usize i = 0; i < got.size(); ++i)
            if (got[i] == p) last = i;
        return last;
    };
    const auto shown = [&](entity::Handle h) {
        for (usize i = 0; i < got.size(); ++i)
            if (got[i].id == cbid::kAddEntity)
                if (Reader r = got[i].read(); static_cast<i32>(r.varint()) == f.id(h)) return i;
        return got.size();
    };
    EXPECT_GT(last_said(passengers(f.id(pig), {f.id(hen)})), std::max(shown(pig), shown(hen)));
    EXPECT_GT(last_said(passengers(f.id(hen), {f.id(bat)})), std::max(shown(hen), shown(bat)));

    // Off again: an empty list.
    f.s.get_off(f.row(hen));
    f.t.passengers_changed(f.row(pig));
    got = f.tick(a);
    EXPECT_LT(index_of(got, passengers(f.id(pig), {})), got.size());
    EXPECT_EQ(count(got, cbid::kSetPassengers), 1u);  // (the bat still sits on the hen)
}

// ServerEntity.sendChanges, of a passenger: "if (entity.isPassenger()) { if (rotated) send(new Rot(...)) ... wasRiding = true }"
// - and the first that is said of one that has got off is where it is, whole.
TEST(RidingTold, WhoRidesHasNoMovementOfItsOwn) {
    Field f;
    const u32 a = f.player(0.5);
    const entity::Handle pig = f.add(et::kPig, 4.5), hen = f.add(et::kChicken, 4.5);
    f.tick(a);
    f.s.board(f.row(hen), f.row(pig), false);
    f.t.passengers_changed(f.row(pig));
    for (int i = 0; i < 6; ++i) f.tick(a);
    std::map<i32, usize> moves, turns, syncs;
    const auto watch = [&](int ticks, double step, float turn) {
        moves.clear(), turns.clear(), syncs.clear();
        for (int i = 0; i < ticks; ++i) {
            for (const entity::Handle h : {pig, hen}) {
                const u32 row = f.row(h);
                f.s.x[row] += step, f.s.yaw[row] += turn;
                f.s.flags[row] |= entity::flag::kMoved;
            }
            for (const Packet& p : f.tick(a)) {
                Reader r = p.read();
                const i32 id = static_cast<i32>(r.varint());
                if (p.id == cbid::kMoveEntityPos || p.id == cbid::kMoveEntityPosRot) ++moves[id];
                if (p.id == cbid::kMoveEntityRot) ++turns[id];
                if (p.id == cbid::kEntityPositionSync) ++syncs[id];
            }
        }
    };
    watch(12, 0.25, 0.0f);
    EXPECT_GE(moves[f.id(pig)], 3u);
    EXPECT_EQ(moves[f.id(hen)] + turns[f.id(hen)] + syncs[f.id(hen)], 0u);
    watch(12, 0.0, 10.0f);
    EXPECT_GE(turns[f.id(hen)], 3u);
    EXPECT_EQ(moves[f.id(hen)] + syncs[f.id(hen)], 0u);
    f.s.get_off(f.row(hen));
    f.t.passengers_changed(f.row(pig));
    watch(6, 0.0, 0.0f);
    EXPECT_EQ(syncs[f.id(hen)], 1u);
}

// What a client reads of a mob it merely sees is little (entity::kShown), and its speed is none of it; the client of who sits on
// it moves it, and is told all - as it changes, and with the mob itself where that is shown to it later.
TEST(RidingTold, ItsMountsSpeedIsToldToWhoRidesIt) {
    ASSERT_EQ(entity::kShown & (1ull << attr::kMovementSpeed), 0u);
    Field f;
    const u32 a = f.player(0.5), b = f.player(1.5);
    const entity::Handle horse = f.add(et::kHorse, 2.5);
    f.tick(a);
    const auto faster = [&](double base) {
        const u32 row = f.row(horse);
        f.s.attrs.touch(f.s.slot[row], attr::kMovementSpeed);
        f.s.attrs.set_base(f.s.slot[row], attr::kMovementSpeed, base);
        f.s.flags[row] |= entity::flag::kAttrSync;
    };
    faster(0.25);
    EXPECT_EQ(count(f.tick(a), cbid::kUpdateAttributes), 0u);
    f.s.board(a, f.row(horse), true);
    f.t.passengers_changed(f.row(horse));
    f.tick(a);
    faster(0.3375);
    const std::vector<Packet> got = f.tick(a);
    ASSERT_EQ(count(got, cbid::kUpdateAttributes), 1u);
    for (const Packet& p : got) {
        if (p.id != cbid::kUpdateAttributes) continue;
        Reader r = p.read();
        EXPECT_EQ(static_cast<i32>(r.varint()), f.id(horse));
        EXPECT_EQ(r.varint(), 1u);
        EXPECT_EQ(r.varint(), static_cast<u32>(attr::kMovementSpeed));
        EXPECT_EQ(r.f64(), 0.3375);
        EXPECT_EQ(r.varint(), 0u);
        EXPECT_TRUE(r.done());
    }
    faster(0.2);
    EXPECT_EQ(count(f.tick(b), cbid::kUpdateAttributes), 0u);
}

// Who joins on what it sat on is on it before the chunk that is in has been sent - and nobody is told anything of an entity it
// has not been shown (ChunkMap.TrackedEntity: "sendToTrackingPlayersAndSelf"): what changed in between comes with it.
TEST(RidingTold, NothingIsSaidOfAMountWhoseChunkIsStillToCome) {
    Field f;
    constexpr u32 kSide = 11;
    u64 bits[(kSide * kSide + 63) / 64];
    std::fill(std::begin(bits), std::end(bits), ~0ull);
    const entity::PendingChunks pending[1] = {{bits, -5, -5, kSide, kSide * kSide}};
    f.t.set_pending_chunks(pending);
    const u32 a = f.player(0.5);
    const entity::Handle horse = f.add(et::kHorse, 2.5);
    f.s.board(a, f.row(horse), true);
    f.t.passengers_changed(f.row(horse));
    const u32 row = f.row(horse);
    f.s.attrs.touch(f.s.slot[row], attr::kMovementSpeed);
    f.s.attrs.set_base(f.s.slot[row], attr::kMovementSpeed, 0.3375);
    f.s.flags[row] |= entity::flag::kAttrSync;
    std::vector<Packet> got = f.tick(a);
    EXPECT_EQ(count(got, cbid::kAddEntity), 0u);
    EXPECT_EQ(count(got, cbid::kUpdateAttributes), 0u);

    f.t.set_pending_chunks(nullptr);
    f.s.flags[a] |= entity::flag::kMoved;  // (Game::send_chunks: its view is looked at anew: Tracker::appear)
    got = f.tick(a);
    const auto first = [&](u32 id) {
        return std::find_if(got.begin(), got.end(), [&](const Packet& p) { return p.id == id; }) - got.begin();
    };
    EXPECT_EQ(count(got, cbid::kAddEntity), 1u);
    EXPECT_EQ(count(got, cbid::kUpdateAttributes), 1u);
    EXPECT_LT(first(cbid::kAddEntity), first(cbid::kUpdateAttributes));
}

// ChunkMap.addEntity shows somebody new to whoever is to see it there and then. Here the level's next tick does - but to who gets
// on it before that, whose client is told of it what nobody else's is.
TEST(RidingTold, WhoGetsOnWhatIsNewIsShownItFirst) {
    Field f;
    const u32 a = f.player(0.5), b = f.player(1.5);
    f.tick(a);
    const entity::Handle pig = f.add(et::kPig, 2.5);
    f.t.show_now(a, f.row(pig), *f.outs[a]);
    f.t.show_now(a, f.row(pig), *f.outs[a]);
    EXPECT_TRUE(f.t.sees(a, f.row(pig)));
    EXPECT_FALSE(f.t.sees(b, f.row(pig)));
    EXPECT_EQ(count(f.tick(a), cbid::kAddEntity), 1u) << "once, and not again with the tick";
    EXPECT_TRUE(f.t.sees(b, f.row(pig)));
}

// ---------------------------------------------------------------------------- the packets

TEST(RidingPackets, SetPassengersIsTheVehicleAndAllWhoSitOnIt) {
    const i32 who[] = {7, 300};
    u8 buf[64];
    const cb::SetPassengers p{129, who};
    u8* end = p.encode(buf);
    ASSERT_LE(static_cast<usize>(end - buf), p.bound());
    Reader r(buf, static_cast<usize>(end - buf));
    EXPECT_EQ(r.varint(), 129u);
    EXPECT_EQ(r.varint(), 2u);  // writeVarIntArray: how many, then each
    EXPECT_EQ(r.varint(), 7u);
    EXPECT_EQ(r.varint(), 300u);
    EXPECT_TRUE(r.done());
    const cb::SetPassengers none{129, {}};
    end = none.encode(buf);
    EXPECT_EQ(std::vector<u8>(buf, end), (std::vector<u8>{0x81, 0x01, 0x00}));
}

TEST(RidingPackets, MoveVehicleIsAPlaceAndAWayAndFromAClientWhetherItStands) {
    u8 buf[64];
    const cb::MoveVehicle p{1.5, -60.0, 8.25, 90.0f, -10.0f};
    const u8* const end = p.encode(buf);
    ASSERT_EQ(static_cast<usize>(end - buf), p.bound());
    Reader r(buf, static_cast<usize>(end - buf));
    EXPECT_EQ(r.f64(), 1.5);
    EXPECT_EQ(r.f64(), -60.0);
    EXPECT_EQ(r.f64(), 8.25);
    EXPECT_EQ(r.f32(), 90.0f);
    EXPECT_EQ(r.f32(), -10.0f);
    EXPECT_TRUE(r.done());

    buf[end - buf] = 1;
    Reader said(buf, static_cast<usize>(end - buf) + 1);
    const sb::MoveVehicle m = sb::MoveVehicle::decode(said);
    EXPECT_TRUE(said.done());
    EXPECT_EQ(m.x, 1.5);
    EXPECT_EQ(m.y, -60.0);
    EXPECT_EQ(m.z, 8.25);
    EXPECT_EQ(m.yaw, 90.0f);
    EXPECT_EQ(m.pitch, -10.0f);
    EXPECT_TRUE(m.on_ground);
}

TEST(RidingPackets, PaddlesAreLeftThenRight) {
    const u8 left[] = {1, 0};
    Reader r(left, 2);
    const sb::PaddleBoat b = sb::PaddleBoat::decode(r);
    EXPECT_TRUE(r.done());
    EXPECT_TRUE(b.left);
    EXPECT_FALSE(b.right);
}
