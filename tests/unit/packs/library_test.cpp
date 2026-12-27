// SPDX-License-Identifier: GPL-3.0-or-later
// What the data packs hold, found by its name (server/packs/library.hpp).
#include "server/packs/library.hpp"

#include <gtest/gtest.h>

TEST(PackLibrary, AFunctionIsFoundByItsName) {
    server::packs::Library library;
    EXPECT_EQ(library.function("other:a"), nullptr);  // (of no pack, and there all the same)
    auto functions = std::make_shared<server::packs::Functions>();
    for (const char* id : {"minecraft:a", "minecraft:b/c", "other:a"}) functions->all.push_back({id, {}, {}});
    functions->tags.push_back({"minecraft:tick", {2}});
    library.functions = functions;
    ASSERT_NE(library.function("other:a"), nullptr);
    EXPECT_EQ(library.function("other:a"), &functions->all[2]);
    EXPECT_EQ(library.function("minecraft:b"), nullptr);
    EXPECT_EQ(library.function(""), nullptr);
    ASSERT_NE(library.function_tag("minecraft:tick"), nullptr);
    EXPECT_EQ(library.function_tag("minecraft:load"), nullptr);
    ASSERT_TRUE(library.loot);
    EXPECT_FALSE(library.loot->predicates.touched);
}

// A client is told of a part that is another object than it was: which library that was is what it is told by.
TEST(PackLibrary, KnowsWhichPartsAreOthers) {
    using namespace server::packs;
    Library first, second;
    first.version = 1, second.version = 2;
    EXPECT_EQ(parts_of(first, second), first.parts);
    second.tags = std::make_shared<const proto::Tags>(std::vector<proto::Tags::Registry>());
    second.parts = parts_of(first, second);
    EXPECT_EQ(second.parts, (Parts{2, 1, 1}));
    Library third;
    third.version = 3, third.tags = second.tags;
    third.parts = parts_of(second, third);
    EXPECT_EQ(third.parts, second.parts);
    Library fourth;  // the pack is off again
    fourth.version = 4;
    EXPECT_EQ(parts_of(third, fourth), (Parts{4, 1, 1}));
}
