// SPDX-License-Identifier: GPL-3.0-or-later
// What the data packs hold, found by its name (server/packs/library.hpp).
#include "server/packs/library.hpp"

#include <gtest/gtest.h>

TEST(PackLibrary, AFunctionIsFoundByItsName) {
    server::packs::Library library;
    for (const char* id : {"minecraft:a", "minecraft:b/c", "other:a"}) library.functions.push_back({id, {}, {}});
    library.function_tags.push_back({"minecraft:tick", {2}});
    ASSERT_NE(library.function("other:a"), nullptr);
    EXPECT_EQ(library.function("other:a"), &library.functions[2]);
    EXPECT_EQ(library.function("minecraft:b"), nullptr);
    EXPECT_EQ(library.function(""), nullptr);
    ASSERT_NE(library.function_tag("minecraft:tick"), nullptr);
    EXPECT_EQ(library.function_tag("minecraft:load"), nullptr);
    ASSERT_TRUE(library.loot);  // (of no pack, and there all the same)
    EXPECT_FALSE(library.loot->predicates.touched);
}
