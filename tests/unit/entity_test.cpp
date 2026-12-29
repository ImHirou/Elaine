// SPDX-License-Identifier: GPL-3.0-or-later
// The entity table and the tracker, tested from the outside: a miniature client decodes exactly
// what a player's connection would carry and its picture of the world is compared with the truth.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "entity/store.hpp"
#include "entity/tracker.hpp"
#include "item/stack.hpp"
#include "proto/frame.hpp"
#include "proto/packets.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

using namespace proto;
using entity::Store;
using entity::Tracker;
namespace flag = entity::flag;
namespace cold = entity::cold;
namespace cbid = ids::play::cb;
namespace et = proto::entity_type;
namespace ed = proto::entity_data;

namespace {

// LpVec3.read
void read_lp_vec3(Reader& r, double out[3]) {
    const u64 lowest = r.u8v();
    out[0] = out[1] = out[2] = 0;
    if (lowest == 0) return;
    const u64 middle = r.u8v();
    const u64 buffer = (static_cast<u64>(r.be32()) << 16) | (middle << 8) | lowest;
    u64 scale = lowest & 3;
    if (lowest & 4) scale |= static_cast<u64>(r.varint()) << 2;
    const auto unpack = [](u64 v) { return std::min(static_cast<double>(v & 32767), 32766.0) * 2.0 / 32766.0 - 1.0; };
    out[0] = unpack(buffer >> 3) * static_cast<double>(scale);
    out[1] = unpack(buffer >> 18) * static_cast<double>(scale);
    out[2] = unpack(buffer >> 33) * static_cast<double>(scale);
}

// An item stack as a client reads it (ItemStack.OPTIONAL_STREAM_CODEC). Of the components only
// `damage` is understood - enough to see that a patch travels.
struct Stack {
    u32 item = 0, count = 0;
    i32 damage = -1;  // -1: no patch
    bool operator==(const Stack&) const = default;
    static Stack read(Reader& r) {
        Stack s;
        s.count = r.varint();
        if (!s.count) return s;
        s.item = r.varint();
        const u32 added = r.varint(), removed = r.varint();
        EXPECT_EQ(removed, 0u);
        EXPECT_LE(added, 1u);
        if (added) {
            const u32 type = r.varint();
            if (type == proto::gen::component::kCustomModelData) {  // floats, then three empty lists: a heavy stack
                r.bytes(4 * r.varint());
                EXPECT_EQ(r.varint() + r.varint() + r.varint(), 0u);
                s.damage = -2;
                return s;
            }
            EXPECT_EQ(type, proto::gen::component::kDamage);
            s.damage = static_cast<i32>(r.varint());
        }
        return s;
    }
};
void PrintTo(const Stack& s, std::ostream* os) { *os << "item " << s.item << " x " << s.count << " damage " << s.damage; }

struct Seen {  // one entity as a client holds it
    Uuid uuid;
    u32 type = 0, object = 0;  // (`object`: ClientboundAddEntityPacket.data)
    double base[3] = {};       // VecDeltaCodec base
    double vel[3] = {};
    float yaw = 0, pitch = 0;
    i8 head = 0;
    bool on_ground = false;
    bool bundled = false;
    std::map<u32, double> data;      // accessor -> value (all the values in use fit a double)
    std::vector<u32> steps;          // tick counts of the path steps, in arrival order
    bool at_once = false;            // ...and whether the last of them was to be begun at once (startImmediately)
    std::map<u32, Stack> equipment;  // EquipmentSlot -> what it holds, for the slots that hold something
    Stack item;                      // the ITEM_STACK value among its data, if it has one
};

// What ClientPacketListener does with entity packets, as far as position, rotation and data go.
struct Client {
    i32 own_id = 0;
    i32 threshold = kNoCompression;
    std::map<i32, Seen> seen;
    std::map<u32, double> own_data;
    std::vector<std::string> log;  // "name id" per packet, in order
    bool in_bundle = false;

    static void read_data(Reader& r, std::map<u32, double>& into, Stack* item = nullptr) {
        for (;;) {
            const u32 accessor = r.u8v();
            if (accessor == 0xFF || !r.ok) return;
            const u32 ser = r.varint();
            if (ser == ed::serializer::kByte)
                into[accessor] = r.u8v();
            else if (ser == ed::serializer::kBoolean)
                into[accessor] = r.boolean();
            else if (ser == ed::serializer::kItemStack && item) {
                *item = Stack::read(r);
                into[accessor] = item->count;
            } else if (ser == ed::serializer::kFloat)
                into[accessor] = r.f32();
            else if (ser == ed::serializer::kPose || ser == ed::serializer::kHumanoidArm || ser == ed::serializer::kInt ||
                     ser == ed::serializer::kOptionalBlockState)
                into[accessor] = r.varint();
            // A farm animal's variant and sound variant: a registry id (CowVariant.STREAM_CODEC ...: holderRegistry) -
            // kept here with its serializer, so that a value under the wrong one is seen.
            else if (ser == ed::serializer::kCowVariant || ser == ed::serializer::kCowSoundVariant ||
                     ser == ed::serializer::kPigVariant || ser == ed::serializer::kPigSoundVariant ||
                     ser == ed::serializer::kChickenVariant || ser == ed::serializer::kChickenSoundVariant ||
                     ser == ed::serializer::kFrogVariant || ser == ed::serializer::kCatVariant ||
                     ser == ed::serializer::kCatSoundVariant || ser == ed::serializer::kZombieNautilusVariant)
                into[accessor] = ser * 100.0 + r.varint();
            else if (ser == ed::serializer::kVillagerData) {  // VillagerData.STREAM_CODEC: the kind, the trade, the level
                const u32 kind = r.varint(), trade = r.varint();
                into[accessor] = kind * 10000.0 + trade * 100.0 + r.varint();
            } else if (ser == ed::serializer::kLong) {  // ByteBufCodecs.VAR_LONG: seven bits a byte, the lowest first
                u64 v = 0;
                u32 shift = 0;
                u8 b = 0;
                do {
                    b = r.u8v();
                    v |= static_cast<u64>(b & 0x7F) << shift;
                    shift += 7;
                } while (r.ok && (b & 0x80) && shift < 70);
                EXPECT_EQ(b & 0x80, 0) << "a VarLong of more than ten bytes";
                into[accessor] = static_cast<double>(static_cast<i64>(v));
            } else if (ser == ed::serializer::kParticle) {  // ParticleTypes.STREAM_CODEC: its type, and - of those a cloud has
                                                            // here - four bytes: a colour, a power
                const double kind = r.varint();
                into[accessor] = kind * 4294967296.0 + static_cast<double>(r.be32());
            } else if (ser == ed::serializer::kOptionalUnsignedInt)  // "VarInt.write(output, value.orElse(-1) + 1)"; -1: none
                into[accessor] = ser * 100.0 + r.varint() - 1.0;
            else if (ser == ed::serializer::kDirection ||  // Direction.STREAM_CODEC: its id (kept with its serializer too)
                     ser == ed::serializer::kDyeColor ||   // DyeColor.STREAM_CODEC: likewise
                     // PaintingVariant.STREAM_CODEC: ByteBufCodecs.holder - its number in the registry and one, or zero and all
                     // of it
                     ser == ed::serializer::kPaintingVariant ||
                     ser == ed::serializer::kSnifferState)  // Sniffer.State.STREAM_CODEC: likewise
                into[accessor] = ser * 100.0 + r.varint();
            else if (ser ==
                     ed::serializer::kOptionalBlockPos) {  // whether there is one, then a packed position (all near nought)
                const bool there = r.boolean();
                const u64 at = there ? r.be64() : 0;
                const i64 x = static_cast<i64>(at) >> 38, z = static_cast<i64>(at << 26) >> 38,
                          y = static_cast<i64>(at << 52) >> 52;
                into[accessor] = there ? ser * 1e9 + static_cast<double>(x * 1000000 + y * 1000 + z) : ser * -1e9;
            } else if (ser ==
                       ed::serializer::kOptionalComponent) {  // a name: here the byte array heavy_name makes, by its length
                ASSERT_TRUE(r.boolean());
                ASSERT_EQ(r.u8v(), 7);
                const u32 bytes = r.be32();
                r.bytes(bytes);
                into[accessor] = bytes;
            } else
                FAIL() << "serializer " << ser;
        }
    }
    static void delta(Seen& e, Reader& r) {  // VecDeltaCodec.decode + setBase
        for (double& b : e.base) {
            const i16 d = static_cast<i16>(r.be16());
            if (d) b = (std::floor(b * 4096.0 + 0.5) + d) / 4096.0;
        }
    }

    void feed(base::ByteBuf& buf) {
        const u8* p = buf.data;
        const u8* end = buf.data + buf.len;
        while (p < end) {
            std::span<const u8> body;
            u32 used = 0;
            ASSERT_EQ(frame_split(p, end, kMaxFrame, body, used), FrameStatus::Ok);
            p += used;
            if (threshold >= 0) {  // [0][body] below the threshold, [size][zlib] from it on
                const usize framed = body.size();
                ASSERT_TRUE(frame_inflate(body, threshold, body));
                ASSERT_EQ(body.size() + 1 == framed, body.size() < static_cast<usize>(threshold))
                    << "stored and compressed frames are on the wrong sides of the threshold";
            }
            Reader r(body);
            const u32 id = r.varint();
            if (id == cbid::kBundleDelimiter) {
                in_bundle = !in_bundle;
                log.push_back("bundle");
                ASSERT_TRUE(r.done());
                continue;
            }
            if (id == cbid::kRemoveEntities) {
                ASSERT_EQ(r.varint(), 1u);
                const i32 eid = static_cast<i32>(r.varint());
                ASSERT_EQ(seen.erase(eid), 1u) << "removed an entity the client never had: " << eid;
                log.push_back("remove " + std::to_string(eid));
                ASSERT_TRUE(r.done());
                continue;
            }
            if (id == cbid::kEntityEvent) {  // the one packet here whose entity id is a plain int
                const i32 who = static_cast<i32>(r.be32());
                const u8 event = r.u8v();
                ASSERT_EQ(seen.count(who), 1u) << "an event for an unknown entity";
                if (event == cb::EntityEvent::kSwapHands) {  // LivingEntity.handleEntityEvent(55)
                    auto& eq = seen[who].equipment;
                    const Stack main = eq.count(0) ? eq[0] : Stack(), off = eq.count(1) ? eq[1] : Stack();
                    eq.erase(0), eq.erase(1);
                    if (off.count) eq[0] = off;
                    if (main.count) eq[1] = main;
                }
                log.push_back("event " + std::to_string(who) + " " + std::to_string(event));
                ASSERT_TRUE(r.done());
                continue;
            }
            const i32 eid = static_cast<i32>(r.varint());
            if (id == cbid::kAddEntity) {
                ASSERT_NE(eid, own_id) << "shown itself";
                ASSERT_EQ(seen.count(eid), 0u) << "added twice: " << eid;
                Seen& e = seen[eid];
                e.uuid = r.uuid();
                e.type = r.varint();
                for (double& b : e.base) b = r.f64();
                read_lp_vec3(r, e.vel);
                e.pitch = unpack_degrees(r.u8v());
                e.yaw = unpack_degrees(r.u8v());
                e.head = static_cast<i8>(r.u8v());
                // HangingEntity.getAddEntityPacket: "getDirection().get3DDataValue()"; FishingHook's: the id of whose it is; of
                // all else here nothing
                e.object = r.varint();
                EXPECT_TRUE(entity::hangs(e.type) || e.type == et::kFishingBobber || e.object == 0u) << e.object;
                e.bundled = in_bundle;
                log.push_back("add " + std::to_string(eid));
            } else if (id == cbid::kSetEntityData) {
                if (eid == own_id) {
                    read_data(r, own_data);
                } else {
                    ASSERT_EQ(seen.count(eid), 1u) << "data for an unknown entity";
                    read_data(r, seen[eid].data, &seen[eid].item);
                }
                log.push_back("data " + std::to_string(eid));
            } else if (id == cbid::kSetEquipment) {  // handleSetEquipment
                ASSERT_EQ(seen.count(eid), 1u) << "equipment of an unknown entity";
                std::string line = "equip " + std::to_string(eid);
                for (bool more = true; more && r.ok;) {
                    const u8 slot = r.u8v();
                    more = slot & 0x80;
                    const Stack stack = Stack::read(r);
                    if (stack.count)
                        seen[eid].equipment[slot & 0x7F] = stack;
                    else
                        seen[eid].equipment.erase(slot & 0x7F);
                    line += " " + std::to_string(slot & 0x7F);
                }
                log.push_back(line);
            } else if (id == cbid::kTakeItemEntity) {
                ASSERT_EQ(seen.count(eid), 1u) << "an unknown item was taken";
                const u32 collector = r.varint(), amount = r.varint();
                log.push_back("take " + std::to_string(eid) + " by " + std::to_string(collector) + " x " +
                              std::to_string(amount));
            } else {
                ASSERT_EQ(seen.count(eid), 1u) << "packet " << id << " for an unknown entity " << eid;
                Seen& e = seen[eid];
                if (id == cbid::kMoveEntityPos || id == cbid::kMoveEntityPosRot) {
                    const u32 props = r.varint();
                    ASSERT_LE(props >> 1, 1u);
                    if (props >> 1) {
                        e.at_once = r.boolean();
                        e.steps.push_back(r.varint());
                    }
                    delta(e, r);
                    if (id == cbid::kMoveEntityPosRot) {
                        e.yaw = unpack_degrees(r.u8v());
                        e.pitch = unpack_degrees(r.u8v());
                    }
                    e.on_ground = props & 1;
                    log.push_back((id == cbid::kMoveEntityPos ? "pos " : "posrot ") + std::to_string(eid));
                } else if (id == cbid::kMoveEntityRot) {
                    e.on_ground = r.boolean();
                    e.yaw = unpack_degrees(r.u8v());
                    e.pitch = unpack_degrees(r.u8v());
                    log.push_back("rot " + std::to_string(eid));
                } else if (id == cbid::kEntityPositionSync) {
                    const u32 kind = r.varint();
                    ASSERT_LE(kind, 1u);
                    if (kind) {
                        ASSERT_EQ(r.varint(), 1u);
                    }
                    for (double& b : e.base) b = r.f64();
                    if (kind) {
                        e.steps.push_back(r.varint());
                        e.at_once = r.boolean();
                    }
                    e.yaw = r.f32();
                    e.pitch = r.f32();
                    e.head = static_cast<i8>(pack_degrees(r.f32()));
                    e.on_ground = r.boolean();
                    log.push_back("sync " + std::to_string(eid));
                } else if (id == cbid::kRotateHead) {
                    e.head = static_cast<i8>(r.u8v());
                    log.push_back("head " + std::to_string(eid));
                } else if (id == cbid::kSetEntityMotion) {
                    read_lp_vec3(r, e.vel);
                    log.push_back("motion " + std::to_string(eid));
                } else {
                    FAIL() << "unexpected packet " << id;
                }
            }
            ASSERT_TRUE(r.done()) << "packet " << id;
        }
        ASSERT_FALSE(in_bundle) << "a bundle was left open";
        buf.clear();
    }
    // ItemEntity.tick begins "if (getItem().isEmpty()) discard()", on a client too: an item that lies on the ground and is none
    // is gone with the client's next tick, and what is said of it later finds nobody. (Which fails here: "an unknown entity".)
    void tick() {
        std::erase_if(seen, [](const auto& one) { return one.second.type == et::kItem && one.second.item.count == 0; });
    }
};

// The part of server::Game that owns players: one output buffer and one client per player row,
// kept in step with the store's row moves.
struct World {
    // Seats for the most players a test here has (151), as the game's max-players: what is not a
    // player has an id above them.
    static constexpr u32 kSeats = 160;
    Store store{kSeats};
    Tracker tracker;
    entity::Seats seats{kSeats};
    std::vector<std::unique_ptr<base::ByteBuf>> bufs;
    std::vector<base::ByteBuf*> outs;
    std::vector<std::unique_ptr<Client>> clients;
    std::vector<u32> views;  // per player row, in chunks
    u64 next_uuid = 1;

    i32 threshold;

    explicit World(i32 threshold_ = kNoCompression, u32 range_percent = 100)
        : tracker(store, threshold_, range_percent), threshold(threshold_) {}

    u32 add_player(double x, double y, double z, u32 view_chunks) {
        Store::Moves mv;
        const u32 seat = seats.take();
        EXPECT_NE(seat, entity::kNone);
        const u32 p = tracker.spawn(et::kPlayer, true, Uuid{7, next_uuid++}, x, y, z, 0, 0, mv, seat);
        EXPECT_EQ(p, bufs.size());
        bufs.push_back(std::make_unique<base::ByteBuf>(1024));
        outs.push_back(bufs.back().get());
        clients.push_back(std::make_unique<Client>());
        clients.back()->own_id = store.net_id(p);
        clients.back()->threshold = threshold;
        views.push_back(view_chunks);
        tracker.set_view_distance(p, view_chunks);
        return p;
    }
    u32 add(u32 type, double x, double y, double z) {
        Store::Moves mv;
        const u32 e = tracker.spawn(type, false, Uuid{9, next_uuid++}, x, y, z, 0, 0, mv);
        if (type == et::kItem) store.set_item(e, item::ItemStack(proto::gen::item::kStone, 1));  // (one is never none)
        return e;
    }
    void remove(u32 e) {
        const u32 players = store.players();
        if (e < players) seats.give(store.slot[e]);  // as Game::remove_player
        Store::Moves mv;
        tracker.despawn(e, outs.data(), mv);
        if (e < players) {  // as Game::remove_player: the last player takes the row
            const u32 last = players - 1;
            if (e != last) {
                bufs[e] = std::move(bufs[last]);
                clients[e] = std::move(clients[last]);
                views[e] = views[last];
            }
            bufs.pop_back();
            clients.pop_back();
            views.pop_back();
            outs.clear();
            for (auto& b : bufs) outs.push_back(b.get());
        }
    }
    void move(u32 e, double x, double y, double z) {
        store.x[e] = x;
        store.y[e] = y;
        store.z[e] = z;
        if (e < store.players()) store.flags[e] |= flag::kMoved;  // what a movement packet does
    }
    // One server tick: the tracker, what is owed (Game::settle_debts), then the players' own tick (the head follows the body).
    void tick() {
        tracker.tick(outs.data());
        tracker.purses().settle([&](entity::Purses::Debt& d, i64 most) { return tracker.tell_owed(d, most, outs.data()); });
        tracker.purses().next_tick();
        for (u32 p = 0; p < store.players(); ++p) {
            store.head_yaw[p] = store.yaw[p];
            clients[p]->feed(*bufs[p]);
            clients[p]->tick();
        }
    }
    void ticks(int n) {
        for (int i = 0; i < n; ++i) tick();
    }
    Client& client(u32 p) { return *clients[p]; }
    const Seen& view(u32 viewer, u32 e) { return clients[viewer]->seen.at(store.net_id(e)); }
    bool shown(u32 viewer, u32 e) { return clients[viewer]->seen.count(store.net_id(e)) != 0; }
    // ChunkMap.TrackedEntity.updatePlayer, the scalar way.
    bool in_range(u32 viewer, u32 e) const {
        if (viewer == e) return false;
        const double dx = store.x[viewer] - store.x[e], dz = store.z[viewer] - store.z[e];
        const double range = std::min<double>(et::kInfo[store.type[e]].tracking_range * 16, views[viewer] * 16);
        return !(dx * dx + dz * dz > range * range);
    }
};

std::vector<std::string> take(std::vector<std::string>& log) {
    std::vector<std::string> out;
    out.swap(log);
    return out;
}
using Log = std::vector<std::string>;

constexpr u32 kHealth = ed::living_entity::kHealth, kFlags = ed::entity::kSharedFlags;

}  // namespace

// ---------------------------------------------------------------------------- store

TEST(EntityStore, PlayersStayInFrontAndMovesAreReported) {
    Store s{4};  // seats 0..3: what is not a player has a slot from 4 up
    Store::Moves mv;
    const u32 m0 = s.create(et::kPig, false, Uuid{0, 1}, 1, 0, 0, 0, 0, mv);
    const u32 m1 = s.create(et::kCow, false, Uuid{0, 2}, 2, 0, 0, 0, 0, mv);
    EXPECT_EQ(m0, 0u);
    EXPECT_EQ(m1, 1u);
    EXPECT_EQ(mv.n, 0u);
    const entity::Handle pig = s.handle(m0), cow = s.handle(m1);

    // A player takes row 0; the pig that was there goes to the end.
    const u32 p0 = s.create(et::kPlayer, true, Uuid{0, 3}, 3, 0, 0, 0, 0, mv, 2);
    EXPECT_EQ(p0, 0u);
    ASSERT_EQ(mv.n, 1u);
    EXPECT_EQ(mv.m[0].from, 0u);
    EXPECT_EQ(mv.m[0].to, 2u);
    EXPECT_EQ(s.players(), 1u);
    EXPECT_EQ(s.size(), 3u);
    EXPECT_EQ(s.resolve(pig), 2u);
    EXPECT_EQ(s.resolve(cow), 1u);
    EXPECT_EQ(s.x[s.resolve(pig)], 1.0);
    EXPECT_EQ(s.type[s.resolve(cow)], et::kCow);
    const u32 p1 = s.create(et::kPlayer, true, Uuid{0, 4}, 4, 0, 0, 0, 0, mv, 3);
    EXPECT_EQ(p1, 1u);
    EXPECT_EQ(s.resolve(cow), 3u);
    const entity::Handle h0 = s.handle(p0), h1 = s.handle(p1);

    // Network ids are slot + 1 - a player's its seat's, the others' from the seats up in creation
    // order - and find their rows wherever those went.
    EXPECT_EQ(s.net_id(s.resolve(pig)), 5);
    EXPECT_EQ(s.net_id(s.resolve(cow)), 6);
    EXPECT_EQ(s.net_id(p0), 3);
    EXPECT_EQ(s.net_id(p1), 4);
    EXPECT_EQ(s.by_net_id(5), s.resolve(pig));
    EXPECT_EQ(s.by_net_id(4), p1);
    EXPECT_EQ(s.by_net_id(1), entity::kNone);  // a seat nobody sits in
    EXPECT_EQ(s.by_net_id(7), entity::kNone);
    EXPECT_EQ(s.by_net_id(0), entity::kNone);

    // Removing the first player: the last player fills its row, the last entity fills that one.
    s.destroy(p0, mv);
    ASSERT_EQ(mv.n, 2u);
    EXPECT_EQ(mv.m[0].from, 1u);
    EXPECT_EQ(mv.m[0].to, 0u);
    EXPECT_EQ(mv.m[1].from, 3u);
    EXPECT_EQ(mv.m[1].to, 1u);
    EXPECT_EQ(s.players(), 1u);
    EXPECT_EQ(s.size(), 3u);
    EXPECT_EQ(s.resolve(h0), entity::kNone);
    EXPECT_EQ(s.resolve(h1), 0u);
    EXPECT_EQ(s.x[0], 4.0);
    EXPECT_EQ(s.resolve(cow), 1u);
    EXPECT_EQ(s.resolve(pig), 2u);
    EXPECT_EQ(s.by_net_id(3), entity::kNone);

    // The freed seat is no slot for anything else: a zombie gets the next slot above the seats...
    const u32 m2 = s.create(et::kZombie, false, Uuid{0, 5}, 5, 0, 0, 0, 0, mv);
    EXPECT_EQ(s.net_id(m2), 7);
    EXPECT_EQ(s.by_net_id(3), entity::kNone);
    // ...and the next player seated there has the id again, under a new generation: the old handle stays dead.
    const u32 p2 = s.create(et::kPlayer, true, Uuid{0, 6}, 6, 0, 0, 0, 0, mv, 2);
    EXPECT_EQ(s.net_id(p2), 3);
    EXPECT_NE(s.handle(p2), h0);
    EXPECT_EQ(s.resolve(h0), entity::kNone);
    EXPECT_EQ(s.resolve(s.handle(p2)), p2);
    EXPECT_EQ(s.resolve(s.handle(m2)), m2);
    EXPECT_EQ(s.resolve(0), entity::kNone);
    EXPECT_EQ(s.handle(m2), entity::handle_of(0, 1, 6)) << "its slot, its first generation, and dimension 0";

    // A non-player's freed slot is another non-player's, once it has rested.
    const entity::Handle zombie = s.handle(m2);
    s.destroy(m2, mv);
    s.clock_ms += Store::kRestMs;
    const u32 m3 = s.create(et::kSheep, false, Uuid{0, 7}, 7, 0, 0, 0, 0, mv);
    EXPECT_EQ(s.net_id(m3), 7);
    EXPECT_NE(s.handle(m3), zombie);
    EXPECT_EQ(s.resolve(zombie), entity::kNone);

    // Type facts land in the flags.
    EXPECT_TRUE(s.flags[m3] & flag::kLiving);
    EXPECT_TRUE(s.flags[m3] & flag::kTrackDeltas);
    EXPECT_FALSE(s.flags[0] & flag::kTrackDeltas);  // the player
    const u32 item = s.create(et::kItem, false, Uuid{0, 6}, 0, 0, 0, 0, 0, mv);
    EXPECT_FALSE(s.flags[item] & flag::kLiving);
}

TEST(EntityStore, TheSlotsBelowTheSeatsArePlayers) {
    Store s{3};
    Store::Moves mv;
    EXPECT_EQ(s.seats(), 3u);
    EXPECT_EQ(s.slot_count(), 3u);  // the seats are slots from the start, free
    for (u32 seat = 0; seat < 3; ++seat) EXPECT_EQ(s.by_slot(seat), entity::kNone);
    const u32 pig = s.create(et::kPig, false, Uuid{1, 1}, 0, 0, 0, 0, 0, mv);
    EXPECT_EQ(s.slot[pig], 3u);
    EXPECT_EQ(s.net_id(pig), 4);
    // A player is made in the seat it is given, whichever that is and in whatever order.
    const u32 a = s.create(et::kPlayer, true, Uuid{1, 2}, 0, 0, 0, 0, 0, mv, 1);
    EXPECT_EQ(s.slot[a], 1u);
    EXPECT_EQ(s.net_id(a), 2);
    const u32 b = s.create(et::kPlayer, true, Uuid{1, 3}, 0, 0, 0, 0, 0, mv, 0);
    EXPECT_EQ(s.slot[b], 0u);
    EXPECT_EQ(s.net_id(b), 1);
    EXPECT_EQ(s.by_net_id(1), b);
    EXPECT_EQ(s.slot_count(), 4u);
}

TEST(EntityStore, SeatsGiveTheLowestFree) {
    entity::Seats seats{130};  // three words, the last with two seats
    EXPECT_EQ(seats.count(), 130u);
    for (u32 i = 0; i < 130; ++i) ASSERT_EQ(seats.take(), i);
    EXPECT_EQ(seats.take(), entity::kNone);  // full: the bits past the last seat are no seats
    seats.give(70);
    seats.give(3);
    seats.give(129);
    EXPECT_EQ(seats.take(), 3u);
    EXPECT_EQ(seats.take(), 70u);
    EXPECT_EQ(seats.take(), 129u);
    EXPECT_EQ(seats.take(), entity::kNone);
    entity::Seats none{0};
    EXPECT_EQ(none.take(), entity::kNone);
    entity::Seats word{64};
    for (u32 i = 0; i < 64; ++i) ASSERT_EQ(word.take(), i);
    EXPECT_EQ(word.take(), entity::kNone);
}

TEST(EntityStore, RoomIsWhatIsLeftAboveTheSeats) {
    // (Sixteen million rows. At the edge itself a table that ends sooner is tried: ATableThatIsFullSaysSo.)
    Store s{500};
    Store::Moves mv;
    EXPECT_EQ(s.room(), entity::kMaxEntities - 500);
    EXPECT_FALSE(s.full());
    const entity::Handle pig = s.handle(s.create(et::kPig, false, Uuid{2, 1}, 0, 0, 0, 0, 0, mv));
    EXPECT_EQ(s.room(), entity::kMaxEntities - 501);
    // A player takes no room: its seat is its own.
    const u32 player = s.create(et::kPlayer, true, Uuid{2, 2}, 0, 0, 0, 0, 0, mv, 0);
    EXPECT_EQ(s.room(), entity::kMaxEntities - 501);
    s.destroy(s.resolve(pig), mv);
    EXPECT_EQ(s.room(), entity::kMaxEntities - 500);
    s.destroy(player, mv);
    EXPECT_EQ(s.room(), entity::kMaxEntities - 500);
    Store seatless;
    EXPECT_EQ(seatless.room(), entity::kMaxEntities);
}

// A client goes on naming what is gone for as long as its line takes to say so: what was freed first is the first to be given
// again, and nothing before it has rested.
TEST(EntityStore, AFreedSlotRests) {
    Store s{2};
    Store::Moves mv;
    s.clock_ms = ~0u - 1000;  // (and the clock goes round)
    const auto made = [&] { return s.net_id(s.create(et::kItem, false, Uuid{4, 1}, 0, 0, 0, 0, 0, mv)); };
    const auto gone = [&](i32 id) { s.destroy(s.by_net_id(id), mv); };
    for (i32 id = 3; id < 7; ++id) ASSERT_EQ(made(), id);
    gone(5);
    s.clock_ms += 500;
    gone(3);
    EXPECT_EQ(made(), 7);  // both rest
    s.clock_ms += Store::kRestMs - 501;
    EXPECT_EQ(made(), 8);
    s.clock_ms += 1;
    EXPECT_EQ(made(), 5);
    EXPECT_EQ(made(), 9);  // the other has half a second to go
    s.clock_ms += 500;
    gone(4);
    EXPECT_EQ(made(), 3);
    EXPECT_EQ(made(), 10);
    s.clock_ms += Store::kRestMs;
    EXPECT_EQ(made(), 4);
    EXPECT_EQ(made(), 11);
    for (i32 id = 3; id < 12; ++id) EXPECT_NE(s.by_net_id(id), entity::kNone) << id;
}

// What is kept by slot is as long as the highest: only so many rest, and then the one that has rested longest is given.
TEST(EntityStore, SoManyRestAndNoMore) {
    Store s;
    Store::Moves mv;
    const auto made_and_gone = [&] {
        const u32 row = s.create(et::kItem, false, Uuid{4, 2}, 0, 0, 0, 0, 0, mv), slot = s.slot[row];
        s.destroy(row, mv);
        return slot;
    };
    for (u32 i = 0; i <= Store::kMostResting; ++i) ASSERT_EQ(made_and_gone(), i);
    for (u32 i = 0; i < 100; ++i) ASSERT_EQ(made_and_gone(), i);
    EXPECT_EQ(s.slot_count(), Store::kMostResting + 1);
}

// A client numbers a dragon's parts itself, the dragon's id and one to eight: they are nobody else's, ever, and name the dragon.
TEST(EntityStore, ADragonTakesNineSlotsInARow) {
    Store s{3};
    Store::Moves mv;
    const auto make = [&](u32 type) { return s.net_id(s.create(type, false, Uuid{5, 1}, 0, 0, 0, 0, 0, mv)); };
    const auto gone = [&](i32 id) { s.destroy(s.by_net_id(id), mv); };
    const auto part_of = [&](i32 id) -> std::pair<i32, u32> {
        u32 part = 99;
        const u32 row = s.dragon_of_part(id, part);
        return {row == entity::kNone ? 0 : s.net_id(row), part};
    };
    const u32 whole = s.room();
    ASSERT_EQ(make(et::kPig), 4);
    const i32 dragon = make(et::kEnderDragon);
    ASSERT_EQ(dragon, 5);
    ASSERT_EQ(make(et::kCow), 14);
    EXPECT_EQ(s.room(), whole - 11);
    EXPECT_EQ(s.slot_count(), 14u);  // (the seats among them)
    const entity::Handle h = s.handle(s.by_net_id(dragon));
    for (u32 k = 0; k < entity::kDragonParts; ++k) {
        const i32 id = dragon + 1 + static_cast<i32>(k);
        EXPECT_EQ(s.by_net_id(id), entity::kNone);
        EXPECT_EQ(part_of(id), (std::pair<i32, u32>{dragon, k}));
    }
    // Nobody else's number is a part: not the dragon's own, nor its neighbours', nor what no client was told.
    for (const i32 id : {dragon, dragon - 1, dragon + 9, dragon + 10, 0, 1, -1, INT32_MIN, INT32_MAX})
        EXPECT_EQ(part_of(id).first, 0) << id;

    // Gone, the nine rest together: what is made meanwhile, or when they have rested, is given none of them.
    gone(dragon);
    EXPECT_EQ(s.resolve(h), entity::kNone);
    EXPECT_EQ(part_of(dragon + 3).first, 0);
    EXPECT_EQ(s.room(), whole - 11);  // (eleven that no pig may have)
    EXPECT_EQ(make(et::kEnderDragon), 15);
    s.clock_ms += Store::kRestMs;
    EXPECT_EQ(make(et::kPig), 24);
    // ...and the next dragon has them again, under a new generation.
    EXPECT_EQ(make(et::kEnderDragon), dragon);
    EXPECT_NE(s.handle(s.by_net_id(dragon)), h);
    EXPECT_EQ(part_of(dragon + 8), (std::pair<i32, u32>{dragon, 7}));
    // A player takes the first row behind the players: whose it was is moved, and is a dragon with its parts as before.
    s.create(et::kPlayer, true, Uuid{5, 2}, 0, 0, 0, 0, 0, mv, 1);
    EXPECT_EQ(part_of(dragon + 1), (std::pair<i32, u32>{dragon, 0}));
    EXPECT_EQ(part_of(3).first, 0);  // (its seat, and the pig's number below)
}

// A dragon a tick, made and gone: the table grows by those that rest, and no further.
TEST(EntityStore, SoManyDragonsRestAndNoMore) {
    Store s;
    Store::Moves mv;
    const auto made_and_gone = [&] {
        const u32 row = s.create(et::kEnderDragon, false, Uuid{5, 3}, 0, 0, 0, 0, 0, mv), slot = s.slot[row];
        s.destroy(row, mv);
        return slot;
    };
    const u32 most = Store::kMostResting / entity::kDragonSlots + 1;
    for (u32 i = 0; i < most; ++i) ASSERT_EQ(made_and_gone(), i * entity::kDragonSlots);
    for (u32 i = 0; i < 20; ++i) ASSERT_EQ(made_and_gone(), i * entity::kDragonSlots);
    EXPECT_EQ(s.slot_count(), most * entity::kDragonSlots);
}

// Whoever makes something asks full() first, and is given a slot whenever that said no: to the last of them, whatever rests.
TEST(EntityStore, ATableThatIsFullSaysSo) {
    constexpr u32 kSeats = 3, kMost = 40;
    Store s{kSeats, 0, kMost};
    Store::Moves mv;
    const auto make = [&](u32 type) { return s.net_id(s.create(type, false, Uuid{6, 1}, 0, 0, 0, 0, 0, mv)); };
    const auto gone = [&](i32 id) { s.destroy(s.by_net_id(id), mv); };
    std::vector<i32> pigs, dragons;
    for (u32 i = 0; i < 3; ++i) dragons.push_back(make(et::kEnderDragon));  // 3 + 27 slots: ten are left
    EXPECT_EQ(s.room(), 10u);
    pigs.push_back(make(et::kPig));
    // Nine are left, which a fourth dragon would take whole.
    EXPECT_FALSE(s.full());
    pigs.push_back(make(et::kPig));
    // Eight are: a pig would have room, but who asks may be about to make a dragon.
    EXPECT_EQ(s.room(), 8u);
    EXPECT_TRUE(s.full());
    // A dragon that is gone leaves its nine to a dragon, though they have not rested - and to nobody else.
    gone(dragons[1]);
    EXPECT_FALSE(s.full());
    EXPECT_EQ(s.room(), 8u);
    for (u32 i = 0; i < 8; ++i) {
        ASSERT_FALSE(s.full()) << i;
        pigs.push_back(make(et::kPig));
        EXPECT_LE(pigs.back(), static_cast<i32>(kMost));
    }
    EXPECT_EQ(s.room(), 0u);
    EXPECT_TRUE(s.full());
    EXPECT_EQ(s.slot_count(), kMost);
    // A pig that is gone leaves room for one, at once: the one slot that there is.
    const entity::Handle was = s.handle(s.by_net_id(pigs[4]));
    gone(pigs[4]);
    ASSERT_FALSE(s.full());
    EXPECT_EQ(make(et::kEnderDragon), dragons[1]);
    EXPECT_TRUE(s.full());  // (room for a pig, none for a dragon)
    EXPECT_EQ(s.room(), 1u);
    EXPECT_EQ(make(et::kPig), pigs[4]);
    EXPECT_EQ(s.resolve(was), entity::kNone);
    EXPECT_TRUE(s.full());
    EXPECT_EQ(s.room(), 0u);
    EXPECT_EQ(s.slot_count(), kMost);
    // A player has a seat whatever else there is.
    EXPECT_EQ(s.slot[s.create(et::kPlayer, true, Uuid{6, 2}, 0, 0, 0, 0, 0, mv, 2)], 2u);
}

TEST(EntityStore, AHandleNamesItsDimension) {
    Store overworld{2, 0}, nether{2, 1}, end{2, 2};
    Store::Moves mv;
    EXPECT_EQ(nether.dimension(), 1u);
    const entity::Handle pig0 = overworld.handle(overworld.create(et::kPig, false, Uuid{3, 1}, 0, 0, 0, 0, 0, mv));
    const entity::Handle pig1 = nether.handle(nether.create(et::kPig, false, Uuid{3, 2}, 0, 0, 0, 0, 0, mv));
    const entity::Handle player2 = end.handle(end.create(et::kPlayer, true, Uuid{3, 3}, 0, 0, 0, 0, 0, mv, 1));
    const entity::Handle player0 = overworld.handle(overworld.create(et::kPlayer, true, Uuid{3, 4}, 0, 0, 0, 0, 0, mv, 1));
    // The same slot at the same generation in each: only the dimension tells the handles apart.
    constexpr u64 kBelowDimension = (1ull << (entity::kSlotBits + entity::kGenBits)) - 1;
    ASSERT_EQ(pig0 & kBelowDimension, pig1 & kBelowDimension);
    ASSERT_EQ(player2 & kBelowDimension, player0 & kBelowDimension);
    EXPECT_NE(pig0, pig1);
    EXPECT_EQ(overworld.resolve(pig1), entity::kNone);
    EXPECT_EQ(nether.resolve(pig0), entity::kNone);
    EXPECT_EQ(overworld.resolve(player2), entity::kNone);
    EXPECT_EQ(end.resolve(player0), entity::kNone);
    EXPECT_NE(nether.resolve(pig1), entity::kNone);
    EXPECT_NE(overworld.resolve(pig0), entity::kNone);
    EXPECT_EQ(entity::handle_dimension(pig0), 0u);
    EXPECT_EQ(entity::handle_dimension(pig1), 1u);
    EXPECT_EQ(entity::handle_dimension(player2), 2u);
    // (Whatever dimension the eight bits can name.)
    Store last{2, entity::kDimensions - 1};
    const entity::Handle far = last.handle(last.create(et::kPig, false, Uuid{3, 6}, 0, 0, 0, 0, 0, mv));
    EXPECT_EQ(entity::handle_dimension(far), entity::kDimensions - 1);
    EXPECT_EQ(far & kBelowDimension, pig0 & kBelowDimension);
    EXPECT_EQ(last.resolve(far), 0u);
    EXPECT_EQ(nether.resolve(far), entity::kNone);
    EXPECT_EQ(last.resolve(pig0), entity::kNone);
    EXPECT_EQ(last.resolve(0), entity::kNone);
    // ...and the dimension stays through the generations.
    end.destroy(end.resolve(player2), mv);
    const entity::Handle again = end.handle(end.create(et::kPlayer, true, Uuid{3, 5}, 0, 0, 0, 0, 0, mv, 1));
    EXPECT_NE(again, player2);
    EXPECT_EQ(entity::handle_dimension(again), 2u);
    EXPECT_EQ(end.resolve(player2), entity::kNone);
}

TEST(EntityStore, AGenerationWrapsWithinItsBits) {
    // What destroy() makes of a slot's handle (2^32 creations of one slot would be too slow to try).
    using entity::handle_of;
    using entity::next_in_slot;
    EXPECT_EQ(next_in_slot(handle_of(0, 1, 7)), handle_of(0, 2, 7));
    EXPECT_EQ(next_in_slot(handle_of(2, 1, 0xFFFFFF)), handle_of(2, 2, 0xFFFFFF));
    EXPECT_EQ(next_in_slot(handle_of(0, 0xFFFFFFFF, 7)), handle_of(0, 1, 7));  // past the last, never 0
    EXPECT_EQ(next_in_slot(handle_of(2, 0xFFFFFFFF, 7)), handle_of(2, 1, 7));  // and neither the dimension nor the slot touched
    EXPECT_EQ(next_in_slot(handle_of(255, 0xFFFFFFFF, 0)), handle_of(255, 1, 0));
}

TEST(EntityStore, GrowsAndKeepsEverything) {
    constexpr u32 kSeats = 5000 / 7 + 1;
    Store s{kSeats};
    entity::Seats seats{kSeats};
    Store::Moves mv;
    std::vector<entity::Handle> handles;
    for (u32 i = 0; i < 5000; ++i) {
        const bool player = i % 7 == 0;
        const u32 e = s.create(player ? et::kPlayer : et::kPig, player, Uuid{1, i}, i, -static_cast<double>(i), 0.5, 0, 0, mv,
                               player ? seats.take() : entity::kNone);
        handles.push_back(s.handle(e));
    }
    EXPECT_EQ(s.capacity() % 64, 0u);
    for (u32 i = 0; i < 5000; ++i) {
        const u32 e = s.resolve(handles[i]);
        ASSERT_NE(e, entity::kNone);
        EXPECT_EQ(s.x[e], static_cast<double>(i));
        EXPECT_EQ(s.uuid[e], (Uuid{1, i}));
        EXPECT_EQ(e < s.players(), i % 7 == 0);
        EXPECT_EQ(s.columns().x, s.x);
    }
    std::mt19937 rng(3);
    while (s.size() > 100) {
        const u32 e = rng() % s.size();
        const entity::Handle h = s.handle(e);
        if (e < s.players()) seats.give(s.slot[e]);
        s.destroy(e, mv);
        EXPECT_EQ(s.resolve(h), entity::kNone);
    }
    u32 live = 0;
    for (u32 i = 0; i < 5000; ++i) {
        const u32 e = s.resolve(handles[i]);
        if (e == entity::kNone) continue;
        ++live;
        EXPECT_EQ(s.x[e], static_cast<double>(i));
        EXPECT_EQ(e < s.players(), i % 7 == 0);
    }
    EXPECT_EQ(live, 100u);
}

// ---------------------------------------------------------------------------- tracker

TEST(Tracker, PlayersAreShownEachOtherLikeVanilla) {
    World w;
    const u32 a = w.add_player(8.5, -60, 8.5, 10);
    w.tick();
    // Alone: its own data, once (health and nothing else: no skin layers were set).
    EXPECT_EQ(take(w.client(a).log), (Log{"data 1"}));
    EXPECT_EQ(w.client(a).own_data, (std::map<u32, double>{{ed::living_entity::kHealth, 20.0}}));
    w.ticks(3);
    EXPECT_TRUE(w.client(a).log.empty());

    const u32 b = w.add_player(8.5, -60, 1.5, 10);
    w.store.set_skin_parts(b, 0x7F);
    w.tick();
    // The bundle, then b's first update: a zero move (tick 0 of its life is a forced position)
    // and its dirty data - what a vanilla server sent in the same situation.
    EXPECT_EQ(take(w.client(a).log), (Log{"bundle", "add 2", "data 2", "bundle", "pos 2", "data 2"}));
    EXPECT_EQ(take(w.client(b).log), (Log{"bundle", "add 1", "data 1", "bundle", "data 2"}));
    const Seen& sb = w.view(a, b);
    EXPECT_TRUE(sb.bundled);
    EXPECT_EQ(sb.type, et::kPlayer);
    EXPECT_EQ(sb.uuid, (Uuid{7, 2}));
    EXPECT_EQ(sb.base[0], 8.5);
    EXPECT_EQ(sb.base[2], 1.5);
    EXPECT_TRUE(sb.steps.empty()) << "the first move is a plain delta, not a step";
    EXPECT_EQ(sb.data,
              (std::map<u32, double>{{ed::living_entity::kHealth, 20.0}, {ed::avatar::kPlayerModeCustomisation, 127.0}}));
    EXPECT_EQ(w.client(b).own_data, sb.data);
    EXPECT_EQ(w.tracker.viewers(a), 1u);
    EXPECT_TRUE(w.tracker.sees(a, b) && w.tracker.sees(b, a));
    EXPECT_FALSE(w.tracker.sees(a, a));

    // Standing still says nothing...
    w.ticks(40);
    EXPECT_TRUE(w.client(a).log.empty());
    // ...except the position every 60 ticks of each entity's life (a's, then b's).
    w.ticks(19);
    EXPECT_EQ(take(w.client(b).log), (Log{"pos 1"}));
    w.ticks(4);
    EXPECT_EQ(take(w.client(a).log), (Log{"pos 2"}));
}

TEST(Tracker, MovementIsDeltasOfOneStepEveryOtherTick) {
    World w;
    const u32 a = w.add_player(0.5, 64, 0.5, 10), b = w.add_player(2.5, 64, 0.5, 10);
    w.ticks(4);
    take(w.client(a).log);
    // b walks 1/4 block per tick. Its update interval is 2: every second tick, a's client gets
    // one step that took 2 ticks.
    double x = 2.5;
    for (int i = 0; i < 20; ++i) {
        x += 0.25;
        w.move(b, x, 64, 0.5);
        w.tick();
    }
    w.ticks(2);
    const Seen& sb = w.view(a, b);
    EXPECT_EQ(sb.base[0], x);
    EXPECT_EQ(take(w.client(a).log), Log(11, "pos 2"));  // 20 ticks of walking, and the last quarter block after them
    EXPECT_EQ(sb.steps, std::vector<u32>(11, 2u));
    EXPECT_FALSE(sb.on_ground);

    // Landing: the on-ground flag changed, which vanilla answers with an absolute position.
    w.store.flags[b] |= flag::kOnGround;
    w.move(b, x + 0.125, 64, 0.5);
    w.ticks(2);
    EXPECT_EQ(take(w.client(a).log), (Log{"sync 2"}));
    EXPECT_TRUE(sb.on_ground);
    EXPECT_EQ(sb.base[0], x + 0.125);

    // A delta holds +-8 blocks per axis (32767 / 4096); beyond that, absolute again. Exactly -8 fits.
    w.move(b, x + 0.125 - 8.0, 64, 0.5);
    w.ticks(2);
    EXPECT_EQ(take(w.client(a).log), (Log{"pos 2"}));
    w.move(b, x + 0.125, 64, 0.5);  // +8 is one unit too many
    w.ticks(2);
    EXPECT_EQ(take(w.client(a).log), (Log{"sync 2"}));
    EXPECT_EQ(sb.base[0], x + 0.125);

    // Positions that are not multiples of 1/4096: the client is off by less than half a unit,
    // and the error never accumulates (each delta is taken between rounded absolutes).
    double px = x;
    std::mt19937 rng(11);
    for (int i = 0; i < 300; ++i) {
        px += (static_cast<double>(rng() % 2001) - 1000.0) / 7919.0;
        w.move(b, px, 64 + (rng() % 100) / 333.0, 0.5 + (rng() % 100) / 77.0);
        w.tick();
    }
    w.ticks(2);
    EXPECT_NEAR(sb.base[0], px, 1.0 / 8192 + 1e-12);
    EXPECT_NEAR(sb.base[1], w.store.y[b], 1.0 / 8192 + 1e-12);
    EXPECT_NEAR(sb.base[2], w.store.z[b], 1.0 / 8192 + 1e-12);
    EXPECT_EQ(sb.base[0], std::floor(px * 4096.0 + 0.5) / 4096.0);

    // Something threw it (Entity.needsSync): told in that very tick, and as a way to begin at once - and the next as ever.
    EXPECT_FALSE(sb.at_once);
    take(w.client(a).log);
    w.store.flags[b] |= flag::kNeedsSync;
    w.move(b, w.store.x[b] + 0.25, 64, 0.5);
    w.tick();
    EXPECT_EQ(take(w.client(a).log), (Log{"pos 2"}));
    EXPECT_TRUE(sb.at_once);
    w.move(b, w.store.x[b] + 0.25, 64, 0.5);
    w.ticks(2);
    EXPECT_EQ(take(w.client(a).log), (Log{"pos 2"}));
    EXPECT_FALSE(sb.at_once);
    w.store.flags[b] = static_cast<u16>((w.store.flags[b] | flag::kNeedsSync) ^ flag::kOnGround);  // ...an absolute position
    w.move(b, w.store.x[b] + 0.25, 64, 0.5);
    w.tick();
    EXPECT_EQ(take(w.client(a).log), (Log{"sync 2"}));
    EXPECT_TRUE(sb.at_once);
}

TEST(Tracker, AbsolutePositionEvery400Updates) {
    World w;
    const u32 a = w.add_player(0.5, 64, 0.5, 10), b = w.add_player(2.5, 64, 0.5, 10);
    w.ticks(2);
    take(w.client(a).log);
    int syncs = 0, moves = 0;
    for (int i = 0; i < 2000; ++i) {
        w.move(b, 2.5 + ((i + 1) % 64) / 64.0, 64, 0.5);
        w.tick();
        for (const std::string& l : take(w.client(a).log)) (l == "sync 2" ? syncs : moves) += 1;
    }
    // 2000 ticks are 1000 updates, each with a new position; every 401st of them is absolute.
    EXPECT_EQ(syncs, 2);
    EXPECT_EQ(moves, 998);
}

TEST(Tracker, RotationAndTheHeadOneTickBehind) {
    World w;
    const u32 a = w.add_player(0.5, 64, 0.5, 10), b = w.add_player(2.5, 64, 0.5, 10);
    w.ticks(4);  // b's updates now fall on even ticks of this loop
    take(w.client(a).log);
    const Seen& sb = w.view(a, b);

    // The packets of the vanilla capture: a turn of (10, 5) degrees per tick for six ticks.
    Log all;
    for (int i = 1; i <= 6; ++i) {
        w.store.yaw[b] = 10.0f * i;
        w.store.pitch[b] = 5.0f * i;
        w.tick();
        for (auto& l : take(w.client(a).log))
            all.push_back(l + " yaw=" + std::to_string(static_cast<int>(pack_degrees(sb.yaw))) +
                          " head=" + std::to_string(sb.head));
    }
    w.ticks(2);
    for (auto& l : take(w.client(a).log))
        all.push_back(l + " yaw=" + std::to_string(static_cast<int>(pack_degrees(sb.yaw))) + " head=" + std::to_string(sb.head));
    // Body at once; the head is what the body was one tick earlier, because the player's own
    // tick (which copies it) runs after the tracker.
    // These are the bytes the vanilla server sent for the same six turns: yaw 7, 21, 35, 42 and
    // head 14, 28, 42 (10, 30, 50, 60 and 20, 40, 60 degrees).
    EXPECT_EQ(all, (Log{"rot 2 yaw=7 head=0", "rot 2 yaw=21 head=14", "head 2 yaw=21 head=14", "rot 2 yaw=35 head=28",
                        "head 2 yaw=35 head=28", "rot 2 yaw=42 head=42", "head 2 yaw=42 head=42"}));
    EXPECT_EQ(sb.pitch, unpack_degrees(21));

    // Moving and turning in one update is one packet.
    w.store.yaw[b] = 90.0f;
    w.store.pitch[b] = -20.0f;
    w.move(b, 2.75, 64, 0.5);
    w.ticks(2);
    EXPECT_EQ(take(w.client(a).log), (Log{"posrot 2"}));
    EXPECT_EQ(pack_degrees(sb.yaw), 0x40);
    EXPECT_EQ(pack_degrees(sb.pitch), 0xF1);
    w.ticks(2);
    EXPECT_EQ(take(w.client(a).log), (Log{"head 2"}));
    EXPECT_EQ(sb.head, 0x40);

    // An absolute position says how the head is turned as well, and nothing says it again behind it.
    w.store.yaw[b] = 45.0f;
    w.ticks(2);
    EXPECT_EQ(take(w.client(a).log), (Log{"rot 2"}));
    EXPECT_EQ(sb.head, 0x40);
    w.store.flags[b] ^= flag::kOnGround;
    w.ticks(4);
    EXPECT_EQ(take(w.client(a).log), (Log{"sync 2"}));
    EXPECT_EQ(sb.head, 0x20);
}

TEST(Tracker, DataGoesToViewersAndToThePlayerItself) {
    World w;
    const u32 a = w.add_player(0.5, 64, 0.5, 10), b = w.add_player(2.5, 64, 0.5, 10);
    w.ticks(3);
    take(w.client(a).log);
    take(w.client(b).log);

    // A dirty value does not wait for the update interval.
    w.store.set_shared_flag(b, entity::shared_flag::kShiftKeyDown, true);
    w.tick();
    EXPECT_EQ(take(w.client(a).log), (Log{"data 2"}));
    EXPECT_EQ(take(w.client(b).log), (Log{"data 2"}));
    EXPECT_EQ(w.view(a, b).data.at(ed::entity::kSharedFlags), 2.0);
    EXPECT_EQ(w.client(b).own_data.at(ed::entity::kSharedFlags), 2.0);
    w.store.set_shared_flag(b, entity::shared_flag::kShiftKeyDown, true);  // no change: not dirty
    w.store.set_pose(b, pose::kCrouching);
    w.store.set_main_hand(b, entity::kMainHandLeft);
    w.tick();
    EXPECT_EQ(take(w.client(a).log), (Log{"data 2"}));
    EXPECT_EQ(w.view(a, b).data.at(ed::entity::kPose), static_cast<double>(pose::kCrouching));
    EXPECT_EQ(w.view(a, b).data.at(ed::avatar::kPlayerMainHand), 0.0);
    w.ticks(5);
    EXPECT_TRUE(w.client(a).log.empty());

    // Someone new is told what differs from a fresh entity - and nothing that does not.
    w.store.set_pose(b, pose::kStanding);
    w.tick();
    const u32 c = w.add_player(1.5, 64, 0.5, 10);
    w.tick();
    EXPECT_EQ(w.view(c, b).data, (std::map<u32, double>{{kFlags, 2.0}, {kHealth, 20.0}, {ed::avatar::kPlayerMainHand, 0.0}}));
    EXPECT_EQ(w.view(c, a).data, (std::map<u32, double>{{kHealth, 20.0}}));
}

TEST(Tracker, RangeIsHorizontalInclusiveAndTheSmallerOfViewAndType) {
    World w;
    const u32 a = w.add_player(0.5, 64, 0.5, 2);    // sees 32 blocks
    const u32 b = w.add_player(0.5, 64, 32.5, 10);  // sees 160
    w.tick();
    EXPECT_TRUE(w.shown(a, b)) << "exactly 32 blocks is inside";
    EXPECT_TRUE(w.shown(b, a));
    w.move(b, 0.5, 64, 32.5 + 1.0 / 1024);
    w.tick();
    EXPECT_FALSE(w.shown(a, b));
    EXPECT_TRUE(w.shown(b, a)) << "each side uses its own view distance";
    EXPECT_EQ(take(w.client(a).log).back(), "remove 2");
    w.move(b, 0.5, 300, 32.5);  // height does not count
    w.tick();
    EXPECT_TRUE(w.shown(a, b));
    EXPECT_EQ(w.view(a, b).base[1], 300.0);

    // A pig is shown 10 chunks far, an item 6: the type's range when it is the smaller one.
    const u32 pig = w.add(et::kPig, 0.5, 64, -159.5), item = w.add(et::kItem, 0.5, 64, 32.5 + 96.0);
    w.tick();
    EXPECT_FALSE(w.shown(a, pig));
    EXPECT_FALSE(w.shown(b, pig));  // 192 away
    EXPECT_TRUE(w.shown(b, item));  // exactly 96
    w.move(b, 0.5, 64, 0.5);
    w.tick();
    EXPECT_TRUE(w.shown(b, pig));  // exactly 160
    EXPECT_FALSE(w.shown(b, item));
    EXPECT_EQ(w.tracker.viewers(pig), 1u);

    // entity-broadcast-range-percentage scales the type's range (integer arithmetic, as vanilla).
    World half(kNoCompression, 50);
    const u32 p = half.add_player(0.5, 64, 0.5, 32);
    const u32 near = half.add(et::kPig, 80.5, 64, 0.5), far = half.add(et::kPig, 80.75, 64, 0.5);
    half.tick();
    EXPECT_TRUE(half.shown(p, near));
    EXPECT_FALSE(half.shown(p, far));
}

// ChunkMap.isChunkTracked: an entity that stands in a chunk the player has not been sent yet is
// not shown - and is, when the player next says where it is after the chunk has gone out.
TEST(Tracker, WhatStandsInAChunkStillToComeIsNotShown) {
    World w;
    const u32 a = w.add_player(8.5, 64, 8.5, 4);
    const u32 b = w.add_player(40.5, 64, 8.5, 4);     // chunk (2, 0)
    const u32 cow = w.add(et::kCow, 24.5, 64, 8.5);   // chunk (1, 0)
    const u32 pig = w.add(et::kPig, 12.5, 64, 12.5);  // chunk (0, 0)
    // a's window: 11 x 11 chunks around (0, 0); chunks (1, 0) and (2, 0) are waiting to be sent.
    constexpr u32 kSide = 11;
    u64 bits[2] = {};
    const auto set = [&](i32 cx, i32 cz, bool on) {
        const u32 i = static_cast<u32>(cz + 5) * kSide + static_cast<u32>(cx + 5);
        bits[i >> 6] = on ? bits[i >> 6] | 1ull << (i & 63) : bits[i >> 6] & ~(1ull << (i & 63));
    };
    set(1, 0, true);
    set(2, 0, true);
    entity::PendingChunks pending[2] = {{bits, -5, -5, kSide, 2}, {}};
    w.tracker.set_pending_chunks(pending);
    w.tick();
    EXPECT_TRUE(w.shown(a, pig));
    EXPECT_FALSE(w.shown(a, cow));
    EXPECT_FALSE(w.shown(a, b));
    EXPECT_TRUE(w.shown(b, a)) << "b has every chunk";
    EXPECT_TRUE(w.shown(b, cow));
    // The cow's chunk goes out. Nothing is looked at again until a says where it is...
    set(1, 0, false);
    pending[0].count = 1;
    w.ticks(3);
    EXPECT_FALSE(w.shown(a, cow));
    w.move(a, 8.5, 64, 8.5);
    w.tick();
    EXPECT_TRUE(w.shown(a, cow));
    EXPECT_FALSE(w.shown(a, b));
    // ...and the same for the player in the last chunk.
    set(2, 0, false);
    pending[0].count = 0;
    w.move(a, 8.5, 64, 8.5);
    w.tick();
    EXPECT_TRUE(w.shown(a, b));
    // An entity that walks into a chunk that waits goes out of sight like one that leaves.
    set(1, 0, true);
    pending[0].count = 1;
    w.move(pig, 24.5, 64, 12.5);
    w.tick();
    EXPECT_FALSE(w.shown(a, pig));
    EXPECT_TRUE(w.shown(a, cow)) << "what is shown stays until it is looked at again";
    w.tracker.set_pending_chunks(nullptr);
}

// ChunkMap.addEntity as ServerLevel.addDuringTeleport calls it: who comes into a level from another dimension is
// shown to whoever is to see it, and shown what it is to see, where it comes - inside what its client is told of
// the change, not with the level's next tick.
TEST(Tracker, WhoComesIntoALevelIsShownThereAndThen) {
    World w;
    const u32 a = w.add_player(8.5, 64, 8.5, 4);
    const u32 cow = w.add(et::kCow, 24.5, 64, 8.5);   // chunk (1, 0)
    const u32 pig = w.add(et::kPig, 12.5, 64, 12.5);  // chunk (0, 0)
    w.tick();
    take(w.client(a).log);
    // (A player's row is in front of what is no player: the cow's and the pig's are others from here on.)
    const i32 cow_id = w.store.net_id(cow), pig_id = w.store.net_id(pig);
    const u32 b = w.add_player(10.5, 64, 8.5, 4);
    const auto sees = [&](i32 id) { return w.client(b).seen.count(id) != 0; };
    // b's window: the chunk the cow stands in waits to be sent to it; the one all the others stand in is not
    // loaded yet, which is no waiting (PlayerChunkSender.isPending).
    constexpr u32 kSide = 11;
    u64 bits[2] = {};
    const u32 at = 5 * kSide + 6;  // chunk (1, 0) of a window that begins at (-5, -5)
    bits[at >> 6] |= 1ull << (at & 63);
    entity::PendingChunks pending[2] = {{}, {bits, -5, -5, kSide, 1}};
    w.tracker.set_pending_chunks(pending);
    w.tracker.appear(b, w.outs.data());
    for (const u32 p : {a, b}) w.client(p).feed(*w.bufs[p]);
    EXPECT_EQ(take(w.client(a).log), (Log{"bundle", "add 2", "data 2", "bundle"}));
    EXPECT_TRUE(w.shown(b, a));
    EXPECT_TRUE(sees(pig_id));
    EXPECT_FALSE(sees(cow_id)) << "its chunk is still to come";
    EXPECT_TRUE(w.tracker.sees(a, b) && w.tracker.sees(b, a));
    // The tick that follows looks at nobody again - coming in asks for no second look - and says what b's first
    // update says (Tracker.PlayersAreShownEachOtherLikeVanilla).
    take(w.client(b).log);
    w.tick();
    EXPECT_EQ(take(w.client(a).log), (Log{"pos 2", "data 2"}));
    EXPECT_EQ(take(w.client(b).log), (Log{"data 2"}));
    EXPECT_FALSE(sees(cow_id));
    // The cow's chunk goes out, and b says where it is: the cow is shown.
    bits[at >> 6] = 0;
    pending[1].count = 0;
    w.move(b, 10.5, 64, 8.5);
    w.tick();
    EXPECT_TRUE(sees(cow_id));
    w.tracker.set_pending_chunks(nullptr);
}

// The two halves of a tick (ChunkMap.tick; and ChunkMap.sendEntityChanges, behind the entities' own ticks): who sees whom is
// looked at ahead of what the entities do, and what they did is told behind it, in the same tick - with who was made by it shown
// first.
TEST(Tracker, WhatIsDoneBetweenTheLookAndTheTellingIsToldInThatTick) {
    World w;
    const u32 a = w.add_player(0.5, 64, 0.5, 10);
    const u32 pig = w.add(et::kPig, 4.5, 64, 0.5);
    w.ticks(4);
    take(w.client(a).log);
    u32 told = 0;
    const auto hear = [&] {
        w.client(a).feed(*w.bufs[a]);
        w.client(a).tick();
    };
    for (int i = 0; i < 12; ++i) {
        w.tracker.look(w.outs.data());
        w.move(pig, w.store.x[pig] + 0.25, 64, 0.5);
        w.tracker.show_new(w.outs.data());
        w.tracker.tell(w.outs.data());
        hear();
        for (const std::string& what : take(w.client(a).log)) {
            EXPECT_EQ(what, "pos " + std::to_string(w.store.net_id(pig)));
            EXPECT_EQ(w.view(a, pig).base[0], w.store.x[pig]) << "where it was a tick ago";
            ++told;
        }
    }
    EXPECT_EQ(told, 4u);  // (every third tick)

    // Made behind the look, and moved before it is told of: it is added first, and once; what it says of itself comes behind
    // that.
    w.tracker.look(w.outs.data());
    hear();
    EXPECT_EQ(take(w.client(a).log), Log{});
    const u32 cow = w.add(et::kCow, 6.5, 64, 0.5);
    w.move(cow, 6.75, 64, 0.5);
    EXPECT_FALSE(w.tracker.sees(a, cow));
    w.tracker.show_new(w.outs.data());
    EXPECT_TRUE(w.tracker.sees(a, cow));
    hear();
    const std::string id = std::to_string(w.store.net_id(cow));
    Log shown = take(w.client(a).log);
    ASSERT_GE(shown.size(), 3u);
    EXPECT_EQ(shown[0], "bundle");
    EXPECT_EQ(shown[1], "add " + id);
    EXPECT_EQ(shown.back(), "bundle");
    w.tracker.tell(w.outs.data());
    hear();
    EXPECT_EQ(w.view(a, cow).base[0], 6.75);
    take(w.client(a).log);
    // Nobody is shown it a second time: not by the next look, nor by who is made next.
    for (int i = 0; i < 4; ++i) {
        w.tracker.look(w.outs.data());
        w.tracker.show_new(w.outs.data());
        w.tracker.tell(w.outs.data());
        hear();
        for (const std::string& what : take(w.client(a).log)) EXPECT_NE(what, "add " + id);
    }
    // And one that is made and gone before anybody was told is nobody's: whoever took its row is not taken for it.
    const u32 gone = w.add(et::kPig, 8.5, 64, 0.5);
    w.remove(gone);
    w.tracker.show_new(w.outs.data());
    hear();
    EXPECT_EQ(take(w.client(a).log), Log{});
}

TEST(Tracker, OnlyWhatMovedIsLookedAtAgain) {
    // Vanilla re-evaluates a pair when the player sends a movement packet or the entity changes
    // section - not when a mob shuffles inside its section.
    World w;
    const u32 a = w.add_player(0.5, 64, 0.5, 2);
    const u32 pig = w.add(et::kPig, 34.5, 64, 0.5);  // 34 blocks: out of sight
    w.tick();
    EXPECT_FALSE(w.shown(a, pig));
    w.move(pig, 32.25, 64, 0.5);  // in range now, same section (x 32..47), and the player is idle
    w.ticks(3);
    EXPECT_FALSE(w.shown(a, pig));
    w.store.flags[a] |= flag::kMoved;  // any movement packet of the player: its whole row is redone
    w.tick();
    EXPECT_TRUE(w.shown(a, pig));
    w.move(pig, 40.5, 64, 0.5);  // out of range, same section
    w.ticks(3);
    EXPECT_TRUE(w.shown(a, pig));
    w.move(pig, 48.5, 64, 0.5);  // a new section: the pig is tested against everyone
    w.tick();
    EXPECT_FALSE(w.shown(a, pig));
}

TEST(Tracker, MobsAreSteppedEveryThirdTickWithVelocityItemsArePlain) {
    World w;
    const u32 a = w.add_player(0.5, 64, 0.5, 10);
    const u32 pig = w.add(et::kPig, 4.5, 64, 0.5), item = w.add(et::kItem, 0.5, 64, 4.5);
    w.tick();
    const i32 pig_id = w.store.net_id(pig), item_id = w.store.net_id(item);
    const std::string sp = std::to_string(pig_id), si = std::to_string(item_id);
    // Nothing non-default to say about the pig: its bundle holds add_entity alone. An item is a stack.
    EXPECT_EQ(take(w.client(a).log), (Log{"bundle", "add " + sp, "bundle", "bundle", "add " + si, "data " + si, "bundle",
                                          "pos " + sp, "pos " + si, "data " + si, "data 1"}));

    w.store.vx[pig] = 0.1;
    Log seen;
    for (int i = 0; i < 9; ++i) {
        w.move(pig, w.store.x[pig] + 0.1, 64, 0.5);
        w.tick();
        for (auto& l : take(w.client(a).log)) seen.push_back(l);
    }
    // Update interval 3 (tick 0 was the spawn tick): motion once - it only changed once - then moves.
    EXPECT_EQ(seen, (Log{"motion " + sp, "pos " + sp, "pos " + sp, "pos " + sp}));
    EXPECT_EQ(w.view(a, pig).steps, std::vector<u32>(3, 3u));
    EXPECT_NEAR(w.view(a, pig).vel[0], 0.1, 1e-4);
    EXPECT_NEAR(w.view(a, pig).base[0], w.store.x[pig], 1.0 / 8192 + 1e-12);

    // An item: interval 20, no steps (it is not a LivingEntity), velocity tracked too.
    w.store.vy[item] = -0.04;
    w.move(item, 0.5, 63.5, 4.5);
    seen.clear();
    for (int i = 0; i < 20; ++i) {
        w.tick();
        for (auto& l : take(w.client(a).log)) seen.push_back(l);
    }
    EXPECT_EQ(seen, (Log{"motion " + si, "pos " + si}));
    EXPECT_TRUE(w.view(a, item).steps.empty());
    EXPECT_EQ(w.view(a, item).base[1], 63.5);

    // An impulse (Entity.needsSync) does not wait for the interval; Entity.syncVelocity neither.
    w.store.vy[item] = 0.3;
    w.store.flags[item] |= flag::kNeedsSync;
    w.tick();
    EXPECT_EQ(take(w.client(a).log), (Log{"motion " + si}));
    EXPECT_FALSE(w.store.flags[item] & flag::kNeedsSync);
    w.store.flags[item] |= flag::kSyncVelocity;
    w.tick();
    EXPECT_EQ(take(w.client(a).log), (Log{"motion " + si}));
    EXPECT_FALSE(w.store.flags[item] & flag::kSyncVelocity);
}

// ServerEntity.sendChanges: "if (entity.needsSync || trackDelta || entity instanceof LivingEntity living &&
// living.isFallFlying())"
TEST(Tracker, HowFastSomebodyWhoGlidesGoesIsTold) {
    World w;
    const u32 a = w.add_player(0.5, 64, 0.5, 10), b = w.add_player(2.5, 64, 0.5, 10);
    const std::string who = std::to_string(w.store.net_id(b));
    w.ticks(3);
    take(w.client(a).log), take(w.client(b).log);
    // Of a player on foot nobody is told.
    w.store.vx[b] = 0.5;
    w.ticks(4);
    EXPECT_EQ(take(w.client(a).log), Log{});
    // Of one on wings whoever sees it is, with the flag and then with every update of it: every other tick.
    w.store.set_shared_flag(b, entity::shared_flag::kFallFlying, true);
    w.tick();
    EXPECT_EQ(take(w.client(a).log), (Log{"motion " + who, "data " + who}));
    EXPECT_EQ(take(w.client(b).log), (Log{"data " + who}));  // (its own client moves it)
    EXPECT_EQ(w.view(a, b).data.at(ed::entity::kSharedFlags), 128.0);
    EXPECT_NEAR(w.view(a, b).vel[0], 0.5, 1e-4);
    for (int i = 0; i < 6; ++i) {
        w.store.vx[b] += 0.01;
        w.tick();
    }
    EXPECT_EQ(take(w.client(a).log), Log(3, "motion " + who));
    EXPECT_NEAR(w.view(a, b).vel[0], 0.555, 0.006);  // (the last change of the six, or the one before it)
    // One that goes on as it went is told once, and one that has come down no more.
    w.ticks(2);
    take(w.client(a).log);
    w.ticks(4);
    EXPECT_EQ(take(w.client(a).log), Log{});
    w.store.set_shared_flag(b, entity::shared_flag::kFallFlying, false);
    w.tick();
    EXPECT_EQ(take(w.client(a).log), (Log{"data " + who}));
    w.store.vx[b] = 0;
    w.ticks(4);
    EXPECT_EQ(take(w.client(a).log), Log{});
}

TEST(Tracker, ACloudIsToldByWhatDiffersFromANewOne) {
    // AreaEffectCloud.defineSynchedData: a radius of three, not waiting, a swirl that is white. What differs is told to who
    // comes, and what changes to who is there: `kRadius` a FLOAT, `kWaiting` a BOOLEAN, `kParticle` a PARTICLE.
    World w;
    const u32 a = w.add_player(0.5, 64, 0.5, 10);
    const auto cloud = [&](double x) {
        const u32 e = w.add(et::kAreaEffectCloud, x, 64, 0.5);
        w.store.fuse[e] = std::bit_cast<i32>(Store::kCloudRadius);
        return e;
    };
    const u32 plain = cloud(4.5), own = cloud(8.5);
    w.store.set_cloud_radius(own, 2.5f);
    w.store.set_cloud_waits(own, true);
    w.store.set_cloud_particle(own, {28, 0xFF, 0x38, 0x5D, 0xC6});
    w.tick();
    namespace aec = ed::area_effect_cloud;
    constexpr double kSwirl = 28 * 4294967296.0 + 0xFF385DC6u, kBreath = 15 * 4294967296.0 + 0x3F800000u;
    EXPECT_EQ(w.view(a, plain).data, (std::map<u32, double>{}));
    EXPECT_EQ(w.view(a, own).data, (std::map<u32, double>{{aec::kRadius, 2.5}, {aec::kWaiting, 1.0}, {aec::kParticle, kSwirl}}));
    w.ticks(3);
    take(w.client(a).log);
    w.tick();
    EXPECT_TRUE(w.client(a).log.empty());  // nothing changed: nothing is said
    w.store.set_cloud_radius(own, 2.0f);
    w.store.set_cloud_waits(own, false);
    w.store.set_cloud_particle(plain, {15, 0x3F, 0x80, 0, 0});
    w.tick();
    EXPECT_EQ(w.view(a, own).data, (std::map<u32, double>{{aec::kRadius, 2.0}, {aec::kWaiting, 0.0}, {aec::kParticle, kSwirl}}));
    EXPECT_EQ(w.view(a, plain).data, (std::map<u32, double>{{aec::kParticle, kBreath}}));
    w.store.set_cloud_radius(own, 2.0f);  // the same: not dirty
    take(w.client(a).log);
    w.tick();
    EXPECT_TRUE(w.client(a).log.empty());
}

TEST(Tracker, WhatWasChangedBeforeAnybodySawItIsAddedAsItIs) {
    // ServerLevel.addFreshEntity -> ChunkMap.addEntity: "new ServerEntity(...)" takes the entity's place, its angles, its
    // head's and its velocity as they are then, and whether it is on the ground. A pig that is turned, moved, thrown and set
    // down between spawn() and the tick is told of in one add_entity, and nothing of it again; one of which the tracker is not
    // told is added where it was, and catches up.
    World w;
    const u32 a = w.add_player(0.5, 64, 0.5, 10);
    w.ticks(2);
    take(w.client(a).log);
    const u32 told = w.add(et::kPig, 4.5, 64, 0.5), not_told = w.add(et::kPig, 4.5, 64, 4.5);
    for (const u32 pig : {told, not_told}) {
        w.move(pig, 40.5, 70.25, -3.5);  // (another section, too)
        w.store.yaw[pig] = 90.0f, w.store.pitch[pig] = 45.0f, w.store.head_yaw[pig] = -90.0f;
        w.store.vx[pig] = 0.5;
        w.store.flags[pig] |= flag::kOnGround;
    }
    w.tracker.created_as_it_is(told);
    w.tick();
    const Seen& seen = w.view(a, told);
    EXPECT_EQ(seen.base[0], 40.5);
    EXPECT_EQ(seen.base[1], 70.25);
    EXPECT_EQ(seen.base[2], -3.5);
    EXPECT_EQ(seen.yaw, 90.0f);
    EXPECT_EQ(seen.pitch, 45.0f);
    EXPECT_EQ(seen.head, -64);
    EXPECT_NEAR(seen.vel[0], 0.5, 1e-4);
    Log of_told, of_other;
    const std::string id = std::to_string(w.store.net_id(told)), other = std::to_string(w.store.net_id(not_told));
    for (const std::string& line : take(w.client(a).log)) {
        if (line.ends_with(" " + id)) of_told.push_back(line);
        if (line.ends_with(" " + other)) of_other.push_back(line);
    }
    EXPECT_EQ(of_told, (Log{"add " + id, "pos " + id}));  // (the position every entity's first tick forces)
    EXPECT_GT(of_other.size(), 2u);
}

TEST(Tracker, WhatIsMadeOnTheGroundIsNotSyncedForIt) {
    // ServerEntity's constructor: "wasOnGround = entity.onGround()". createMovePacket sends the whole place of what has come to
    // the ground since, or left it. Of what stood there from the first the first update is, as every entity's, a move of nothing.
    World w;
    const u32 a = w.add_player(0.5, 64, 0.5, 10);
    w.ticks(2);
    take(w.client(a).log);
    const u32 stands = w.add(et::kPig, 4.5, 64, 0.5), untold = w.add(et::kPig, 4.5, 64, 4.5),
              hangs = w.add(et::kPig, 4.5, 70, 8.5);
    for (const u32 pig : {stands, untold}) w.store.flags[pig] |= flag::kOnGround;
    w.tracker.created_on_ground(stands);
    w.tracker.created_on_ground(hangs);
    const auto told = [&](u32 pig) {
        const std::string id = " " + std::to_string(w.store.net_id(pig));
        Log of;
        for (const std::string& line : w.client(a).log)
            if (line.ends_with(id)) of.push_back(line.substr(0, line.size() - id.size()));
        return of;
    };
    w.tick();
    EXPECT_EQ(told(stands), (Log{"add", "pos"}));
    EXPECT_TRUE(w.view(a, stands).on_ground);
    EXPECT_EQ(told(untold), (Log{"add", "sync"}));
    EXPECT_EQ(told(hangs), (Log{"add", "pos"}));
    w.store.flags[stands] &= static_cast<u16>(~flag::kOnGround);
    w.ticks(et::kInfo[et::kPig].update_interval);
    EXPECT_EQ(told(stands), (Log{"add", "pos", "sync"}));
    EXPECT_FALSE(w.view(a, stands).on_ground);
}

TEST(Tracker, DespawnTellsViewersAndRowsKeepTheirPairs) {
    World w;
    // Three players within sight, one far away, two pigs near the first three.
    const u32 a = w.add_player(0.5, 64, 0.5, 4), b = w.add_player(2.5, 64, 0.5, 4), c = w.add_player(4.5, 64, 0.5, 4);
    const u32 far = w.add_player(1000.5, 64, 0.5, 4);
    const u32 pig1 = w.add(et::kPig, 6.5, 64, 0.5), pig2 = w.add(et::kPig, 1002.5, 64, 0.5);
    w.ticks(2);
    const i32 id_b = w.store.net_id(b), id_c = w.store.net_id(c), id_far = w.store.net_id(far), id_p1 = w.store.net_id(pig1),
              id_p2 = w.store.net_id(pig2);
    Client* client_c = w.clients[c].get();
    Client* client_far = w.clients[far].get();
    EXPECT_EQ(w.client(a).seen.size(), 3u);
    EXPECT_EQ(client_far->seen.size(), 1u);
    take(w.client(a).log);

    // a leaves: b and c are told; `far` (the last player) takes row 0, the last pig its row.
    const entity::Handle hb = w.store.handle(b), hc = w.store.handle(c), hfar = w.store.handle(far), hp1 = w.store.handle(pig1),
                         hp2 = w.store.handle(pig2);
    w.remove(a);
    EXPECT_EQ(w.store.resolve(hfar), 0u);
    EXPECT_EQ(w.store.players(), 3u);
    w.tick();
    const u32 nb = w.store.resolve(hb), nc = w.store.resolve(hc), nfar = w.store.resolve(hfar), np1 = w.store.resolve(hp1),
              np2 = w.store.resolve(hp2);
    EXPECT_EQ(w.clients[nc].get(), client_c);
    EXPECT_EQ(w.clients[nfar].get(), client_far);
    const auto ids = [](const Client& cl) {
        std::set<i32> s;
        for (const auto& [id, e] : cl.seen) s.insert(id);
        return s;
    };
    EXPECT_EQ(ids(w.client(nb)), (std::set<i32>{id_c, id_p1}));
    EXPECT_EQ(ids(w.client(nc)), (std::set<i32>{id_b, id_p1}));
    EXPECT_EQ(ids(w.client(nfar)), (std::set<i32>{id_p2}));
    EXPECT_TRUE(w.tracker.sees(nb, nc) && w.tracker.sees(nb, np1) && !w.tracker.sees(nb, np2) && !w.tracker.sees(nb, nfar));
    EXPECT_TRUE(w.tracker.sees(nfar, np2) && !w.tracker.sees(nfar, nb));
    EXPECT_EQ(w.tracker.viewers(np1), 2u);
    EXPECT_EQ(w.tracker.viewers(nc), 1u);

    // The bits moved with their rows: updates still reach the right clients.
    w.move(np1, 6.75, 64, 0.5);
    w.move(np2, 1002.75, 64, 0.5);
    w.ticks(3);
    EXPECT_EQ(w.client(nb).seen.at(id_p1).base[0], 6.75);
    EXPECT_EQ(w.client(nc).seen.at(id_p1).base[0], 6.75);
    EXPECT_EQ(w.client(nfar).seen.at(id_p2).base[0], 1002.75);

    // A pig dies; its id, when it has rested, is taken by the next entity, which the same clients then see as new.
    w.remove(np1);
    w.store.clock_ms += Store::kRestMs;
    w.tick();
    EXPECT_EQ(ids(w.client(w.store.resolve(hb))), (std::set<i32>{id_c}));
    const u32 cow = w.add(et::kCow, 3.5, 64, 0.5);
    EXPECT_EQ(w.store.net_id(cow), id_p1);
    w.tick();
    EXPECT_EQ(w.client(w.store.resolve(hb)).seen.at(id_p1).type, et::kCow);
    (void)id_far;
}

TEST(Tracker, RandomWorldMatchesBruteForce) {
    // Hundreds of entities over several words of the bit rows, spawning, dying and moving at
    // random; every player is "moved" each tick so that visibility is plain geometry. After each
    // tick every client must hold exactly the entities in range, and after things settle, at
    // exactly the place they are.
    for (const i32 threshold : {kNoCompression, 256, 16}) {
        World w(threshold);
        std::mt19937 rng(static_cast<u32>(threshold) + 99);
        const auto coord = [&] {
            return static_cast<double>(static_cast<i32>(rng() % 6400) - 3200) / 16.0;
        };  // +-200, multiples of 1/16
        std::vector<entity::Handle> all;
        for (int i = 0; i < 70; ++i) all.push_back(w.store.handle(w.add_player(coord(), 64, coord(), 1 + rng() % 8)));
        for (int i = 0; i < 300; ++i) all.push_back(w.store.handle(w.add(i % 3 ? et::kPig : et::kItem, coord(), 64, coord())));
        const u32 kinds[] = {et::kPig, et::kItem, et::kZombie, et::kArmorStand};

        for (int tick = 0; tick < 150; ++tick) {
            const bool calm = tick >= 120;  // the last 30 ticks: nothing changes any more, updates drain
            if (!calm) {
                for (int k = 0; k < 6; ++k) {  // some die, some are born
                    const u32 e = w.store.resolve(all[rng() % all.size()]);
                    if (e != entity::kNone && w.store.size() > 200) w.remove(e);
                    if (rng() % 2)
                        all.push_back(w.store.handle(w.add(kinds[rng() % 4], coord(), 64, coord())));
                    else if (w.store.players() < 90)
                        all.push_back(w.store.handle(w.add_player(coord(), 64, coord(), 1 + rng() % 8)));
                }
                for (u32 e = 0; e < w.store.size(); ++e) {
                    if (rng() % 3 == 0)
                        w.move(e, w.store.x[e] + (static_cast<i32>(rng() % 97) - 48) / 16.0, 64,
                               w.store.z[e] + (static_cast<i32>(rng() % 97) - 48) / 16.0);
                    if (rng() % 9 == 0) w.store.yaw[e] = static_cast<float>(rng() % 360);
                }
            }
            for (u32 e = 0; e < w.store.size(); ++e) w.store.flags[e] |= flag::kMoved;
            w.tick();
            if (::testing::Test::HasFatalFailure()) return;

            for (u32 p = 0; p < w.store.players(); ++p) {
                std::set<i32> expect, have;
                for (u32 e = 0; e < w.store.size(); ++e) {
                    ASSERT_EQ(w.tracker.sees(p, e), w.in_range(p, e)) << "row " << p << " -> " << e << " at tick " << tick;
                    if (w.in_range(p, e)) expect.insert(w.store.net_id(e));
                }
                for (const auto& [id, seen] : w.client(p).seen) have.insert(id);
                ASSERT_EQ(have, expect) << "player row " << p << " at tick " << tick;
            }
        }
        // When things have settled, every client has everything it sees exactly where it is.
        for (u32 p = 0; p < w.store.players(); ++p) {
            for (const auto& [id, s] : w.client(p).seen) {
                const u32 e = w.store.by_net_id(id);
                ASSERT_NE(e, entity::kNone);
                EXPECT_EQ(s.base[0], w.store.x[e]) << "entity " << id << " as seen by row " << p;
                EXPECT_EQ(s.base[2], w.store.z[e]);
                EXPECT_EQ(s.uuid, w.store.uuid[e]);
                EXPECT_EQ(s.type, w.store.type[e]);
                if (w.store.flags[e] & flag::kLiving) {
                    EXPECT_EQ(pack_degrees(s.yaw), pack_degrees(w.store.yaw[e]));
                }
            }
        }
        u32 pairs = 0;
        for (u32 e = 0; e < w.store.size(); ++e) pairs += w.tracker.viewers(e);
        u32 held = 0;
        for (u32 p = 0; p < w.store.players(); ++p) held += static_cast<u32>(w.client(p).seen.size());
        EXPECT_EQ(pairs, held);
        EXPECT_GT(pairs, 500u) << "the test world is too sparse to mean anything";
    }
}

TEST(Tracker, GrowthKeepsEveryPair) {
    // More entities than the first allocation holds and more players than the first rows: the
    // bit rows are laid out again, and nobody may lose or gain a pair by it.
    World w;
    const u32 a = w.add_player(0.5, 64, 0.5, 10);
    for (int i = 0; i < 40; ++i) w.add(et::kPig, 1.5 + i, 64, 0.5);
    w.tick();
    EXPECT_EQ(w.client(a).seen.size(), 40u);
    const u32 capacity = w.store.capacity();
    for (int i = 0; i < 3000; ++i) w.add(et::kPig, (i % 100) - 50.5, 64, (i / 100) - 15.5);
    for (int i = 0; i < 150; ++i) w.add_player(0.5 + i * 0.25, 64, 2.5, 10);  // each pushes a pig to the end
    EXPECT_GT(w.store.capacity(), capacity);
    w.tick();
    for (u32 p = 0; p < w.store.players(); ++p) {
        u32 expect = 0;
        for (u32 e = 0; e < w.store.size(); ++e) {
            ASSERT_EQ(w.tracker.sees(p, e), w.in_range(p, e)) << p << " -> " << e;
            expect += w.in_range(p, e);
        }
        ASSERT_EQ(w.client(p).seen.size(), expect);
        ASSERT_EQ(expect, 3040u + 150u);
    }
    for (u32 e = 0; e < w.store.size(); ++e) ASSERT_EQ(w.tracker.viewers(e), e < w.store.players() ? 150u : 151u);
}

TEST(Tracker, VisibilityBitsAreTheGeometry) {
    // The SIMD scan against the scalar rule, pair by pair - with pairs placed exactly on the
    // boundary, where "<=" and "<" (or a fused multiply-add) would disagree.
    World w;
    std::mt19937 rng(5);
    const auto coord = [&] { return (static_cast<i32>(rng() % 801) - 400) * 0.5; };
    for (int i = 0; i < 100; ++i) w.add_player(coord(), 64, coord(), 1 + rng() % 12);
    for (int i = 0; i < 700; ++i) w.add(i % 2 ? et::kPig : et::kArrow, coord(), 64, coord());
    for (u32 p = 0; p < 20; ++p) {  // one arrow (shown 64 blocks far) and one pig (160) on each of these players' limits
        w.add(et::kArrow, w.store.x[p] + std::min(64.0, w.views[p] * 16.0), 64, w.store.z[p]);
        w.add(et::kPig, w.store.x[p], 64, w.store.z[p] - std::min(160.0, w.views[p] * 16.0));
    }
    w.tick();
    u32 on_boundary = 0, visible = 0;
    for (u32 p = 0; p < w.store.players(); ++p) {
        for (u32 e = 0; e < w.store.size(); ++e) {
            const double dx = w.store.x[p] - w.store.x[e], dz = w.store.z[p] - w.store.z[e];
            const double range = std::min<double>(et::kInfo[w.store.type[e]].tracking_range * 16, w.views[p] * 16);
            on_boundary += e != p && dx * dx + dz * dz == range * range;
            visible += w.tracker.sees(p, e);
            ASSERT_EQ(w.tracker.sees(p, e), w.in_range(p, e)) << p << " -> " << e;
        }
    }
    EXPECT_GE(on_boundary, 40u);
    EXPECT_GT(visible, 1000u);
}

// ---------------------------------------------------------------------------- equipment, items

namespace {

namespace equip = item::equip;
namespace it = proto::gen::item;

struct Worn {
    item::ItemStack slot[equip::kCount];
};

// A stack with a damage component, as a client would send it.
item::ItemStack damaged(u32 item_id, u32 damage) {
    u8 buf[32];
    u8* p = put_varint(put_varint(buf, 1), item_id);  // count, item
    p = put_varint(put_varint(p, 1), 0);              // one added, none removed
    p = put_varint(p, proto::gen::component::kDamage);
    p = put_varint(put_varint(p, varint_size(damage)), damage);  // length, value
    Reader r(buf, static_cast<usize>(p - buf));
    item::ItemStack s;
    EXPECT_EQ(item::read_untrusted(r, s), item::Verdict::kOk);
    return s;
}

// A stack of about a megabyte: custom model data of 250 000 floats - or of so many.
item::ItemStack heavy(u32 item_id, u32 floats = 250000) {
    std::vector<u8> buf(64 + 4 * floats);
    u8* p = put_varint(put_varint(buf.data(), 1), item_id);
    p = put_varint(put_varint(p, 1), 0);
    p = put_varint(p, proto::gen::component::kCustomModelData);
    p = put_varint(p, varint_size(floats) + 4 * floats + 3);
    p = put_varint(p, floats) + 4 * floats;  // (zeroes)
    p += 3;                                  // no flags, no strings, no colours
    Reader r(buf.data(), static_cast<usize>(p - buf.data()));
    item::ItemStack s;
    EXPECT_EQ(item::read_untrusted(r, s), item::Verdict::kOk);
    EXPECT_GE(item::patch_bytes(s), 4 * floats);
    return s;
}

}  // namespace

TEST(Tracker, EquipmentGoesToViewersChangedSlotsOnly) {
    World w;
    const u32 a = w.add_player(0, 64, 0, 10), b = w.add_player(5, 64, 0, 10);
    w.ticks(2);
    const std::string ida = std::to_string(w.store.net_id(a)), idb = std::to_string(w.store.net_id(b));
    take(w.client(a).log), take(w.client(b).log);

    Worn worn;
    w.tracker.show_equipment(b, worn.slot, w.outs.data());  // nothing held, nothing said
    w.tick();
    EXPECT_TRUE(w.client(a).log.empty());

    worn.slot[equip::kMainhand] = item::ItemStack(it::kStone, 64);
    worn.slot[equip::kHead] = damaged(it::kDiamondHelmet, 7);
    w.tracker.show_equipment(b, worn.slot, w.outs.data());
    w.tick();
    EXPECT_EQ(take(w.client(a).log), (Log{"equip " + idb + " 0 5"}));  // one packet, slots in EquipmentSlot order
    EXPECT_TRUE(w.client(b).log.empty());                              // not to the wearer: its client knows
    EXPECT_EQ(w.view(a, b).equipment.at(equip::kMainhand), (Stack{it::kStone, 64, -1}));
    EXPECT_EQ(w.view(a, b).equipment.at(equip::kHead), (Stack{it::kDiamondHelmet, 1, 7}));  // components and all

    w.tracker.show_equipment(b, worn.slot, w.outs.data());  // the same again: silence
    w.tick();
    EXPECT_TRUE(w.client(a).log.empty());

    worn.slot[equip::kMainhand].shrink(1);  // a count is a change (ItemStack.matches)
    w.tracker.show_equipment(b, worn.slot, w.outs.data());
    w.tick();
    EXPECT_EQ(take(w.client(a).log), (Log{"equip " + idb + " 0"}));
    EXPECT_EQ(w.view(a, b).equipment.at(equip::kMainhand).count, 63u);

    worn.slot[equip::kHead] = {};  // taken off: an empty stack for that slot
    w.tracker.show_equipment(b, worn.slot, w.outs.data());
    w.tick();
    EXPECT_EQ(take(w.client(a).log), (Log{"equip " + idb + " 5"}));
    EXPECT_EQ(w.view(a, b).equipment.count(equip::kHead), 0u);
}

TEST(Tracker, SwappedHandsAreAnEvent) {
    World w;
    const u32 a = w.add_player(0, 64, 0, 10), b = w.add_player(5, 64, 0, 10);
    w.ticks(2);
    const std::string idb = std::to_string(w.store.net_id(b));
    Worn worn;
    worn.slot[equip::kMainhand] = item::ItemStack(it::kStone, 3);
    worn.slot[equip::kOffhand] = item::ItemStack(it::kShield, 1);
    w.tracker.show_equipment(b, worn.slot, w.outs.data());
    w.tick();
    take(w.client(a).log);

    std::swap(worn.slot[equip::kMainhand], worn.slot[equip::kOffhand]);
    w.tracker.show_equipment(b, worn.slot, w.outs.data());
    w.tick();
    EXPECT_EQ(take(w.client(a).log), (Log{"event " + idb + " 55"}));  // no stacks on the wire: the viewer swaps its own
    EXPECT_EQ(w.view(a, b).equipment.at(equip::kMainhand).item, it::kShield);
    EXPECT_EQ(w.view(a, b).equipment.at(equip::kOffhand).item, it::kStone);

    // A swap together with another change: the event, then the other slot.
    std::swap(worn.slot[equip::kMainhand], worn.slot[equip::kOffhand]);
    worn.slot[equip::kFeet] = item::ItemStack(it::kLeatherBoots, 1);
    w.tracker.show_equipment(b, worn.slot, w.outs.data());
    w.tick();
    EXPECT_EQ(take(w.client(a).log), (Log{"event " + idb + " 55", "equip " + idb + " 2"}));

    // Not a swap: one hand emptied, the other changed.
    worn.slot[equip::kMainhand] = {};
    worn.slot[equip::kOffhand] = item::ItemStack(it::kStone, 3);
    w.tracker.show_equipment(b, worn.slot, w.outs.data());
    w.tick();
    EXPECT_EQ(take(w.client(a).log), (Log{"equip " + idb + " 0 1"}));
    // A swap with one hand empty is still a swap.
    std::swap(worn.slot[equip::kMainhand], worn.slot[equip::kOffhand]);
    w.tracker.show_equipment(b, worn.slot, w.outs.data());
    w.tick();
    EXPECT_EQ(take(w.client(a).log), (Log{"event " + idb + " 55"}));
    EXPECT_EQ(w.view(a, b).equipment.count(equip::kOffhand), 0u);
    EXPECT_EQ(w.view(a, b).equipment.at(equip::kMainhand).item, it::kStone);
}

TEST(Tracker, NewcomersAreShownEquipmentWithTheEntityAndRowsKeepTheirs) {
    World w;
    const u32 a = w.add_player(0, 64, 0, 10);
    u32 b = w.add_player(5, 64, 0, 10);
    w.ticks(2);
    Worn worn;
    worn.slot[equip::kOffhand] = item::ItemStack(it::kShield, 1);
    worn.slot[equip::kChest] = item::ItemStack(it::kElytra, 1);
    w.tracker.show_equipment(b, worn.slot, w.outs.data());
    w.tick();

    // The first player leaves: B's row moves into its place, and what B wears moves along.
    const i32 id_b = w.store.net_id(b);
    w.remove(a);
    b = w.store.by_net_id(id_b);
    ASSERT_EQ(b, 0u);
    const u32 c = w.add_player(3, 64, 3, 10);
    w.tick();
    // The bundle: add_entity, its data, then every slot that holds something (ServerEntity.sendPairingData).
    const std::string sb = std::to_string(id_b);
    EXPECT_EQ(take(w.client(c).log), (Log{"bundle", "add " + sb, "data " + sb, "equip " + sb + " 1 4", "bundle",
                                          "data " + std::to_string(w.store.net_id(c))}));
    EXPECT_EQ(w.view(c, b).equipment.at(equip::kOffhand).item, it::kShield);
    EXPECT_EQ(w.view(c, b).equipment.at(equip::kChest).item, it::kElytra);
    EXPECT_EQ(w.view(c, b).equipment.size(), 2u);
    // C wears nothing: no equipment packet about it reaches B.
    for (const std::string& line : w.client(b).log) EXPECT_NE(line.rfind("equip", 0), 0u) << line;

    // Everything off: later newcomers get no equipment packet at all.
    w.tracker.show_equipment(b, Worn().slot, w.outs.data());
    w.tick();
    const u32 d = w.add_player(-3, 64, 3, 10);
    w.tick();
    for (const std::string& line : w.client(d).log) EXPECT_NE(line.rfind("equip", 0), 0u) << line;
    // Leaving with equipment on gives the patch references back (checked by the store at exit).
    worn.slot[equip::kHead] = damaged(it::kDiamondHelmet, 3);
    w.tracker.show_equipment(b, worn.slot, w.outs.data());
    w.tick();
    w.remove(b);
    w.tick();
}

// What heavy(it::kStone) is to one who has been told all of it (Stack::read).
constexpr Stack kHeavyStone{it::kStone, 1, -2};

static Log equips(const Log& log) {
    Log out;
    for (const std::string& line : log)
        if (line.rfind("equip", 0) == 0) out.push_back(line);
    return out;
}

// What is heavy is owed to those who look, and told as the purse of whoever shows it and the tick allow (entity/purses.hpp).
// Nobody waits for what somebody else shows; and nobody is kept out of sight for it, nor is what they hold.
TEST(Tracker, WhatOnePlayerShowsKeepsNobodyElseWaiting) {
    World w;
    const u32 a = w.add_player(0, 64, 0, 10), b = w.add_player(5, 64, 0, 10), c = w.add_player(0, 64, 5, 10);
    w.ticks(2);
    // How much of what B wears that viewer sees, and how much of it with its components.
    const auto shown_of_b = [&](u32 viewer) { return w.view(viewer, b).equipment.size(); };
    const auto whole_of_b = [&](u32 viewer) {
        const auto& worn = w.view(viewer, b).equipment;
        return std::count_if(worn.begin(), worn.end(), [](const auto& slot) { return slot.second == kHeavyStone; });
    };

    // B puts on five megabytes, C a stack of five kilobytes and a light one, in one tick. Two look at each.
    Worn wb, wc;
    const item::ItemStack megabyte = heavy(it::kStone);
    for (u32 slot = 0; slot < 5; ++slot) wb.slot[slot] = megabyte;
    wc.slot[equip::kMainhand] = heavy(it::kDirt, 1250);
    wc.slot[equip::kHead] = damaged(it::kDiamondHelmet, 3);
    w.tracker.show_equipment(b, wb.slot, w.outs.data());
    w.tracker.show_equipment(c, wc.slot, w.outs.data());
    w.tick();
    for (const u32 viewer : {a, b}) {
        EXPECT_EQ(w.view(viewer, c).equipment.at(equip::kMainhand).item, it::kDirt);
        EXPECT_EQ(w.view(viewer, c).equipment.at(equip::kHead), (Stack{it::kDiamondHelmet, 1, 3}));
    }
    // All five stones are seen, and of one of them the components, by both: that is several ticks' worth. Those of the others
    // wait for the ticks to pass, and come one by one - and C goes on showing what it likes: at once what it is, and all of it in
    // the same tick, but where that tick is one of B's.
    EXPECT_EQ(shown_of_b(a), 5u);
    EXPECT_EQ(shown_of_b(c), 5u);
    EXPECT_EQ(whole_of_b(a), 1);
    EXPECT_EQ(whole_of_b(c), 1);
    int waited = 0;
    for (; waited < 100 && !(whole_of_b(a) == 5 && whole_of_b(c) == 5); ++waited) {
        const auto before = whole_of_b(a);
        const u32 item = waited % 2 ? it::kDirt : it::kStone;
        wc.slot[equip::kMainhand] = heavy(item, 1250);
        w.tracker.show_equipment(c, wc.slot, w.outs.data());
        w.tick();
        const auto more = whole_of_b(a) - before;
        EXPECT_LE(more, 1);
        EXPECT_EQ(w.view(a, c).equipment.at(equip::kMainhand), (Stack{item, 1, more ? -1 : -2})) << waited;
    }
    EXPECT_GT(waited, 5);
    EXPECT_LT(waited, 40);

    // A newcomer sees both of them at once, and what they have on; the rest comes when B's purse can pay for it, and once.
    const u32 d = w.add_player(3, 64, 3, 10);
    w.tick();
    ASSERT_TRUE(w.shown(d, b));
    ASSERT_TRUE(w.shown(d, c));
    EXPECT_EQ(w.view(d, c).equipment.size(), 2u);
    EXPECT_EQ(shown_of_b(d), 5u);
    EXPECT_EQ(whole_of_b(d), 0);
    for (waited = 0; waited < 200 && whole_of_b(d) < 5; ++waited) w.tick();
    EXPECT_EQ(whole_of_b(d), 5);
    for (const u32 p : {a, b, c, d}) take(w.client(p).log);
    w.ticks(30);
    for (const u32 p : {a, b, c, d}) EXPECT_TRUE(equips(w.client(p).log).empty()) << p;
}

// A name of `bytes` bytes. (No text a client would read, but as long as one: the tracker does not look into it.)
static std::vector<u8> heavy_name(u32 bytes) {
    std::vector<u8> tag{7};
    for (u32 shift = 32; shift;) tag.push_back(static_cast<u8>(bytes >> (shift -= 8)));
    tag.resize(tag.size() + bytes, u8{1});
    return tag;
}

// ...and so it is with names: what a tag of a name in a creative hand gives a mob goes to everyone who sees that mob, and it is
// who used the tag that pays for it.
TEST(Tracker, ANameIsPaidForByWhoGaveIt) {
    World w;
    const u32 a = w.add_player(0, 64, 0, 10), b = w.add_player(5, 64, 0, 10);
    std::vector<u32> pigs;
    for (int i = 0; i < 7; ++i) pigs.push_back(w.add(et::kPig, 3 + i, 64, 3));
    w.ticks(2);
    constexpr u32 kName = ed::entity::kCustomName, kHeavy = 1000000;
    const auto name = [&](u32 by, u32 pig, u32 bytes) {  // Game::name_with_tag, of a packet of `by`
        w.tracker.set_acting(w.store.handle(by));
        w.store.make_cold(pig).name = heavy_name(bytes);
        w.store.dirty[pig] |= 1u << kName;
        w.tracker.answers_for(pig);
        w.tracker.set_acting(0);
    };
    const auto called = [&](u32 viewer, u32 pig) {
        const auto& data = w.view(viewer, pig).data;
        return data.count(kName) ? data.at(kName) : 0.0;
    };
    // A name as an anvil gives it is told with what else is new.
    for (const u32 pig : pigs) name(a, pig, 150);
    w.tick();
    for (const u32 pig : pigs) EXPECT_EQ(called(b, pig), 150.0);

    // Six of a megabyte, by A, before two who look: that is more than a purse holds. B gives a seventh a long one, and it is told
    // in the next tick, for one of A's takes a tick by itself. Whatever else is to be said of any of them does not wait.
    for (usize i = 0; i < 6; ++i) name(a, pigs[i], kHeavy);
    name(b, pigs[6], 2000);
    for (const u32 pig : pigs) w.store.shared_flags[pig] = 0x20, w.store.dirty[pig] |= 1u << kFlags;
    w.tick();
    const auto heavy_ones = [&] {
        u32 n = 0;
        for (const u32 pig : pigs) n += (called(a, pig) == kHeavy) + (called(b, pig) == kHeavy);
        return n;
    };
    EXPECT_EQ(heavy_ones(), 2u);  // (one of them, to both)
    for (const u32 pig : pigs) EXPECT_EQ(w.view(a, pig).data.at(kFlags), 0x20);
    w.tick();
    EXPECT_EQ(called(a, pigs[6]), 2000.0);
    EXPECT_EQ(called(b, pigs[6]), 2000.0);
    int ticks = 0;
    for (; ticks < 300 && heavy_ones() < 12; ++ticks) {
        // (One that is changed again before it was told is told once, as it is.)
        if (ticks == 0) name(a, pigs[5], kHeavy - 1), name(a, pigs[5], kHeavy);
        // (B's go on as they come, but in a tick that is one of A's.)
        const u32 before = heavy_ones();
        name(b, pigs[6], 2001 + static_cast<u32>(ticks));
        w.tick();
        if (heavy_ones() == before) {
            EXPECT_EQ(called(a, pigs[6]), 2001.0 + ticks);
        }
    }
    EXPECT_EQ(heavy_ones(), 12u);
    EXPECT_GT(ticks, 20);
    w.tick();
    take(w.client(a).log);
    w.ticks(20);
    for (const std::string& line : take(w.client(a).log)) EXPECT_NE(line.rfind("data", 0), 0u) << line;  // and once

    // Whoever A was, the mobs stay when it has left, and are the ground's to pay for.
    const entity::Handle first = w.store.handle(pigs[0]);
    w.remove(a);
    const u32 c = w.add_player(3, 64, 0, 10);
    w.tick();
    ASSERT_TRUE(w.shown(c, w.store.resolve(first)));
    for (ticks = 0; ticks < 300 && !w.view(c, w.store.resolve(first)).data.count(kName); ++ticks) w.tick();
    EXPECT_EQ(called(c, w.store.resolve(first)), static_cast<double>(kHeavy));
}

// What nobody who is here has done is the ground's to pay for, which has a purse for what is heavy and one for the rest:
// somebody's cat is called by its name, whatever a clock, or one who has left, keeps the other busy with.
TEST(Tracker, AShortNameWaitsForNothingHeavyOnTheGround) {
    World w;
    const u32 a = w.add_player(0, 64, 0, 10);
    const u32 ogre = w.add(et::kPig, 3, 64, 3), cat = w.add(et::kPig, 4, 64, 3);
    w.ticks(2);
    constexpr u32 kName = ed::entity::kCustomName;
    const auto name = [&](u32 pig, u32 bytes) {
        w.store.make_cold(pig).name = heavy_name(bytes);
        w.store.dirty[pig] |= 1u << kName;
    };
    const auto called = [&](u32 pig) {
        const auto& data = w.view(a, pig).data;
        return data.count(kName) ? data.at(kName) : 0.0;
    };
    entity::Purses& purses = w.tracker.purses();
    while (purses.pay(purses.ground(0, 0, true), entity::Purses::kAtOnce)) purses.next_tick();
    name(ogre, 50000), name(cat, 40);
    w.tick();
    EXPECT_EQ(called(cat), 40.0);
    EXPECT_EQ(called(ogre), 0.0);
    int ticks = 0;
    for (; ticks < 100 && called(ogre) != 50000.0; ++ticks) {
        name(cat, 41 + static_cast<u32>(ticks));
        w.tick();
        EXPECT_EQ(called(cat), 41.0 + ticks);
    }
    EXPECT_GT(ticks, 1);
    EXPECT_LT(ticks, 100);
}

// Of one whose purse is empty even what is light waits - and it is seen all the same, by one who comes into a level and is shown
// what is there at once (Tracker::appear), too.
TEST(Tracker, OneWhoseBundleIsPutTogetherWithAnEmptyPurseIsSeenAllTheSame) {
    World w;
    const u32 a = w.add_player(0, 64, 0, 10), b = w.add_player(5, 64, 0, 10);
    Worn worn;
    worn.slot[equip::kHead] = damaged(it::kDiamondHelmet, 3);
    w.tracker.show_equipment(b, worn.slot, w.outs.data());
    w.ticks(3);
    ASSERT_EQ(w.view(a, b).equipment.size(), 1u);
    w.tracker.vanish(a, w.outs.data());
    w.ticks(3);
    ASSERT_FALSE(w.shown(a, b));
    entity::Purses& purses = w.tracker.purses();
    while (purses.pay(w.store.slot[b], entity::Purses::kAtOnce)) purses.next_tick();
    w.store.flags[a] &= static_cast<u16>(~flag::kGone);
    w.tracker.appear(a, w.outs.data());
    w.client(a).feed(*w.bufs[a]);
    ASSERT_TRUE(w.shown(a, b));
    ASSERT_EQ(w.view(a, b).equipment.size(), 1u);
    EXPECT_EQ(w.view(a, b).equipment.at(equip::kHead), (Stack{it::kDiamondHelmet, 1, -1}));  // (what it is, and no more)
    int ticks = 0;
    for (; ticks < 100 && w.view(a, b).equipment.at(equip::kHead).damage != 3; ++ticks) w.tick();
    EXPECT_GT(ticks, 1);
    EXPECT_LT(ticks, 100);
}

// What is owed is told as it is when its turn comes - of a thing that some have been told of before it changed, too.
TEST(Tracker, WhatIsOwedIsToldAsItIs) {
    World w;
    const u32 b = w.add_player(5, 64, 0, 10);
    std::vector<u32> viewers;  // (four are told in the time that one is: of these, two have to wait)
    for (int i = 0; i < 6; ++i) viewers.push_back(w.add_player(0, 64, 2 * i, 10));
    w.ticks(2);
    // How many of them see this in that hand.
    const auto see = [&](u32 hand, const Stack& stack) {
        u32 n = 0;
        for (const u32 v : viewers) {
            const auto& shown = w.view(v, b).equipment;
            n += shown.count(hand) && shown.at(hand) == stack;
        }
        return n;
    };
    // A heavy one, as who has its components sees it, and who has not.
    const auto whole = [](u32 item) { return Stack{item, 1, -2}; };
    const auto plain = [](u32 item) { return Stack{item, 1, -1}; };
    const Stack shield{it::kShield, 1, 4};
    Worn worn;
    const auto show = [&](u32 hand, item::ItemStack stack) {
        worn.slot[hand] = std::move(stack);
        w.tracker.show_equipment(b, worn.slot, w.outs.data());
    };
    show(equip::kOffhand, damaged(it::kShield, 4));
    show(equip::kMainhand, heavy(it::kStone));
    w.tick();
    EXPECT_EQ(see(equip::kMainhand, whole(it::kStone)), 4u);
    EXPECT_EQ(see(equip::kMainhand, plain(it::kStone)), 2u);
    EXPECT_EQ(see(equip::kOffhand, shield), 6u);
    for (const u32 v : viewers) take(w.client(v).log);

    // It swaps its hands: viewers do that themselves (entity event 55). Who has not seen all of what the one held is told of the
    // other.
    std::swap(worn.slot[equip::kMainhand], worn.slot[equip::kOffhand]);
    w.tracker.show_equipment(b, worn.slot, w.outs.data());
    w.ticks(20);
    EXPECT_EQ(see(equip::kMainhand, shield), 6u);
    EXPECT_EQ(see(equip::kOffhand, whole(it::kStone)), 6u);
    usize told = 0;
    for (const u32 v : viewers) told += equips(take(w.client(v).log)).size();
    EXPECT_EQ(told, 2u);

    // Another heavy one, and four are told all of it. Then everyone looks away, and it is a third.
    show(equip::kMainhand, heavy(it::kDirt));
    w.tick();
    EXPECT_EQ(see(equip::kMainhand, whole(it::kDirt)), 4u);
    EXPECT_EQ(see(equip::kMainhand, plain(it::kDirt)), 2u);
    for (usize i = 0; i < viewers.size(); ++i) w.move(viewers[i], 500, 64, 500 + 2.0 * static_cast<double>(i));
    w.tick();
    for (const u32 v : viewers) ASSERT_FALSE(w.shown(v, b));
    show(equip::kMainhand, heavy(it::kSponge));
    w.tick();
    for (usize i = 0; i < viewers.size(); ++i) w.move(viewers[i], 0, 64, 2.0 * static_cast<double>(i));
    for (int i = 0; i < 40; ++i) {
        w.tick();
        EXPECT_EQ(see(equip::kMainhand, whole(it::kSponge)) + see(equip::kMainhand, plain(it::kSponge)), 6u) << i;
    }
    EXPECT_EQ(see(equip::kMainhand, whole(it::kSponge)), 6u);
    EXPECT_EQ(see(equip::kOffhand, whole(it::kStone)), 6u);

    // Where only its components change, those it had are seen until the others come: it is not seen without any in between.
    show(equip::kMainhand, heavy(it::kSponge, 200000));
    w.tick();
    EXPECT_EQ(see(equip::kMainhand, whole(it::kSponge)), 6u);
    w.ticks(20);

    // A light one in its place before all were told: everyone is told that, and nobody the other behind it.
    show(equip::kMainhand, heavy(it::kStone));
    w.tick();
    EXPECT_EQ(see(equip::kMainhand, whole(it::kStone)), 4u);
    show(equip::kMainhand, item::ItemStack(it::kStick, 1));
    for (int i = 0; i < 20; ++i) {
        w.tick();
        EXPECT_EQ(see(equip::kMainhand, plain(it::kStick)), 6u) << i;
    }
    EXPECT_FALSE(w.tracker.purses().waiting());

    // What is gone is owed nobody.
    show(equip::kMainhand, heavy(it::kDirt));
    EXPECT_TRUE(w.tracker.purses().waiting());
    w.remove(b);
    EXPECT_FALSE(w.tracker.purses().waiting());
    w.ticks(3);
}

// What lies on the ground is there for all who come by, whatever it holds. A client takes an item that is none away with its next
// tick (Client::tick) and has lost it for good: so the stack is told with the entity, and what is owed of it is its components.
TEST(Tracker, AnItemIsNeverShownWithoutItsStack) {
    World w;
    std::vector<u32> viewers;
    for (int i = 0; i < 20; ++i) viewers.push_back(w.add_player(i, 64, 0, 10));
    w.ticks(2);
    const auto drop = [&](u32 by, item::ItemStack stack) {  // (of a packet of that player's: it pays)
        w.tracker.set_acting(w.store.handle(by));
        const u32 e = w.add(et::kItem, 5, 64, 3);
        w.store.set_item(e, std::move(stack));
        w.tracker.set_acting(0);
        return e;
    };
    const auto see = [&](u32 e, const Stack& stack) {
        u32 n = 0;
        for (const u32 v : viewers) n += w.shown(v, e) && w.view(v, e).item == stack;
        return n;
    };

    // Three of a hundred kilobytes each, as somebody leaves them who dies: all twenty see all three from the first tick on, and
    // one after the other whole.
    constexpr Stack kPlainStone{it::kStone, 1, -1};
    u32 pile[3];
    for (u32& e : pile) e = drop(viewers[0], heavy(it::kStone, 25000));
    int ticks = 0;
    for (u32 whole = 0; whole < 60 && ticks < 100; ++ticks) {
        w.tick();
        whole = 0;
        for (const u32 e : pile) {
            EXPECT_EQ(see(e, kPlainStone) + see(e, kHeavyStone), 20u) << ticks;
            whole += see(e, kHeavyStone);
        }
        if (ticks == 0) {
            EXPECT_GE(whole, 4u);
            EXPECT_LT(whole, 20u);
        }
    }
    EXPECT_LT(ticks, 20);

    // A light one, of somebody whose purse is empty.
    entity::Purses& purses = w.tracker.purses();
    while (purses.pay(w.store.slot[viewers[1]], entity::Purses::kAtOnce)) purses.next_tick();
    const u32 sword = drop(viewers[1], damaged(it::kDiamondSword, 40));
    w.tick();
    EXPECT_EQ(see(sword, {it::kDiamondSword, 1, -1}), 20u);
    for (ticks = 0; ticks < 100 && see(sword, {it::kDiamondSword, 1, 40}) < 20; ++ticks) w.tick();
    EXPECT_GT(ticks, 1);
    EXPECT_LT(ticks, 100);

    // ...and all of it is there for one who comes by later.
    entity::Handle lies[4] = {w.store.handle(sword)};
    for (int i = 0; i < 3; ++i) lies[i + 1] = w.store.handle(pile[i]);
    const u32 late = w.add_player(3, 64, 3, 10);
    for (ticks = 0; ticks < 30; ++ticks) {
        w.tick();
        for (const entity::Handle e : lies) ASSERT_TRUE(w.shown(late, w.store.resolve(e))) << ticks;
    }
    EXPECT_EQ(w.view(late, w.store.resolve(lies[0])).item, (Stack{it::kDiamondSword, 1, 40}));
    for (int i = 1; i < 4; ++i) EXPECT_EQ(w.view(late, w.store.resolve(lies[i])).item, kHeavyStone) << i;
}

// What appears to many at once is a copy more for each of them. (One alone counts as four: Purses::copies.)
TEST(Tracker, ACrowdThatComesTogetherIsShownWhatIsLightAtOnce) {
    World w;
    const u32 a = w.add_player(0, 64, 0, 10);
    std::vector<u32> crowd;
    for (int i = 0; i < 119; ++i) crowd.push_back(w.add_player(1000 + i % 10, 64, i / 10, 10));
    w.tracker.set_acting(w.store.handle(a));
    std::vector<u32> items;
    for (int i = 0; i < 4; ++i) {
        items.push_back(w.add(et::kItem, 2 + i, 64, 2));
        w.store.set_item(items.back(), heavy(it::kStone, 1000));  // (as much as a stack may have and be no heavy one)
    }
    w.tracker.set_acting(0);
    w.ticks(3);
    const u64 bytes = item::patch_bytes(w.store.item[items[0]]);
    ASSERT_LE(bytes, item::kHeavyPatchBytes);
    ASSERT_LE(entity::Purses::copies(bytes, crowd.size()) * items.size(), static_cast<u64>(entity::Purses::kAtOnce));
    ASSERT_GT(entity::Purses::copies(bytes, 1) * crowd.size() * items.size(), static_cast<u64>(entity::Purses::kAtOnce));
    for (const u32 v : crowd) w.move(v, 3, 64, 5);
    w.tick();
    for (const u32 v : crowd)
        for (const u32 e : items) ASSERT_EQ(w.view(v, e).item, kHeavyStone) << v;
}

// An arrow keeps the stack it is picked up as, and nobody is told of that: the value of that number is its flags, which wait
// for nothing.
TEST(Tracker, AnArrowIsNotWhatItIsPickedUpAs) {
    World w;
    const u32 a = w.add_player(0, 64, 0, 10);
    w.ticks(2);
    const u32 arrow = w.add(et::kArrow, 2, 64, 2);
    w.store.item[arrow] = heavy(it::kArrow);
    for (int i = 0; i < 6; ++i) {
        w.store.set_arrow_flag(arrow, entity::shot::kCritical, i % 2 == 0);
        w.tick();
        ASSERT_TRUE(w.shown(a, arrow));
        EXPECT_EQ(w.view(a, arrow).data.at(ed::abstract_arrow::kIdFlags), i % 2 == 0 ? entity::shot::kCritical : 0) << i;
        EXPECT_FALSE(w.tracker.purses().waiting());
    }
}

TEST(Tracker, WhatHangsIsShownWithTheWayItFacesAndWhatItShows) {
    // HangingEntity.DATA_DIRECTION is a DIRECTION, ItemFrame.DATA_ITEM an ITEM_STACK, DATA_ROTATION an INT,
    // Painting.DATA_PAINTING_VARIANT_ID a PAINTING_VARIANT, Cushion.DATA_COLOR a DYE_COLOR. Who comes is told what is not as it
    // is made: to the south, empty, not turned, the first picture there is, white.
    const auto as = [](u32 serializer, u32 v) { return serializer * 100.0 + v; };
    World w;
    const u32 a = w.add_player(0.5, 64, 0.5, 10);
    w.ticks(2);
    const auto hung = [&](u32 type, double x, u32 dir) {
        const u32 e = w.add(type, x, 64, 2.5);
        w.store.set_hung(e, 0, dir);
        w.store.dirty[e] = 0;
        return e;
    };
    const u32 south = hung(et::kItemFrame, 2.5, 3), full = hung(et::kGlowItemFrame, 3.5, 4), first = hung(et::kPainting, 4.5, 3),
              other = hung(et::kPainting, 5.5, 2), white = w.add(et::kCushion, 6.5, 64, 2.5),
              red = w.add(et::kCushion, 7.5, 64, 2.5);
    w.store.set_framed(full, item::ItemStack(it::kElytra, 1));
    w.store.set_framed_turn(full, 5);
    w.store.set_painting(other, reg::painting_variant::kWither);
    w.store.set_cushion(red, 14);
    w.tick();
    EXPECT_EQ(w.view(a, south).object, 3u);
    EXPECT_EQ(w.view(a, full).object, 4u);
    EXPECT_EQ(w.view(a, other).object, 2u);
    EXPECT_TRUE(w.view(a, south).data.empty());
    EXPECT_TRUE(w.view(a, first).data.empty());
    EXPECT_TRUE(w.view(a, white).data.empty());
    EXPECT_EQ(w.view(a, full).data, (std::map<u32, double>{{ed::hanging_entity::kDirection, as(ed::serializer::kDirection, 4)},
                                                           {ed::item_frame::kItem, 1.0},
                                                           {ed::item_frame::kRotation, 5.0}}));
    EXPECT_EQ(w.view(a, full).item, (Stack{it::kElytra, 1, -1}));
    EXPECT_EQ(w.view(a, other).data,
              (std::map<u32, double>{
                  {ed::hanging_entity::kDirection, as(ed::serializer::kDirection, 2)},
                  {ed::painting::kPaintingVariant, as(ed::serializer::kPaintingVariant, reg::painting_variant::kWither + 1)}}));
    EXPECT_EQ(w.view(a, red).data, (std::map<u32, double>{{ed::cushion::kColor, as(ed::serializer::kDyeColor, 14)}}));

    // What changes is told, and what does not is not.
    w.ticks(3);
    take(w.client(a).log);
    w.store.set_framed(south, {});  // (it was empty)
    w.store.set_framed_turn(full, 5);
    w.store.set_painting(other, reg::painting_variant::kWither);
    w.store.set_cushion(red, 14);
    w.tick();
    EXPECT_TRUE(take(w.client(a).log).empty());
    w.store.set_framed(full, {});
    w.tick();
    EXPECT_EQ(take(w.client(a).log), (Log{"data " + std::to_string(w.store.net_id(full))}));
    EXPECT_EQ(w.view(a, full).item.count, 0u);
}

// AbstractArrow.PIERCE_LEVEL: whoever comes to see an arrow is told how many it goes through, if that is any, and whoever sees it
// that it goes through no more (Tracker::put_data; a byte, and what a tag says of it may be less than nought).
TEST(Tracker, AnArrowSaysHowManyItGoesThrough) {
    World w;
    const u32 a = w.add_player(0, 64, 0, 10);
    w.ticks(2);
    const u32 plain = w.add(et::kArrow, 2, 64, 2), piercing = w.add(et::kArrow, 2, 64, 3);
    w.store.set_arrow_pierce(piercing, 4);
    EXPECT_EQ(w.store.arrow_pierce(piercing), 4);
    w.tick();
    EXPECT_EQ(w.view(a, plain).data.count(ed::abstract_arrow::kPierceLevel), 0u);
    EXPECT_EQ(w.view(a, piercing).data.at(ed::abstract_arrow::kPierceLevel), 4);
    w.store.set_arrow_pierce(piercing, 0);
    w.tick();
    EXPECT_EQ(w.view(a, piercing).data.at(ed::abstract_arrow::kPierceLevel), 0);
    w.store.set_arrow_pierce(piercing, -5);
    EXPECT_EQ(w.store.arrow_pierce(piercing), -5);
}

// ThrownTrident.ID_LOYALTY and ID_FOIL: how hard it is drawn back and whether it shines, each told where it is not nought - and
// no colour, which an arrow has in the same column -; and that it goes through everything by now (FLAG_NOPHYSICS).
TEST(Tracker, ATridentSaysWhetherItComesBackAndShines) {
    World w;
    const u32 a = w.add_player(0, 64, 0, 10);
    w.ticks(2);
    const u32 plain = w.add(et::kTrident, 2, 64, 2), loyal = w.add(et::kTrident, 2, 64, 3);
    w.store.fuse[plain] = w.store.fuse[loyal] = 0;
    w.store.set_trident(loyal, 127, true);
    EXPECT_EQ(w.store.trident_loyalty(loyal), 127);
    EXPECT_TRUE(w.store.trident_foil(loyal));
    w.tick();
    namespace trident = ed::thrown_trident;
    EXPECT_EQ(w.view(a, plain).data.count(trident::kIdLoyalty), 0u);
    EXPECT_EQ(w.view(a, plain).data.count(trident::kIdFoil), 0u);
    EXPECT_EQ(w.view(a, loyal).data.at(trident::kIdLoyalty), 127);
    EXPECT_EQ(w.view(a, loyal).data.at(trident::kIdFoil), 1);
    // One of the two changes: that one is told.
    w.store.set_trident(plain, 3, false);
    w.store.set_arrow_flag(plain, entity::shot::kNoPhysics, true);
    w.tick();
    EXPECT_EQ(w.view(a, plain).data.at(trident::kIdLoyalty), 3);
    EXPECT_EQ(w.view(a, plain).data.count(trident::kIdFoil), 0u);
    EXPECT_EQ(w.view(a, plain).data.at(ed::abstract_arrow::kIdFlags), entity::shot::kNoPhysics);
}

// A firework rocket: the stack it is shown as, always (its class's default is another object); whom it is attached to, as the
// id and one (OPTIONAL_UNSIGNED_INT); whether it was shot at an angle.
TEST(Tracker, ARocketSaysWhomItPullsAlong) {
    World w;
    const u32 a = w.add_player(0, 64, 0, 10);
    w.ticks(2);
    const u32 plain = w.add(et::kFireworkRocket, 2, 64, 2), held = w.add(et::kFireworkRocket, 0, 64, 0);
    for (const u32 e : {plain, held}) w.store.fuse[e] = 0, w.store.set_thrown_item(e, item::ItemStack(it::kFireworkRocket, 3));
    w.store.set_attached_to(held, static_cast<u32>(w.store.net_id(a)));
    w.tick();
    namespace rocket = ed::firework_rocket_entity;
    EXPECT_EQ(w.view(a, plain).item, (Stack{it::kFireworkRocket, 3}));
    EXPECT_EQ(w.view(a, plain).data.count(rocket::kAttachedToTarget), 0u);
    EXPECT_EQ(w.view(a, plain).data.count(rocket::kShotAtAngle), 0u);
    EXPECT_EQ(w.view(a, held).data.at(rocket::kAttachedToTarget),
              ed::serializer::kOptionalUnsignedInt * 100.0 + w.store.net_id(a));
    w.store.set_arrow_flag(plain, entity::shot::kAtAngle, true);
    w.tick();
    EXPECT_EQ(w.view(a, plain).data.at(rocket::kShotAtAngle), 1.0);
    EXPECT_EQ(w.view(a, held).data.count(rocket::kShotAtAngle), 0u);
}

// A fishing hook: whom it is in, as the id and one (INT; nobody: 0, which a client assumes), and whether something bites.
TEST(Tracker, AHookSaysWhomItIsInAndWhatBites) {
    World w;
    const u32 a = w.add_player(0, 64, 0, 10);
    w.ticks(2);
    const u32 hook = w.add(et::kFishingBobber, 2, 64, 2), in_her = w.add(et::kFishingBobber, 0, 64, 0);
    w.store.fuse[hook] = w.store.fuse[in_her] = 0;
    w.store.set_hooked(in_her, w.store.net_id(a) + 1);
    w.tick();
    EXPECT_TRUE(w.view(a, hook).data.empty());
    EXPECT_EQ(w.view(a, in_her).data, (std::map<u32, double>{{ed::fishing_hook::kHookedEntity, w.store.net_id(a) + 1.0}}));
    w.store.set_biting(hook, true);
    w.store.set_hooked(in_her, 0);
    w.tick();
    EXPECT_EQ(w.view(a, hook).data, (std::map<u32, double>{{ed::fishing_hook::kBiting, 1.0}}));
    EXPECT_EQ(w.view(a, in_her).data.at(ed::fishing_hook::kHookedEntity), 0.0);
    w.store.set_biting(hook, false);
    w.tick();
    EXPECT_EQ(w.view(a, hook).data.at(ed::fishing_hook::kBiting), 0.0);
}

TEST(Tracker, ItemEntitiesCarryTheirStack) {
    World w;
    const u32 a = w.add_player(0, 64, 0, 10);
    w.ticks(2);
    take(w.client(a).log);
    u32 e = w.add(et::kItem, 2, 64, 2);
    w.store.set_item(e, damaged(it::kDiamondSword, 40));
    w.store.set_no_gravity(e, true);
    const std::string id = std::to_string(w.store.net_id(e));
    w.tick();
    // The bundle holds every non-default value; the first sendChanges then sends them again as
    // "dirty", exactly as a vanilla entity whose constructor set its data does.
    EXPECT_EQ(take(w.client(a).log), (Log{"bundle", "add " + id, "data " + id, "bundle", "pos " + id, "data " + id}));
    EXPECT_EQ(w.view(a, e).item, (Stack{it::kDiamondSword, 1, 40}));
    EXPECT_EQ(w.view(a, e).data.at(ed::entity::kNoGravity), 1.0);
    EXPECT_EQ(w.view(a, e).data.count(ed::item_entity::kItem), 1u);

    w.store.set_item(e, item::ItemStack(it::kStone, 5));  // ItemEntity.setItem: viewers hear at once
    w.tick();
    EXPECT_EQ(take(w.client(a).log), (Log{"data " + id}));
    EXPECT_EQ(w.view(a, e).item, (Stack{it::kStone, 5, -1}));
    w.store.item[e].shrink(2);  // changed in place, as a partial pickup does: nobody is told
    w.ticks(3);
    EXPECT_TRUE(take(w.client(a).log).empty());
    EXPECT_EQ(w.view(a, e).item.count, 5u);

    // sendToTrackingPlayers: to those who see the entity, and nobody else.
    const u32 far = w.add_player(900, 64, 900, 10);
    e = w.store.by_net_id(std::stoi(id));  // the new player took the item's row
    w.ticks(2);
    take(w.client(a).log), take(w.client(far).log);
    base::ByteBuf framed;
    write_packet(framed, w.threshold, cb::TakeItemEntity{w.store.net_id(e), w.store.net_id(a), 3});
    w.tracker.broadcast(e, {framed.data, framed.len}, w.outs.data());
    w.tick();
    EXPECT_EQ(take(w.client(a).log), (Log{"take " + id + " by " + std::to_string(w.store.net_id(a)) + " x 3"}));
    EXPECT_TRUE(w.client(far).log.empty());

    w.remove(e);
    w.tick();
    EXPECT_EQ(take(w.client(a).log), (Log{"remove " + id}));
}

// An experience orb's value is the one number of its own (ExperienceOrb.DATA_VALUE: accessor 8, an INT) - told with
// the entity where it is not nothing, which is what a client makes an orb with - and a player's score
// (Player.DATA_SCORE_ID, an INT) goes to whoever sees it and to itself.
TEST(Tracker, AnOrbCarriesItsValueAndAPlayerItsScore) {
    World w;
    const u32 a = w.add_player(0.5, 64, 0.5, 10), b = w.add_player(2.5, 64, 0.5, 10);
    w.ticks(2);
    take(w.client(a).log), take(w.client(b).log);
    const u32 orb = w.add(et::kExperienceOrb, 2, 64, 2);
    w.store.set_orb_value(orb, 73);
    const u32 worthless = w.add(et::kExperienceOrb, 3, 64, 2);
    w.tick();
    EXPECT_EQ(w.view(a, orb).type, static_cast<u32>(et::kExperienceOrb));
    EXPECT_EQ(w.view(a, orb).data, (std::map<u32, double>{{ed::experience_orb::kValue, 73.0}}));
    EXPECT_TRUE(w.view(a, worthless).data.empty());
    take(w.client(a).log), take(w.client(b).log);

    w.store.set_score(b, 100);
    w.store.set_score(b, 100);  // no change: not dirty twice
    w.tick();
    EXPECT_EQ(take(w.client(a).log), (Log{"data 2"}));
    EXPECT_EQ(w.view(a, b).data.at(ed::player::kScore), 100.0);
    EXPECT_EQ(w.client(b).own_data.at(ed::player::kScore), 100.0);
    // ...and whoever comes to see it later is told with the rest of what is not as a new player's.
    const u32 c = w.add_player(1.5, 64, 0.5, 10);
    w.tick();
    EXPECT_EQ(w.view(c, b).data, (std::map<u32, double>{{kHealth, 20.0}, {ed::player::kScore, 100.0}}));
}

// Player.DATA_SHOULDER_PARROT_LEFT and _RIGHT (accessors 19 and 20), each an OPTIONAL_UNSIGNED_INT: the coat of the parrot that
// sits there, "value.orElse(-1) + 1" - told to whoever sees the player and to the player, and to whoever comes to see them.
TEST(Tracker, WhoSitsOnAPlayerIsShownByItsCoat) {
    World w;
    const u32 a = w.add_player(0.5, 64, 0.5, 10), b = w.add_player(2.5, 64, 0.5, 10);
    w.ticks(2);
    take(w.client(a).log), take(w.client(b).log);
    const auto coat = [](double v) { return ed::serializer::kOptionalUnsignedInt * 100.0 + v; };
    EXPECT_EQ(ed::player::kShoulderParrotLeft, 19u);
    EXPECT_EQ(ed::player::kShoulderParrotRight, 20u);
    w.store.set_shoulder_parrot(b, 1, 0);  // (nobody was there: nothing to tell)
    w.tick();
    EXPECT_TRUE(take(w.client(a).log).empty());
    w.store.set_shoulder_parrot(b, 1, 1);  // the red one, whose id is nought
    w.store.set_shoulder_parrot(b, 0, 5);
    w.tick();
    EXPECT_EQ(w.view(a, b).data.at(19), coat(4.0));
    EXPECT_EQ(w.view(a, b).data.at(20), coat(0.0));
    EXPECT_EQ(w.client(b).own_data.at(19), coat(4.0));
    w.store.set_shoulder_parrot(b, 0, 0);
    w.tick();
    EXPECT_EQ(w.view(a, b).data.at(19), coat(-1.0));
    const u32 c = w.add_player(1.5, 64, 0.5, 10);
    w.tick();
    EXPECT_EQ(w.view(c, b).data, (std::map<u32, double>{{kHealth, 20.0}, {20, coat(0.0)}}));
}

TEST(Tracker, AMonsterIsShownAsWhatItsClassSays) {
    // What a monster shows of itself - entity::Cold::monster, set through Store::set_monster - is the synchronized
    // value of its class: Mob's flags (4: its arms are up), Zombie.DATA_BABY_ID and DATA_DROWNED_CONVERSION_ID (a husk
    // that shakes), a creeper's DATA_SWELL_DIR (an int: 1, where it is made with -1), DATA_IS_POWERED and
    // DATA_IS_IGNITED, Spider.DATA_FLAGS_ID (1: at a wall), Skeleton.DATA_STRAY_CONVERSION_ID, Bogged.DATA_SHEARED.
    World w;
    const u32 a = w.add_player(0.5, 64, 0.5, 10);
    w.ticks(2);
    take(w.client(a).log);
    const u32 plain = w.add(et::kZombie, 2, 64, 2), baby = w.add(et::kZombie, 3, 64, 2);
    const u32 creeper = w.add(et::kCreeper, 4, 64, 2), spider = w.add(et::kSpider, 5, 64, 2),
              bones = w.add(et::kSkeleton, 6, 64, 2), husk = w.add(et::kHusk, 7, 64, 2);
    const u32 freezing = w.add(et::kSkeleton, 8, 64, 2), shorn = w.add(et::kBogged, 9, 64, 2);
    w.store.set_monster(baby, cold::kBabyZombie, true, ed::zombie::kBaby);
    w.store.set_monster(husk, cold::kConverting, true, ed::zombie::kDrownedConversion);
    w.store.set_monster(freezing, cold::kConverting, true, ed::skeleton::kStrayConversion);
    w.store.set_monster(shorn, cold::kSheared, true, ed::bogged::kSheared);
    w.store.set_monster(baby, cold::kAggressive, true, ed::mob::kMobFlags);
    w.store.set_monster(creeper, cold::kPowered, true, ed::creeper::kIsPowered);
    w.store.set_monster(creeper, cold::kSwelling, true, ed::creeper::kSwellDir);
    w.store.set_monster(spider, cold::kClimbing, true, ed::spider::kFlags);
    w.store.set_living_flags(bones, 1);  // (a skeleton that draws its bow: LivingEntity.DATA_LIVING_ENTITY_FLAGS)
    w.tick();
    EXPECT_TRUE(w.view(a, plain).data.empty());
    EXPECT_EQ(w.view(a, baby).data, (std::map<u32, double>{{ed::mob::kMobFlags, 4.0}, {ed::zombie::kBaby, 1.0}}));
    EXPECT_EQ(w.view(a, creeper).data, (std::map<u32, double>{{ed::creeper::kSwellDir, 1.0}, {ed::creeper::kIsPowered, 1.0}}));
    EXPECT_EQ(w.view(a, spider).data, (std::map<u32, double>{{ed::spider::kFlags, 1.0}}));
    EXPECT_EQ(w.view(a, bones).data, (std::map<u32, double>{{ed::living_entity::kLivingEntityFlags, 1.0}}));
    EXPECT_EQ(w.view(a, husk).data, (std::map<u32, double>{{ed::zombie::kDrownedConversion, 1.0}}));
    EXPECT_EQ(w.view(a, freezing).data, (std::map<u32, double>{{ed::skeleton::kStrayConversion, 1.0}}));
    EXPECT_EQ(w.view(a, shorn).data, (std::map<u32, double>{{ed::bogged::kSheared, 1.0}}));
    take(w.client(a).log);
    // What changes is told to who sees it: a creeper whose fuse burns back (-1, as a VarInt of the int), one that
    // is lit, a spider that has left the wall, arms that come down.
    w.store.set_monster(creeper, cold::kSwelling, false, ed::creeper::kSwellDir);
    w.store.set_monster(creeper, cold::kIgnited, true, ed::creeper::kIsIgnited);
    w.store.set_monster(spider, cold::kClimbing, false, ed::spider::kFlags);
    w.store.set_monster(baby, cold::kAggressive, false, ed::mob::kMobFlags);
    w.tick();
    EXPECT_EQ(w.view(a, creeper).data.at(ed::creeper::kSwellDir), static_cast<double>(0xFFFFFFFFu));
    EXPECT_EQ(w.view(a, creeper).data.at(ed::creeper::kIsIgnited), 1.0);
    EXPECT_EQ(w.view(a, spider).data.at(ed::spider::kFlags), 0.0);
    EXPECT_EQ(w.view(a, baby).data.at(ed::mob::kMobFlags), 0.0);
    // Somebody who comes to see them is told what they are now, and nothing that is as they are made.
    const u32 b = w.add_player(1.5, 64, 0.5, 10);
    w.ticks(2);
    EXPECT_EQ(w.view(b, creeper).data, (std::map<u32, double>{{ed::creeper::kIsPowered, 1.0}, {ed::creeper::kIsIgnited, 1.0}}));
    EXPECT_TRUE(w.view(b, spider).data.empty());
    EXPECT_EQ(w.view(b, baby).data, (std::map<u32, double>{{ed::zombie::kBaby, 1.0}}));
    EXPECT_EQ(w.view(b, husk).data, (std::map<u32, double>{{ed::zombie::kDrownedConversion, 1.0}}));
}

TEST(Tracker, ASnowGolemIsShownWithoutItsPumpkin) {
    // SnowGolem.DATA_PUMPKIN_ID is a byte made with 16 (its pumpkin on): one that was shorn is shown 0 - to who sees
    // it, and to who comes to see it - and one that has it is told nothing.
    World w;
    const u32 a = w.add_player(0.5, 64, 0.5, 10);
    w.ticks(2);
    take(w.client(a).log);
    const u32 plain = w.add(et::kSnowGolem, 2, 64, 2), shorn = w.add(et::kSnowGolem, 4, 64, 2);
    w.tick();
    EXPECT_TRUE(w.view(a, plain).data.empty());
    EXPECT_TRUE(w.view(a, shorn).data.empty());
    w.store.set_monster(shorn, cold::kSheared, true, ed::snow_golem::kPumpkin);
    w.tick();
    EXPECT_EQ(w.view(a, shorn).data, (std::map<u32, double>{{ed::snow_golem::kPumpkin, 0.0}}));
    const u32 b = w.add_player(1.5, 64, 0.5, 10);
    w.ticks(2);
    EXPECT_EQ(w.view(b, shorn).data, (std::map<u32, double>{{ed::snow_golem::kPumpkin, 0.0}}));
}

TEST(Tracker, APolarBearIsShownStanding) {
    // PolarBear.DATA_STANDING_ID, a BOOLEAN of the accessor behind AgeableMob's two (kept in Cold::monster as a
    // monster's bits are): told when it changes, and to who comes to see it only while it stands.
    World w;
    const u32 a = w.add_player(0.5, 64, 0.5, 10);
    w.ticks(2);
    take(w.client(a).log);
    const u32 plain = w.add(et::kPolarBear, 2, 64, 2), up = w.add(et::kPolarBear, 4, 64, 2);
    EXPECT_EQ(ed::polar_bear::kStanding, 18u);
    w.store.set_monster(up, cold::kStanding, true, ed::polar_bear::kStanding);
    w.tick();
    EXPECT_TRUE(w.view(a, plain).data.empty());
    EXPECT_EQ(w.view(a, up).data, (std::map<u32, double>{{ed::polar_bear::kStanding, 1.0}}));
    w.store.set_monster(up, cold::kStanding, false, ed::polar_bear::kStanding);
    w.tick();
    EXPECT_EQ(w.view(a, up).data.at(ed::polar_bear::kStanding), 0.0);
    const u32 b = w.add_player(1.5, 64, 0.5, 10);
    w.ticks(2);
    EXPECT_TRUE(w.view(b, up).data.empty());
}

TEST(Tracker, AHoglinIsShownImmuneToZombification) {
    // Hoglin.DATA_IMMUNE_TO_ZOMBIFICATION, a BOOLEAN of the accessor behind AgeableMob's two: its client shakes one that
    // is not and that is outside the nether, so one that is is told so - and one that is not, nothing.
    World w;
    const u32 a = w.add_player(0.5, 64, 0.5, 10);
    w.ticks(2);
    take(w.client(a).log);
    const u32 plain = w.add(et::kHoglin, 2, 64, 2), safe = w.add(et::kHoglin, 5, 64, 2);
    EXPECT_EQ(ed::hoglin::kImmuneToZombification, 18u);
    w.store.set_monster(safe, cold::kImmuneToZombification, true, ed::hoglin::kImmuneToZombification);
    w.tick();
    EXPECT_TRUE(w.view(a, plain).data.empty());
    EXPECT_EQ(w.view(a, safe).data, (std::map<u32, double>{{ed::hoglin::kImmuneToZombification, 1.0}}));
    // (A player takes the first row behind the players: whoever was there has another from then on.)
    const auto plain_one = w.store.handle(plain), safe_one = w.store.handle(safe);
    const u32 b = w.add_player(1.5, 64, 0.5, 10);
    w.ticks(2);
    EXPECT_TRUE(w.view(b, w.store.resolve(plain_one)).data.empty());
    EXPECT_EQ(w.view(b, w.store.resolve(safe_one)).data, (std::map<u32, double>{{ed::hoglin::kImmuneToZombification, 1.0}}));
}

TEST(Tracker, AnIronGolemIsShownBuiltByAPlayer) {
    // IronGolem.DATA_FLAGS_ID is a byte made with 0: one a player built is shown 1 - to who sees it, and to who comes
    // to see it - and one that is not is told nothing.
    World w;
    const u32 a = w.add_player(0.5, 64, 0.5, 10);
    w.ticks(2);
    take(w.client(a).log);
    const u32 wild = w.add(et::kIronGolem, 2, 64, 2), built = w.add(et::kIronGolem, 5, 64, 2);
    w.tick();
    EXPECT_TRUE(w.view(a, wild).data.empty());
    EXPECT_TRUE(w.view(a, built).data.empty());
    w.store.set_monster(built, cold::kPlayerCreated, true, ed::iron_golem::kFlags);
    w.tick();
    EXPECT_EQ(w.view(a, built).data, (std::map<u32, double>{{ed::iron_golem::kFlags, 1.0}}));
    EXPECT_TRUE(w.view(a, wild).data.empty());
    const u32 b = w.add_player(1.5, 64, 0.5, 10);
    w.ticks(2);
    EXPECT_EQ(w.view(b, built).data, (std::map<u32, double>{{ed::iron_golem::kFlags, 1.0}}));
}

TEST(Tracker, ACamelIsShownLyingSinceWhen) {
    // AbstractHorse.DATA_ID_FLAGS is a byte made with 0, Camel.LAST_POSE_CHANGE_TICK a LONG made with 0 - a VarLong: of a
    // camel that lies it is less than nothing, ten bytes -, and the pose is Entity's. Told when they change, and to who
    // comes to see it; one as it is made is told of with nothing. A camel husk is a camel; a horse is not.
    World w;
    const u32 a = w.add_player(0.5, 64, 0.5, 10);
    w.ticks(2);
    take(w.client(a).log);
    const u32 plain = w.add(et::kCamel, 2, 64, 2), lies = w.add(et::kCamel, 5, 64, 2), husk = w.add(et::kCamelHusk, 8, 64, 2);
    EXPECT_EQ(ed::abstract_horse::kIdFlags, 18u);
    EXPECT_EQ(ed::camel::kLastPoseChangeTick, 20u);
    w.store.set_pose(lies, static_cast<u8>(pose::kSitting));
    w.store.set_last_pose_tick(lies, -1234567);
    w.store.set_horse_flag(lies, entity::horse::kTame, true);
    w.store.set_last_pose_tick(husk, 77);
    w.tick();
    EXPECT_TRUE(w.view(a, plain).data.empty());
    const std::map<u32, double> lying = {{ed::entity::kPose, static_cast<double>(pose::kSitting)},
                                         {ed::abstract_horse::kIdFlags, 2.0},
                                         {ed::camel::kLastPoseChangeTick, -1234567.0}};
    EXPECT_EQ(w.view(a, lies).data, lying);
    EXPECT_EQ(w.view(a, husk).data, (std::map<u32, double>{{ed::camel::kLastPoseChangeTick, 77.0}}));
    // It grazes, and its clock says it stands: each is told by itself, and what it was told of before stays.
    w.store.set_horse_flag(lies, entity::horse::kEating, true);
    w.store.set_last_pose_tick(lies, 1'300'000'000'000);
    w.tick();
    EXPECT_EQ(w.view(a, lies).data.at(ed::abstract_horse::kIdFlags), 18.0);
    EXPECT_EQ(w.view(a, lies).data.at(ed::camel::kLastPoseChangeTick), 1'300'000'000'000.0);
    w.store.set_horse_flag(lies, entity::horse::kEating, false);
    w.store.set_last_pose_tick(lies, -1234567);
    w.tick();
    // (A player's row is among the players': the entity that had it has another.)
    const i32 plain_id = w.store.net_id(plain), lies_id = w.store.net_id(lies);
    const u32 b = w.add_player(1.5, 64, 0.5, 10);
    w.ticks(2);
    EXPECT_TRUE(w.view(b, w.store.by_net_id(plain_id)).data.empty());
    EXPECT_EQ(w.view(b, w.store.by_net_id(lies_id)).data, lying);
}

TEST(Tracker, AnEndermanIsShownWithItsBlock) {
    // Enderman.DATA_CARRY_STATE is an OPTIONAL_BLOCK_STATE - a VarInt: the state's id, nought for none - and
    // DATA_CREEPY and DATA_STARED_AT are booleans: told when they change, and to who comes to see it.
    World w;
    const u32 a = w.add_player(0.5, 64, 0.5, 10);
    w.ticks(2);
    take(w.client(a).log);
    const u32 plain = w.add(et::kEnderman, 2, 64, 2), angry = w.add(et::kEnderman, 4, 64, 2);
    w.store.set_carried(angry, 300);
    w.store.set_monster(angry, cold::kCreepy, true, ed::enderman::kCreepy);
    w.tick();
    EXPECT_TRUE(w.view(a, plain).data.empty());
    EXPECT_EQ(w.view(a, angry).data, (std::map<u32, double>{{ed::enderman::kCarryState, 300.0}, {ed::enderman::kCreepy, 1.0}}));
    take(w.client(a).log);
    w.store.set_carried(angry, 0);
    w.store.set_monster(angry, cold::kStaredAt, true, ed::enderman::kStaredAt);
    w.store.set_carried(plain, 9);
    w.tick();
    EXPECT_EQ(w.view(a, angry).data.at(ed::enderman::kCarryState), 0.0);
    EXPECT_EQ(w.view(a, angry).data.at(ed::enderman::kStaredAt), 1.0);
    // (A player's row is among the players': the entity that had it has another.)
    const i32 plain_id = w.store.net_id(plain);
    const u32 b = w.add_player(1.5, 64, 0.5, 10);
    w.ticks(2);
    EXPECT_EQ(w.view(b, angry).data, (std::map<u32, double>{{ed::enderman::kCreepy, 1.0}, {ed::enderman::kStaredAt, 1.0}}));
    EXPECT_EQ(w.view(b, w.store.by_net_id(plain_id)).data, (std::map<u32, double>{{ed::enderman::kCarryState, 9.0}}));
}

TEST(Tracker, AGoatIsShownByItsVoiceAndItsHorns) {
    // Goat.DATA_IS_SCREAMING_GOAT, DATA_HAS_LEFT_HORN and DATA_HAS_RIGHT_HORN are booleans of the accessors behind
    // AgeableMob's two: a goat is made silent and with both horns, so what is told of one is that it screams and which
    // horn is gone. Told when it changes - each by itself -, and to who comes to see it.
    World w;
    const u32 a = w.add_player(0.5, 64, 0.5, 10);
    w.ticks(2);
    take(w.client(a).log);
    EXPECT_EQ(ed::goat::kIsScreamingGoat, 18u);
    EXPECT_EQ(ed::goat::kHasLeftHorn, 19u);
    EXPECT_EQ(ed::goat::kHasRightHorn, 20u);
    const u32 plain = w.add(et::kGoat, 2, 64, 2), loud = w.add(et::kGoat, 4, 64, 2);
    w.tick();
    EXPECT_TRUE(w.view(a, plain).data.empty());
    EXPECT_TRUE(w.view(a, loud).data.empty());
    w.store.set_state(loud, entity::goat::kScreaming, ed::goat::kIsScreamingGoat);
    w.tick();
    EXPECT_EQ(w.view(a, loud).data, (std::map<u32, double>{{ed::goat::kIsScreamingGoat, 1.0}}));
    w.store.set_state(loud, entity::goat::kScreaming | entity::goat::kNoRightHorn, ed::goat::kHasRightHorn);
    w.store.set_state(plain, entity::goat::kNoLeftHorn, ed::goat::kHasLeftHorn);
    w.tick();
    EXPECT_EQ(w.view(a, loud).data, (std::map<u32, double>{{ed::goat::kIsScreamingGoat, 1.0}, {ed::goat::kHasRightHorn, 0.0}}));
    EXPECT_EQ(w.view(a, plain).data, (std::map<u32, double>{{ed::goat::kHasLeftHorn, 0.0}}));
    // (A player's row is among the players': the entity that had it has another.)
    const i32 plain_id = w.store.net_id(plain), loud_id = w.store.net_id(loud);
    const u32 b = w.add_player(1.5, 64, 0.5, 10);
    w.ticks(2);
    EXPECT_EQ(w.view(b, w.store.by_net_id(loud_id)).data,
              (std::map<u32, double>{{ed::goat::kIsScreamingGoat, 1.0}, {ed::goat::kHasRightHorn, 0.0}}));
    EXPECT_EQ(w.view(b, w.store.by_net_id(plain_id)).data, (std::map<u32, double>{{ed::goat::kHasLeftHorn, 0.0}}));
}

TEST(Tracker, ACreakingIsShownByWhatItMayDoAndWhereItsHeartIs) {
    // Creaking.CAN_MOVE, IS_ACTIVE and IS_TEARING_DOWN are booleans - it is made able to move, after nobody, whole - and HOME_POS
    // is an OPTIONAL_BLOCK_POS, empty of one that no heart made. Each is told when it changes, and to who comes to see it.
    World w;
    const u32 a = w.add_player(0.5, 64, 0.5, 10);
    w.ticks(2);
    take(w.client(a).log);
    EXPECT_EQ(ed::creaking::kCanMove, 16u);
    EXPECT_EQ(ed::creaking::kIsActive, 17u);
    EXPECT_EQ(ed::creaking::kIsTearingDown, 18u);
    EXPECT_EQ(ed::creaking::kHomePos, 19u);
    const auto home = [](i32 x, i32 y, i32 z) {
        return ed::serializer::kOptionalBlockPos * 1e9 + x * 1000000.0 + y * 1000.0 + z;
    };
    const u32 plain = w.add(et::kCreaking, 2, 64, 2), bound = w.add(et::kCreaking, 4, 64, 2);
    w.store.set_creaking_home(bound, {-7, 63, 9});
    w.tick();
    EXPECT_TRUE(w.view(a, plain).data.empty());
    EXPECT_EQ(w.view(a, bound).data, (std::map<u32, double>{{ed::creaking::kHomePos, home(-7, 63, 9)}}));
    w.store.set_creaking(bound, entity::creaking::kFrozen, true);
    w.store.set_creaking(bound, entity::creaking::kActive, true);
    w.tick();
    const std::map<u32, double> looked_at = {
        {ed::creaking::kCanMove, 0.0}, {ed::creaking::kIsActive, 1.0}, {ed::creaking::kHomePos, home(-7, 63, 9)}};
    EXPECT_EQ(w.view(a, bound).data, looked_at);
    // What is said twice is told once.
    take(w.client(a).log);
    w.store.set_creaking(bound, entity::creaking::kFrozen, true);
    w.store.set_creaking_home(bound, {-7, 63, 9});
    w.tick();
    EXPECT_TRUE(take(w.client(a).log).empty());
    w.store.set_creaking(plain, entity::creaking::kTearingDown, true);
    w.tick();
    EXPECT_EQ(w.view(a, plain).data, (std::map<u32, double>{{ed::creaking::kIsTearingDown, 1.0}}));
    // (A player's row is among the players': the entity that had it has another.)
    const i32 plain_id = w.store.net_id(plain), bound_id = w.store.net_id(bound);
    const u32 b = w.add_player(1.5, 64, 0.5, 10);
    w.ticks(2);
    EXPECT_EQ(w.view(b, w.store.by_net_id(bound_id)).data, looked_at);
    EXPECT_EQ(w.view(b, w.store.by_net_id(plain_id)).data, (std::map<u32, double>{{ed::creaking::kIsTearingDown, 1.0}}));
}

TEST(Tracker, WhatWasTurnedAsItWasMadeAppearsTurned) {
    // Entity.load comes before addEntity, and ServerEntity's constructor takes the three angles as they are by then: they are
    // in the add_entity - a head that is not turned as its body is, too - and nothing says behind it that it turned.
    World w;
    const u32 a = w.add_player(0.5, 64, 0.5, 10);
    w.ticks(2);
    take(w.client(a).log);
    const u32 loaded = w.add(et::kGoat, 2, 64, 2), other = w.add(et::kGoat, 4, 64, 2);
    for (const u32 goat : {loaded, other}) {
        w.store.yaw[goat] = 90.0f;
        w.store.pitch[goat] = -20.0f;
        w.store.head_yaw[goat] = 15.0f;
    }
    w.tracker.created_turned(loaded);
    w.ticks(6);
    const auto turns = [&](u32 goat) {
        const std::string id = " " + std::to_string(w.store.net_id(goat));
        u32 n = 0;
        for (const std::string& line : w.client(a).log) n += line == "rot" + id || line == "posrot" + id || line == "head" + id;
        return n;
    };
    EXPECT_EQ(turns(loaded), 0u);
    EXPECT_EQ(turns(other), 2u);  // one whose angles nobody noted appears as it was made first, and turns: itself, and its head
    for (const u32 goat : {loaded, other}) {
        EXPECT_EQ(pack_degrees(w.view(a, goat).yaw), 0x40);
        EXPECT_EQ(pack_degrees(w.view(a, goat).pitch), 0xF1);
        EXPECT_EQ(w.view(a, goat).head, 10);  // (15 * 256 / 360 is 10.67)
    }
}

TEST(Tracker, AShulkerIsShownWithItsFaceItsLidAndItsColour) {
    // Shulker.DATA_ATTACH_FACE_ID is a DIRECTION - Direction.STREAM_CODEC: its id, a VarInt - and DATA_PEEK_ID and
    // DATA_COLOR_ID are bytes (the colour a DyeColor's id; sixteen, as it is made, is none). Told when they change,
    // and to who comes to see it; of one as it is made - on a floor, shut, of no colour - nothing is told.
    const double kFace = ed::serializer::kDirection * 100.0;
    World w;
    const u32 a = w.add_player(0.5, 64, 0.5, 10);
    w.ticks(2);
    take(w.client(a).log);
    const u32 plain = w.add(et::kShulker, 2, 64, 2), wall = w.add(et::kShulker, 4, 64, 2);
    w.store.set_attach(wall, 3);
    w.store.set_state(wall, 30, ed::shulker::kPeek);
    w.store.make_cold(wall).variant = 14 + 1;  // red
    w.tick();
    EXPECT_TRUE(w.view(a, plain).data.empty());
    EXPECT_EQ(w.view(a, wall).data,
              (std::map<u32, double>{
                  {ed::shulker::kAttachFace, kFace + 3.0}, {ed::shulker::kPeek, 30.0}, {ed::shulker::kColor, 14.0}}));
    take(w.client(a).log);
    w.store.set_state(wall, 100, ed::shulker::kPeek);
    w.store.set_attach(plain, 1);
    w.tick();
    EXPECT_EQ(w.view(a, wall).data.at(ed::shulker::kPeek), 100.0);
    EXPECT_EQ(w.view(a, plain).data, (std::map<u32, double>{{ed::shulker::kAttachFace, kFace + 1.0}}));
    // (A player's row is among the players': the entity that had it has another.)
    const i32 plain_id = w.store.net_id(plain), wall_id = w.store.net_id(wall);
    const u32 b = w.add_player(1.5, 64, 0.5, 10);
    w.ticks(2);
    EXPECT_EQ(w.view(b, w.store.by_net_id(plain_id)).data, (std::map<u32, double>{{ed::shulker::kAttachFace, kFace + 1.0}}));
    EXPECT_EQ(w.view(b, w.store.by_net_id(wall_id)).data,
              (std::map<u32, double>{
                  {ed::shulker::kAttachFace, kFace + 3.0}, {ed::shulker::kPeek, 100.0}, {ed::shulker::kColor, 14.0}}));
}

TEST(Tracker, ASnifferIsShownWithWhatItDoes) {
    // Sniffer.DATA_STATE is a SNIFFER_STATE (ByteBufCodecs.idMapper: a VarInt), DATA_DROP_SEED_AT_TICK an INT. Told when
    // they change, and to who comes to see it: a state it no longer has is nothing, the tick it last dug by is (nothing
    // takes it back).
    const double kState = ed::serializer::kSnifferState * 100.0;
    World w;
    const u32 a = w.add_player(0.5, 64, 0.5, 10);
    w.ticks(2);
    take(w.client(a).log);
    const u32 plain = w.add(et::kSniffer, 2, 64, 2), digs = w.add(et::kSniffer, 6, 64, 2);
    w.store.set_state(digs, entity::sniffer::kDigging, ed::sniffer::kState);
    w.store.make_cold(digs).drop_seed_at = 345;
    w.store.dirty[digs] |= 1u << ed::sniffer::kDropSeedAtTick;
    w.tick();
    EXPECT_TRUE(w.view(a, plain).data.empty());
    EXPECT_EQ(w.view(a, digs).data,
              (std::map<u32, double>{{ed::sniffer::kState, kState + 5.0}, {ed::sniffer::kDropSeedAtTick, 345.0}}));
    w.store.set_state(digs, entity::sniffer::kIdling, ed::sniffer::kState);
    w.tick();
    EXPECT_EQ(w.view(a, digs).data.at(ed::sniffer::kState), kState);
    // (A player's row is among the players': the entity that had it has another.)
    const i32 digs_id = w.store.net_id(digs);
    const u32 b = w.add_player(1.5, 64, 0.5, 10);
    w.ticks(2);
    EXPECT_EQ(w.view(b, w.store.by_net_id(digs_id)).data, (std::map<u32, double>{{ed::sniffer::kDropSeedAtTick, 345.0}}));
}

TEST(Tracker, WhoStandsInAVillageIsShownAsWhatATagSaidOfThem) {
    // Those that a structure comes with: a villager's and a zombie villager's kind, trade and level, a cat's and a
    // horse's coat, a zombie nautilus's variant - and nothing of one nobody said anything about.
    namespace reg = proto::reg;
    namespace gen = proto::gen;
    World w;
    const u32 a = w.add_player(0.5, 64, 0.5, 10);
    w.ticks(2);
    const u32 plain = w.add(et::kVillager, 2, 64, 2), nitwit = w.add(et::kVillager, 3, 64, 2),
              child = w.add(et::kVillager, 4, 64, 2);
    const u32 zombie = w.add(et::kZombieVillager, 5, 64, 2), cat = w.add(et::kCat, 2, 64, 4), horse = w.add(et::kHorse, 3, 64, 4);
    const u32 nautilus = w.add(et::kZombieNautilus, 4, 64, 4);
    const auto be = [&](u32 who, u32 kind, u32 trade, i32 level) {
        entity::Cold& c = w.store.make_cold(who);
        c.villager_type = static_cast<u8>(kind), c.villager_profession = static_cast<u8>(trade), c.villager_level = level;
    };
    be(nitwit, gen::villager_type::kDesert, gen::villager_profession::kNitwit, 1);
    be(child, gen::villager_type::kTaiga, gen::villager_profession::kNone, 1);
    w.store.make_cold(child).age = -21359;
    be(zombie, gen::villager_type::kPlains, gen::villager_profession::kNone, 1);  // (told all the same: a client draws its own)
    w.store.make_cold(cat).variant = reg::cat_variant::kSiamese + 1;
    w.store.make_cold(cat).sound = reg::cat_sound_variant::kRoyal + 1;
    w.store.make_cold(horse).horse_variant = 5 | 2 << 8;
    w.store.make_cold(nautilus).variant = reg::zombie_nautilus_variant::kWarm + 1;
    w.tick();
    const auto as = [](u32 serializer, u32 id) { return serializer * 100.0 + id; };
    EXPECT_TRUE(w.view(a, plain).data.empty());
    EXPECT_EQ(w.view(a, nitwit).data, (std::map<u32, double>{{ed::villager::kVillagerData, 0 * 10000 + 11 * 100 + 1}}));
    EXPECT_EQ(w.view(a, child).data,
              (std::map<u32, double>{{ed::ageable_mob::kBaby, 1.0}, {ed::villager::kVillagerData, 6 * 10000 + 0 * 100 + 1}}));
    EXPECT_EQ(w.view(a, zombie).data, (std::map<u32, double>{{ed::zombie_villager::kVillagerData, 2 * 10000 + 0 * 100 + 1}}));
    EXPECT_EQ(
        w.view(a, cat).data,
        (std::map<u32, double>{{ed::cat::kVariant, as(ed::serializer::kCatVariant, reg::cat_variant::kSiamese)},
                               {ed::cat::kSoundVariant, as(ed::serializer::kCatSoundVariant, reg::cat_sound_variant::kRoyal)}}));
    EXPECT_EQ(w.view(a, horse).data, (std::map<u32, double>{{ed::horse::kIdTypeVariant, 517.0}}));
    EXPECT_EQ(w.view(a, nautilus).data,
              (std::map<u32, double>{{ed::zombie_nautilus::kVariant,
                                      as(ed::serializer::kZombieNautilusVariant, reg::zombie_nautilus_variant::kWarm)}}));
}

TEST(Tracker, AZombieVillagerIsShownYoungAndOnItsWayBack) {
    // A client draws it by what every zombie shows (Zombie.DATA_BABY_ID, and DATA_DROWNED_CONVERSION_ID, by which one shakes that
    // drowns - a tag may say it of this one, which never does) and by its own (ZombieVillager.DATA_CONVERTING_ID: it shakes on
    // its way back). Whoever comes later is shown the same, and what ends is told as ended. A drowned is a zombie too, and may be
    // young.
    namespace cold = entity::cold;
    World w;
    const u32 a = w.add_player(0.5, 64, 0.5, 10);
    w.ticks(2);
    const u32 young = w.add(et::kZombieVillager, 2, 64, 2), cured = w.add(et::kZombieVillager, 3, 64, 2);
    const u32 drowned = w.add(et::kDrowned, 4, 64, 2), grown = w.add(et::kDrowned, 5, 64, 2);
    w.store.set_monster(young, cold::kBabyZombie, true, ed::zombie::kBaby);
    w.store.set_monster(drowned, cold::kBabyZombie, true, ed::zombie::kBaby);
    entity::Cold& c = w.store.make_cold(cured);
    c.villager_type = proto::gen::villager_type::kSnow, c.villager_level = 2;
    w.store.set_shown(cured, ed::zombie_villager::kConverting, 1);
    w.store.set_monster(young, cold::kConverting, true, ed::zombie::kDrownedConversion);
    w.ticks(2);
    const double snow = proto::gen::villager_type::kSnow * 10000 + proto::gen::villager_profession::kNone * 100 + 2;
    EXPECT_EQ(w.view(a, young).data, (std::map<u32, double>{{ed::zombie::kBaby, 1.0}, {ed::zombie::kDrownedConversion, 1.0}}));
    EXPECT_EQ(w.view(a, drowned).data, (std::map<u32, double>{{ed::zombie::kBaby, 1.0}}));
    EXPECT_TRUE(w.view(a, grown).data.empty());
    EXPECT_EQ(w.view(a, cured).data,
              (std::map<u32, double>{{ed::zombie_villager::kConverting, 1.0}, {ed::zombie_villager::kVillagerData, snow}}));
    const u32 b = w.add_player(1.5, 64, 0.5, 10);
    w.ticks(2);
    EXPECT_EQ(w.view(b, cured).data, w.view(a, cured).data);
    w.store.set_shown(cured, ed::zombie_villager::kConverting, 0);
    w.ticks(2);
    EXPECT_EQ(w.view(a, cured).data.at(ed::zombie_villager::kConverting), 0.0);
}

TEST(Tracker, AFarmAnimalIsShownAsWhatItIsOneOf) {
    // What a tag, a spawn or a hand made of an animal - entity::Cold - is its synchronized data: nothing where it
    // is what its kind is made as, and else the value under its class's accessor and serializer.
    namespace reg = proto::reg;
    World w;
    const u32 a = w.add_player(0.5, 64, 0.5, 10);
    w.ticks(2);
    take(w.client(a).log);
    const u32 plain = w.add(et::kCow, 2, 64, 2);
    const u32 cow = w.add(et::kCow, 3, 64, 2), pig = w.add(et::kPig, 4, 64, 2), hen = w.add(et::kChicken, 5, 64, 2);
    const u32 sheep = w.add(et::kSheep, 2, 64, 4), moo = w.add(et::kMooshroom, 3, 64, 4), calf = w.add(et::kCow, 4, 64, 4);
    w.store.make_cold(cow).variant = reg::cow_variant::kWarm + 1;
    w.store.make_cold(cow).sound = reg::cow_sound_variant::kMoody + 1;
    w.store.make_cold(pig).variant = reg::pig_variant::kCold + 1;
    w.store.make_cold(pig).sound = reg::pig_sound_variant::kBig + 1;
    w.store.make_cold(hen).variant = reg::chicken_variant::kTemperate + 1;  // (what a chicken is anyway: not told)
    w.store.make_cold(hen).sound = reg::chicken_sound_variant::kPicky + 1;
    w.store.make_cold(sheep).wool = 14 | 16;  // red, and shorn
    w.store.make_cold(moo).variant = 2;       // MushroomCow.Variant.BROWN
    w.store.make_cold(calf).age = -100;
    w.store.make_cold(calf).bits |= cold::kAgeLocked;
    w.tick();
    const auto as = [](u32 serializer, u32 id) { return serializer * 100.0 + id; };
    EXPECT_TRUE(w.view(a, plain).data.empty());
    EXPECT_EQ(
        w.view(a, cow).data,
        (std::map<u32, double>{{ed::cow::kVariant, as(ed::serializer::kCowVariant, reg::cow_variant::kWarm)},
                               {ed::cow::kSoundVariant, as(ed::serializer::kCowSoundVariant, reg::cow_sound_variant::kMoody)}}));
    EXPECT_EQ(
        w.view(a, pig).data,
        (std::map<u32, double>{{ed::pig::kVariant, as(ed::serializer::kPigVariant, reg::pig_variant::kCold)},
                               {ed::pig::kSoundVariant, as(ed::serializer::kPigSoundVariant, reg::pig_sound_variant::kBig)}}));
    EXPECT_EQ(w.view(a, hen).data, (std::map<u32, double>{{ed::chicken::kSoundVariant, as(ed::serializer::kChickenSoundVariant,
                                                                                          reg::chicken_sound_variant::kPicky)}}));
    EXPECT_EQ(w.view(a, sheep).data, (std::map<u32, double>{{ed::sheep::kWool, 30.0}}));
    EXPECT_EQ(w.view(a, moo).data, (std::map<u32, double>{{ed::mushroom_cow::kType, 1.0}}));
    EXPECT_EQ(w.view(a, calf).data, (std::map<u32, double>{{ed::ageable_mob::kBaby, 1.0}, {ed::ageable_mob::kAgeLocked, 1.0}}));
    take(w.client(a).log);
    // A value that changes is told to who sees it: a sheep that is dyed, a calf that may grow again.
    w.store.make_cold(sheep).wool = 11;
    w.store.dirty[sheep] |= 1u << ed::sheep::kWool;
    w.store.make_cold(calf).bits &= static_cast<u16>(~cold::kAgeLocked);
    w.store.dirty[calf] |= 1u << ed::ageable_mob::kAgeLocked;
    w.tick();
    EXPECT_EQ(w.view(a, sheep).data.at(ed::sheep::kWool), 11.0);
    EXPECT_EQ(w.view(a, calf).data.at(ed::ageable_mob::kAgeLocked), 0.0);
}

TEST(Tracker, AFrogIsShownWithItsKindAndItsTongue) {
    // Frog.DATA_VARIANT_ID is a Holder<FrogVariant> (a registry id: cold, temperate, warm), DATA_TONGUE_TARGET_ID an
    // OptionalInt: the id of what its tongue is out for, or that it is out for nothing. A frog is made temperate and with its
    // tongue in, so that is not told; and AgeableMob's own value is told by its age alone, though it is never young
    // (Frog.canBeABaby) - and never that its age is locked, which it cannot be.
    namespace reg = proto::reg;
    World w;
    const u32 a = w.add_player(0.5, 64, 0.5, 10);
    w.ticks(2);
    take(w.client(a).log);
    EXPECT_EQ(ed::frog::kVariant, 18u);
    EXPECT_EQ(ed::frog::kTongueTarget, 19u);
    const u32 plain = w.add(et::kFrog, 2, 64, 2), warm = w.add(et::kFrog, 3, 64, 2), cold = w.add(et::kFrog, 4, 64, 2);
    const u32 slime = w.add(et::kSlime, 3, 64, 3);
    w.store.make_cold(plain).variant = reg::frog_variant::kTemperate + 1;  // (what a frog is anyway: not told)
    w.store.make_cold(warm).variant = reg::frog_variant::kWarm + 1;
    w.store.make_cold(cold).variant = reg::frog_variant::kCold + 1;
    w.store.make_cold(cold).age = -24000;
    w.store.set_tongue_target(warm, w.store.net_id(slime));
    w.tick();
    const auto as = [](u32 serializer, double id) { return serializer * 100.0 + id; };
    const double slime_id = w.store.net_id(slime);
    EXPECT_TRUE(w.view(a, plain).data.empty());
    EXPECT_EQ(w.view(a, cold).data,
              (std::map<u32, double>{{ed::ageable_mob::kBaby, 1.0},
                                     {ed::frog::kVariant, as(ed::serializer::kFrogVariant, reg::frog_variant::kCold)}}));
    EXPECT_EQ(w.view(a, warm).data,
              (std::map<u32, double>{{ed::frog::kVariant, as(ed::serializer::kFrogVariant, reg::frog_variant::kWarm)},
                                     {ed::frog::kTongueTarget, as(ed::serializer::kOptionalUnsignedInt, slime_id)}}));
    // It is told when it changes - to who sees it: another target, and then none. The same again is nothing to tell.
    w.store.set_tongue_target(plain, w.store.net_id(slime));
    w.store.set_tongue_target(warm, 0);
    w.tick();
    EXPECT_EQ(w.view(a, plain).data.at(ed::frog::kTongueTarget), as(ed::serializer::kOptionalUnsignedInt, slime_id));
    EXPECT_EQ(w.view(a, warm).data.at(ed::frog::kTongueTarget), as(ed::serializer::kOptionalUnsignedInt, -1.0));
    w.ticks(2);
    take(w.client(a).log);
    w.store.set_tongue_target(plain, w.store.net_id(slime));
    EXPECT_EQ(w.store.dirty[plain], 0u);
    // Who comes to see them is told what is not as they are made: a tongue that is out, and of the other's nothing.
    const i32 plain_id = w.store.net_id(plain), warm_id = w.store.net_id(warm);
    const u32 b = w.add_player(1.5, 64, 0.5, 10);
    w.ticks(2);
    EXPECT_EQ(w.view(b, w.store.by_net_id(plain_id)).data,
              (std::map<u32, double>{{ed::frog::kTongueTarget, as(ed::serializer::kOptionalUnsignedInt, slime_id)}}));
    EXPECT_EQ(w.view(b, w.store.by_net_id(warm_id)).data,
              (std::map<u32, double>{{ed::frog::kVariant, as(ed::serializer::kFrogVariant, reg::frog_variant::kWarm)}}));
}

TEST(Grid, SmallCellsForSmallQuestions) {
    // The same grid with small cells (the game keeps items in one of 2 blocks): here 4.
    entity::BasicGrid<2> grid;
    static_assert(entity::BasicGrid<2>::cell_of(3) == 0 && entity::BasicGrid<2>::cell_of(4) == 1 &&
                  entity::BasicGrid<2>::cell_of(-1) == -1);
    static_assert(entity::Grid::cell_of(63) == 0 && entity::Grid::cell_of(64) == 1);
    const u32 a = grid.add(0, 0, 100), b = grid.add(0, 0, 101), c = grid.add(5, -3, 102);
    EXPECT_EQ(a, 0u);
    EXPECT_EQ(b, 1u);
    EXPECT_EQ(c, 0u);
    grid.add(40, 40, 103);  // another region
    const auto found = [&](i32 x0, i32 z0, i32 x1, i32 z1) {
        std::set<u32> out;
        grid.for_each(x0, z0, x1, z1, [&](u32 slot) { EXPECT_TRUE(out.insert(slot).second); });
        return out;
    };
    EXPECT_EQ(found(0, 0, 0, 0), (std::set<u32>{100, 101}));
    EXPECT_EQ(found(-1, -4, 5, 0), (std::set<u32>{100, 101, 102}));
    EXPECT_EQ(found(1, 1, 4, 4), (std::set<u32>{}));
    EXPECT_EQ(found(-100, -100, 100, 100), (std::set<u32>{100, 101, 102, 103}));
    EXPECT_EQ(grid.remove(0, 0, a), 101u);  // the cell's last entry fills the gap, and says so
    EXPECT_EQ(found(0, 0, 0, 0), (std::set<u32>{101}));
    EXPECT_EQ(grid.remove(0, 0, 0), ~0u);
    EXPECT_EQ(grid.size(), 2u);
}

// A box of more regions than the table has places is not looked up region by region: a step from one end of the world to
// the other - which is what a client may say it took - is a box of two million regions a side. What is in it comes out as
// ever, region after region.
TEST(Grid, ABoxAcrossTheWorldIsNoSearch) {
    using Cells = entity::BasicGrid<2>;
    constexpr i32 kEdge = Cells::cell_of(30'000'000), kSpan = 60;  // (regions a side of where most of them stand)
    Cells grid;
    std::mt19937 random(20261222);
    std::vector<std::array<i32, 2>> at;
    const auto put = [&](i32 cx, i32 cz) {
        grid.add(cx, cz, static_cast<u32>(at.size()));
        at.push_back({cx, cz});
    };
    for (u32 i = 0; i < 600; ++i)
        put(static_cast<i32>(random() % (kSpan * 8)) - kSpan * 4, static_cast<i32>(random() % (kSpan * 8)) - kSpan * 4);
    put(kEdge, kEdge);
    put(-kEdge - 1, kEdge);
    put(kEdge, -kEdge - 1);
    put(-kEdge - 1, -kEdge - 1);
    const auto found = [&](i32 x0, i32 z0, i32 x1, i32 z1) {
        std::vector<u32> out;
        grid.for_each(x0, z0, x1, z1, [&](u32 e) { out.push_back(e); });
        return out;
    };
    // The whole world: everybody, once.
    std::vector<u32> all = found(-kEdge - 1, -kEdge - 1, kEdge, kEdge);
    EXPECT_EQ(all.front(), 603u);  // (north-west corner first, south-east last)
    EXPECT_EQ(all.back(), 600u);
    std::sort(all.begin(), all.end());
    ASSERT_EQ(all.size(), at.size());
    for (u32 i = 0; i < all.size(); ++i) EXPECT_EQ(all[i], i);
    // A large box, whose ends are in the middle of a region, hands out in the order of the small ones it is made of,
    // each of which is looked up.
    const i32 x0 = -kSpan * 4 + 3, z0 = -kSpan * 4 + 5, x1 = kSpan * 4 - 6, z1 = kSpan * 4 - 2;
    std::vector<u32> by_region;
    for (i32 rz = z0 >> 3; rz <= z1 >> 3; ++rz) {
        for (i32 rx = x0 >> 3; rx <= x1 >> 3; ++rx) {
            const std::vector<u32> part =
                found(std::max(x0, rx * 8), std::max(z0, rz * 8), std::min(x1, rx * 8 + 7), std::min(z1, rz * 8 + 7));
            by_region.insert(by_region.end(), part.begin(), part.end());
        }
    }
    EXPECT_EQ(found(x0, z0, x1, z1), by_region);
    usize inside = 0;
    for (const auto& [x, z] : at) inside += x >= x0 && x <= x1 && z >= z0 && z <= z1;
    EXPECT_EQ(by_region.size(), inside);
    EXPECT_GT(inside, 500u);
    // A box that ends before it begins holds nothing, however far.
    EXPECT_TRUE(found(kEdge, kEdge, -kEdge, -kEdge).empty());
    EXPECT_TRUE(found(kEdge, 0, -kEdge, 0).empty());
}

// A region that nothing stands in any more is given back, a few places of the table looked at whenever one is made:
// wherever entities have been, the grid holds little more than what they stand in now.
TEST(Grid, RegionsThatHoldNothingAreGivenBack) {
    entity::BasicGrid<2> grid;
    struct One {
        i32 cx = 0, cz = 0;
        u32 pos = 0;
    };
    std::vector<One> all(40);
    std::mt19937 random(7);
    std::set<std::pair<i32, i32>> been;
    const auto enter = [&](u32 e) {
        all[e].pos = grid.add(all[e].cx, all[e].cz, e);
        been.insert({all[e].cx >> 3, all[e].cz >> 3});
    };
    for (u32 e = 0; e < all.size(); ++e) {
        all[e].cx = static_cast<i32>(e % 8), all[e].cz = static_cast<i32>(e / 8);
        enter(e);
    }
    usize most = 0;
    for (u32 step = 0; step < 40'000; ++step) {
        // They go their ways, each its own.
        const u32 e = random() % static_cast<u32>(all.size());
        const u32 moved = grid.remove(all[e].cx, all[e].cz, all[e].pos);
        if (moved != ~0u) all[moved].pos = all[e].pos;
        all[e].cx += static_cast<i32>(random() % 6) - static_cast<i32>(e % 6);
        all[e].cz += static_cast<i32>(random() % 6) - static_cast<i32>(e / 7);
        enter(e);
        most = std::max(most, grid.regions());
        if (step % 211 != 0) continue;
        for (u32 at = 0; at < all.size(); ++at) {
            u32 times = 0;
            grid.for_each(all[at].cx, all[at].cz, all[at].cx, all[at].cz, [&](u32 found) { times += found == at; });
            ASSERT_EQ(times, 1u) << "step " << step << ", entity " << at;
        }
    }
    EXPECT_EQ(grid.size(), all.size());
    EXPECT_GT(been.size(), 5000u);
    // Forty at most that they are in, and an eighth of the table that nobody has looked at since they left: of 128 places.
    EXPECT_LT(most, 64u);
    // Nobody left: what remains goes as new ones are made.
    for (u32 e = 0; e < all.size(); ++e) {
        const u32 moved = grid.remove(all[e].cx, all[e].cz, all[e].pos);
        if (moved != ~0u) all[moved].pos = all[e].pos;
    }
    for (i32 k = 0; k < 64; ++k) grid.remove(k * 8, 0, grid.add(k * 8, 0, 0));
    EXPECT_LE(grid.regions(), 17u);
}
