// SPDX-License-Identifier: GPL-3.0-or-later
// Structure templates as files (server/templates.hpp): StructureTemplate.load and save, StructureTemplateManager's sources and
// what it keeps; where an entity of one comes to stand (worldgen/template.hpp); and the packet of a jigsaw block's button.
//
// The files are written out by hand, their entries in the order the jar's own files have them - a HashMap's. (All 1511 templates
// of the 26.3 jar were read and written again once, 2026-12-26: 1499 came out byte for byte, and of twelve one compound of a
// block entity has its entries in another order.)
#include <gtest/gtest.h>

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <thread>

#include "../nbt_bytes.hpp"
#include "../temp_dir.hpp"
#include "nbt/nbt.hpp"
#include "proto/packets.hpp"
#include "server/templates.hpp"
#include "server/tests/registry.hpp"
#include "world/block.hpp"
#include "world/region.hpp"
#include "world/ticks.hpp"
#include "worldgen/template.hpp"

using namespace nbt_bytes;
using server::Templates;
using worldgen::LooseTemplate;
using worldgen::Pos;
namespace blk = proto::gen::block;
namespace limits = server::template_limits;

namespace {

Bytes f64(double v) {
    u64 bits;
    std::memcpy(&bits, &v, sizeof bits);
    return be64(bits);
}
Bytes f32(float v) {
    u32 bits;
    std::memcpy(&bits, &v, sizeof bits);
    return be32(bits);
}
Bytes ints(std::string_view name, i32 x, i32 y, i32 z) {
    return l(name, 3, {be32(static_cast<u32>(x)), be32(static_cast<u32>(y)), be32(static_cast<u32>(z))});
}
Bytes block(i32 x, i32 y, i32 z, u32 state) { return compound({ints("pos", x, y, z), i("state", state)}); }
Bytes tagged(i32 x, i32 y, i32 z, u32 state, std::initializer_list<Bytes> nbt) {
    return compound({c("nbt", nbt), ints("pos", x, y, z), i("state", state)});
}
Bytes file(std::initializer_list<Bytes> entries) { return Bytes{10, 0, 0} + compound(entries); }
Bytes none(std::string_view name) { return l(name, 0, {}); }

bool load(const Bytes& bytes, LooseTemplate& out, std::string& why) {
    nbt::Doc doc;
    if (doc.parse(bytes, nbt::Form::kNamed, nbt::kTrusted) != nbt::Error::kNone) {
        why = "no tag";
        return false;
    }
    return server::read_template(doc.root(), out, why);
}
Bytes saved(const LooseTemplate& t) {
    base::ByteBuf out;
    server::write_template(t, out);
    return {out.data, out.data + out.len};
}
std::shared_ptr<LooseTemplate> of_one(u16 state) {
    auto t = std::make_shared<LooseTemplate>();
    t->size = {1, 1, 1};
    t->palettes = {{{{0, 0, 0}, state, -1}}};
    return t;
}
u16 state_of(const Templates::Ptr& t) {
    return t && !t->palettes.empty() && !t->palettes[0].empty() ? t->palettes[0][0].state : u16{0xFFFF};
}

void put_file(const std::string& path, const Bytes& raw) {
    std::filesystem::create_directories(std::filesystem::path(path).parent_path());
    std::vector<u8> gz;
    world::deflate_gzip(raw, gz);
    std::ofstream(path, std::ios::binary)
        .write(reinterpret_cast<const char*>(gz.data()), static_cast<std::streamsize>(gz.size()));
}

// A chest with a stone in it, a torch and a stone, a cow: in the order vanilla saves them in.
const Bytes kHouse = file(
    {ints("size", 2, 3, 1),
     l("entities", 10,
       {compound(
           {c("nbt", {s("id", "minecraft:cow")}), ints("blockPos", 1, 0, 0), l("pos", 6, {f64(1.5), f64(0.0), f64(0.25)})})}),
     l("blocks", 10, {block(1, 0, 0, 0), block(0, 1, 0, 0), block(0, 2, 0, 1), tagged(0, 0, 0, 2, {s("id", "minecraft:chest")})}),
     l("palette", 10,
       {compound({s("id", "minecraft:stone")}), compound({s("id", "minecraft:torch")}),
        compound({s("id", "minecraft:chest"),
                  c("properties", {s("waterlogged", "false"), s("facing", "east"), s("type", "single")})})}),
     i("DataVersion", proto::gen::kWorldVersion)});

}  // namespace

TEST(Templates, AFileIsReadAndWrittenAgainAsItWas) {
    LooseTemplate t;
    std::string why;
    ASSERT_TRUE(load(kHouse, t, why)) << why;
    EXPECT_EQ(t.size, (Pos{2, 3, 1}));
    EXPECT_EQ(t.author, "?");  // (StructureTemplate's constructor: no file says who made it)
    ASSERT_EQ(t.palettes.size(), 1u);
    ASSERT_EQ(t.palettes[0].size(), 4u);
    EXPECT_EQ(t.palettes[0][0].at, (Pos{1, 0, 0}));
    EXPECT_EQ(t.palettes[0][0].state, blk::kStone);
    EXPECT_EQ(t.palettes[0][2].state, blk::kTorch);
    const LooseTemplate::Block& chest = t.palettes[0][3];
    EXPECT_EQ(world::block_of(chest.state), world::block_of(blk::kChest));
    EXPECT_NE(chest.state, blk::kChest);  // (it faces east)
    ASSERT_EQ(chest.tag, 0);
    EXPECT_EQ(t.tags[0], root(10, compound({s("id", "minecraft:chest")})));
    ASSERT_EQ(t.entities.size(), 1u);
    EXPECT_EQ(t.entities[0].x, 1.5);
    EXPECT_EQ(t.entities[0].block, (Pos{1, 0, 0}));

    // Its bytes again.
    EXPECT_EQ(saved(t), kHouse);
}

// buildInfoList: whole blocks, the rest, those with a tag; each from below, by x, then by z.
TEST(Templates, BlocksAreKeptInVanillasOrder) {
    LooseTemplate t;
    std::string why;
    ASSERT_TRUE(load(file({ints("size", 2, 2, 2),
                           l("blocks", 10,
                             {tagged(0, 0, 0, 0, {}), block(1, 1, 0, 1), block(0, 1, 1, 0), block(1, 0, 1, 1), block(1, 0, 0, 0),
                              block(0, 0, 1, 0), block(0, 1, 0, 2)}),
                           l("palette", 10,
                             {compound({s("id", "minecraft:stone")}), compound({s("id", "minecraft:torch")}),
                              compound({s("id", "minecraft:shulker_box")})}),
                           none("entities")}),
                     t, why))
        << why;
    std::vector<Pos> order;
    for (const auto& b : t.palettes[0]) order.push_back(b.at);
    // (A shulker box is a whole block whose shape is dynamic: it is none of the whole ones.)
    EXPECT_EQ(order, (std::vector<Pos>{{0, 0, 1}, {1, 0, 0}, {0, 1, 1}, {1, 0, 1}, {0, 1, 0}, {1, 1, 0}, {0, 0, 0}}));
}

// Several palettes: each block is in all of them, and is drawn with the one that is drawn. SimplePalette numbers the first's.
TEST(Templates, SeveralPalettesStayInStep) {
    const auto palette = [](std::string_view a, std::string_view b) {
        return list(10, {compound({s("id", a)}), compound({s("id", b)})});
    };
    const Bytes ship =
        file({ints("size", 1, 2, 1), none("entities"), l("blocks", 10, {block(0, 0, 0, 0), block(0, 1, 0, 1)}),
              l("palettes", 9, {palette("minecraft:oak_planks", "minecraft:stone"), palette("minecraft:dirt", "minecraft:sand")}),
              i("DataVersion", proto::gen::kWorldVersion)});
    LooseTemplate t;
    std::string why;
    ASSERT_TRUE(load(ship, t, why)) << why;
    ASSERT_EQ(t.palettes.size(), 2u);
    EXPECT_EQ(t.palettes[1][0].state, blk::kDirt);
    EXPECT_EQ(t.palettes[1][1].state, blk::kSand);
    EXPECT_EQ(saved(t), ship);
    // An empty list of them is a template without any, which nothing is placed of: not one of one palette.
    ASSERT_TRUE(load(file({none("palettes"), l("blocks", 10, {block(0, 0, 0, 0)})}), t, why)) << why;
    EXPECT_TRUE(t.palettes.empty());
}

// Before 5006 a block state was {Name, Properties}: nearly every file there is.
TEST(Templates, AnOlderFileHasItsBlocks) {
    const auto of = [](u32 version, std::string_view id, std::string_view properties) {
        LooseTemplate t;
        std::string why;
        EXPECT_TRUE(load(file({ints("size", 1, 1, 1), l("blocks", 10, {block(0, 0, 0, 0)}),
                               l("palette", 10, {compound({s(id, "minecraft:oak_log"), c(properties, {s("axis", "x")})})}),
                               i("DataVersion", version)}),
                         t, why))
            << why;
        return t.palettes.at(0).at(0).state;
    };
    const u16 lies = of(5006, "id", "properties");
    EXPECT_EQ(world::block_of(lies), world::block_of(blk::kOakLog));
    EXPECT_NE(lies, blk::kOakLog);
    EXPECT_EQ(of(3465, "Name", "Properties"), lies);
    EXPECT_EQ(of(3465, "id", "properties"), lies);  // (brought up to date, and its number left)
    EXPECT_EQ(of(5023, "Name", "Properties"), world::kAir);
}

// What a file says is any of it: vanilla's getters make the best of it, and what has no end there has one here.
TEST(Templates, AStrangersFileComesToAnEnd) {
    LooseTemplate t;
    std::string why;
    ASSERT_TRUE(load(file({}), t, why));
    EXPECT_EQ(t.size, (Pos{0, 0, 0}));
    ASSERT_EQ(t.palettes.size(), 1u);
    EXPECT_TRUE(t.palettes[0].empty());
    // A state there is not, a number that is none, an array where a list is asked for, a block that is none.
    ASSERT_TRUE(load(file({l("size", 8, {str("wide")}),
                           l("blocks", 10,
                             {block(0, 0, 0, 7), block(1, 0, 0, static_cast<u32>(-1)), block(2, 0, 0, 0),
                              compound({entry(11, "pos", be32(3) + be32(9) + be32(9) + be32(9)), s("state", "x")})}),
                           l("palette", 10, {compound({s("id", "nobody:knows")})})}),
                     t, why))
        << why;
    EXPECT_EQ(t.size, (Pos{0, 0, 0}));
    ASSERT_EQ(t.palettes[0].size(), 4u);
    for (const auto& b : t.palettes[0]) EXPECT_EQ(b.state, world::kAir);
    EXPECT_EQ(t.palettes[0][0].at, (Pos{0, 0, 0}));  // (twice: the last is at nought as well)
    EXPECT_EQ(t.palettes[0][1].at, (Pos{0, 0, 0}));

    for (const i32 far : {std::numeric_limits<i32>::max(), std::numeric_limits<i32>::min(), limits::kSide, -limits::kSide - 1}) {
        EXPECT_FALSE(load(file({l("blocks", 10, {block(far, 0, 0, 0)})}), t, why));
        EXPECT_EQ(why, "a block of it is too far from its corner");
    }
    const i32 most = limits::kSide - 1;
    EXPECT_TRUE(load(file({l("blocks", 10, {block(most, 0, 0, 0)})}), t, why));
    EXPECT_FALSE(
        load(file({l("blocks", 10, {block(most, most, most, 0), block(-most, -most, -most, 0)})}), t, why));  // (a box of 2^30)
    EXPECT_EQ(why, "it is larger than this server places at once");
    // A block in each of two million palettes: a file of a few megabytes, and vanilla's memory.
    Bytes palettes = Bytes{9} + str("palettes") + Bytes{9} + be32(1u << 21);
    palettes.insert(palettes.end(), usize{5} << 21, u8{0});
    EXPECT_FALSE(load(file({l("blocks", 10, {block(0, 0, 0, 0), block(1, 0, 0, 0), block(2, 0, 0, 0)}), palettes}), t, why));
    // An entity that is nowhere is left out.
    const auto entity = [](double x) {
        return compound({c("nbt", {s("id", "minecraft:cow")}), l("pos", 6, {f64(x), f64(0.0), f64(0.0)})});
    };
    ASSERT_TRUE(load(file({l("entities", 10, {entity(1e300), entity(std::nan("")), entity(3.5), compound({})})}), t, why));
    ASSERT_EQ(t.entities.size(), 1u);
    EXPECT_EQ(t.entities[0].x, 3.5);
}

// placeEntities: its place and its angle turned with the template, its UUID gone, the block it hangs at only where it had one.
TEST(Templates, AnEntityIsTurnedWithItsTemplate) {
    LooseTemplate::Entity e;
    e.x = 1.25, e.y = 2.0, e.z = 0.5;
    e.block = {1, 2, 0};
    e.tag = root(10, compound({s("id", "minecraft:cow"), l("Rotation", 5, {f32(10.0f), f32(20.0f)}),
                               entry(11, "UUID", be32(4) + be64(1) + be64(2)), l("Pos", 6, {f64(500.0), f64(1.0), f64(2.0)}),
                               l("Passengers", 10, {compound({s("id", "minecraft:chicken")})})}));
    base::ByteBuf tag;
    Pos in{0, 0, 0};
    double at[3];
    ASSERT_TRUE(
        worldgen::template_entity_tag(e, {100, 60, -20}, worldgen::kMirrorNone, worldgen::kClockwise90, {0, 0, 0}, tag, in, at));
    // transform(Vec3): x = 1 - z, z = x
    EXPECT_EQ(at[0], 100.5);
    EXPECT_EQ(at[1], 62.0);
    EXPECT_EQ(at[2], -18.75);
    EXPECT_EQ(in, (Pos{100, 62, -19}));
    nbt::Doc doc;
    ASSERT_EQ(doc.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
    EXPECT_EQ(doc.root().size(), 3u);
    EXPECT_EQ(doc.root().get("id").str(), "minecraft:cow");
    EXPECT_FALSE(doc.root().get("UUID"));
    EXPECT_FALSE(doc.root().get("Passengers"));  // ("entity.load(input)", which reads nobody else)
    EXPECT_FALSE(doc.root().get("block_pos"));
    EXPECT_EQ((*doc.root().get("Rotation").elements().begin()).as_float(), 100.0f);
    // No angle at all is none; and a tag that is none makes nobody.
    e.tag = root(10, compound({l("Rotation", 5, {f32(std::numeric_limits<float>::infinity()), f32(std::nanf(""))}),
                               ints("block_pos", 7, 7, 7)}));
    tag.clear();
    ASSERT_TRUE(
        worldgen::template_entity_tag(e, {0, 0, 0}, worldgen::kMirrorNone, worldgen::kRotationNone, {0, 0, 0}, tag, in, at));
    ASSERT_EQ(doc.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
    for (const nbt::Tag v : doc.root().get("Rotation").elements()) EXPECT_EQ(v.as_float(), 0.0f);
    EXPECT_TRUE(doc.root().get("block_pos"));
    e.tag = {1, 2};
    EXPECT_FALSE(worldgen::template_entity_tag(e, {0, 0, 0}, 0, 0, {0, 0, 0}, tag, in, at));
}

// FileUtil.decomposePath, isPathPartPortable: no name leads out of the folder, and none is a device of another system's.
TEST(Templates, ANameIsAFileOfTheFolderOrNone) {
    std::string path, why;
    ASSERT_TRUE(Templates::file_of("w", "minecraft:house/small.v2", path, why));
    EXPECT_EQ(path, "w/generated/minecraft/structure/house/small.v2.nbt");
    ASSERT_TRUE(Templates::file_of("w", "a_pack:comet/console", path, why));
    EXPECT_EQ(path, "w/generated/a_pack/structure/comet/console.nbt");
    for (const char* bad : {"minecraft:../../../secret", "minecraft:a/../b", "minecraft:a//b", "minecraft:/etc", "..:x",
                            "minecraft:./x", "minecraft:A", "minecraft:x y"})
        EXPECT_FALSE(Templates::file_of("w", bad, path, why)) << bad;
    for (const char* bad : {"minecraft:con", "minecraft:aux.old", "minecraft:lpt1/x", "minecraft:x/com9", "minecraft:dots./x"}) {
        EXPECT_FALSE(Templates::file_of("w", bad, path, why)) << bad;
        EXPECT_NE(why.find("is not portable"), std::string::npos) << why;
    }
    for (const char* good : {"minecraft:com", "minecraft:com0", "minecraft:lpt10", "minecraft:confetti"}) {
        // (The ending makes "com" a "com.nbt", which is one of those names; and "com0", "lpt10" are no device.)
        EXPECT_EQ(Templates::file_of("w", good, path, why), std::string_view(good) != "minecraft:com") << good;
    }
}

TEST(Templates, TheWorldsOwnComeBeforeThePacksAndTheJars) {
    struct Pack final : Templates::Packs {
        Has read(std::string_view id, std::vector<u8>& gzipped, std::string&) const override {
            ++asked;
            if (id == "minecraft:igloo/middle") return Has::kBlocked;
            if (id != "minecraft:igloo/top" && id != "pack:hut") return Has::kNone;
            world::deflate_gzip(saved(*of_one(blk::kDirt)), gzipped);
            return Has::kOne;
        }
        u64 length(std::string_view id) const override { return id == "pack:hut" ? Templates::kLong + 1 : 0; }
        bool took_away(std::string_view id) const override { return id == "minecraft:igloo/middle"; }
        void each(const std::function<void(std::string_view)>& fn) const override { fn("pack:hut"), fn("minecraft:igloo/top"); }
        mutable u32 asked = 0;
    };
    TempDir dir;
    Templates all;
    all.open(dir.path, true);
    const Templates::Ptr jars = all.get("minecraft:igloo/top");
    ASSERT_TRUE(jars);
    EXPECT_EQ(jars->size, (Pos{7, 5, 8}));
    EXPECT_EQ(all.get("minecraft:igloo/top"), jars);  // in memory
    EXPECT_FALSE(all.get("minecraft:igloo/attic"));
    EXPECT_FALSE(all.get("other:igloo/top"));

    const auto pack = std::make_shared<Pack>();
    all.set_packs(pack);
    EXPECT_EQ(state_of(all.get("minecraft:igloo/top")), blk::kDirt);
    EXPECT_TRUE(all.takes_long("pack:hut"));
    EXPECT_EQ(state_of(all.get("pack:hut")), blk::kDirt);
    EXPECT_FALSE(all.takes_long("pack:hut"));
    EXPECT_FALSE(all.get("minecraft:igloo/middle"));  // (its filter has taken the jar's away)
    EXPECT_TRUE(all.get("minecraft:igloo/bottom"));
    const u32 asked = pack->asked;
    EXPECT_FALSE(all.get("minecraft:igloo/middle"));
    EXPECT_EQ(pack->asked, asked);  // that there is none is remembered

    put_file(dir.path + "/generated/minecraft/structure/igloo/top.nbt", saved(*of_one(blk::kSand)));
    EXPECT_EQ(state_of(all.get("minecraft:igloo/top")), blk::kDirt);  // "structureRepository": what was found stays
    all.remove("minecraft:igloo/top");
    EXPECT_EQ(state_of(all.get("minecraft:igloo/top")), blk::kSand);
    // A file that is none is said and passed over.
    std::ofstream(dir.path + "/generated/minecraft/structure/broken.nbt") << "hello";
    put_file(dir.path + "/generated/pack/structure/hut.nbt", Bytes{1, 0, 0, 5});
    all.clear();
    EXPECT_FALSE(all.get("minecraft:broken"));
    EXPECT_EQ(state_of(all.get("pack:hut")), blk::kDirt);

    // listTemplates: each once, the world's first; what is no name is none.
    put_file(dir.path + "/generated/minecraft/structure/No Name.nbt", Bytes{});
    std::ofstream(dir.path + "/generated/minecraft/structure/readme.txt") << "x";
    const std::vector<std::string> names = all.list();
    EXPECT_EQ(std::ranges::count(names, "minecraft:igloo/top"), 1);
    EXPECT_EQ(std::ranges::count(names, "pack:hut"), 1);
    EXPECT_EQ(std::ranges::count(names, "minecraft:igloo/bottom"), 1);
    EXPECT_EQ(std::ranges::count(names, "minecraft:igloo/middle"), 0);  // (a filter has it)
    EXPECT_LT(std::ranges::find(names, "minecraft:broken"), std::ranges::find(names, "minecraft:igloo/bottom"));
    EXPECT_EQ(std::ranges::count_if(names, [](const std::string& n) { return n.contains("ame") && n.contains("No"); }), 0);
}

TEST(Templates, WhatIsSavedIsThereAndOnlyTheLast) {
    TempDir dir;
    Templates all;
    all.open(dir.path, true);
    std::string why;
    const std::string path = dir.path + "/generated/minecraft/structure/house.nbt";
    ASSERT_TRUE(all.put("minecraft:house", of_one(blk::kStone)));
    EXPECT_FALSE(std::filesystem::exists(path));  // (a signal saves it in memory alone)
    all.remove("minecraft:house");
    EXPECT_FALSE(all.get("minecraft:house"));

    // Two of one name on their way at once, the later done first: the earlier does not take its place.
    ASSERT_TRUE(all.put("minecraft:house", of_one(blk::kStone)));
    const u64 first = all.begin_save("minecraft:house", all.get("minecraft:house"));
    all.put("minecraft:house", of_one(blk::kDirt));
    const u64 second = all.begin_save("minecraft:house", all.get("minecraft:house"));
    all.remove("minecraft:house");
    EXPECT_EQ(state_of(all.get("minecraft:house")), blk::kDirt);  // forgotten before it was on the disk: it is found all the same
    EXPECT_TRUE(all.save("minecraft:house", second, why)) << why;
    EXPECT_TRUE(all.save("minecraft:house", first, why)) << why;
    all.clear();
    EXPECT_EQ(state_of(all.get("minecraft:house")), blk::kDirt);
    u32 files = 0;
    for (const auto& f : std::filesystem::directory_iterator(dir.path + "/generated/minecraft/structure"))
        files += f.is_regular_file();
    EXPECT_EQ(files, 1u);  // nothing is left lying beside it

    // What cannot be written says so, and stays in memory.
    ASSERT_TRUE(all.put("minecraft:con", of_one(blk::kStone)));
    EXPECT_FALSE(all.save("minecraft:con", all.begin_save("minecraft:con", all.get("minecraft:con")), why));
    EXPECT_NE(why.find("not portable"), std::string::npos);
    EXPECT_EQ(state_of(all.get("minecraft:con")), blk::kStone);
    all.open(dir.path, false);  // a world that is only read
    ASSERT_TRUE(all.put("minecraft:hut", of_one(blk::kStone)));
    EXPECT_FALSE(all.save("minecraft:hut", all.begin_save("minecraft:hut", all.get("minecraft:hut")), why));
    EXPECT_FALSE(std::filesystem::exists(dir.path + "/generated/minecraft/structure/hut.nbt"));
    // A world that is not kept has it for as long as it runs.
    Templates loose;
    loose.open("", true);
    ASSERT_TRUE(loose.put("minecraft:hut", of_one(blk::kStone)));
    EXPECT_TRUE(loose.save("minecraft:hut", loose.begin_save("minecraft:hut", loose.get("minecraft:hut")), why));
    EXPECT_EQ(state_of(loose.get("minecraft:hut")), blk::kStone);
}

// TemplateSource.readStructure: DataFixTypes.STRUCTURE.updateToCurrentVersion, whatever of an older version it is.
TEST(Templates, AnOlderFileIsBroughtUpToThisVersion) {
    TempDir dir;
    Templates all;
    all.open(dir.path, true);
    const Bytes stick = compound({s("id", "minecraft:stick"), entry(1, "Count", {5}), entry(1, "Slot", {3})});
    put_file(dir.path + "/generated/minecraft/structure/old.nbt",
             file({i("DataVersion", 3465), ints("size", 1, 1, 1),
                   l("palette", 10,
                     {compound({s("Name", "minecraft:chest"),
                                c("Properties", {s("facing", "east"), s("type", "single"), s("waterlogged", "false")})})}),
                   l("blocks", 10, {tagged(0, 0, 0, 0, {s("id", "minecraft:chest"), l("Items", 10, {stick})})})}));
    const Templates::Ptr t = all.get("minecraft:old");
    ASSERT_TRUE(t);
    ASSERT_EQ(t->palettes.at(0).size(), 1u);
    const LooseTemplate::Block& chest = t->palettes[0][0];
    EXPECT_EQ(world::block_of(chest.state), world::block_of(blk::kChest));
    ASSERT_NE(chest.tag, -1);
    nbt::Doc doc;
    ASSERT_EQ(doc.parse(t->tags.at(static_cast<usize>(chest.tag)), nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
    const nbt::Tag item = *doc.root().get("Items").elements().begin();
    EXPECT_EQ(item.get("count").type, nbt::kInt);
    EXPECT_EQ(item.get("count").as_int(), 5);
    EXPECT_FALSE(item.get("Count"));
}

// What takes more of a tick than it has: a file of some size, that nobody has read yet.
TEST(Templates, WhichOnesTakeLongToRead) {
    TempDir dir;
    Templates all;
    all.open(dir.path, true);
    Bytes noise(8192);
    u32 x = 1;
    for (u8& b : noise) b = static_cast<u8>((x = x * 1664525 + 1013904223) >> 24);
    auto t = of_one(blk::kStone);
    t->palettes[0][0].tag = 0;
    t->tags.push_back(root(10, compound({entry(7, "x", be32(static_cast<u32>(noise.size())) + noise)})));
    put_file(dir.path + "/generated/minecraft/structure/big.nbt", saved(*t));
    put_file(dir.path + "/generated/minecraft/structure/small.nbt", saved(*of_one(blk::kStone)));
    EXPECT_TRUE(all.takes_long("minecraft:big"));
    EXPECT_FALSE(all.takes_long("minecraft:small"));
    EXPECT_FALSE(all.takes_long("minecraft:igloo/top"));
    EXPECT_FALSE(all.takes_long("minecraft:none"));
    ASSERT_TRUE(all.get("minecraft:big"));
    EXPECT_FALSE(all.takes_long("minecraft:big"));  // in memory
    all.clear();
    EXPECT_TRUE(all.takes_long("minecraft:big"));
    all.begin_save("minecraft:big", of_one(blk::kStone));
    EXPECT_FALSE(all.takes_long("minecraft:big"));  // on its way to the disk
}

// What is written can be read again: at the limit it is there, one byte over it there is no file, and what was there stays.
TEST(Templates, WhatIsTooLargeToBeReadAgainIsNotWritten) {
    TempDir dir;
    Templates all;
    all.open(dir.path, true);
    std::string why;
    const auto of_size = [](usize filler) {
        auto t = of_one(blk::kStone);
        t->palettes[0][0].tag = 0;
        t->tags.push_back(root(10, compound({entry(7, "x", be32(static_cast<u32>(filler)) + Bytes(filler))})));
        return t;
    };
    base::ByteBuf raw;
    server::write_template(*of_size(0), raw);
    const usize most = limits::kBytes - raw.len;
    const auto write = [&](std::shared_ptr<LooseTemplate> t) {
        const u64 number = all.begin_save("minecraft:big", std::move(t));
        return all.save("minecraft:big", number, why);
    };
    ASSERT_TRUE(write(of_size(most))) << why;
    all.clear();
    const Templates::Ptr back = all.get("minecraft:big");
    ASSERT_TRUE(back);
    EXPECT_EQ(back->tags.at(0).size(), 1 + 1 + 3 + 4 + most + 1);
    EXPECT_FALSE(write(of_size(most + 1)));
    EXPECT_EQ(why, "it is more than this server would read again");
    all.clear();
    ASSERT_TRUE(all.get("minecraft:big"));
    EXPECT_EQ(all.get("minecraft:big")->tags.at(0).size(), 1 + 1 + 3 + 4 + most + 1);
}

// Two games that save one name at one time: the file is whole, the later's, and nothing lies beside it.
TEST(Templates, TwoThreadsSaveOneName) {
    TempDir dir;
    Templates all;
    all.open(dir.path, true);
    for (u32 round = 0; round < 40; ++round) {
        const u16 states[2] = {blk::kStone, blk::kDirt};
        u64 number[2] = {};
        std::thread games[2];
        for (u32 g = 0; g < 2; ++g)
            games[g] = std::thread([&, g] {
                std::string wrong;
                number[g] = all.begin_save("minecraft:ours", of_one(states[g]));
                EXPECT_TRUE(all.get("minecraft:ours"));
                EXPECT_TRUE(all.save("minecraft:ours", number[g], wrong)) << wrong;
                EXPECT_TRUE(all.get("minecraft:ours"));
            });
        for (std::thread& g : games) g.join();
        const u16 later = states[number[1] > number[0]];
        EXPECT_EQ(state_of(all.get("minecraft:ours")), later);
        all.clear();
        ASSERT_EQ(state_of(all.get("minecraft:ours")), later) << round;
        u32 files = 0;
        for (const auto& f : std::filesystem::directory_iterator(dir.path + "/generated/minecraft/structure"))
            files += f.is_regular_file();
        EXPECT_EQ(files, 1u);
    }
}

// onResourceManagerReload while somebody looks for one: what the old packs had is that answer, and is not kept.
TEST(Templates, ATemplateOfTheOldPacksIsNotKeptOverAReload) {
    struct Pack final : Templates::Packs {
        Has read(std::string_view, std::vector<u8>& gzipped, std::string&) const override {
            if (then) then();
            world::deflate_gzip(saved(*of_one(state)), gzipped);
            return Has::kOne;
        }
        u64 length(std::string_view) const override { return 0; }
        bool took_away(std::string_view) const override { return false; }
        void each(const std::function<void(std::string_view)>&) const override {}
        u16 state = blk::kStone;
        std::function<void()> then;
    };
    Templates all;
    const auto old = std::make_shared<Pack>();
    all.set_packs(old);
    old->then = [&] { all.clear(); };
    EXPECT_EQ(state_of(all.get("pack:hut")), blk::kStone);
    old->then = nullptr;
    old->state = blk::kDirt;
    EXPECT_EQ(state_of(all.get("pack:hut")), blk::kDirt);
    old->state = blk::kSand;
    EXPECT_EQ(state_of(all.get("pack:hut")), blk::kDirt);  // (in memory from here on)
}

// A gzip of a few kilobytes is not made a gigabyte of.
TEST(Templates, AFileIsNotInflatedWithoutEnd) {
    std::vector<u8> gz, out;
    world::deflate_gzip(Bytes(1u << 20, 0), gz);
    EXPECT_LT(gz.size(), 8192u);
    EXPECT_FALSE(world::inflate_gzip(gz, out, 1u << 19));
    EXPECT_LE(out.size(), 1u << 19);
    ASSERT_TRUE(world::inflate_gzip(gz, out, 1u << 20));
    EXPECT_EQ(out.size(), 1u << 20);
}

// ServerboundJigsawGeneratePacket: the block, how many levels (a VarInt), whether the jigsaws stay.
TEST(Templates, JigsawGenerateLayout) {
    const Bytes bytes =
        be64(static_cast<u64>(5) << 38 | static_cast<u64>(7) << 12 | static_cast<u64>(-60 & 0xFFF)) + Bytes{0x94, 0x01, 1};
    proto::Reader r(bytes.data(), bytes.size());
    const auto j = proto::sb::JigsawGenerate::decode(r);
    EXPECT_TRUE(r.done());
    EXPECT_EQ(j.pos, (proto::BlockPos{5, -60, 7}));
    EXPECT_EQ(j.levels, 148);
    EXPECT_TRUE(j.keep_jigsaws);
    proto::Reader cut(bytes.data(), bytes.size() - 1);
    proto::sb::JigsawGenerate::decode(cut);
    EXPECT_FALSE(cut.ok);
}

// TestData.CODEC, of the one test the jar has: what its file says, and the defaults of what it does not.
TEST(Templates, TheTestsOfTheRegistry) {
    ASSERT_EQ(server::all_tests().size(), 1u);
    const server::TestInstance* t = server::find_test("minecraft:always_pass");
    ASSERT_TRUE(t);
    EXPECT_EQ(t->structure, "minecraft:empty");
    EXPECT_EQ(t->dimension, "minecraft:overworld");
    EXPECT_EQ(t->max_ticks, 1);
    EXPECT_EQ(t->setup_ticks, 1);
    EXPECT_FALSE(t->required);
    EXPECT_EQ(t->max_attempts, 1);
    EXPECT_EQ(t->padding, 0);
    EXPECT_FALSE(server::find_test("minecraft:never_pass"));
}

// LevelTicks.clearArea: what waits in the box and what was to run in this tick is gone - and may be asked for again.
TEST(Templates, TheTicksOfARoomAreCleared) {
    world::LevelTicks ticks(100, -64, 384);
    world::Chunk c;
    c.x = 0, c.z = 0;
    c.block_refs = 1, c.ticking = true;
    ticks.schedule(c, 1, 10, 1, 7, 0);
    ticks.schedule(c, 9, 10, 1, 7, 0);
    ticks.schedule(c, 1, 11, 1, 7, 5);
    ticks.schedule(c, 9, 11, 1, 7, 4);
    ticks.collect(0);
    const i32 lo[3] = {0, 10, 0}, hi[3] = {4, 11, 4};
    ticks.clear_waiting(c, lo, hi);
    ticks.clear_running(lo, hi);
    world::LevelTicks::Due due;
    ASSERT_TRUE(ticks.next(due));
    EXPECT_EQ(due.x, 9);
    EXPECT_FALSE(ticks.next(due));
    ticks.finish();
    EXPECT_FALSE(ticks.has(c, 1, 11, 1, 7));
    EXPECT_TRUE(ticks.has(c, 9, 11, 1, 7));
    EXPECT_EQ(ticks.count(), 1u);
    ticks.schedule(c, 1, 11, 1, 7, 3);
    ticks.collect(9);
    ASSERT_TRUE(ticks.next(due));
    EXPECT_EQ(due.x, 1);
    ASSERT_TRUE(ticks.next(due));
    EXPECT_EQ(due.x, 9);
    ticks.finish();
    ticks.release(c);
}
