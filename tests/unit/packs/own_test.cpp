// SPDX-License-Identifier: GPL-3.0-or-later
// The jar's own data pack as the program has it (server/packs/own.hpp).
#include "server/packs/own.hpp"

#include <gtest/gtest.h>

#include <algorithm>

#include "proto/gen/current.hpp"
#include "server/packs/json.hpp"
#include "server/packs/kinds.hpp"

using namespace server::packs;

TEST(OwnPack, HasEveryFileUnderAFolderThatVanillaReads) {
    const OwnPack jar;
    usize files = 0;
    for (u32 k = 0; k < jar.kinds().size(); ++k) {
        const OwnKind& kind = jar.kinds()[k];
        EXPECT_EQ(jar.kind_of(kind.folder), k);
        std::string folder;
        EXPECT_TRUE(kind_of(std::string(kind.folder) + "/x" + std::string(kind.ending), &folder)) << kind.folder;
        EXPECT_EQ(folder, kind.folder);
        EXPECT_FALSE(kind.names.empty());
        EXPECT_TRUE(std::is_sorted(kind.names.begin(), kind.names.end())) << kind.folder;
        EXPECT_EQ(kind.rows, kind.folder == "structure");
        for (const OwnKind::Tag& tag : kind.tags) {
            ASSERT_LT(tag.kind, jar.kinds().size());
            const OwnKind& of = jar.kinds()[tag.kind];
            ASSERT_TRUE(tag.path.starts_with(std::string(of.folder) + "/")) << tag.path;
            const std::string name = "minecraft:" + std::string(tag.path.substr(of.folder.size() + 1));
            EXPECT_TRUE(std::binary_search(of.names.begin(), of.names.end(), name)) << tag.path;
        }
        for (u32 f = 0; f < kind.names.size(); ++f, ++files) {
            EXPECT_TRUE(kind.names[f].starts_with("minecraft:")) << kind.names[f];
            Json json;
            std::string why;
            if (kind.rows)
                EXPECT_TRUE(jar.text(k, f).empty());
            else
                EXPECT_TRUE(json.parse(jar.text(k, f), why)) << kind.folder << " " << kind.names[f] << ": " << why;
        }
    }
    EXPECT_GT(files, 9000u);
    EXPECT_EQ(jar.kind_of("function"), OwnPack::kNone);
    EXPECT_EQ(jar.kind_of("tags"), OwnPack::kNone);
}

// The numbers that the program has of the jar's entries are the places of their files.
TEST(OwnPack, ItsEntriesAreInTheOrderOfTheirNumbers) {
    const OwnPack jar;
    const auto same = [&](std::string_view folder, const auto& names) {
        const u32 kind = jar.kind_of(folder);
        ASSERT_NE(kind, OwnPack::kNone) << folder;
        EXPECT_TRUE(
            std::equal(std::begin(names), std::end(names), jar.kinds()[kind].names.begin(), jar.kinds()[kind].names.end()))
            << folder;
    };
    namespace reg = proto::reg;
    same("enchantment", reg::enchantment::kNames);
    same("damage_type", reg::damage_type::kNames);
    same("wolf_variant", reg::wolf_variant::kNames);
    same("painting_variant", reg::painting_variant::kNames);
    same("worldgen/biome", reg::worldgen_biome::kNames);
    same("dimension_type", reg::dimension_type::kNames);
}

// server/items/jar_loot.cpp asks the jar for four of the six registries of loot.
TEST(OwnPack, HasNoLootOfTheOthers) {
    OwnPack jar;
    for (const char* none : {"item_modifier", "slot_source"}) EXPECT_EQ(jar.kind_of(none), OwnPack::kNone) << none;
    // A kind is handed over whole, and stays when the pack is gone.
    const OwnFiles predicates = [&] {
        OwnPack another;
        return another.take(another.kind_of("predicate"));
    }();
    const u32 kind = jar.kind_of("predicate");
    ASSERT_EQ(predicates.all.size(), jar.kinds()[kind].names.size());
    for (u32 i = 0; i < predicates.all.size(); ++i) {
        EXPECT_EQ(predicates.all[i].name, jar.kinds()[kind].names[i]);
        EXPECT_EQ(predicates.all[i].text, jar.text(kind, i));
    }
}
