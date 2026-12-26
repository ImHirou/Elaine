// SPDX-License-Identifier: GPL-3.0-or-later
// pack.mcmeta (server/packs/metadata.hpp): the formats a pack is for as vanilla takes them and refuses them, its overlays, its
// filter, the features it asks for.
#include "server/packs/metadata.hpp"

#include <gtest/gtest.h>

#include "text/text.hpp"

using namespace server::packs;

namespace {

struct Read {
    bool is_one = false;
    Metadata said;
    std::vector<std::string> log;
};
Read read(std::string_view text) {
    Read r;
    r.is_one = read_metadata(text, r.said, r.log);
    return r;
}
// A pack whose section holds this beside its description.
Read pack(const std::string& more) { return read("{\"pack\":{\"description\":\"d\"" + (more.empty() ? "" : "," + more) + "}}"); }
bool said(const Read& r, std::string_view words) {
    for (const std::string& line : r.log)
        if (line.find(words) != std::string::npos) return true;
    return false;
}

}  // namespace

TEST(PackMetadata, ThisVersionsFormat) {
    EXPECT_EQ(current_format(), (Format{121, 0}));  // version.json of 26.3: "data_major" 121, "data_minor" 0
}

TEST(PackMetadata, TheFormatsOfAPack) {
    Read r = pack("\"min_format\":121,\"max_format\":121");
    ASSERT_TRUE(r.is_one && r.said.formats);
    EXPECT_EQ(r.said.formats->min, (Format{121, 0}));
    EXPECT_EQ(r.said.formats->max, (Format{121, kAnyMinor}));  // every minor one of it
    EXPECT_TRUE(r.said.formats->has(current_format()));
    r = pack("\"min_format\":[88,1],\"max_format\":[121,0]");
    ASSERT_TRUE(r.said.formats);
    EXPECT_EQ(r.said.formats->min, (Format{88, 1}));
    EXPECT_EQ(r.said.formats->max, (Format{121, 0}));
    r = pack("\"pack_format\":48");
    ASSERT_TRUE(r.said.formats);
    EXPECT_EQ(r.said.formats->max, (Format{48, 0}));
    r = pack("\"pack_format\":48,\"supported_formats\":{\"min_inclusive\":41,\"max_inclusive\":57}");
    ASSERT_TRUE(r.said.formats);
    EXPECT_EQ(r.said.formats->min, (Format{41, 0}));
    r = pack("\"pack_format\":48,\"supported_formats\":[41,81],\"min_format\":41,\"max_format\":121");
    ASSERT_TRUE(r.said.formats);
    EXPECT_EQ(r.said.formats->max, (Format{121, kAnyMinor}));
    EXPECT_TRUE(r.log.empty());
}

// PackFormat.IntermediaryFormat.validate: a pack that says this of itself is one all the same, for its description
// (FALLBACK_TYPE).
TEST(PackMetadata, FormatsThatVanillaRefuses) {
    const struct {
        const char *said, *words;
    } kWrong[] = {
        {"", "could not be parsed, missing format version information"},
        {"\"pack_format\":121",
         "declares support for version newer than 81, but is missing mandatory fields min_format and max_format"},
        {"\"min_format\":121", "must declare both min_format and max_format"},
        {"\"min_format\":122,\"max_format\":121", "min_format (122.0) is greater than max_format (121.*)"},
        {"\"min_format\":121,\"max_format\":121,\"supported_formats\":[41,81]",
         "key supported_formats is deprecated starting from pack format 82"},
        {"\"min_format\":121,\"max_format\":121,\"pack_format\":48",
         "declared support for versions 121 to 121 but declared main format is 48"},
        {"\"min_format\":48,\"max_format\":121", "require a supported_formats field. Add \"supported_formats\": [48, 81]"},
        {"\"min_format\":48,\"max_format\":121,\"supported_formats\":[41,81]", "(from 41) and min_format (48.0)"},
        {"\"min_format\":48,\"max_format\":121,\"supported_formats\":[48,60]", "(up to 60) and max_format (121.*)"},
        {"\"min_format\":48,\"max_format\":121,\"supported_formats\":[48,81]",
         "require a pack_format field. Add \"pack_format\": 48"},
        {"\"pack_format\":48,\"supported_formats\":[41,90]", "declares support for version newer than 81"},
        {"\"supported_formats\":[41,57]", "require a pack_format field"},
        {"\"pack_format\":10,\"supported_formats\":[10,57]", "minimum version of less than 15"},
        {"\"pack_format\":48,\"supported_formats\":[57,41]", "supported_formats"},
        {"\"min_format\":-1,\"max_format\":121", "min_format"},
        {"\"min_format\":[],\"max_format\":121", "min_format"},
        {"\"pack_format\":\"48\"", "pack_format"},
    };
    for (const auto& w : kWrong) {
        const Read r = pack(w.said);
        EXPECT_TRUE(r.is_one) << w.said;
        EXPECT_FALSE(r.said.formats) << w.said;
        EXPECT_TRUE(said(r, w.words)) << w.said << ": " << (r.log.empty() ? "" : r.log[0]);
        EXPECT_TRUE(said(r, "attempting fallback type")) << w.said;
    }
}

TEST(PackMetadata, WhatIsNoPack) {
    for (const char* wrong :
         {"", "{", "[]", "{\"pack\":{}}", "{\"pack\":{\"pack_format\":48}}", "{\"pack\":{\"pack_format\":48,\"description\":5}}",
          "{\"pack\":7}", "{\"pack\":{\"pack_format\":48,\"description\":\"d\"},\"overlays\":{}}",
          "{\"pack\":{\"pack_format\":48,\"description\":\"d\"},\"features\":{\"enabled\":[\"minecraft:nothing\"]}}"}) {
        const Read r = read(wrong);
        EXPECT_FALSE(r.is_one) << wrong;
        EXPECT_FALSE(r.log.empty()) << wrong;
    }
    // A section that is null is there, and is wrong (ResourceMetadata.getSection asks for JsonObject.get's null, not for
    // JsonNull).
    for (const char* section : {"features", "overlays"}) {
        const Read r = read("{\"pack\":{\"pack_format\":48,\"description\":\"d\"},\"" + std::string(section) + "\":null}");
        EXPECT_FALSE(r.is_one) << section;
        EXPECT_FALSE(r.log.empty()) << section;
    }
    Read none = read("{\"pack\":null}");
    EXPECT_FALSE(none.is_one || none.log.empty());
    // One that says nothing of a pack is none, and there is nothing more to say of it.
    none = read("{\"packs\":{}}");
    EXPECT_FALSE(none.is_one);
    EXPECT_TRUE(none.log.empty());
}

TEST(PackMetadata, FeaturesAndTheDescription) {
    const Read r = read(
        "{\"pack\":{\"min_format\":121,\"max_format\":121,\"description\":{\"text\":\"a\",\"extra\":[\"b\"]}},"
        "\"features\":{\"enabled\":[\"minecraft:minecart_improvements\",\"vanilla\"]}}");
    ASSERT_TRUE(r.is_one);
    EXPECT_EQ(r.said.features, (std::vector<std::string>{"minecraft:minecart_improvements", "minecraft:vanilla"}));
    EXPECT_EQ(missing_features(r.said.features), "minecraft:minecart_improvements");
    EXPECT_EQ(missing_features({"minecraft:vanilla"}), "");
    // (In the order of a HashSet, whatever the file's is.)
    EXPECT_EQ(missing_features({"minecraft:minecart_improvements", "minecraft:trade_rebalance", "minecraft:vanilla",
                                "minecraft:redstone_experiments"}),
              "minecraft:redstone_experiments, minecraft:trade_rebalance, minecraft:minecart_improvements");
    EXPECT_EQ(text::Text::encoded(r.said.description).plain(), "ab");
}

TEST(PackMetadata, TheOverlaysOfThisVersion) {
    const auto with = [](const std::string& entries) {
        return read("{\"pack\":{\"description\":\"d\",\"min_format\":121,\"max_format\":121},\"overlays\":{\"entries\":[" +
                    entries + "]}}");
    };
    Read r = with(
        "{\"directory\":\"old\",\"min_format\":88,\"max_format\":120},{\"directory\":\"now\",\"min_format\":121,\"max_format\":"
        "130},"
        "{\"directory\":\"too\",\"min_format\":[121,0],\"max_format\":[121,0]},{\"directory\":\"later\",\"min_format\":[121,1],"
        "\"max_format\":130}");
    ASSERT_TRUE(r.is_one) << r.log[0];
    EXPECT_EQ(r.said.overlays, (std::vector<std::string>{"now", "too"}));
    // One that is for an older version makes the older field a must for all of them.
    r = with("{\"directory\":\"a\",\"formats\":[48,81],\"min_format\":48,\"max_format\":130}");
    ASSERT_TRUE(r.is_one) << r.log[0];
    EXPECT_EQ(r.said.overlays, (std::vector<std::string>{"a"}));
    r = with("{\"directory\":\"a\",\"formats\":[48,57]},{\"directory\":\"b\",\"min_format\":121,\"max_format\":130}");
    EXPECT_FALSE(r.is_one);
    EXPECT_TRUE(said(r, "Overlay \"b\" missing required field formats"));
    // One that says nothing of formats is passed over; a folder that is none, or leaves the pack, makes it no pack.
    r = with("{\"directory\":\"a\"},{\"directory\":\"b\",\"min_format\":121,\"max_format\":130}");
    ASSERT_TRUE(r.is_one);
    EXPECT_EQ(r.said.overlays, (std::vector<std::string>{"b"}));
    EXPECT_TRUE(said(r, "Unknown or broken overlay entry a"));
    EXPECT_TRUE(with("{\"directory\":\".\",\"min_format\":121,\"max_format\":130}").is_one);  // (itself, laid over itself)
    for (const char* folder : {"..", "a/b", "", "a b"})
        EXPECT_FALSE(with("{\"directory\":\"" + std::string(folder) + "\",\"min_format\":121,\"max_format\":130}").is_one)
            << folder;
}

TEST(PackMetadata, AFilterAsksForSpaceAndPathApart) {
    Filter f;
    std::string why;
    ASSERT_TRUE(read_filter("{\"pack\":{}}", f, why));
    EXPECT_TRUE(f.blocks.empty());
    EXPECT_FALSE(f.blocks_file("minecraft", "function/a.mcfunction"));
    ASSERT_TRUE(
        read_filter("{\"filter\":{\"block\":[{\"namespace\":\"^minecraft$\",\"path\":\"^loot_table/"
                    "\"},{\"namespace\":\"foo\",\"path\":\"^function/x\"}]}}",
                    f, why))
        << why;
    EXPECT_TRUE(f.blocks_file("minecraft", "loot_table/a.json"));
    EXPECT_FALSE(f.blocks_file("minecraft2", "loot_table/a.json"));
    EXPECT_TRUE(f.blocks_file("minecraft", "function/x.mcfunction"));  // the one's namespace, the other's path
    EXPECT_FALSE(f.blocks_file("minecraft", "function/y.mcfunction"));
    ASSERT_TRUE(read_filter("{\"filter\":{\"block\":[{}]}}", f, why));
    EXPECT_TRUE(f.blocks_file("any", "thing"));
    EXPECT_FALSE(read_filter("{\"filter\":{\"block\":[{\"path\":\"(\"}]}}", f, why));
    EXPECT_FALSE(read_filter("{\"filter\":{}}", f, why));
}

TEST(PackMetadata, ANewPacksFile) {
    base::ByteBuf tag;
    text::Text::literal("mine").encode(tag);
    const std::string made = new_metadata({tag.data, tag.data + tag.len});
    EXPECT_EQ(made,
              "{\n"
              "  \"pack\": {\n"
              "    \"description\": \"mine\",\n"
              "    \"min_format\": 121,\n"
              "    \"max_format\": 121\n"
              "  }\n"
              "}");
    EXPECT_TRUE(read(made).said.formats);
}
