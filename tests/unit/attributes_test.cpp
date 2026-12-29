// SPDX-License-Identifier: GPL-3.0-or-later
// Entity attributes: what an attribute is worth, bit for bit; which instances exist and who is yet
// to be told of them; what is kept.
//
// tests/unit/data/attribute_sums.bin is what a vanilla 26.3 server answered `/attribute ... get`
// while tools/vanilla/command_probe.py (attribute_sums) added and removed modifiers so that the
// order they are summed in shows: `command_probe.py vectors` wrote it. The other numbers that are
// vanilla's - a modifier that loading leaves in two maps, an attribute a tag names twice - were
// read off the same recording.
#include <gtest/gtest.h>

#include <bit>
#include <cmath>
#include <limits>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "entity/attributes.hpp"
#include "entity/store.hpp"

using entity::Attributes;
using entity::Modifier;
using entity::Store;
namespace attr = entity::attr;
namespace et = proto::gen::entity_type;

namespace {

constexpr unsigned char kSums[] = {
#embed "data/attribute_sums.bin"
};

u64 bits(double v) { return std::bit_cast<u64>(v); }

struct World {
    Store s{4};
    Store::Moves mv;
    u32 seated = 0;  // a player of a test here never leaves: each takes the next seat
    u32 make(u32 type, bool player = false, Uuid id = {7, 9}) {
        return s.slot[s.create(type, player, id, 0, 0, 0, 0, 0, mv, player ? seated++ : entity::kNone)];
    }
};

// Object2ObjectOpenHashMap as its bytecode reads, with arrays as it has them: what entity::OpMap
// - which keeps a list and a table of indices - has to hand its values out like.
struct FastutilMap {
    std::vector<std::optional<std::string>> key;
    u32 n = 32, size = 0;
    FastutilMap() : key(32) {}
    static u32 mix(i32 h) {
        const u32 x = static_cast<u32>(h) * 0x9E3779B9u;
        return x ^ (x >> 16);
    }
    u32 home(const std::string& k) const { return mix(entity::identifier_hash(k)) & (n - 1); }
    static u32 max_fill(u32 n) { return std::min(static_cast<u32>(std::ceil(n * 0.75)), n - 1); }
    void rehash(u32 to) {
        std::vector<std::optional<std::string>> fresh(to);
        for (u32 i = n; i-- != 0;) {
            if (!key[i]) continue;
            u32 pos = mix(entity::identifier_hash(*key[i])) & (to - 1);
            while (fresh[pos]) pos = (pos + 1) & (to - 1);
            fresh[pos] = key[i];
        }
        key = std::move(fresh);
        n = to;
    }
    void put(const std::string& k) {
        u32 pos = home(k);
        while (key[pos]) {
            if (*key[pos] == k) return;
            pos = (pos + 1) & (n - 1);
        }
        key[pos] = k;
        if (size++ >= max_fill(n)) {
            u32 want = 2;
            while (want < static_cast<u32>(std::ceil((size + 1) / 0.75))) want *= 2;
            rehash(want);
        }
    }
    void remove(const std::string& k) {
        u32 pos = home(k);
        while (key[pos] && *key[pos] != k) pos = (pos + 1) & (n - 1);
        if (!key[pos]) return;
        --size;
        for (;;) {  // shiftKeys
            const u32 last = pos;
            pos = (pos + 1) & (n - 1);
            for (;;) {
                if (!key[pos]) {
                    key[last].reset();
                    if (n > 32 && size < max_fill(n) / 4) rehash(n / 2);
                    return;
                }
                const u32 slot = home(*key[pos]);
                if (last <= pos ? last >= slot || slot > pos : last >= slot && slot > pos) break;
                pos = (pos + 1) & (n - 1);
            }
            key[last] = key[pos];
        }
    }
    std::vector<std::string> order() const {
        std::vector<std::string> out;
        for (u32 i = n; i-- != 0;)
            if (key[i]) out.push_back(*key[i]);
        return out;
    }
};

}  // namespace

TEST(Attributes, TheTablesAreTheGames) {
    EXPECT_EQ(attr::kCount, 40u);
    EXPECT_EQ(attr::kInfo[attr::kGravity].name, "minecraft:gravity");
    EXPECT_EQ(attr::kInfo[attr::kGravity].def, 0.08);
    EXPECT_EQ(attr::kInfo[attr::kGravity].min, -1.0);
    EXPECT_TRUE(attr::kInfo[attr::kGravity].syncable);
    EXPECT_FALSE(attr::kInfo[attr::kFollowRange].syncable);
    EXPECT_FALSE((attr::kSyncable >> attr::kAttackDamage) & 1);
    for (u32 a = 0; a < attr::kCount; ++a) EXPECT_EQ(entity::find_attribute(attr::kInfo[a].name), a);
    EXPECT_EQ(entity::find_attribute("minecraft:nonsense"), attr::kCount);
    EXPECT_EQ(entity::find_attribute("minecraft:"), attr::kCount);
    EXPECT_EQ(entity::find_operation("add_multiplied_total"), attr::kAddMultipliedTotal);
    EXPECT_EQ(entity::find_operation("nonsense"), attr::kOperations);
    // Player.createAttributes and Pig.createAttributes, by way of DefaultAttributes.
    World w;
    const u32 player = w.make(et::kPlayer, true), pig = w.make(et::kPig), item = w.make(et::kItem);
    const Attributes& a = w.s.attrs;
    EXPECT_EQ(a.value(player, attr::kMovementSpeed), 0.10000000149011612);
    EXPECT_EQ(a.value(player, attr::kBlockInteractionRange), 4.5);
    EXPECT_EQ(a.value(player, attr::kWaypointTransmitRange), 6.0E7);
    EXPECT_FALSE(a.has(player, attr::kFollowRange));
    EXPECT_EQ(a.value(pig, attr::kMaxHealth), 10.0);
    EXPECT_EQ(a.value(pig, attr::kMovementSpeed), 0.25);
    EXPECT_EQ(a.value(pig, attr::kFollowRange), 16.0);
    EXPECT_FALSE(a.has(pig, attr::kAttackDamage));
    EXPECT_FALSE(a.living(item));
    EXPECT_FALSE(a.has(item, attr::kGravity));
    // A cube has what its supplier says until somebody says how large it is, which is as it is made (AbstractCubeMob.setSize:
    // server/mobs/mob_cubes.cpp).
    const u32 slime = w.make(et::kSlime), magma = w.make(et::kMagmaCube), sulfur = w.make(et::kSulfurCube),
              frog = w.make(et::kFrog);
    for (const u32 cube : {slime, magma}) {
        EXPECT_EQ(a.value(cube, attr::kMaxHealth), 20.0);
        EXPECT_EQ(a.value(cube, attr::kAttackDamage), 2.0);
        EXPECT_EQ(a.value(cube, attr::kArmor), 0.0);
    }
    EXPECT_EQ(a.value(slime, attr::kMovementSpeed), 0.7);
    EXPECT_EQ(a.value(magma, attr::kMovementSpeed), 0.20000000298023224);
    EXPECT_EQ(a.value(sulfur, attr::kMovementSpeed), 0.7);
    EXPECT_EQ(a.value(sulfur, attr::kMaxHealth), 20.0);
    EXPECT_EQ(a.value(sulfur, attr::kTemptRange), 8.0);  // createSulfurCubeAttributes
    EXPECT_FALSE(a.has(sulfur, attr::kAttackDamage));
    // Frog.createAttributes
    EXPECT_EQ(a.value(frog, attr::kMovementSpeed), 1.0);
    EXPECT_EQ(a.value(frog, attr::kMaxHealth), 10.0);
    EXPECT_EQ(a.value(frog, attr::kAttackDamage), 10.0);
    EXPECT_EQ(a.value(frog, attr::kStepHeight), 1.0);
    // The modifiers the game's own code adds.
    EXPECT_EQ(attr::kSprinting.id, "minecraft:sprinting");
    EXPECT_EQ(attr::kSprinting.amount, 0.30000001192092896);
    EXPECT_EQ(attr::kSprinting.operation, attr::kAddMultipliedTotal);
    EXPECT_EQ(attr::kSprinting.attribute, attr::kMovementSpeed);
    EXPECT_EQ(attr::kCreativeBlockRange.amount, 0.5);
    EXPECT_EQ(attr::kCreativeEntityRange.amount, 2.0);
    EXPECT_EQ(attr::kWaypointCrouch.amount, -1.0);
}

TEST(Attributes, AValueIsClampedAsARangedAttributeDoes) {
    EXPECT_EQ(entity::sanitize(attr::kGravity, 5.0), 1.0);
    EXPECT_EQ(entity::sanitize(attr::kGravity, -7.25), -1.0);
    EXPECT_EQ(entity::sanitize(attr::kGravity, 0.05), 0.05);
    EXPECT_EQ(entity::sanitize(attr::kMaxHealth, -60.0), 1.0);
    // "if (Double.isNaN(value)) return this.minValue"
    EXPECT_EQ(entity::sanitize(attr::kGravity, std::numeric_limits<double>::quiet_NaN()), -1.0);
    EXPECT_EQ(entity::sanitize(attr::kScale, std::numeric_limits<double>::quiet_NaN()), 0.0625);
    EXPECT_EQ(entity::sanitize(attr::kLuck, std::numeric_limits<double>::infinity()), 1024.0);
    EXPECT_EQ(entity::sanitize(attr::kLuck, -std::numeric_limits<double>::infinity()), -1024.0);
    // Math.clamp is "Math.min(max, Math.max(value, min))", and to Math.max a nought is more than a negative one.
    EXPECT_EQ(bits(entity::sanitize(attr::kArmor, -0.0)), bits(0.0));
    EXPECT_EQ(bits(entity::sanitize(attr::kLuck, -0.0)), bits(-0.0));  // (which nothing holds at nought)
}

TEST(Attributes, AnIdentifierHashesAsJavasDoes) {
    // (31 * namespace.hashCode() + path.hashCode(), computed apart: tools/vanilla/command_probe.py.)
    EXPECT_EQ(entity::identifier_hash("minecraft:sprinting"), 1502241659);
    EXPECT_EQ(entity::identifier_hash("probe:a15"), -979722091);
    EXPECT_EQ(entity::identifier_hash("minecraft:random_spawn_bonus"), 419635410);
    EXPECT_EQ(entity::identifier_hash("minecraft:creative_mode_block_range"), 324133106);
}

// The order a map of fastutil hands its values out in, under puts and removals drawn at random
// among keys that crowd a few slots - against the map written out as its bytecode has it.
TEST(Attributes, AnOperationsMapHasFastutilsOrder) {
    std::mt19937 rng(20261130);
    for (u32 round = 0; round < 200; ++round) {
        entity::OpMap ours;
        FastutilMap theirs;
        std::vector<std::string> keys;
        const u32 pool = 8 + rng() % 120;
        for (u32 i = 0; i < pool; ++i) keys.push_back("probe:k" + std::to_string(rng() % 400));
        const u32 steps = 50 + rng() % 400;
        for (u32 i = 0; i < steps; ++i) {
            const std::string& k = keys[rng() % keys.size()];
            // (More puts than removals at first, then the other way: the table grows and shrinks.)
            if (rng() % 100 < (i < steps / 2 ? 70u : 35u)) {
                ours.put(entity::make_modifier(k, 1.0, attr::kAddValue));
                theirs.put(k);
            } else {
                ours.remove(k, entity::identifier_hash(k));
                theirs.remove(k);
            }
            std::vector<std::string> order;
            ours.each([&](const Modifier& m) { order.emplace_back(m.id()); });
            ASSERT_EQ(order, theirs.order()) << "round " << round << ", step " << i;
        }
    }
}

// A put of a key that is there changes its value and nothing else.
TEST(Attributes, AnOperationsMapKeepsAKeyWhereItIs) {
    entity::OpMap map;
    for (const char* id : {"probe:a15", "probe:a49", "probe:b11"}) map.put(entity::make_modifier(id, 1.0, attr::kAddValue));
    std::vector<std::string> before, after;
    map.each([&](const Modifier& m) { before.emplace_back(m.id()); });
    map.put(entity::make_modifier("probe:a49", 5.0, attr::kAddValue));
    double sum = 0;
    map.each([&](const Modifier& m) { after.emplace_back(m.id()), sum += m.amount; });
    EXPECT_EQ(before, after);
    EXPECT_EQ(sum, 7.0);
    EXPECT_EQ(map.size(), 3u);
    EXPECT_FALSE(map.remove("probe:nobody", entity::identifier_hash("probe:nobody")));
}

TEST(Attributes, SumsAreWhatAVanillaServerSummed) {
    World w;
    const u32 slot = w.make(et::kPlayer, true);
    Attributes& a = w.s.attrs;
    proto::Reader r(kSums, sizeof kSums);
    u32 step = 0, values = 0;
    const auto id = [&] {
        const u32 n = r.u8v();
        const auto s = r.bytes(n);
        return std::string(reinterpret_cast<const char*>(s.data()), s.size());
    };
    while (r.remaining()) {
        const u8 kind = r.u8v();
        ++step;
        if (kind == 0) {
            a.set_base(slot, attr::kLuck, r.f64());
        } else if (kind == 1) {
            const std::string name = id();
            const double amount = r.f64();
            const u8 op = r.u8v();
            ASSERT_FALSE(a.has_modifier(slot, attr::kLuck, name));
            a.add_modifier(slot, attr::kLuck, entity::make_modifier(name, amount, op), true);
        } else if (kind == 2) {
            ASSERT_TRUE(a.remove_modifier(slot, attr::kLuck, id())) << "step " << step;
        } else {
            ASSERT_EQ(kind, 3);
            const double expected = r.f64();
            ++values;
            EXPECT_EQ(bits(a.value(slot, attr::kLuck)), bits(expected))
                << "step " << step << ": " << a.value(slot, attr::kLuck) << ", vanilla's " << expected;
        }
        ASSERT_TRUE(r.ok);
    }
    EXPECT_EQ(values, 21u);
}

TEST(Attributes, AnInstanceIsMadeWhenItIsAskedForAndToldOnce) {
    World w;
    const u32 pig = w.make(et::kPig);
    Attributes& a = w.s.attrs;
    EXPECT_EQ(a.touched(pig), 0u);
    EXPECT_EQ(a.to_sync(pig), 0u);
    // Reading makes nothing (AttributeMap.getValue falls back on the supplier).
    EXPECT_EQ(a.value(pig, attr::kGravity), 0.08);
    EXPECT_EQ(a.touched(pig), 0u);
    // getInstance: made, a copy of the supplier's, and dirty.
    EXPECT_TRUE(a.touch(pig, attr::kMovementSpeed));
    EXPECT_EQ(a.touched(pig), 1ull << attr::kMovementSpeed);
    EXPECT_EQ(a.to_sync(pig), 1ull << attr::kMovementSpeed);
    EXPECT_EQ(a.instance(pig, attr::kMovementSpeed), nullptr);  // (and still nothing of its own)
    a.synced(pig);
    EXPECT_FALSE(a.touch(pig, attr::kMovementSpeed));
    EXPECT_EQ(a.to_sync(pig), 0u);
    // One clients are not told of is made all the same.
    EXPECT_TRUE(a.touch(pig, attr::kFollowRange));
    EXPECT_EQ(a.to_sync(pig), 0u);
    EXPECT_EQ(a.touched(pig), (1ull << attr::kMovementSpeed) | (1ull << attr::kFollowRange));
}

TEST(Attributes, ABaseIsSetOnlyWhereItDiffers) {
    World w;
    const u32 pig = w.make(et::kPig);
    Attributes& a = w.s.attrs;
    // "if (baseValue == this.baseValue) return": the instance is made (getInstance), nothing more.
    a.set_base(pig, attr::kGravity, 0.08);
    EXPECT_EQ(a.touched(pig), 1ull << attr::kGravity);
    EXPECT_EQ(a.instance(pig, attr::kGravity), nullptr);
    a.synced(pig);
    a.set_base(pig, attr::kGravity, 0.08);
    EXPECT_EQ(a.to_sync(pig), 0u);
    a.set_base(pig, attr::kGravity, 0.05);
    EXPECT_EQ(a.to_sync(pig), 1ull << attr::kGravity);
    EXPECT_EQ(a.value(pig, attr::kGravity), 0.05);
    EXPECT_EQ(a.base(pig, attr::kGravity), 0.05);
    // The base is kept as it was given; the value is what the attribute may be.
    a.set_base(pig, attr::kGravity, 5.0);
    EXPECT_EQ(a.base(pig, attr::kGravity), 5.0);
    EXPECT_EQ(a.value(pig, attr::kGravity), 1.0);
    // A NaN is never the base that is there: dirty every time, and worth the least there is.
    const double nan = std::numeric_limits<double>::quiet_NaN();
    a.set_base(pig, attr::kGravity, nan);
    a.synced(pig);
    a.set_base(pig, attr::kGravity, nan);
    EXPECT_EQ(a.to_sync(pig), 1ull << attr::kGravity);
    EXPECT_EQ(a.value(pig, attr::kGravity), -1.0);
    // resetBaseValue: of an instance that exists; one nobody asked for is not made for it.
    a.reset_base(pig, attr::kGravity);
    EXPECT_EQ(a.value(pig, attr::kGravity), 0.08);
    a.reset_base(pig, attr::kStepHeight);
    EXPECT_FALSE((a.touched(pig) >> attr::kStepHeight) & 1);
    // Zero and its negative are equal: nothing is set.
    a.set_base(pig, attr::kArmor, -0.0);
    EXPECT_EQ(bits(a.base(pig, attr::kArmor)), bits(0.0));
}

TEST(Attributes, ModifiersComeAndGo) {
    World w;
    const u32 player = w.make(et::kPlayer, true);
    Attributes& a = w.s.attrs;
    a.add_modifier(player, attr::kArmor, entity::make_modifier("probe:plate", 3.0, attr::kAddValue), true);
    a.add_modifier(player, attr::kArmor, entity::make_modifier("minecraft:plate", 0.5, attr::kAddMultipliedTotal), true);
    EXPECT_EQ(a.value(player, attr::kArmor), 4.5);  // (vanilla's answer, of the recording)
    EXPECT_TRUE(a.has_modifier(player, attr::kArmor, "probe:plate"));
    EXPECT_FALSE(a.has_modifier(player, attr::kArmor, "probe:none"));
    EXPECT_FALSE(a.has_modifier(player, attr::kLuck, "probe:plate"));
    double amount = 0;
    EXPECT_TRUE(a.modifier_value(player, attr::kArmor, "probe:plate", amount));
    EXPECT_EQ(amount, 3.0);
    EXPECT_FALSE(a.modifier_value(player, attr::kArmor, "probe:none", amount));
    // In the order they came: the order on the wire.
    std::vector<std::string> ids;
    a.each_modifier(player, attr::kArmor, false, [&](std::string_view id, double, u32) { ids.emplace_back(id); });
    EXPECT_EQ(ids, (std::vector<std::string>{"probe:plate", "minecraft:plate"}));
    EXPECT_EQ(a.weight(player), 11u + 24 + 15 + 24);
    a.synced(player);
    EXPECT_TRUE(a.remove_modifier(player, attr::kArmor, "probe:plate"));
    EXPECT_EQ(a.to_sync(player), 1ull << attr::kArmor);
    EXPECT_FALSE(a.remove_modifier(player, attr::kArmor, "probe:plate"));
    EXPECT_TRUE(a.remove_modifier(player, attr::kArmor, "minecraft:plate"));
    EXPECT_EQ(a.value(player, attr::kArmor), 0.0);
    // A modifier of the server's own: transient - on the wire, and not saved.
    a.add_modifier(player, attr::kMovementSpeed, entity::fixed_modifier(attr::kSprinting), false);
    EXPECT_EQ(a.value(player, attr::kMovementSpeed), 0.10000000149011612 * (1.0 + 0.30000001192092896));
    u32 all = 0, kept = 0;
    a.each_modifier(player, attr::kMovementSpeed, false, [&](std::string_view, double, u32) { ++all; });
    a.each_modifier(player, attr::kMovementSpeed, true, [&](std::string_view, double, u32) { ++kept; });
    EXPECT_EQ(all, 1u);
    EXPECT_EQ(kept, 0u);
}

// change_modifiers is removeModifier and addTransientModifier of each, one after the other - the order on the wire, the order
// they are summed in, what is left of the permanent ones -, and only the sum is made once.
TEST(Attributes, ManyModifiersAtOnceAreEachOneByOne) {
    std::mt19937 random(20261226);
    const auto any = [&](u32 n) { return static_cast<u32>(random() % n); };
    for (u32 round = 0; round < 200; ++round) {
        World w;
        const u32 one = w.make(et::kPlayer, true), all = w.make(et::kPlayer, true, {7, 10});
        Attributes& a = w.s.attrs;
        for (u32 k = 0, n = any(6); k < n; ++k) {  // what is there: some of it permanent, as a command leaves it
            const Modifier m = entity::make_modifier("a:m" + std::to_string(k), 0.1 * k, any(3));
            for (const u32 who : {one, all}) a.add_modifier(who, attr::kArmor, m, (k & 1) != 0);
        }
        std::vector<std::string> names;
        for (u32 k = 0, n = any(40); k < n; ++k) names.push_back("a:m" + std::to_string(any(30)));
        const std::vector<std::string_view> gone(names.begin(), names.end());
        std::vector<Modifier> come;
        for (u32 k = 0, n = any(60); k < n; ++k)
            come.push_back(entity::make_modifier("a:m" + std::to_string(any(50)), any(1000) * 0.001, any(3)));
        a.synced(one), a.synced(all);
        for (const std::string_view id : gone) a.remove_modifier(one, attr::kArmor, id);
        for (const Modifier& m : come) {
            a.remove_modifier(one, attr::kArmor, m.id());
            a.add_modifier(one, attr::kArmor, m, false);
        }
        a.change_modifiers(all, attr::kArmor, gone, come);
        ASSERT_EQ(bits(a.value(one, attr::kArmor)), bits(a.value(all, attr::kArmor))) << round;
        ASSERT_EQ(a.to_sync(one), a.to_sync(all)) << round;
        for (const bool permanent : {false, true}) {
            std::string said[2];
            for (const u32 k : {0u, 1u})
                a.each_modifier(k ? all : one, attr::kArmor, permanent, [&](std::string_view id, double amount, u32 op) {
                    said[k] += std::string(id) + "=" + std::to_string(amount) + "/" + std::to_string(op) + " ";
                });
            ASSERT_EQ(said[0], said[1]) << round;
        }
    }
}

// addOrUpdateTransientModifier compares objects: the same static again is nothing at all.
TEST(Attributes, AStaticModifierIsPutOnce) {
    World w;
    const u32 player = w.make(et::kPlayer, true);
    Attributes& a = w.s.attrs;
    a.add_or_update_transient(player, attr::kBlockInteractionRange, attr::kCreativeBlockRange);
    EXPECT_EQ(a.value(player, attr::kBlockInteractionRange), 5.0);
    EXPECT_EQ(a.to_sync(player), 1ull << attr::kBlockInteractionRange);
    a.synced(player);
    a.add_or_update_transient(player, attr::kBlockInteractionRange, attr::kCreativeBlockRange);
    EXPECT_EQ(a.to_sync(player), 0u);
    EXPECT_TRUE(a.remove_modifier(player, attr::kBlockInteractionRange, attr::kCreativeBlockRange.id));
    EXPECT_EQ(a.value(player, attr::kBlockInteractionRange), 4.5);
    // One of that id that somebody else put there gives way - and goes on being saved as it was.
    a.add_modifier(player, attr::kBlockInteractionRange,
                   entity::make_modifier(attr::kCreativeBlockRange.id, 10.0, attr::kAddValue), true);
    a.add_or_update_transient(player, attr::kBlockInteractionRange, attr::kCreativeBlockRange);
    EXPECT_EQ(a.value(player, attr::kBlockInteractionRange), 5.0);
    double saved = 0;
    a.each_modifier(player, attr::kBlockInteractionRange, true, [&](std::string_view, double amount, u32) { saved = amount; });
    EXPECT_EQ(saved, 10.0);
}

// AttributeInstance.apply puts a modifier into the map of its operation and takes none out: one
// id under two operations is summed twice, and named once. (1.875, then 1.25: a vanilla server's.)
TEST(Attributes, LoadingLeavesAModifierInTheMapItWasIn) {
    World w;
    const u32 pig = w.make(et::kPig);
    Attributes& a = w.s.attrs;
    const Modifier twice[] = {entity::make_modifier("probe:x", 0.25, attr::kAddValue),
                              entity::make_modifier("probe:x", 0.5, attr::kAddMultipliedBase)};
    a.apply(pig, attr::kArmor, 1.0, twice);
    EXPECT_EQ(a.value(pig, attr::kArmor), 1.875);
    double amount = 0;
    EXPECT_TRUE(a.modifier_value(pig, attr::kArmor, "probe:x", amount));
    EXPECT_EQ(amount, 0.5);
    u32 listed = 0;
    a.each_modifier(pig, attr::kArmor, true, [&](std::string_view, double, u32 op) {
        ++listed;
        EXPECT_EQ(op, attr::kAddMultipliedBase);
    });
    EXPECT_EQ(listed, 1u);
    EXPECT_TRUE(a.remove_modifier(pig, attr::kArmor, "probe:x"));
    EXPECT_EQ(a.value(pig, attr::kArmor), 1.25);  // the one nobody can name any more
    EXPECT_FALSE(a.remove_modifier(pig, attr::kArmor, "probe:x"));
    // An attribute a tag names twice: the later base, the modifiers of both. (7.5: vanilla's.)
    const u32 other = w.make(et::kPig, false, {1, 2});
    const Modifier first[] = {entity::make_modifier("probe:x", 2.0, attr::kAddValue)};
    const Modifier second[] = {entity::make_modifier("probe:y", 0.5, attr::kAddMultipliedTotal)};
    a.apply(other, attr::kArmor, 1.0, first);
    a.apply(other, attr::kArmor, 3.0, second);
    EXPECT_EQ(a.value(other, attr::kArmor), 7.5);
    // What says what the supplier says needs nothing of its own - and is dirty all the same.
    a.synced(other);
    a.apply(other, attr::kGravity, 0.08, {});
    EXPECT_EQ(a.instance(other, attr::kGravity), nullptr);
    EXPECT_EQ(a.to_sync(other), 1ull << attr::kGravity);
}

TEST(Attributes, TheSpawnBonusIsAModifierOnceItIsAskedFor) {
    World w;
    const u32 pig = w.make(et::kPig, false, {0x1234, 0x5678}), cow = w.make(et::kCow, false, {0x1234, 0x9999});
    Attributes& a = w.s.attrs;
    a.give_spawn_bonus(pig);
    a.give_spawn_bonus(cow);
    EXPECT_TRUE(a.implicit_bonus(pig));
    EXPECT_EQ(a.instance(pig, attr::kFollowRange), nullptr);
    EXPECT_EQ(a.touched(pig), 1ull << attr::kFollowRange);
    EXPECT_EQ(a.to_sync(pig), 0u);  // nobody is told how far a mob follows
    double amount = 0, other = 0;
    ASSERT_TRUE(a.modifier_value(pig, attr::kFollowRange, attr::kRandomSpawnBonus, amount));
    ASSERT_TRUE(a.modifier_value(cow, attr::kFollowRange, attr::kRandomSpawnBonus, other));
    EXPECT_NE(amount, other);  // each mob's own
    EXPECT_LT(std::fabs(amount), 0.11485000000000001);
    EXPECT_EQ(a.value(pig, attr::kFollowRange), 16.0 + 16.0 * amount);
    EXPECT_TRUE(a.has_modifier(pig, attr::kFollowRange, attr::kRandomSpawnBonus));
    u32 listed = 0;
    a.each_modifier(pig, attr::kFollowRange, true, [&](std::string_view id, double m, u32 op) {
        ++listed;
        EXPECT_EQ(id, attr::kRandomSpawnBonus);
        EXPECT_EQ(m, amount);
        EXPECT_EQ(op, attr::kAddMultipliedBase);
    });
    EXPECT_EQ(listed, 1u);
    // Again: "if (!followRange.hasModifier(RANDOM_SPAWN_BONUS_ID))".
    a.give_spawn_bonus(pig);
    EXPECT_TRUE(a.implicit_bonus(pig));
    // Whatever writes to the instance finds the modifier there, the same amount.
    a.set_base(pig, attr::kFollowRange, 20.0);
    EXPECT_FALSE(a.implicit_bonus(pig));
    EXPECT_EQ(a.value(pig, attr::kFollowRange), 20.0 + 20.0 * amount);
    EXPECT_TRUE(a.remove_modifier(pig, attr::kFollowRange, attr::kRandomSpawnBonus));
    EXPECT_EQ(a.value(pig, attr::kFollowRange), 20.0);
    // ...and taken off while it is no modifier yet: gone as well.
    EXPECT_TRUE(a.remove_modifier(cow, attr::kFollowRange, attr::kRandomSpawnBonus));
    EXPECT_FALSE(a.implicit_bonus(cow));
    EXPECT_EQ(a.value(cow, attr::kFollowRange), 16.0);
    // A player follows nobody.
    const u32 player = w.make(et::kPlayer, true);
    a.give_spawn_bonus(player);
    EXPECT_EQ(a.touched(player), 0u);
}

TEST(Attributes, TheSpawnBonusSaidBackIsTheBonusStill) {
    // What a mob saves of FOLLOW_RANGE loaded into it again (TypedEntityData.loadInto: a spawn egg's mob): the same base and
    // the same modifier, and nothing of its own to keep them in. Any other base, amount or modifier is one.
    World w;
    const u32 pig = w.make(et::kPig, false, {0x1234, 0x5678}), cow = w.make(et::kCow, false, {0x1234, 0x9999}),
              sheep = w.make(et::kSheep, false, {3, 4}), hen = w.make(et::kChicken, false, {5, 6});
    Attributes& a = w.s.attrs;
    double amount[4] = {};
    const u32 all[4] = {pig, cow, sheep, hen};
    for (u32 i = 0; i < 4; ++i) {
        a.give_spawn_bonus(all[i]);
        ASSERT_TRUE(a.modifier_value(all[i], attr::kFollowRange, attr::kRandomSpawnBonus, amount[i]));
    }
    const auto said = [](double by) {
        return std::vector<Modifier>{entity::make_modifier(attr::kRandomSpawnBonus, by, attr::kAddMultipliedBase)};
    };
    a.apply(pig, attr::kFollowRange, 16.0, said(amount[0]));
    EXPECT_TRUE(a.implicit_bonus(pig));
    EXPECT_EQ(a.instance(pig, attr::kFollowRange), nullptr);
    EXPECT_EQ(bits(a.value(pig, attr::kFollowRange)), bits(16.0 + 16.0 * amount[0]));
    // Another amount under its id: that one.
    a.apply(cow, attr::kFollowRange, 16.0, said(0.25));
    EXPECT_FALSE(a.implicit_bonus(cow));
    EXPECT_EQ(a.value(cow, attr::kFollowRange), 20.0);
    // Another base under it.
    a.apply(sheep, attr::kFollowRange, 32.0, said(amount[2]));
    EXPECT_FALSE(a.implicit_bonus(sheep));
    EXPECT_EQ(a.value(sheep, attr::kFollowRange), 32.0 + 32.0 * amount[2]);
    // A modifier of another id goes beside it, as vanilla's puts it over what is there: nothing is taken off.
    const Modifier more[] = {entity::make_modifier("probe:far", 4.0, attr::kAddValue)};
    a.apply(hen, attr::kFollowRange, 16.0, more);
    EXPECT_FALSE(a.implicit_bonus(hen));
    EXPECT_TRUE(a.has_modifier(hen, attr::kFollowRange, attr::kRandomSpawnBonus));
    EXPECT_EQ(a.value(hen, attr::kFollowRange), 20.0 + 20.0 * amount[3]);
}

TEST(Attributes, AreKeptAsTheyWere) {
    World w;
    const u32 pig = w.make(et::kPig, false, {0x1234, 0x5678});
    Attributes& a = w.s.attrs;
    a.give_spawn_bonus(pig);
    a.touch(pig, attr::kMovementSpeed);
    a.set_base(pig, attr::kGravity, 0.02);
    a.add_modifier(pig, attr::kMaxHealth, entity::make_modifier("probe:frail", -0.5, attr::kAddMultipliedTotal), true);
    a.add_modifier(pig, attr::kMaxHealth, entity::make_modifier("probe:b", 3.0, attr::kAddValue), true);
    a.add_modifier(pig, attr::kArmor, entity::fixed_modifier(attr::kSprinting), false);  // transient: not kept
    const double health = a.value(pig, attr::kMaxHealth), follow = a.value(pig, attr::kFollowRange);
    base::ByteBuf kept;
    a.save(pig, kept);

    World again;
    const u32 back = again.make(et::kPig, false, {0x1234, 0x5678});
    Attributes& b = again.s.attrs;
    proto::Reader r(kept.data, kept.len);
    ASSERT_TRUE(b.load(back, r));
    EXPECT_TRUE(r.done());
    EXPECT_EQ(b.touched(back), a.touched(pig));
    EXPECT_TRUE(b.implicit_bonus(back));
    EXPECT_EQ(b.value(back, attr::kGravity), 0.02);
    EXPECT_EQ(bits(b.value(back, attr::kMaxHealth)), bits(health));
    EXPECT_EQ(bits(b.value(back, attr::kFollowRange)), bits(follow));
    EXPECT_EQ(b.value(back, attr::kArmor), 0.0);
    EXPECT_FALSE(b.has_modifier(back, attr::kArmor, attr::kSprinting.id));
    std::vector<std::string> ids;
    b.each_modifier(back, attr::kMaxHealth, true, [&](std::string_view id, double, u32) { ids.emplace_back(id); });
    EXPECT_EQ(ids, (std::vector<std::string>{"probe:frail", "probe:b"}));
    // AttributeMap.apply: whatever was loaded is dirty, and whoever sees the entity is told.
    EXPECT_EQ(b.to_sync(back), b.touched(back) & attr::kSyncable);
    // The same bytes again.
    base::ByteBuf twice;
    b.save(back, twice);
    ASSERT_EQ(twice.len, kept.len);
    EXPECT_EQ(std::memcmp(twice.data, kept.data, kept.len), 0);

    // An entity nobody touched: three bytes, and nothing when they are read.
    const u32 plain = again.make(et::kCow, false, {5, 5});
    base::ByteBuf none;
    b.save(plain, none);
    EXPECT_EQ(none.len, 3u);
    proto::Reader rn(none.data, none.len);
    ASSERT_TRUE(b.load(plain, rn));
    EXPECT_EQ(b.touched(plain), 0u);

    // What is not this layout is refused, and leaves nothing behind.
    const u32 fresh = again.make(et::kPig, false, {6, 6});
    for (u32 cut = 0; cut < kept.len; ++cut) {
        proto::Reader part(kept.data, cut);
        EXPECT_FALSE(b.load(fresh, part)) << "cut at " << cut;
        EXPECT_EQ(b.touched(fresh), 0u) << "cut at " << cut;
    }
    std::vector<u8> bad(kept.data, kept.data + kept.len);
    bad[0] = 0x80;  // a flag nobody knows
    proto::Reader rb(bad.data(), bad.size());
    EXPECT_FALSE(b.load(fresh, rb));
}

TEST(Attributes, GoWithTheirEntity) {
    World w;
    const u32 ei = w.s.create(et::kPig, false, {1, 1}, 0, 0, 0, 0, 0, w.mv);
    const u32 slot = w.s.slot[ei];
    w.s.attrs.set_base(slot, attr::kGravity, 0.02);
    w.s.attrs.add_modifier(slot, attr::kArmor, entity::make_modifier("probe:x", 1.0, attr::kAddValue), true);
    w.s.destroy(ei, w.mv);
    EXPECT_FALSE(w.s.attrs.living(slot));
    w.s.clock_ms += entity::Store::kRestMs;
    // The slot is another entity's now: what it is by its type, and nothing more.
    const u32 next = w.s.create(et::kCow, false, {2, 2}, 0, 0, 0, 0, 0, w.mv);
    ASSERT_EQ(w.s.slot[next], slot);
    EXPECT_EQ(w.s.attrs.touched(slot), 0u);
    EXPECT_EQ(w.s.attrs.value(slot, attr::kGravity), 0.08);
    EXPECT_EQ(w.s.attrs.value(slot, attr::kArmor), 0.0);
    EXPECT_EQ(w.s.attrs.instance(slot, attr::kGravity), nullptr);
    // ...and an item's slot has none at all.
    w.s.destroy(next, w.mv);
    w.s.clock_ms += entity::Store::kRestMs;
    const u32 item = w.s.create(et::kItem, false, {3, 3}, 0, 0, 0, 0, 0, w.mv);
    ASSERT_EQ(w.s.slot[item], slot);
    EXPECT_FALSE(w.s.attrs.living(slot));
}
