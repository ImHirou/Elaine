// SPDX-License-Identifier: GPL-3.0-or-later
// What a data pack leaves in the world's files, and what of it is there once the pack is gone (docs/conventions/data-packs.md,
// "What a pack leaves behind"): a stack loses what it does not know and keeps the rest, a chunk has plains for the biome, and a
// number that was given stands for nothing else ever after.
#include <cstring>

#include "base/buf.hpp"
#include "item/components.hpp"
#include "item/stack.hpp"
#include "nbt/snbt.hpp"
#include "numbers.hpp"
#include "proto/packets.hpp"
#include "server/packs/own.hpp"
#include "server/packs/start.hpp"
#include "server/save/world_info.hpp"
#include "world/chunk_io.hpp"
#include "worldgen/structure.hpp"

#include PROTO_GEN_ITEMS_HPP

using namespace pack_numbers;
using item::ItemStack;
using item::Verdict;
namespace comp = proto::gen::component;
namespace it = proto::gen::item;

namespace {

using Bytes = std::vector<u8>;

Bytes operator+(Bytes a, const Bytes& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}
Bytes vi(u32 v) {
    u8 buf[8];
    return {buf, proto::put_varint(buf, v)};
}
Bytes str(std::string_view s) { return vi(static_cast<u32>(s.size())) + Bytes(s.begin(), s.end()); }
struct Value {
    u32 type;
    Bytes bytes;
};
using Values = std::vector<Value>;
// ItemStack.OPTIONAL_UNTRUSTED_STREAM_CODEC, which is how a stack stands in a file: count, item, and a patch whose values have
// their lengths.
Bytes stack(u32 item, const Values& values) {
    Bytes out = vi(1) + vi(item) + vi(static_cast<u32>(values.size())) + vi(0);
    for (const Value& v : values) out = out + vi(v.type) + vi(static_cast<u32>(v.bytes.size())) + v.bytes;
    return out;
}
// ...and one that lies in another, whose values have none.
Bytes inner(u32 item, const Values& values) {
    Bytes out = vi(item) + vi(1) + vi(static_cast<u32>(values.size())) + vi(0);
    for (const Value& v : values) out = out + vi(v.type) + v.bytes;
    return out;
}
// ItemEnchantments: how many, and (enchantment, level) of each.
Bytes levels(std::initializer_list<std::pair<u32, u32>> of) {
    Bytes out = vi(static_cast<u32>(of.size()));
    for (const auto& [enchantment, level] : of) out = out + vi(enchantment) + vi(level);
    return out;
}
// BannerPatternLayers: how many, and (pattern + 1, colour) of each.
Bytes layers(std::initializer_list<u32> patterns) {
    Bytes out = vi(static_cast<u32>(patterns.size()));
    for (const u32 p : patterns) out = out + vi(p + 1) + vi(3);
    return out;
}
Bytes name(std::string_view text) {  // a text component, as the string tag it is
    return Bytes{8, 0, static_cast<u8>(text.size())} + Bytes(text.begin(), text.end());
}

// What a file says, read and written again. "": it is refused.
struct Again {
    Verdict verdict;
    Bytes written;  // into a file
    Bytes sent;     // ...and what a client is sent of its patch
};
Again again(const Bytes& file) {
    proto::Reader r(file.data(), file.size());
    ItemStack s;
    Again out{item::read_kept(r, s), {}, {}};
    if (out.verdict != Verdict::kOk) return out;
    EXPECT_TRUE(r.done());
    base::ByteBuf b;
    item::write_kept(b, s);
    out.written.assign(b.data, b.data + b.len);
    if (s.patch()) {
        const std::span<const u8> wire = item::patches().wire(s.patch());
        out.sent.assign(wire.begin(), wire.end());
    }
    return out;
}
Verdict from_a_client(const Bytes& sent) {
    proto::Reader r(sent.data(), sent.size());
    ItemStack s;
    return item::read_untrusted(r, s);
}

constexpr u32 kSharpness = reg::enchantment::kSharpness, kUnbreaking = reg::enchantment::kUnbreaking;
constexpr u32 kEnchantments = reg::enchantment::kCount, kPatterns = reg::banner_pattern::kCount,
              kMaterials = reg::trim_material::kCount, kInstruments = reg::instrument::kCount,
              kWolves = reg::wolf_variant::kCount, kBiomes = reg::worldgen_biome::kCount,
              kStructures = reg::worldgen_structure::kCount;
const Value kNamed{comp::kCustomName, name("mine")};

struct PackLeaves : PackNumbers {
    void SetUp() override {
        put("a",
            {"a/enchantment/first.json", "a/banner_pattern/first.json", "a/trim_material/first.json", "a/instrument/first.json",
             "a/wolf_variant/first.json", "a/worldgen/biome/first.json", "a/worldgen/structure/first.json"});
        put("b", {"b/enchantment/second.json", "b/banner_pattern/second.json", "b/worldgen/biome/second.json",
                  "b/worldgen/structure/second.json"});
        run({"a"});  // (which gives a's the lower numbers, for good)
    }
};

}  // namespace

// TagValueInput.read keeps what could be read ("error.partialValue()"): of the patch the components, of the enchantments and a
// banner's layers each by itself.
TEST_F(PackLeaves, AStackLosesWhatIsGoneAndKeepsTheRest) {
    const Bytes sword =
        stack(it::kDiamondSword,
              {{comp::kEnchantments, levels({{kSharpness, 3}, {kEnchantments, 2}, {kEnchantments + 1, 4}})}, kNamed});
    const Bytes banner = stack(it::kWhiteBanner, {{comp::kBannerPatterns, layers({5, kPatterns, kPatterns + 1, 6})}});
    const Bytes helmet = stack(it::kIronHelmet, {{comp::kTrim, vi(kMaterials + 1) + vi(1)}, kNamed});
    {
        const auto all = run({"a", "b"});
        for (const Bytes& s : {sword, banner, helmet}) {
            const Again same = again(s);
            ASSERT_EQ(same.verdict, Verdict::kOk);
            EXPECT_EQ(from_a_client(s), Verdict::kOk);
        }
    }
    {
        // What was behind a's has moved up, and is itself: in the file it keeps its number.
        const auto second = run({"b"});
        ASSERT_TRUE(reg::apart);
        Again s = again(sword);
        ASSERT_EQ(s.verdict, Verdict::kOk);
        EXPECT_EQ(s.sent, vi(2) + vi(0) + vi(comp::kCustomName) + kNamed.bytes + vi(comp::kEnchantments) +
                              levels({{kSharpness, 3}, {kEnchantments, 4}}));
        EXPECT_EQ(s.written,
                  stack(it::kDiamondSword, {kNamed, {comp::kEnchantments, levels({{kSharpness, 3}, {kEnchantments + 1, 4}})}}));
        EXPECT_EQ(again(s.written).written, s.written);
        s = again(banner);
        EXPECT_EQ(s.sent, vi(1) + vi(0) + vi(comp::kBannerPatterns) + layers({5, kPatterns, 6}));
        EXPECT_EQ(s.written, stack(it::kWhiteBanner, {{comp::kBannerPatterns, layers({5, kPatterns + 1, 6})}}));
        s = again(helmet);  // (a trim is its material and its pattern: without the one it is none)
        EXPECT_EQ(s.sent, vi(1) + vi(0) + vi(comp::kCustomName) + kNamed.bytes);
        // A client knows the numbers of this run and no others.
        EXPECT_EQ(from_a_client(stack(it::kDiamondSword, {{comp::kEnchantments, levels({{kEnchantments, 1}})}})), Verdict::kOk);
        EXPECT_EQ(from_a_client(sword), Verdict::kMalformed);
        EXPECT_EQ(from_a_client(banner), Verdict::kMalformed);
    }
    const auto none = run({});
    EXPECT_FALSE(reg::apart);  // (who is left has the number it has here)
    Again s = again(sword);
    EXPECT_EQ(s.written, stack(it::kDiamondSword, {kNamed, {comp::kEnchantments, levels({{kSharpness, 3}})}}));
    // One that had nothing else is as if it had never had any.
    s = again(stack(it::kDiamondSword, {{comp::kEnchantments, levels({{kEnchantments, 1}})}}));
    ASSERT_EQ(s.verdict, Verdict::kOk);
    EXPECT_EQ(s.written, stack(it::kDiamondSword, {}));
    // And what nobody was ever given a number of is in no file of this world.
    for (const Value& v : Values{{comp::kEnchantments, levels({{kEnchantments + 2, 1}})},
                                 {comp::kBannerPatterns, layers({kPatterns + 2})},
                                 {comp::kInstrument, vi(kInstruments + 2)},
                                 {comp::kWolfVariant, vi(kWolves + 1)}})
        EXPECT_EQ(again(stack(it::kStick, {v})).verdict, Verdict::kMalformed) << v.type;
}

TEST_F(PackLeaves, WhatIsOneThingIsGoneAsOne) {
    const auto none = run({});
    const Values gone{
        {comp::kInstrument, vi(kInstruments + 1)},
        {comp::kWolfVariant, vi(kWolves)},
        {comp::kProvidesTrimMaterial, vi(kMaterials + 1)},
        {comp::kTrim, vi(kMaterials + 1) + vi(1)},
        // A tag that a pack had, and a text with a stack in it that has the pack's enchantment: these are named where they stand.
        {comp::kProvidesBannerPatterns, vi(0) + str("a:mine")},
        {comp::kProvidesBannerPatterns, vi(2) + vi(kPatterns)},  // (a set of one is that one)
    };
    for (const Value& v : gone) {
        const Again s = again(stack(it::kStick, {v, kNamed}));
        ASSERT_EQ(s.verdict, Verdict::kOk) << v.type;
        EXPECT_EQ(s.written, stack(it::kStick, {kNamed})) << v.type;
    }
    // Of a list of patterns those are left that are there.
    const Again some = again(stack(it::kStick, {{comp::kProvidesBannerPatterns, vi(4) + vi(3) + vi(kPatterns) + vi(9)}}));
    EXPECT_EQ(some.written, stack(it::kStick, {{comp::kProvidesBannerPatterns, vi(3) + vi(3) + vi(9)}}));
}

// A stack in a stack has its components without a length each: what is gone is read to its end, and the next one is found.
TEST_F(PackLeaves, SoDoesAStackInAStack) {
    const Values had{
        {comp::kInstrument, vi(kInstruments + 1)}, kNamed, {comp::kEnchantments, levels({{kEnchantments, 1}, {kUnbreaking, 2}})}};
    const Bytes bundle = inner(it::kStick, had) + inner(it::kStone, {});
    const Bytes box = stack(it::kShulkerBox,
                            {{comp::kContainer, vi(2) + Bytes{1} + inner(it::kBundle, {{comp::kBundleContents, vi(2) + bundle}}) +
                                                    Bytes{1} + inner(it::kStick, had)}});
    {
        const auto all = run({"a", "b"});
        ASSERT_EQ(again(box).verdict, Verdict::kOk);
    }
    const auto none = run({});
    const Again s = again(box);
    ASSERT_EQ(s.verdict, Verdict::kOk);
    const Bytes stick = inner(it::kStick, {kNamed, {comp::kEnchantments, levels({{kUnbreaking, 2}})}});
    EXPECT_EQ(s.written,
              stack(it::kShulkerBox,
                    {{comp::kContainer, vi(2) + Bytes{1} +
                                            inner(it::kBundle, {{comp::kBundleContents, vi(2) + stick + inner(it::kStone, {})}}) +
                                            Bytes{1} + stick}}));
}

// ---------------------------------------------------------------------------- chunks

namespace {

constexpr world::Layout kLayout{-64, -4, 24, true};

// A chunk of stone and nothing, as a file has it.
Bytes chunk_bytes(world::Chunk& c) {
    base::ByteBuf out;
    world::encode_chunk(c, {}, out);
    return {out.data, out.data + out.len};
}
struct ReadChunk {
    world::LoadedChunk made;
    std::string err;
    bool ok;
    explicit ReadChunk(const Bytes& bytes) {
        world::EmptyGenerator gen(63, reg::worldgen_biome::kPlains);
        ok = world::load_chunk(bytes, 3, -7, kLayout, gen, made, err);
    }
    const world::Chunk& chunk() const { return made.chunk; }
};

}  // namespace

// PalettedContainerFactory: the default of a biome that is none is plains, for each entry of a section's palette by itself.
TEST_F(PackLeaves, AChunkHasPlainsWhereABiomeIsGone) {
    constexpr u16 kPlains = reg::worldgen_biome::kPlains, kDesert = reg::worldgen_biome::kDesert;
    Bytes file;
    {
        const auto all = run({"a", "b"});
        world::Chunk c;
        c.x = 3, c.z = -7, c.sections_count = 24, c.light_count = 26;
        for (u32 si = 0; si < 24; ++si) c.biome[si] = kPlains;
        c.biome[0] = kBiomes, c.biome[1] = kBiomes + 1;
        world::BiomeSection cells[world::kMaxSections];
        cells[2].count = 4;
        const u16 palette[] = {kBiomes, kDesert, kPlains, kBiomes + 1};
        std::copy(std::begin(palette), std::end(palette), cells[2].palette);
        for (u32 i = 0; i < 64; ++i) cells[2].index[i] = static_cast<u8>(i % 4);
        cells[3].count = 2, cells[3].palette[0] = kBiomes, cells[3].palette[1] = kPlains;
        for (u32 i = 0; i < 64; ++i) cells[3].index[i] = static_cast<u8>(i % 2);
        c.biomes = cells;
        world::StructureBox boxes[] = {
            {7, 0, 0xf0, 0xf0, 0, 5}, {kStructures, 1, 0xf0, 0xf0, 0, 9}, {kStructures + 1, 0, 0x10, 0x10, 3, 4}};
        c.structure_boxes = {sizeof boxes, reinterpret_cast<u8*>(boxes)}, c.boxes_known = true;
        file = chunk_bytes(c);
        const ReadChunk same(file);
        ASSERT_TRUE(same.ok) << same.err;
        EXPECT_FALSE(same.chunk().dirty);
        EXPECT_EQ(same.chunk().biome[1], kBiomes + 1);
        EXPECT_EQ(world::boxes_of(same.chunk()).size(), 3u);
    }
    {
        const auto second = run({"b"});
        const ReadChunk r(file);
        ASSERT_TRUE(r.ok) << r.err;
        const world::Chunk& c = r.chunk();
        EXPECT_TRUE(c.dirty);  // (so that it is forgotten there as well)
        EXPECT_EQ(c.biome[0], kPlains);
        EXPECT_EQ(c.biome[1], kBiomes);  // b's, which has moved up
        const world::BiomeSection& cells = c.biomes[2];
        EXPECT_EQ(cells.count, 3);  // (each once: what was a's and what was plains are one)
        for (u32 i = 0; i < 64; ++i)
            ASSERT_EQ(cells.palette[cells.index[i]], (std::array<u16, 4>{kPlains, kDesert, kPlains, kBiomes})[i % 4]) << i;
        EXPECT_EQ(c.biomes[3].count, 0);
        EXPECT_EQ(c.biome[3], kPlains);
        const auto boxes = world::boxes_of(c);
        ASSERT_EQ(boxes.size(), 2u);
        EXPECT_EQ(boxes[0].structure, 7);
        EXPECT_EQ(boxes[1], (world::StructureBox{kStructures, 0, 0x10, 0x10, 3, 4}));
        // Written, b's have the numbers they were given.
        const Bytes written = chunk_bytes(const_cast<world::Chunk&>(c));
        const auto all = run({"a", "b"});  // (upon the other: what is asked here is what stands in the file)
        const ReadChunk back(written);
        ASSERT_TRUE(back.ok) << back.err;
        EXPECT_FALSE(back.chunk().dirty);
        EXPECT_EQ(back.chunk().biome[0], kPlains);  // a is there again, and what was its is not
        EXPECT_EQ(back.chunk().biome[1], kBiomes + 1);
        EXPECT_EQ(world::boxes_of(back.chunk())[1].structure, kStructures + 1);
    }
    // A number that nobody was given is in no file of this world.
    const auto none = run({});
    Bytes broken = file;
    ReadChunk first(file);
    ASSERT_TRUE(first.ok);
    const Bytes low{static_cast<u8>(kBiomes), 0, 0}, high{static_cast<u8>(kBiomes + 2), 0, 0};
    const auto at = std::search(broken.begin(), broken.end(), low.begin(), low.end());
    ASSERT_NE(at, broken.end());
    std::copy(high.begin(), high.end(), at);
    EXPECT_FALSE(ReadChunk(broken).ok);
}

// A structure's number in a chunk is its place among worldgen's rows and in the registry: one and the same.
TEST(Registries, StructuresAndBiomesAreNumberedAsTheJarsFiles) {
    const OwnPack jar;
    const auto& structures = jar.kinds()[jar.kind_of("worldgen/structure")].names;
    ASSERT_EQ(structures.size(), worldgen::structure_count());
    for (u32 i = 0; i < structures.size(); ++i) EXPECT_EQ(structures[i], "minecraft:" + std::string(worldgen::structure_name(i)));
    // And of what a client is told the jar's order is that of its files. (Not of the dimensions, which no file of the jar's
    // says.)
    for (const reg::Registry& r : std::span(reg::registries, reg::kRegistries)) {
        const u32 kind = jar.kind_of(r.key.substr(10));
        if (!r.names || kind == OwnPack::kNone) continue;
        const auto& names = jar.kinds()[kind].names;
        ASSERT_EQ(names.size(), r.jar) << r.key;
        for (u32 i = 0; i < r.jar; ++i) EXPECT_EQ(names[i], r.names[i]) << r.key;
    }
}

// ---------------------------------------------------------------------------- world.json

// What the numbers mean is written down with the world, and read ahead of it; with a mistake in that no file of the world's can
// be read, and the server does not start.
TEST_F(PackLeaves, TheWorldKeepsWhatEachNumberIs) {
    run({"a", "b"});
    ASSERT_EQ(kept.of.size(), 7u);  // (of the registries of which a file has numbers)
    const std::string path = dir.path + "/world.json";
    server::Settings s;
    s.level_name = dir.path;
    const auto opened = [&](server::WorldInfo& world) {
        err.clear();
        return find_packs(s, world, err) && read_packs(world, nullptr, err);
    };
    {
        server::WorldInfo world;
        world.kept.numbers = kept;
        std::ofstream(path) << server::world_json(world, {}, world.kept);
    }
    {
        server::WorldInfo world;
        ASSERT_TRUE(opened(world)) << err;
        EXPECT_EQ(world.kept.numbers, kept);
        EXPECT_FALSE(world.once.numbered);
        // No pack is on, and what they left is known to be gone.
        EXPECT_EQ(reg::enchantment::count(), kEnchantments);
        EXPECT_TRUE(reg::in_a_file(reg::registries[reg::enchantment::kRegistry], kEnchantments + 1));
        EXPECT_EQ(server::world_json(world, {}, world.kept).find("\"b:second\"") == std::string::npos, false);
    }
    EXPECT_FALSE(reg::in_a_file(reg::registries[reg::enchantment::kRegistry], kEnchantments));  // (the program is itself again)
    {
        server::WorldInfo world;  // (a world that never had a pack says nothing of it)
        EXPECT_EQ(server::world_json(world, {}, world.kept).find("registries"), std::string::npos);
    }
    for (const char* text : {"[]", "{\"minecraft:enchantment\":[]}", "{\"minecraft:enchantment\":{\"names\":[]}}",
                             "{\"minecraft:enchantment\":{\"jar\":43}}", "{\"minecraft:enchantment\":{\"jar\":43,\"names\":[1]}}",
                             "{\"minecraft:enchantment\":{\"jar\":43,\"names\":[\"a:a\",\"a:a\"]}}",
                             "{\"minecraft:enchantment\":{\"jar\":-1,\"names\":[\"a:a\"]}}",
                             // Another version's: its numbers are not ours.
                             "{\"minecraft:enchantment\":{\"jar\":42,\"names\":[\"a:a\"]}}"}) {
        std::ofstream(path) << "{\"data_packs\":{\"enabled\":[],\"disabled\":[]},\"registries\":" << text << "}";
        server::WorldInfo world;
        EXPECT_FALSE(opened(world)) << text;
        EXPECT_NE(err.find("registries") != std::string::npos ? 0u : err.find("enchantment"), std::string::npos) << err;
    }
}
