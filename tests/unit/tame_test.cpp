// SPDX-License-Identifier: GPL-3.0-or-later
// What is tame, as far as it needs no game: what the entity keeps of it and tells (entity::Store), its two synchronized values on
// the wire, and what the goals of it are made of (gen::mobs). Layouts from TamableAnimal and EntityDataSerializers (26.3).
#include <gtest/gtest.h>

#include "entity/store.hpp"
#include "proto/packets.hpp"
#include "proto/wire.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_MOBS_HPP

namespace ed = proto::gen::entity_data;
namespace et = proto::gen::entity_type;
namespace mobs = proto::gen::mobs;
namespace cb = proto::cb;

namespace {

struct Pets {
    entity::Store store{4};
    u32 add(u32 type) {
        entity::Store::Moves moved;
        const u32 row = store.create(type, false, Uuid{7, ++made}, 0, 64, 0, 0, 0, moved);
        store.dirty[row] = 0;
        return row;
    }
    u32 told(u32 row) {
        const u32 mask = store.dirty[row];
        store.dirty[row] = 0;
        return mask;
    }
    u64 made = 0;
};
constexpr u32 kFlags = 1u << 18, kOwner = 1u << 19;  // TamableAnimal's two, behind AgeableMob's 16 and 17

}  // namespace

TEST(Tame, TheTwoValuesAreBehindAnAgeableMobs) {
    EXPECT_EQ(ed::tamable_animal::kFlags, 18u);
    EXPECT_EQ(ed::tamable_animal::kOwneruuid, 19u);
}

TEST(Tame, AFlagIsToldWhenItChangesAndTheOtherStays) {
    Pets w;
    const u32 wolf = w.add(et::kWolf);
    EXPECT_FALSE(w.store.tame_flag(wolf, entity::tame::kTame));
    w.store.set_tame_flag(wolf, entity::tame::kTame, false);
    EXPECT_EQ(w.told(wolf), 0u);
    EXPECT_EQ(w.store.cold(wolf), nullptr);  // (a wild one has nothing kept of it)
    w.store.set_tame_flag(wolf, entity::tame::kTame, true);
    EXPECT_EQ(w.told(wolf), kFlags);
    w.store.set_tame_flag(wolf, entity::tame::kSits, true);
    EXPECT_EQ(w.told(wolf), kFlags);
    EXPECT_EQ(w.store.cold(wolf)->tame, 5);  // "current | 4", "current | 1"
    w.store.set_tame_flag(wolf, entity::tame::kSits, true);
    EXPECT_EQ(w.told(wolf), 0u);
    w.store.set_tame_flag(wolf, entity::tame::kSits, false);
    EXPECT_EQ(w.told(wolf), kFlags);
    EXPECT_EQ(w.store.cold(wolf)->tame, 4);
}

TEST(Tame, AnOwnerIsToldOnceAndIsNobodyAgain) {
    Pets w;
    const u32 cat = w.add(et::kCat);
    w.store.set_owner(cat, {});
    EXPECT_EQ(w.told(cat), 0u);
    const Uuid who{0x0123456789ABCDEFull, 0xFEDCBA9876543210ull};
    w.store.set_owner(cat, {who, 0, true});
    EXPECT_EQ(w.told(cat), kOwner);
    w.store.set_owner(cat, {who, 99, true});  // (the same one, found meanwhile)
    EXPECT_EQ(w.told(cat), 0u);
    EXPECT_EQ(w.store.cold(cat)->owner.at, 99u);
    w.store.set_owner(cat, {Uuid{}, 0, true});  // (a UUID of noughts is one like any other)
    EXPECT_EQ(w.told(cat), kOwner);
    EXPECT_TRUE(w.store.cold(cat)->owner.some);
    w.store.set_owner(cat, {who, 5, false});
    EXPECT_EQ(w.told(cat), kOwner);
    EXPECT_FALSE(w.store.cold(cat)->owner.some);
    EXPECT_EQ(w.store.cold(cat)->owner.at, 0u);
}

TEST(Tame, AnOwnerOnTheWireIsWhetherThereIsOneAndItsUuid) {
    u8 entry[32] = {};
    const Uuid who{0x0123456789ABCDEFull, 0xFEDCBA9876543210ull};
    u8* end = cb::put_entity_optional_reference(entry, ed::tamable_animal::kOwneruuid, true, who);
    ASSERT_EQ(end - entry, 19);
    proto::Reader r{std::span<const u8>(entry, static_cast<usize>(end - entry))};
    EXPECT_EQ(r.u8v(), 19u);
    EXPECT_EQ(r.varint(), ed::serializer::kOptionalLivingEntityReference);
    EXPECT_TRUE(r.boolean());
    EXPECT_EQ(r.uuid(), who);
    EXPECT_TRUE(r.ok);
    end = cb::put_entity_optional_reference(entry, ed::tamable_animal::kOwneruuid, false, who);
    ASSERT_EQ(end - entry, 3);
    EXPECT_EQ(entry[2], 0);
}

TEST(Tame, WhoMayBeTameIsWhoExtendsTamableAnimal) {
    for (const u32 type : {et::kWolf, et::kCat, et::kParrot, et::kNautilus, et::kZombieNautilus})
        EXPECT_TRUE(entity::is_tamable(type));
    for (const u32 type : {et::kOcelot, et::kFox, et::kHorse, et::kPig, et::kPlayer}) EXPECT_FALSE(entity::is_tamable(type));
    EXPECT_EQ(std::size(mobs::kTamables), 5u);
}
