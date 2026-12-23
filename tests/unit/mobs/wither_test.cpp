// SPDX-License-Identifier: GPL-3.0-or-later
// The wither, with no game: what its skulls fly like and break, how a blue one is shown, and who is told to have come to see it.
// What it does with its three heads is a scenario's to see (tests/integration/scenarios/wither.py).
#include <gtest/gtest.h>

#include <algorithm>
#include <vector>

#include "entity/store.hpp"
#include "entity/tracker.hpp"
#include "phys/physics.hpp"
#include "proto/frame.hpp"
#include "proto/packets.hpp"
#include "world/block.hpp"
#include "world/collide.hpp"
#include "world/dimension.hpp"

#include "../states.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

using namespace world;
namespace entity_type = proto::gen::entity_type;
namespace ed = proto::gen::entity_data;
namespace cbid = proto::ids::play::cb;
namespace wither = proto::gen::mobs::wither;

namespace {

struct Flat {
    FlatGenerator gen{-64, 24, FlatGenerator::default_layers(), 39};
    Dimension dim{proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression};
    Flat() { dim.ticking(0, 0); }
};

struct Packet {
    u32 id;
    std::vector<u8> body;
};
// What a client was sent since the last time: the frames as they stand, none of them compressed.
std::vector<Packet> packets(base::ByteBuf& out) {
    std::vector<Packet> all;
    proto::Reader r(out.data, out.len);
    while (r.ok && r.remaining()) {
        proto::Reader frame(r.bytes(r.varint()));
        const u32 id = frame.varint();
        all.push_back({id, {frame.p, frame.end}});
    }
    EXPECT_TRUE(r.ok);
    out.clear();
    return all;
}

}  // namespace

// EntityTypeTags.WITHER_FRIENDS is #undead: whom it is not after. (Asked by a binary search.)
TEST(Wither, ItsFriendsAreTheUndead) {
    const auto friends = [](u32 type) {
        return std::binary_search(std::begin(wither::kFriends), std::end(wither::kFriends), type);
    };
    EXPECT_TRUE(std::is_sorted(std::begin(wither::kFriends), std::end(wither::kFriends)));
    for (const u32 type : {entity_type::kZombie, entity_type::kWitherSkeleton, entity_type::kPhantom, entity_type::kZombieHorse,
                           entity_type::kWither})
        EXPECT_TRUE(friends(type)) << type;
    for (const u32 type : {entity_type::kPlayer, entity_type::kCow, entity_type::kIronGolem, entity_type::kCreeper})
        EXPECT_FALSE(friends(type)) << type;
}

// WitherBoss.canDestroy: "!state.isAir() && !state.is(BlockTags.WITHER_IMMUNE)".
TEST(Wither, ItBreaksWhatIsNotImmune) {
    for (const char* block : {"minecraft:obsidian", "minecraft:water", "minecraft:chest", "minecraft:crying_obsidian"})
        EXPECT_TRUE(wither_breaks(state_of(block))) << block;
    for (const char* block : {"minecraft:air", "minecraft:cave_air", "minecraft:bedrock", "minecraft:barrier",
                              "minecraft:reinforced_deepslate", "minecraft:end_portal_frame"})
        EXPECT_FALSE(wither_breaks(state_of(block))) << block;
}

// WitherSkull.getBlockExplosionResistance: to a blue one's blast nothing resists by more than 0.8 but what is immune. (Every ray
// begins with 1.0 * (0.7 + 0.5 * 0.6) = 1.0 and is at 9.1 with its third step: 0.55 left, of which 1.1 * 0.3 = 0.33 is taken by a
// resistance of 0.8, and by obsidian's 1200 all of it. A black one's is a blast like any other.)
TEST(Wither, ABlueSkullBreaksObsidian) {
    Flat world;
    float strengths[kBlastRays];
    std::fill(std::begin(strengths), std::end(strengths), 0.5f);
    BlastScratch scratch;
    std::vector<BlockAt> out;
    const auto goes = [&](const char* block, BlastRule rule) {
        EXPECT_TRUE(world.dim.set_block(9, 0, 8, state_of(block)));
        blast_positions(world.dim, 8.5, 0.5, 8.5, 1.0f, strengths, scratch, out, rule);
        const bool taken = std::any_of(out.begin(), out.end(), [](const BlockAt& b) { return b.x == 9 && b.y == 0 && b.z == 8; });
        world.dim.set_block(9, 0, 8, kAir);
        return taken;
    };
    for (const char* block : {"minecraft:obsidian", "minecraft:water", "minecraft:stone"}) {
        EXPECT_TRUE(goes(block, BlastRule::kBlueSkull)) << block;
        EXPECT_FALSE(goes(block, BlastRule::kPlain)) << block;
    }
    // (What resists less than that resists as it does.)
    EXPECT_TRUE(goes("minecraft:oak_leaves", BlastRule::kBlueSkull));
    EXPECT_TRUE(goes("minecraft:oak_leaves", BlastRule::kPlain));
    EXPECT_FALSE(goes("minecraft:bedrock", BlastRule::kBlueSkull));
    EXPECT_FALSE(goes("minecraft:reinforced_deepslate", BlastRule::kBlueSkull));
}

// WitherSkull.getInertia: "isDangerous() ? 0.73f : super.getInertia()" - and in water as any other (getLiquidInertia: 0.8f). It
// gains a tenth of a block a tick with each (accelerationPower), before that.
TEST(Wither, ABlueSkullIsSlower) {
    Flat flat;
    phys::Scratch scratch;
    phys::World world{flat.dim, scratch};
    const auto speed = [&](const phys::Kind& kind, bool wet) {
        phys::Motion m{{8.5, 0.0, 8.5}, {0.0, 0.0, 1.0}};
        phys::Body b;
        b.in_water = wet;
        phys::Flight f;
        phys::hurting_begin(world, kind, m, b, 0.1, f);
        return m.vel[2];
    };
    EXPECT_EQ(speed(phys::kBlueSkull, false), (1.0 + 0.1) * static_cast<double>(0.73f));
    EXPECT_EQ(speed(phys::kHurting, false), (1.0 + 0.1) * static_cast<double>(0.95f));
    EXPECT_EQ(speed(phys::kBlueSkull, true), (1.0 + 0.1) * static_cast<double>(0.8f));
    EXPECT_EQ(phys::kBlueSkull.width, entity_type::kInfo[entity_type::kWitherSkull].width);
    EXPECT_EQ(phys::kBlueSkull.height, entity_type::kInfo[entity_type::kWitherSkull].height);
}

// A blue skull is told to be one (WitherSkull.DATA_DANGEROUS, BOOLEAN), a black one says nothing of it; and how fast either goes
// is told with what it speeds up by, in one bundle (ServerEntity.sendChanges, of an AbstractHurtingProjectile).
TEST(Wither, ABlueSkullIsShownBlue) {
    entity::Store store(8);
    entity::Tracker tracker(store, proto::kNoCompression, 100);
    entity::Store::Moves moved;
    base::ByteBuf out(4096);
    base::ByteBuf* outs[] = {&out};
    const u32 pi = tracker.spawn(entity_type::kPlayer, true, Uuid{7, 1}, 0, 64, 0, 0, 0, moved, 0);
    tracker.set_view_distance(pi, 8);
    const u32 black = tracker.spawn(entity_type::kWitherSkull, false, Uuid{9, 1}, 2, 64, 2, 0, 0, moved);
    const u32 blue = tracker.spawn(entity_type::kWitherSkull, false, Uuid{9, 2}, 3, 64, 2, 0, 0, moved);
    store.set_dangerous(blue, true);
    tracker.tick(outs);
    using Told = std::vector<std::vector<u8>>;
    const auto shown = [&](const std::vector<Packet>& sent, u32 row) {
        Told data;
        for (const Packet& p : sent) {
            if (p.id != cbid::kSetEntityData) continue;
            proto::Reader r(p.body);
            if (static_cast<i32>(r.varint()) != store.net_id(row)) continue;
            data.emplace_back(r.p, r.end);
        }
        return data;
    };
    const std::vector<u8> is_blue{ed::wither_skull::kDangerous, ed::serializer::kBoolean, 1, 0xFF};
    static_assert(ed::wither_skull::kDangerous == 8);  // (behind Entity's eight)
    // Twice, as in vanilla: with the pairing ("trackedDataValues = entity.getEntityData().getNonDefaultValues()", which leaves
    // dirty what is), and with the first sendDirtyEntityData, for it was set before the skull was added ("packDirty").
    std::vector<Packet> sent = packets(out);
    EXPECT_EQ(shown(sent, blue), (Told{is_blue, is_blue}));
    EXPECT_EQ(shown(sent, black), Told{});
    store.set_dangerous(black, true), store.set_dangerous(blue, true);  // (the one is another from now on, and is told so once)
    tracker.tick(outs);
    sent = packets(out);
    EXPECT_EQ(shown(sent, black), Told{is_blue});
    EXPECT_EQ(shown(sent, blue), Told{});

    store.vx[blue] = 0.5;
    store.flags[blue] |= entity::flag::kNeedsSync;
    bool power = false;
    for (u32 i = 0; i < 20 && !power; ++i) {  // (it is looked at every tenth tick)
        tracker.tick(outs);
        for (const Packet& p : packets(out)) power |= p.id == cbid::kProjectilePower;
    }
    EXPECT_TRUE(power);
}

// ServerEntity.addPairing, removePairing: "entity.startSeenByPlayer(player)", "entity.stopSeenByPlayer(player)", of a type that
// asked to be told: once as a player comes to see it, once as it sees it no more, and of a player that is out of the level.
TEST(Wither, WhoComesToSeeItIsTold) {
    entity::Store store(8);
    entity::Tracker tracker(store, proto::kNoCompression, 100);
    tracker.tell_seen_of(entity_type::kWither);
    entity::Store::Moves moved;
    base::ByteBuf out(4096);
    base::ByteBuf* outs[] = {&out};
    const u32 pi = tracker.spawn(entity_type::kPlayer, true, Uuid{7, 1}, 0, 64, 0, 0, 0, moved, 0);
    tracker.set_view_distance(pi, 8);
    const u32 row = tracker.spawn(entity_type::kWither, false, Uuid{9, 1}, 4, 64, 4, 0, 0, moved);
    tracker.spawn(entity_type::kCow, false, Uuid{9, 2}, 4, 64, 5, 0, 0, moved);
    const u32 slot = store.slot[row];
    const auto told = [&] {
        std::vector<int> all;
        for (const entity::Tracker::Sighting& s : tracker.sightings()) {
            EXPECT_EQ(s.viewer, store.slot[pi]);
            EXPECT_EQ(s.slot, slot);
            all.push_back(s.sees);
        }
        tracker.sightings().clear();
        return all;
    };
    tracker.tick(outs);
    EXPECT_EQ(told(), std::vector<int>{1});
    tracker.tick(outs);
    EXPECT_TRUE(told().empty());
    store.x[row] = 4000.0;  // out of its sight, and back
    tracker.tick(outs);
    EXPECT_EQ(told(), std::vector<int>{0});
    store.x[row] = 4.0;
    tracker.tick(outs);
    EXPECT_EQ(told(), std::vector<int>{1});
    tracker.vanish(pi, outs);
    EXPECT_EQ(told(), std::vector<int>{0});
}
