// SPDX-License-Identifier: GPL-3.0-or-later
// What a container's loot table puts into it, against the jar: tests/unit/data/worldgen_loot.bin is
// LootTable.fill of every table of the type `chest` - and `archaeology`: what a brush brings out, a row of the
// generator like a container's - for a run of seeds (tools/mcgen/extract/WorldgenLoot.java,
// `WORLDGEN_GOLDEN=loot mcgen.py worldgen golden`, then its loot.bin copied here: `--emit` copies every file
// of the golden directory, as old as each is) - per seed a number made of the 27 slots as text. LOOT_TEXTS=<directory> in the
// environment writes the texts of this side to <directory>/loot.txt, as the script writes its own with WORLDGEN_TEXTS.
#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include "base/types.hpp"
#include "item/codec.hpp"
#include "item/stack.hpp"
#include "nbt/nbt.hpp"
#include "nbt/snbt.hpp"
#include "server/items/jar_loot.hpp"
#include "server/items/loot.hpp"
#include "server/items/loot_table.hpp"
#include "worldgen/random.hpp"

using item::ItemStack;

namespace {

constexpr unsigned char kGolden[] = {
#embed "data/worldgen_loot.bin"
};

struct In {
    const unsigned char* p = kGolden;
    const unsigned char* end = kGolden + sizeof kGolden;

    template <class T>
    T num() {
        EXPECT_LE(p + sizeof(T), end);
        const T v = load_le<T>(p);
        p += sizeof(T);
        return v;
    }
    std::string str() {
        const u32 n = num<u32>();
        std::string text(reinterpret_cast<const char*>(p), n);
        p += n;
        return text;
    }
};

// A stack as the tag ItemStack.CODEC writes, printed.
std::string text_of(const ItemStack& stack) {
    base::ByteBuf tag;
    nbt::Writer w(tag);
    w.root(nbt::kCompound);
    item::stack_to_nbt(stack, w);
    w.end_compound();
    nbt::Doc doc;
    EXPECT_EQ(doc.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
    std::string text;
    nbt::print_snbt(doc.root(), text);
    return text;
}

// The context of a container without a place, drawing from `random`.
template <class Random>
server::loot::Context context_of(Random& random) {
    static const ItemStack kNoTool;
    server::loot::Context ctx{
        world::kAir,
        &kNoTool,
        false,
        &random,
        [](void*, i32) { return world::kAir; },
        [](void* user) { return static_cast<Random*>(user)->next_float(); },
        [](void* user, u32 bound) { return static_cast<u32>(static_cast<Random*>(user)->next_int(static_cast<i32>(bound))); }};
    ctx.next_bool = [](void* user) { return static_cast<Random*>(user)->next_boolean(); };
    return ctx;
}

// The number the script makes of 27 slots.
u64 number_of(const ItemStack (&slots)[27], std::FILE* texts, const std::string& what) {
    u64 h = 0xcbf29ce484222325ull;
    for (u32 slot = 0; slot < 27; ++slot) {
        if (slots[slot].empty()) continue;
        const std::string line = std::to_string(slot) + ":" + text_of(slots[slot]) + "\n";
        for (const char c : line) h = (h ^ static_cast<u8>(c)) * 0x100000001b3ull;
        if (texts) std::fprintf(texts, "%s %s", what.c_str(), line.c_str());
    }
    return h;
}

// LootTable.fill of 27 empty slots, by the rows of a table...
template <class Random>
void fill_by_rows(const std::string& name, Random& random, ItemStack (&slots)[27]) {
    const i32 table = server::loot::chest_table(name);
    if (table >= 0) server::loot::fill(context_of(random), static_cast<u32>(table), slots, 27);
}
// ...and by the table as it is read while the server runs (server/items/loot_table.hpp).
template <class Random>
void fill_as_read(const std::string& name, Random& random, ItemStack (&slots)[27]) {
    const server::LootTable* const table = server::named_loot_table(nullptr, name);
    ASSERT_NE(table, nullptr) << name;
    server::LootLevel nowhere;
    nowhere.own.left = server::kWorkOfTheGame;  // (which no table of the jar's comes near)
    server::LootContext ctx{nowhere,
                            {&random, [](void* r, i32 bound) { return static_cast<Random*>(r)->next_int(bound); },
                             [](void* r) { return static_cast<Random*>(r)->next_float(); }},
                            [](void* r) { return static_cast<Random*>(r)->next_boolean(); }};
    server::fill_from(*table, ctx, slots, 27);
    EXPECT_FALSE(ctx.spent()) << name;
}

struct ByRows {
    static void fill(const std::string& name, auto& random, ItemStack (&slots)[27]) { fill_by_rows(name, random, slots); }
};
struct AsRead {
    static void fill(const std::string& name, auto& random, ItemStack (&slots)[27]) { fill_as_read(name, random, slots); }
};

template <class By>
class ChestLoot : public testing::Test {};
using Ways = testing::Types<ByRows, AsRead>;
TYPED_TEST_SUITE(ChestLoot, Ways);

TYPED_TEST(ChestLoot, AContainerIsFilledAsVanillaFillsIt) {
    item::load_defaults();
    const auto filled = [](const std::string& name, auto& random, std::FILE* texts, const std::string& what) {
        ItemStack slots[27];
        TypeParam::fill(name, random, slots);
        return number_of(slots, texts, what);
    };
    In in;
    ASSERT_EQ(std::string_view(reinterpret_cast<const char*>(in.p), 8), "LOOTCH02");
    in.p += 8;
    std::FILE* texts = nullptr;
    if (const char* dir = std::getenv("LOOT_TEXTS"); dir && *dir)
        texts = std::fopen((std::string(dir) + "/loot.txt").c_str(), "w");
    const u32 tables = in.num<u32>();
    u32 known = 0;
    while (!server::loot::chest_table_name(known).empty()) ++known;
    EXPECT_EQ(tables, known) << "the jar has other tables of containers than the generator made rows of";
    u32 wrong = 0;
    std::vector<std::string> names;
    for (u32 t = 0; t < tables; ++t) {
        const std::string name = in.str();
        names.push_back(name);
        const i32 table = server::loot::chest_table(name);
        EXPECT_GE(table, 0) << name;
        const u32 seeds = in.num<u32>();
        u32 wrong_here = 0;
        for (u32 k = 0; k < seeds; ++k) {
            const i64 seed = in.num<i64>();
            const u64 want = in.num<u64>();
            if (table < 0) continue;
            // LootContext.Builder.withOptionalRandomSeed: RandomSource.create(seed), a LegacyRandomSource.
            worldgen::LegacyRandom random(seed);
            wrong_here += filled(name, random, texts, name + " " + std::to_string(seed)) != want;
        }
        EXPECT_EQ(wrong_here, 0u) << name << ": of " << seeds << " seeds";
        wrong += wrong_here != 0;
    }
    // ---- without a seed: the world's sequence of the table's name, and on from where the last container left it
    const i64 world_seed = in.num<i64>();
    for (const std::string& name : names) {
        const i32 table = server::loot::chest_table(name);
        worldgen::XoroshiroRandom sequence(worldgen::sequence_seed(world_seed, name));
        for (u32 k = 0; k < 2; ++k) {
            const u64 want = in.num<u64>();
            if (table < 0) continue;
            const bool same = filled(name, sequence, texts, name + " sequence") == want;
            EXPECT_TRUE(same) << name << ": container " << k + 1 << " of the world's sequence";
            wrong += !same;
        }
    }
    if (texts) std::fclose(texts);
    EXPECT_EQ(wrong, 0u)
        << "tables that are not filled as the jar fills them (LOOT_TEXTS and WORLDGEN_TEXTS say how each side filled them)";
    EXPECT_EQ(in.p, in.end);
}

}  // namespace
