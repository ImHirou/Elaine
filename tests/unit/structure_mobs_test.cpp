// SPDX-License-Identifier: GPL-3.0-or-later
// The mobs structures place, as the tags a chunk in the making holds of them (src/worldgen/mobs.cpp): what each
// class's finalizeSpawn makes of its mob, held to the 26.3 bytecode. Every draw is made here once more, by hand,
// from a copy of the region's source and in the order of the methods; the source has to stand where the copy does
// afterwards. (That the draws come at the right moment of a chunk's decoration is held by the golden chunks:
// structure_test.cpp compares the source after every one.)
#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "nbt/nbt.hpp"
#include "nbt/snbt.hpp"
#include "worldgen/generator.hpp"
#include "worldgen/mobs.hpp"
#include "worldgen/region.hpp"
#include "worldgen/template.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_WORLDGEN_STRUCTURES_HPP

using namespace worldgen;
namespace et = proto::gen::entity_type;
namespace reg = proto::reg;
namespace st = proto::gen::worldgen::structure;
namespace tp = proto::gen::worldgen::structure::templates;

namespace {

constexpr i32 kX = 11 * 16 + 5, kY = 64, kZ = -6 * 16 + 9;  // a block of the chunk that is decorated

// Nine chunks of air, all of one biome, the middle one being decorated.
struct Nine {
    explicit Nine(u32 biome = reg::worldgen_biome::kPlains) {
        for (i32 i = 0; i < 9; ++i) {
            owned[i] = std::make_unique<world::GenChunk>();
            world::GenChunk& c = *owned[i];
            c.x = 10 + i % 3, c.z = -7 + i / 3;
            c.sections_count = 24;
            for (u32 s = 0; s < 24; ++s) c.sections[s].fill(c.alloc, world::kAir);
            std::fill_n(c.cells, world::kMaxSections * 64, static_cast<u16>(biome));
            c.biomes_present.set(biome);
            prime_heightmaps(c, (1u << world::heightmap::kCount) - 1);
            chunks[i] = &c;
        }
        region = std::make_unique<Region>(work, noise, chunks, 10, -7, 3, 3);
        region->begin(11, -6);
    }
    ~Nine() { region->commit(); }

    // The entity that was put into the middle chunk last, read.
    nbt::Tag last() {
        const std::vector<u8>& bytes = owned[4]->entities;
        usize at = 0, last_at = 0;
        while (at < bytes.size()) last_at = at, at += 4 + load_le<u32>(bytes.data() + at);
        EXPECT_EQ(at, bytes.size());
        EXPECT_EQ(doc.parse({bytes.data() + last_at + 4, load_le<u32>(bytes.data() + last_at)}), nbt::Error::kNone);
        return doc.root();
    }

    const NoiseWorld noise{1};
    RegionWork work;
    std::unique_ptr<world::GenChunk> owned[9];
    world::GenChunk* chunks[16] = {};
    std::unique_ptr<Region> region;
    nbt::Doc doc;
};

std::string text(nbt::Tag tag) { return tag.type == nbt::kString ? std::string(tag.str()) : std::string("(none)"); }
i32 number(nbt::Tag tag) { return tag.numeric() ? tag.as_int() : INT32_MIN; }

nbt::Tag attribute(nbt::Tag mob, std::string_view name) {
    const nbt::Tag list = mob.get("attributes");
    nbt::Tag found;
    if (list.type == nbt::kList)
        for (const nbt::Tag e : list.elements())
            if (e.get("id").str() == name) {
                EXPECT_FALSE(found) << name << " twice";
                found = e;
            }
    return found;
}
// The amount of the modifier `id` of an attribute, whose operation is `operation`; none: a number no draw gives.
double modifier(nbt::Tag attribute, std::string_view id, std::string_view operation) {
    const nbt::Tag list = attribute.get("modifiers");
    double amount = -1000.0;
    if (list.type == nbt::kList)
        for (const nbt::Tag e : list.elements())
            if (e.get("id").str() == id) {
                EXPECT_EQ(amount, -1000.0) << id << " twice";
                EXPECT_EQ(e.get("operation").str(), operation);
                amount = e.get("amount").as_double();
            }
    return amount;
}
constexpr std::string_view kBonus = "minecraft:random_spawn_bonus";

// Mob.finalizeSpawn: "random.triangle(0.0, 0.11485000000000001)" - the mean and the spread by one double less
// another - and "random.nextFloat() < 0.05f".
struct Drawn {
    double bonus;
    bool left_handed;
};
Drawn draw_mob(WorldRandom& r) {
    const double a = r.next_double(), b = r.next_double();
    return {0.0 + 0.11485000000000001 * (a - b), r.next_float() < 0.05f};
}
// Zombie.finalizeSpawn, of a baby: on 0.05 it rides a chicken that is near - and none is -, else on 0.05 a new one, whose
// Chicken.finalizeSpawn draws from the same source: its variant, among one, its sound, among two, and Mob's. Whether it did.
struct Chicken {
    bool came = false;
    i32 sound = 0;
    Drawn mob{};
};
Chicken draw_chicken(WorldRandom& r) {
    Chicken c;
    if (r.next_float() < 0.05 || !(r.next_float() < 0.05)) return c;
    r.next_int(1);
    c.sound = r.next_int(2);
    c.mob = draw_mob(r);
    c.came = true;
    return c;
}
void expect_mob(nbt::Tag mob, const Drawn& drawn, double base) {
    const nbt::Tag range = attribute(mob, "minecraft:follow_range");
    ASSERT_TRUE(range);
    EXPECT_EQ(range.get("base").as_double(), base);
    EXPECT_EQ(modifier(range, kBonus, "add_multiplied_base"), drawn.bonus);
    EXPECT_EQ(number(mob.get("LeftHanded")), drawn.left_handed);
}

// The mob the chunk was given last - or, of one that came on a chicken, the chicken - and who sits on it.
nbt::Tag off_chicken(nbt::Tag last, const Chicken& c) {
    if (!c.came) return last;
    EXPECT_EQ(text(last.get("id")), "minecraft:chicken");
    EXPECT_EQ(number(last.get("IsChickenJockey")), 1);
    EXPECT_EQ(text(last.get("sound_variant")), reg::chicken_sound_variant::kNames[c.sound]);
    EXPECT_FALSE(last.get("PersistenceRequired"));
    EXPECT_EQ(last.get("Pos").size(), 3u);
    expect_mob(last, c.mob, 16.0);
    EXPECT_EQ(last.get("Passengers").size(), 1u);
    nbt::Tag rider;
    for (const nbt::Tag on : last.get("Passengers").elements()) rider = on;
    return rider;
}

// Who sits on it, of all that Zombie.finalizeSpawn does behind the chicken: nothing.
void expect_as_saved_on_its_chicken(nbt::Tag rider) {
    EXPECT_FALSE(rider.get("equipment"));
    EXPECT_FALSE(rider.get("drop_chances"));
    EXPECT_FALSE(attribute(rider, "minecraft:spawn_reinforcements"));
    EXPECT_FALSE(attribute(rider, "minecraft:knockback_resistance"));
    EXPECT_EQ(rider.get("attributes").size(), 1u);  // (Mob's: how far it follows)
}

// A tag written out by hand: its root, then the entries a test adds, then its end.
struct Given {
    std::vector<u8> bytes{nbt::kCompound};
    Given& raw(std::initializer_list<int> v) {
        for (const int b : v) bytes.push_back(static_cast<u8>(b));
        return *this;
    }
    Given& name(int type, std::string_view key) {
        raw({type, 0, static_cast<int>(key.size())});
        bytes.insert(bytes.end(), key.begin(), key.end());
        return *this;
    }
    Given& string(std::string_view key, std::string_view v) {
        name(8, key).raw({0, static_cast<int>(v.size())});
        bytes.insert(bytes.end(), v.begin(), v.end());
        return *this;
    }
    Given& bits_of(double v) {
        const u64 bits = std::bit_cast<u64>(v);
        for (int shift = 56; shift >= 0; shift -= 8) bytes.push_back(static_cast<u8>(bits >> shift));
        return *this;
    }
    Given& real(std::string_view key, double v) { return name(6, key).bits_of(v); }
    Given& pos(double x, double y, double z) { return name(9, "Pos").raw({6, 0, 0, 0, 3}).bits_of(x).bits_of(y).bits_of(z); }
    Given& byte(std::string_view key, int v) { return name(1, key).raw({v}); }
    std::span<const u8> done() {
        bytes.push_back(0);
        return bytes;
    }
};

}  // namespace

TEST(StructureMobs, APieceMakesItsMobInTheMiddleOfItsBlockAndItStays) {
    Nine n;
    WorldRandom source = n.region->random();
    add_mob(*n.region, et::kWitch, {kX, kY, kZ});
    const nbt::Tag witch = n.last();
    EXPECT_EQ(text(witch.get("id")), "minecraft:witch");
    std::vector<double> pos, turn;
    for (const nbt::Tag v : witch.get("Pos").elements()) pos.push_back(v.as_double());
    for (const nbt::Tag v : witch.get("Rotation").elements()) turn.push_back(v.as_double());
    EXPECT_EQ(pos, (std::vector<double>{kX + 0.5, kY, kZ + 0.5}));
    EXPECT_EQ(turn, (std::vector<double>{0.0, 0.0}));
    EXPECT_EQ(number(witch.get("PersistenceRequired")), 1);
    EXPECT_EQ(number(witch.get("CanJoinRaid")), 1);  // (Raider.finalizeSpawn: of a witch that is not spawned by nature)
    EXPECT_FALSE(witch.get("UUID"));                 // (whom the game tells from an imported one by it: world/chunk_io.cpp)
    expect_mob(witch, draw_mob(source), 16.0);
    EXPECT_EQ(n.region->random().next_long(), source.next_long());
    EXPECT_EQ(n.owned[4]->entity_count, 1u);
    // An evoker is as one. A vindicator has its axe, and the chance that it is enchanted is drawn - and none.
    add_mob(*n.region, et::kEvoker, {kX, kY, kZ});
    expect_mob(n.last(), draw_mob(source), 12.0);
    add_mob(*n.region, et::kVindicator, {kX, kY, kZ});
    const nbt::Tag vindicator = n.last();
    expect_mob(vindicator, draw_mob(source), 12.0);
    source.next_float();
    EXPECT_EQ(text(vindicator.get("equipment").get("mainhand").get("id")), "minecraft:iron_axe");
    EXPECT_EQ(number(vindicator.get("CanJoinRaid")), 1);
    // An elder guardian and an allay are Mob's alone: they join nothing.
    for (const u32 type : {et::kElderGuardian, et::kAllay}) {
        add_mob(*n.region, type, {kX, kY, kZ});
        const nbt::Tag mob = n.last();
        expect_mob(mob, draw_mob(source), 16.0);
        EXPECT_FALSE(mob.get("CanJoinRaid"));
        EXPECT_FALSE(mob.get("equipment"));
    }
    EXPECT_EQ(n.region->random().next_long(), source.next_long());
    EXPECT_EQ(n.region->counts().unported_shapes, 0u);
}

TEST(StructureMobs, AHutsCatIsBlackAndAVillagesIsAnyOfThem) {
    Nine n;
    WorldRandom source = n.region->random();
    add_mob(*n.region, et::kCat, {kX, kY, kZ}, {.in_hut = true});
    // Cat.finalizeSpawn: Mob's, then the variant - of the one that a hut's structure picks -, then the sound variant.
    Drawn mob = draw_mob(source);
    source.next_int(1);
    const i32 hut_sound = source.next_int(2);
    expect_mob(n.last(), mob, 16.0);
    EXPECT_EQ(text(n.last().get("variant")), "minecraft:all_black");
    EXPECT_EQ(text(n.last().get("sound_variant")), hut_sound ? "minecraft:royal" : "minecraft:classic");
    u32 seen = 0;
    for (int i = 0; i < 200; ++i) {
        add_mob(*n.region, et::kCat, {kX, kY, kZ});
        mob = draw_mob(source);
        const i32 which = source.next_int(11), sound = source.next_int(2);
        const nbt::Tag cat = n.last();
        ASSERT_EQ(text(cat.get("variant")), reg::cat_variant::kNames[which]);
        ASSERT_EQ(text(cat.get("sound_variant")), reg::cat_sound_variant::kNames[sound]);
        ASSERT_EQ(number(cat.get("LeftHanded")), mob.left_handed);
        seen |= 1u << which;
    }
    EXPECT_EQ(seen, (1u << 11) - 1);
}

TEST(StructureMobs, AFarmAnimalIsOfItsBiome) {
    // #spawns_warm_variant_farm_animals has the desert, #spawns_cold_variant_farm_animals the taiga, neither the plains.
    // A sheep's common colour goes by the same: brown, black, white (SheepColorSpawnRules), and pink one time in 500.
    const struct {
        u32 biome;
        std::string_view variant;
        i32 common;
        i32 rare[4];
    } cases[] = {{reg::worldgen_biome::kDesert, "minecraft:warm", 12, {7, 8, 0, 15}},
                 {reg::worldgen_biome::kTaiga, "minecraft:cold", 15, {8, 7, 0, 12}},
                 {reg::worldgen_biome::kPlains, "minecraft:temperate", 0, {15, 7, 8, 12}}};
    for (const auto& c : cases) {
        Nine n(c.biome);
        WorldRandom source = n.region->random();
        // Cow, Pig.finalizeSpawn: the variant, drawn among one; the sound variant; then Mob's.
        add_mob(*n.region, et::kCow, {kX, kY, kZ});
        source.next_int(1);
        const i32 cow_sound = source.next_int(2);
        expect_mob(n.last(), draw_mob(source), 16.0);
        EXPECT_EQ(text(n.last().get("variant")), c.variant);
        EXPECT_EQ(text(n.last().get("sound_variant")), cow_sound ? "minecraft:moody" : "minecraft:classic");
        add_mob(*n.region, et::kPig, {kX, kY, kZ});
        source.next_int(1);
        const i32 pig_sound = source.next_int(3);
        expect_mob(n.last(), draw_mob(source), 16.0);
        EXPECT_EQ(text(n.last().get("variant")), c.variant);
        EXPECT_EQ(text(n.last().get("sound_variant")), reg::pig_sound_variant::kNames[pig_sound]);
        for (int i = 0; i < 100; ++i) {
            add_mob(*n.region, et::kSheep, {kX, kY, kZ});
            const i32 drawn = source.next_int(100);
            i32 want = drawn < 5    ? c.rare[0]
                       : drawn < 10 ? c.rare[1]
                       : drawn < 15 ? c.rare[2]
                       : drawn < 18 ? c.rare[3]
                                    : c.common;
            if (drawn >= 18 && source.next_int(500) == 499) want = 6;
            draw_mob(source);
            ASSERT_EQ(number(n.last().get("Color")), want) << c.variant << ", sheep " << i;
        }
        EXPECT_EQ(n.region->random().next_long(), source.next_long());
    }
}

TEST(StructureMobs, WhatATemplateSavedOfItStaysButWhatIsDrawn) {
    // A horse as a template has it: its health and its speed of its own, how far it follows with a modifier of
    // somebody else's, an armor nobody draws, a coat, and that it is left-handed.
    Given horse;
    horse.string("id", "minecraft:horse").byte("LeftHanded", 1).byte("Tame", 0).name(3, "Variant").raw({0, 0, 3, 5});
    horse.name(9, "attributes").raw({10, 0, 0, 0, 3});
    horse.string("id", "minecraft:max_health").real("base", 24.0).raw({0});
    horse.string("id", "minecraft:follow_range").real("base", 20.0).name(9, "modifiers").raw({10, 0, 0, 0, 1});
    horse.string("id", "test:far").real("amount", 3.0).string("operation", "add_value").raw({0});
    horse.raw({0});
    horse.string("id", "minecraft:armor").real("base", 2.0).raw({0});
    const std::span<const u8> tag = horse.done();
    Nine n;
    WorldRandom source = n.region->random();
    ASSERT_TRUE(add_spawned(*n.region, et::kHorse, tag, {kX, kY, kZ}));
    // Horse.finalizeSpawn: coat, markings; AbstractHorse's: health of two dice, speed and jump of three doubles each; Mob's.
    const i32 coat = source.next_int(7), markings = source.next_int(5);
    const i32 first = source.next_int(8), second = source.next_int(9);
    double speed = 0.44999998807907104, jump = 0.4000000059604645;
    for (int i = 0; i < 3; ++i) speed = speed + source.next_double() * 0.3;
    for (int i = 0; i < 3; ++i) jump = jump + source.next_double() * 0.2;
    const Drawn mob = draw_mob(source);
    const nbt::Tag made = n.last();
    EXPECT_EQ(number(made.get("Variant")), coat | markings << 8);
    EXPECT_EQ(attribute(made, "minecraft:max_health").get("base").as_double(), 15.0 + first + second);
    EXPECT_EQ(attribute(made, "minecraft:movement_speed").get("base").as_double(), speed * 0.25);
    EXPECT_EQ(attribute(made, "minecraft:jump_strength").get("base").as_double(), jump);
    expect_mob(made, mob, 20.0);  // (the template's own base)
    EXPECT_EQ(modifier(attribute(made, "minecraft:follow_range"), "test:far", "add_value"), 3.0);
    EXPECT_EQ(attribute(made, "minecraft:armor").get("base").as_double(), 2.0);
    EXPECT_EQ(made.get("attributes").size(), 5u);
    EXPECT_EQ(number(made.get("Tame")), 0);
    // One that was saved with the bonus is not given another, and draws none: its hand is all that is drawn.
    ASSERT_TRUE(add_spawned(*n.region, et::kIronGolem, Given{}.string("id", "minecraft:iron_golem").done(), {kX, kY, kZ},
                            {.has_bonus = true}));
    const bool left = source.next_float() < 0.05f;
    EXPECT_EQ(number(n.last().get("LeftHanded")), left);
    EXPECT_FALSE(n.last().get("attributes"));
    EXPECT_EQ(n.region->random().next_long(), source.next_long());
}

TEST(StructureMobs, AZombieVillagerPicksNothingUpAndIsYoungOrArmedByItsDraws) {
    Nine n;
    WorldRandom source = n.region->random();
    u32 young = 0, armed = 0, jockeys = 0;
    for (int i = 0; i < 6000; ++i) {
        n.owned[4]->entities.clear();
        const Region::Pos at{kX + i % 7, kY + i % 50, kZ - i % 9};
        Given given;
        given.string("id", "minecraft:zombie_villager").byte("CanPickUpLoot", 1).byte("CanBreakDoors", 1);
        ASSERT_TRUE(add_spawned(*n.region, et::kZombieVillager, given.done(), at));
        // Zombie.finalizeSpawn, the special multiplier nought: Mob's, canPickUpLoot, the baby - which may ride a chicken -,
        // canBreakDoors, Mob.populateDefaultEquipmentSlots' one draw, a weapon (0.01, of six), and the chance that it is
        // enchanted.
        const Drawn mob = draw_mob(source);
        source.next_float();
        const bool baby = source.next_float() < 0.05f;
        const Chicken chicken = baby ? draw_chicken(source) : Chicken{};
        jockeys += chicken.came;
        source.next_float();
        source.next_float();
        std::string weapon = "(none)";
        if (source.next_float() < 0.01f) {
            const i32 which = source.next_int(6);
            weapon = which == 0 ? "minecraft:iron_sword" : which == 1 ? "minecraft:iron_spear" : "minecraft:iron_shovel";
            source.next_float();
        }
        const nbt::Tag made = off_chicken(n.last(), chicken);
        ASSERT_EQ(text(made.get("id")), "minecraft:zombie_villager");
        expect_mob(made, mob, 35.0);
        ASSERT_EQ(number(made.get("CanPickUpLoot")), 0);
        ASSERT_EQ(static_cast<bool>(made.get("IsBaby")), baby);
        young += baby, armed += weapon != "(none)";
        if (chicken.came) {
            // "level.addFreshEntity(chicken)" in the middle of Zombie.finalizeSpawn: the two are saved as they are then, and what
            // comes behind it - its doors, a weapon, its attributes - is in no record. (Its doors: as its template has it.)
            expect_as_saved_on_its_chicken(made);
            ASSERT_EQ(number(made.get("CanBreakDoors")), 1);
            continue;
        }
        ASSERT_EQ(number(made.get("CanBreakDoors")), 0);
        ASSERT_EQ(text(made.get("equipment").get("mainhand").get("id")), weapon);
        // Zombie.handleAttributes, of a source of its own: within what nextDouble() of each comes to.
        const double calls = attribute(made, "minecraft:spawn_reinforcements").get("base").as_double();
        ASSERT_TRUE(calls >= 0.0 && calls < 0.10000000149011612) << calls;
        const double firm = modifier(attribute(made, "minecraft:knockback_resistance"), kBonus, "add_value");
        ASSERT_TRUE(firm >= 0.0 && firm < 0.05000000074505806) << firm;
    }
    EXPECT_EQ(n.region->random().next_long(), source.next_long());
    EXPECT_GT(young, 0u);
    EXPECT_GT(armed, 0u);
    EXPECT_GT(jockeys, 0u);
    EXPECT_EQ(n.region->counts().unported_shapes, 0u);
}

// Who is put into a chunk in the making is saved there and then (ProtoChunk.addEntity: entity.save), and AbstractHorse
// writes "Tame": isTamed(), which Camel answers yes to, whatever the template said. So it is a tame one from the first.
TEST(StructureMobs, ACamelIsTameSinceItWasPutThere) {
    for (const int said : {0, 1, -1}) {
        Nine n;
        WorldRandom source = n.region->random();
        Given given;
        given.string("id", "minecraft:camel");
        if (said >= 0) given.byte("Tame", said);
        ASSERT_TRUE(add_spawned(*n.region, et::kCamel, given.done(), {kX, kY, kZ}));
        expect_mob(n.last(), draw_mob(source), 16.0);
        EXPECT_EQ(number(n.last().get("Tame")), 1) << said;
        EXPECT_FALSE(n.last().get("LastPoseTick"));
        EXPECT_EQ(n.region->random().next_long(), source.next_long());
    }
}

// A chunk that a server made before it knew any of this holds its mobs as their pieces and templates had them. As it is read
// they are made what they would be now: by the draws of their classes, one after the other from one source, by the climate
// where they stand - and what nothing finalizes in vanilla, or is no mob, or cannot be read, is as it was and draws nothing.
TEST(StructureMobs, WhoWasPutThereBeforeIsFinalizedAsTheChunkIsRead) {
    const NoiseWorld noise{1};
    Sampler sampler(noise.noises());
    StartClimate climate{sampler, noise.generation()};
    const auto begun = [&] { return noise.random(proto::gen::worldgen::random_name::kWorldgenRegionRandom).at(kX, 0, kZ); };
    WorldRandom random = begun(), source = begun();
    base::ByteBuf out;
    nbt::Doc doc;
    std::vector<world::StructureBox> boxes;  // those of the chunk
    const auto kept = [&](std::span<const u8> tag) {
        out.clear();
        finalize_kept(noise, random, climate, boxes, tag, out);
        EXPECT_EQ(doc.parse({out.data, out.len}), nbt::Error::kNone);
        return doc.root();
    };
    const auto as_it_was = [&](std::span<const u8> tag) {
        out.clear();
        finalize_kept(noise, random, climate, boxes, tag, out);
        return out.len == tag.size() && std::equal(tag.begin(), tag.end(), out.data);
    };

    // A mansion's vindicator, which had no axe.
    Given vindicator;
    vindicator.string("id", "minecraft:vindicator").byte("PersistenceRequired", 1).pos(kX + 0.5, kY, kZ + 0.5);
    nbt::Tag made = kept(vindicator.done());
    expect_mob(made, draw_mob(source), 12.0);
    source.next_float();
    EXPECT_EQ(text(made.get("equipment").get("mainhand").get("id")), "minecraft:iron_axe");
    EXPECT_EQ(number(made.get("PersistenceRequired")), 1);
    EXPECT_EQ(made.get("Pos").size(), 3u);

    // An iron golem whose template was saved with the bonus of its follow range: it has it, and draws none.
    Given golem;
    golem.string("id", "minecraft:iron_golem").pos(kX, kY, kZ).name(9, "attributes").raw({10, 0, 0, 0, 1});
    golem.string("id", "minecraft:follow_range").real("base", 16.0).name(9, "modifiers").raw({10, 0, 0, 0, 1});
    golem.string("id", "minecraft:random_spawn_bonus")
        .real("amount", 0.25)
        .string("operation", "add_multiplied_base")
        .raw({0, 0});
    made = kept(golem.done());
    const bool left = source.next_float() < 0.05f;
    EXPECT_EQ(number(made.get("LeftHanded")), left);
    EXPECT_EQ(modifier(attribute(made, "minecraft:follow_range"), kBonus, "add_multiplied_base"), 0.25);

    // A cat in a piece of a hut (StructureCheck: getStructureWithPieceAt) is a hut's, whatever the climate. Beside the hut, over
    // it, in the box around another structure and in a piece of one it is any of a village's - in a swamp too: where a hut may
    // stand none has to.
    const u8 hut = static_cast<u8>(find_structure("swamp_hut")), outpost = static_cast<u8>(find_structure("pillager_outpost"));
    i32 swamp = 0;
    for (;; swamp += 64) {  // (there is one somewhere along a line of a world without end)
        const QuartCell cell = zoom_cell(noise.zoom_seed(), swamp, 64, 0);
        if (climate.biome(cell.x, cell.y, cell.z) == reg::worldgen_biome::kSwamp) break;
    }
    const auto cat_at = [&](i32 x, i32 y) {
        Given cat;
        cat.string("id", "minecraft:cat").pos(x + 0.5, y, 5.5);
        const std::string is = text(kept(cat.done()).get("variant"));
        draw_mob(source);
        return is;
    };
    boxes = {{outpost, 0, 0 | 15 << 4, 0 | 15 << 4, -64, 319}, {hut, 0, 2 | 8 << 4, 0 | 8 << 4, 64, 70}};
    for (const i32 x : {kX & ~15, swamp}) {
        for (int i = 0; i < 3; ++i) {
            EXPECT_EQ(cat_at(x + 2 + 3 * i, 64 + 3 * i), "minecraft:all_black") << x << ", " << i;
            source.next_int(static_cast<i32>(std::size(st::kHutCats)));
            source.next_int(st::kCatSoundVariants);
        }
        for (const auto& [dx, y] : {std::pair{1, 64}, {9, 64}, {5, 63}, {5, 71}}) {
            const std::string is = cat_at(x + dx, y);
            EXPECT_EQ(is, reg::cat_variant::kNames[source.next_int(st::kVillageCatVariants)]) << x << ", " << dx << ", " << y;
            source.next_int(st::kCatSoundVariants);
        }
    }
    boxes = {{hut, 1, 0 | 15 << 4, 0 | 15 << 4, -64, 319}};  // (the box around all of one: no piece of it is asked for)
    const std::string beside = cat_at(swamp, 64);
    EXPECT_EQ(beside, reg::cat_variant::kNames[source.next_int(st::kVillageCatVariants)]);
    source.next_int(st::kCatSoundVariants);
    boxes.clear();

    // An igloo's two (StructurePlaceSettings.finalizeEntities: nobody asked for it), what is no mob, a mob that is nowhere,
    // or further off than any world reaches, one of no type, and bytes that are no tag.
    Given cleric, unemployed, chest, nowhere, beyond, nobody;
    cleric.string("id", "minecraft:zombie_villager").pos(kX, kY, kZ).name(10, "VillagerData");
    cleric.string("profession", "minecraft:cleric").raw({0});
    EXPECT_TRUE(as_it_was(cleric.done()));
    chest.string("id", "minecraft:chest_minecart").pos(kX, kY, kZ);
    EXPECT_TRUE(as_it_was(chest.done()));
    nowhere.string("id", "minecraft:witch");
    EXPECT_TRUE(as_it_was(nowhere.done()));
    beyond.string("id", "minecraft:witch").pos(kX, 1.0E300, kZ);
    EXPECT_TRUE(as_it_was(beyond.done()));
    nobody.string("id", "minecraft:nobody").pos(kX, kY, kZ);
    EXPECT_TRUE(as_it_was(nobody.done()));
    EXPECT_TRUE(as_it_was(std::vector<u8>{10, 8, 0, 9}));
    // ...where a village's, which has no trade, is finalized: it picks nothing up.
    unemployed.string("id", "minecraft:zombie_villager").byte("CanPickUpLoot", 1).pos(kX, kY, kZ).name(10, "VillagerData");
    unemployed.string("profession", "minecraft:none").raw({0});
    made = kept(unemployed.done());
    expect_mob(made, draw_mob(source), 35.0);
    EXPECT_EQ(number(made.get("CanPickUpLoot")), 0);

    // The generator, for all the entities of a chunk: from the source of that chunk, and the same whenever it is asked.
    NoiseGenerator gen(1);
    std::vector<u8> records;
    for (int i = 0; i < 2; ++i) {
        Given witch;
        witch.string("id", "minecraft:witch").pos(11 * 16 + i, kY, -6 * 16);
        const std::span<const u8> tag = witch.done();
        for (u32 b = 0; b < 4; ++b) records.push_back(static_cast<u8>(tag.size() >> (8 * b)));
        records.insert(records.end(), tag.begin(), tag.end());
    }
    base::ByteBuf once, twice;
    const auto chunk = std::make_unique<world::Chunk>();
    chunk->x = 11, chunk->z = -6;
    gen.finalize_entities(*chunk, records, once);
    gen.finalize_entities(*chunk, records, twice);
    ASSERT_EQ(once.len, twice.len);
    EXPECT_TRUE(std::equal(once.data, once.data + once.len, twice.data));
    source = noise.random(proto::gen::worldgen::random_name::kWorldgenRegionRandom).at(11 * 16, 0, -6 * 16);
    u32 witches = 0;
    for (usize at = 0; at < once.len; at += 4 + load_le<u32>(once.data + at), ++witches) {
        ASSERT_EQ(doc.parse({once.data + at + 4, load_le<u32>(once.data + at)}), nbt::Error::kNone);
        expect_mob(doc.root(), draw_mob(source), 16.0);
        EXPECT_EQ(number(doc.root().get("CanJoinRaid")), 1);
    }
    EXPECT_EQ(witches, 2u);
}

TEST(StructureMobs, ADrownedWithATridentMayComeOnANautilus) {
    for (const u32 biome : {reg::worldgen_biome::kColdOcean, reg::worldgen_biome::kWarmOcean, reg::worldgen_biome::kRiver}) {
        Nine n(biome);
        WorldRandom source = n.region->random();
        u32 ridden = 0, shells = 0, tridents = 0, jockeys = 0;
        for (int i = 0; i < 3000; ++i) {
            add_mob(*n.region, et::kDrowned, {kX, kY, kZ});
            // Zombie's, with Drowned.populateDefaultEquipmentSlots in the middle of it: "(double) nextFloat() > 0.9", ten of
            // sixteen a trident; then Drowned's own: a shell on 0.03, and with a trident - grown, not in a river - a mount.
            const Drawn mob = draw_mob(source);
            source.next_float();
            const bool baby = source.next_float() < 0.05f;
            const Chicken chicken = baby ? draw_chicken(source) : Chicken{};
            source.next_float();
            std::string holds = "(none)";
            if (source.next_float() > 0.9) {
                holds = source.next_int(16) < 10 ? "minecraft:trident" : "minecraft:fishing_rod";
                source.next_float();
            }
            const bool shell = source.next_float() < 0.03f;
            const bool trident = holds == "minecraft:trident";
            const bool rides = trident && source.next_float() < 0.5f && !baby && biome != reg::worldgen_biome::kRiver;
            nbt::Tag drowned = off_chicken(n.last(), chicken);
            if (rides) {
                // ZombieNautilus.finalizeSpawn: its variant, among one; NautilusAi.initMemories, 2400 to 3600; Mob's.
                source.next_int(1);
                const i32 waits = 2400 + source.next_int(1201);
                const nbt::Tag nautilus = drowned;
                ASSERT_EQ(text(nautilus.get("id")), "minecraft:zombie_nautilus");
                ASSERT_EQ(text(nautilus.get("variant")),
                          biome == reg::worldgen_biome::kWarmOcean ? "minecraft:warm" : "minecraft:temperate");
                ASSERT_EQ(number(nautilus.get("Brain").get("memories").get("minecraft:attack_target_cooldown").get("value")),
                          waits);
                ASSERT_EQ(number(nautilus.get("PersistenceRequired")), 1);
                expect_mob(nautilus, draw_mob(source), 16.0);
                ASSERT_EQ(nautilus.get("Passengers").size(), 1u);
                for (const nbt::Tag rider : nautilus.get("Passengers").elements()) drowned = rider;
            }
            ASSERT_EQ(text(drowned.get("id")), "minecraft:drowned");
            expect_mob(drowned, mob, 35.0);
            ridden += rides, shells += shell, tridents += trident, jockeys += chicken.came;
            if (chicken.came) {
                expect_as_saved_on_its_chicken(drowned);
                continue;
            }
            ASSERT_EQ(text(drowned.get("equipment").get("mainhand").get("id")), holds);
            ASSERT_EQ(text(drowned.get("equipment").get("offhand").get("id")), shell ? "minecraft:nautilus_shell" : "(none)");
            if (shell) {
                ASSERT_EQ(drowned.get("drop_chances").get("offhand").as_double(), 2.0);
            }
        }
        EXPECT_EQ(n.region->random().next_long(), source.next_long());
        EXPECT_EQ(n.region->counts().unported_shapes, 0u);
        EXPECT_GT(jockeys, 0u);
        EXPECT_GT(shells, 0u);
        EXPECT_GT(tridents, 0u);
        EXPECT_EQ(ridden > 0, biome != reg::worldgen_biome::kRiver);
        EXPECT_EQ(n.owned[4]->entity_count, 3000u);  // (a rider is in its mount's tag, and nowhere else)
    }
}

TEST(StructureMobs, WhatABastionHoldsRemembersAndIsDressed) {
    Nine n;
    WorldRandom source = n.region->random();
    u32 dressed = 0;
    for (int i = 0; i < 100; ++i) {
        // With a crossbow in its hand and a brain that remembers nothing, as a template has it.
        Given given;
        given.string("id", "minecraft:piglin").name(10, "Brain").name(10, "memories").raw({0, 0});
        given.name(10, "equipment").name(10, "mainhand").string("id", "minecraft:crossbow").raw({0, 0});
        ASSERT_TRUE(add_spawned(*n.region, et::kPiglin, given.done(), {kX, kY, kZ}));
        // Piglin.finalizeSpawn(STRUCTURE): initMemories, "TIME_BETWEEN_HUNTS = rangeOfSeconds(30, 120)"; four pieces on a
        // tenth each; the chance of an enchantment for the crossbow and each of them; Mob's.
        const i32 hunts = 600 + source.next_int(1801);
        static constexpr std::string_view kSlots[4] = {"head", "chest", "legs", "feet"};
        static constexpr std::string_view kPieces[4] = {"helmet", "chestplate", "leggings", "boots"};
        bool worn[4];
        for (bool& w : worn) w = source.next_float() < 0.1f;
        const nbt::Tag piglin = n.last();
        source.next_float();
        for (int k = 0; k < 4; ++k) {
            ASSERT_EQ(text(piglin.get("equipment").get(kSlots[k]).get("id")),
                      worn[k] ? "minecraft:golden_" + std::string(kPieces[k]) : "(none)");
            if (worn[k]) source.next_float(), ++dressed;
        }
        expect_mob(piglin, draw_mob(source), 16.0);
        ASSERT_EQ(text(piglin.get("equipment").get("mainhand").get("id")), "minecraft:crossbow");
        const nbt::Tag hunted = piglin.get("Brain").get("memories").get("minecraft:hunted_recently");
        ASSERT_EQ(number(hunted.get("value")), 1);
        ASSERT_EQ(number(hunted.get("ttl")), hunts);
    }
    EXPECT_GT(dressed, 0u);
    // PiglinBrute.finalizeSpawn: HOME is where it stands, an axe is in its hand; Mob's is all it draws.
    add_mob(*n.region, et::kPiglinBrute, {kX, kY, kZ});
    const nbt::Tag brute = n.last(), home = brute.get("Brain").get("memories").get("minecraft:home").get("value");
    expect_mob(brute, draw_mob(source), 12.0);
    EXPECT_EQ(text(brute.get("equipment").get("mainhand").get("id")), "minecraft:golden_axe");
    EXPECT_EQ(text(home.get("dimension")), "minecraft:overworld");  // (the dimension this region is of)
    std::vector<i32> pos;
    for (const nbt::Tag v : home.get("pos").elements()) pos.push_back(v.as_int());
    EXPECT_EQ(pos, (std::vector<i32>{kX, kY, kZ}));
    // Hoglin.finalizeSpawn: one in five is a young one (AgeableMob.BABY_START_AGE), then Mob's.
    for (int i = 0; i < 40; ++i) {
        add_mob(*n.region, et::kHoglin, {kX, kY, kZ});
        const bool baby = source.next_float() < 0.2f;
        draw_mob(source);
        ASSERT_EQ(number(n.last().get("Age")), baby ? -24000 : INT32_MIN);
    }
    EXPECT_EQ(n.region->random().next_long(), source.next_long());
}

TEST(StructureMobs, WhatIsNoMobGoesInAsItIs) {
    Nine n;
    WorldRandom source = n.region->random();
    for (const std::string_view id : {"minecraft:cushion", "minecraft:armor_stand"}) {
        Given given;
        const std::span<const u8> tag = given.string("id", id).byte("color", 4).done();
        ASSERT_TRUE(add_spawned(*n.region, world::find_entity_type(id), tag, {kX, kY, kZ}));
        const std::vector<u8>& held = n.owned[4]->entities;
        ASSERT_GE(held.size(), tag.size());
        EXPECT_TRUE(std::equal(tag.begin(), tag.end(), held.end() - static_cast<std::ptrdiff_t>(tag.size()))) << id;
    }
    // ...and so does a mob nobody wrote down here, but for the word to the game that it has yet to finalize it.
    ASSERT_TRUE(
        add_spawned(*n.region, et::kZombie, Given{}.string("id", "minecraft:zombie").byte("IsBaby", 0).done(), {kX, kY, kZ}));
    std::string said;
    nbt::print_snbt(n.last(), said);
    EXPECT_EQ(said, "{IsBaby:0b,finalize_spawn:1b,id:\"minecraft:zombie\"}");  // (printed by name)
    // Nothing of that has drawn. One whose class adds nothing to Mob's own is done here.
    ASSERT_TRUE(add_spawned(*n.region, et::kBat, Given{}.string("id", "minecraft:bat").done(), {kX, kY, kZ}));
    expect_mob(n.last(), draw_mob(source), 16.0);
    EXPECT_FALSE(n.last().get(kYetToSpawn));
    EXPECT_EQ(n.region->random().next_long(), source.next_long());
}

// The igloo's basement holds a villager at (2.5, 1, 1.5), turned by -4.3277 degrees and looking up by 3.4165, and a zombie
// villager at (4.5, 1, 1.3), turned by -95.78888: StructureTemplate.transform and Entity.rotate, mirror by hand.
TEST(StructureMobs, AMobOfATemplateStandsAndIsTurnedAsItsTemplateIs) {
    const struct {
        u32 rotation, mirror;
        double villager[2], zombie[2];  // x and z from the template's place
        float yaw[2];
    } cases[] = {
        {kRotationNone, kMirrorNone, {2.5, 1.5}, {4.5, 1.300000011920929}, {-4.327698f, -95.78888f}},
        // CLOCKWISE_90: (1 - z, x), and a quarter more
        {kClockwise90, kMirrorNone, {-0.5, 2.5}, {1 - 1.300000011920929, 4.5}, {-4.327698f + 90, -95.78888f + 90}},
        // FRONT_BACK: x is 1 - x, and it looks the other way about; CLOCKWISE_180: (1 - x, 1 - z), and a half more
        {kClockwise180,
         kMirrorFrontBack,
         {2.5, -0.5},
         {4.5, 1 - 1.300000011920929},
         {-4.327698f + 180 + 2 * 4.327698f, -95.78888f + 180 + 2 * 95.78888f}},
    };
    for (const auto& c : cases) {
        Nine n;
        FeatureWork work;
        FeatureRandom random{XoroshiroRandom(i64{7})};
        TemplateSettings s;
        s.rotation = c.rotation, s.mirror = c.mirror;
        const Pos at{11 * 16 + 8, 100, -6 * 16 + 8};
        WorldRandom source = n.region->random();
        ASSERT_TRUE(TemplatePlacer(*n.region, work).place(tp::kIglooBottom, at, s, random, 2));
        // (An igloo's settings do not say finalizeEntities: nothing is drawn, and what the tag says is what it is.)
        EXPECT_EQ(n.region->random().next_long(), source.next_long());
        u32 seen = 0;
        for (i32 i = 0; i < 9; ++i) {
            const std::vector<u8>& bytes = n.owned[i]->entities;
            for (usize p = 0; p < bytes.size(); p += 4 + load_le<u32>(bytes.data() + p)) {
                nbt::Doc doc;
                ASSERT_EQ(doc.parse({bytes.data() + p + 4, load_le<u32>(bytes.data() + p)}), nbt::Error::kNone);
                const nbt::Tag mob = doc.root();
                const bool zombie = mob.get("id").str() == "minecraft:zombie_villager";
                const double* const want = zombie ? c.zombie : c.villager;
                std::vector<double> pos, turn;
                for (const nbt::Tag v : mob.get("Pos").elements()) pos.push_back(v.as_double());
                for (const nbt::Tag v : mob.get("Rotation").elements()) turn.push_back(v.as_double());
                ASSERT_EQ(pos.size(), 3u);
                ASSERT_EQ(turn.size(), 2u);
                EXPECT_DOUBLE_EQ(pos[0], at.x + want[0]);
                EXPECT_EQ(pos[1], 101.0);
                EXPECT_DOUBLE_EQ(pos[2], at.z + want[1]);
                EXPECT_NEAR(turn[0], static_cast<double>(c.yaw[zombie]), 1e-3);
                EXPECT_NEAR(turn[1], zombie ? 0.0 : -3.4165499, 1e-6);
                EXPECT_EQ(text(mob.get("VillagerData").get("profession")), "minecraft:cleric");
                EXPECT_FALSE(mob.get("UUID"));
                ++seen;
            }
        }
        EXPECT_EQ(seen, 2u);
    }
}
