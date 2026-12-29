// SPDX-License-Identifier: GPL-3.0-or-later
// The records a chunk keeps for the game (server/save/persist.cpp has the layouts), for the two that
// write them: the game itself, and the import of a vanilla world.
#pragma once

#include <span>

#include "base/buf.hpp"
#include "proto/wire.hpp"
#include "world/older.hpp"

namespace server::record {

// What a run of records says of itself ahead of them, those of block entities, those of entities and what a player's file has of
// its vehicle: the version of their form, and - since version 9 of either - the data version whose numbers they hold.
struct Of {
    u8 version = 0;
    const world::older::Numbers* old = nullptr;  // null: this version's
};
inline constexpr u8 kSaysDataVersion = 9;
inline constexpr u32 kOfBytes = 3;
inline u8* put_of(u8* p, u8 version) {
    static_assert(proto::gen::kWorldVersion <= 0xffff);
    return proto::put_be16(proto::put_u8(p, version), static_cast<u16>(proto::gen::kWorldVersion));
}
// What of a chunk's records could not be read: how much, and the first of it in words. The records go into a file of their own
// then (world::ChunkStore::put_aside), for the chunk is written without it.
struct Unread {
    u32 count = 0;
    std::string first;
    void add(std::string what) {
        if (count++ == 0) first = std::move(what);
    }
    // Reads a stack; one that is none leaves `to` empty, and is said.
    void stack(proto::Reader& r, item::ItemStack& to, const world::older::Numbers* old, const char* where) {
        const item::Verdict v = item::read_kept(r, to, old);
        if (LIKELY(v == item::Verdict::kOk)) return;
        to = {};
        add(std::string("a stack of ") + where +
            (v == item::Verdict::kUnsupported ? " has something this server does not read" : " is none"));
    }
};
// False: of a form (`newest` is ours), or of a version of the game, that this server does not read.
inline bool read_of(proto::Reader& r, u8 newest, Of& of) {
    of.version = r.u8v();
    if (!r.ok || of.version < 1 || of.version > newest) return false;
    return of.version < kSaysDataVersion ? world::older::numbers_unsaid(of.old)
                                         : world::older::numbers_of(r.be16(), of.old) && r.ok;
}

// block entities. Version 2 knows one kind more than version 1 (a furnace with the speed of its
// fuel), version 3 one more than that (a sign), version 4 another (a conduit); otherwise they are
// the same. A furnace is written as the newer kind.
// Version 5 knows a comparator and a daylight detector (kGadget), and a block a piston is moving (kMoving).
// Version 6 knows a sculk catalyst with the charges that spread from it (kCatalyst).
// Version 7 knows the block entities that are a few stacks and a few numbers (kNumbered: a chiseled bookshelf, a
// jukebox, a campfire).
// Version 8 has the ticks a crafter still shows that it made something in an i32, as a tag may say any (kMachine).
// Version 9 says of which data version it is (Of).
inline constexpr u8 kVersion = 9;
enum : u8 {
    kKept = 0,
    kChest = 1,
    kFurnaceV1 = 2,
    kFurnace = 3,
    kSign = 4,
    kConduit = 5,
    kGadget = 6,
    kMoving = 7,
    kMachine = 8,
    kCatalyst = 9,
    kNumbered = 10
};
inline constexpr u8 kSignWaxed = 1, kSignAllowsOp = 2;  // a sign's flags
// entities. Version 2 knows one kind more than version 1 (a falling block); version 3 has a tag
// behind every record: what a tag once said of the entity (its name, its pose...), empty for most;
// version 4, behind that of the kind kOther - which is what can be alive - its attributes
// (entity::Attributes::save), empty for what has none; version 5 knows one kind more (an experience orb);
// version 6 another (what flies: an arrow, what is thrown); version 7 has an item's health in a short, as a tag may say one;
// version 8 has behind every record who rides that one, and who rides those - and is of a server where boats and carts move: one
// kept before that has the flag of no gravity only because nothing did move it; version 9 says of which data version it is (Of).
inline constexpr u8 kEntitiesVersion = 9;
enum : u8 { kItem = 1, kTnt = 2, kOther = 3, kFalling = 4, kOrb = 5, kShot = 6 };
inline constexpr u8 kOnGround = 1, kNoGravity = 2;
inline constexpr u8 kDropItem = 1, kCancelDrop = 2;  // a falling block's flags
// ...and a projectile's: somebody shot it (whose uuid follows), it is clear of them, it has had a tick; an arrow
// is in the ground, is critical, knows the block it hit.
inline constexpr u8 kShotOwner = 1, kShotLeftOwner = 2, kShotHasBeenShot = 4, kShotInGround = 8, kShotCritical = 16,
                    kShotLastState = 32;
inline constexpr u16 kNeverPickUp = 32767;  // ItemEntity.INFINITE_PICKUP_DELAY

inline void put_counted(base::ByteBuf& out, std::span<const u8> bytes) {
    u8* p = out.reserve(proto::kVarIntMaxBytes + bytes.size());
    p = proto::put_varint(p, static_cast<u32>(bytes.size()));
    p = proto::put_bytes(p, bytes.data(), bytes.size());
    out.commit(p);
}

inline void put_block_entities_head(base::ByteBuf& out, u32 count) {
    u8* p = out.reserve(kOfBytes + proto::kVarIntMaxBytes);
    p = put_of(p, kVersion);
    out.commit(proto::put_varint(p, count));
}

inline void put_block_entity(base::ByteBuf& out, u8 xz, i32 y, u32 type, u8 kind) {
    u8* p = out.reserve(4 + proto::kVarIntMaxBytes);
    p = proto::put_u8(p, xz);
    p = proto::put_be16(p, static_cast<u16>(y));
    p = proto::put_varint(p, type);
    out.commit(proto::put_u8(p, kind));
}

// A stack without components, in the form item::read_kept takes; count 0: an empty slot.
inline void put_plain_stack(base::ByteBuf& out, u32 item, u32 count) {
    u8* p = out.reserve(4 * proto::kVarIntMaxBytes);
    p = proto::put_varint(p, count);
    if (count) {
        p = proto::put_varint(p, item);
        p = proto::put_varint(p, 0);  // components added
        p = proto::put_varint(p, 0);  // ...and removed
    }
    out.commit(p);
}

}  // namespace server::record
