// SPDX-License-Identifier: GPL-3.0-or-later
// Structure templates out of files, in the form that world generation places one in (server/loaded_template.cpp), and what is
// placed of one (worldgen/template.cpp).
//
// The oracle: the jar's own templates, each once more as a file, are the rows that tools/mcgen/gen_templates.py has made of them.
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include "../void_region.hpp"
#include "nbt/ops.hpp"
#include "nbt/snbt.hpp"
#include "numbers.hpp"
#include "server/loaded_template.hpp"
#include "server/packs/kinds.hpp"
#include "server/packs/once.hpp"
#include "server/templates.hpp"
#include "world/block.hpp"
#include "world/gen_chunk.hpp"
#include "world/region.hpp"
#include "worldgen/generator.hpp"
#include "worldgen/names.hpp"
#include "worldgen/template_view.hpp"

namespace {

namespace blk = proto::gen::block;
using worldgen::LoadedTemplate;
using worldgen::LooseTemplate;
using worldgen::Pos;
using worldgen::TemplateView;
namespace tpl = worldgen::tpl;
namespace ft = worldgen::ft;

std::unique_ptr<LoadedTemplate> loaded(const LooseTemplate& from) {
    std::string why;
    auto made = server::load_template(from, why);
    EXPECT_TRUE(made) << why;
    return made;
}

struct Seen {
    Pos at;
    u16 state;
    u32 tag;
};
std::vector<Seen> blocks_of(const TemplateView& t, usize palette) {
    std::vector<Seen> all;
    t.each_block(t.palettes[palette], [&](Pos at, u16 state, u32 tag) { all.push_back({at, state, tag}); });
    return all;
}

base::ByteBuf compound(std::span<const u8> entries) {
    base::ByteBuf out;
    nbt::Writer w(out);
    w.root(nbt::kCompound);
    w.put_raw(entries);
    w.end_compound();
    return out;
}

std::string snbt(nbt::Tag tag) {
    std::string out;
    nbt::print_snbt(tag, out);
    return out;
}

// ...of what is one value however it is written: a number by its size, a text of nothing as a compound or as a string (a sign's
// lines), what a field is where nothing is said of it (a vault's table).
std::string plain(nbt::Tag tag) {
    if (tag.numeric()) return std::to_string(tag.as_double());
    std::string out = snbt(tag);
    // {text:"a"} is "a"; and what a filter made of a sign's lines is said only where it is another thing.
    if (const usize at = out.find("filtered_messages:["); at != std::string::npos) out.erase(at, out.find("],", at) + 2 - at);
    for (usize at; (at = out.find("{text:\"")) != std::string::npos;) out.erase(out.find("\"}", at) + 1, 1), out.erase(at, 6);
    constexpr std::string_view kUsual = ",loot_table:\"minecraft:chests/trial_chambers/reward\"";  // (a vault's)
    if (const usize at = out.find(kUsual); at != std::string::npos) out.erase(at, kUsual.size());
    return out;
}

// What a file says of a block entity is what the game wrote when it was saved; the jar's rows are what this version saves once it
// has read that. A field may be there that was not, with what it is where nothing is said; none may have changed.
void same_entries(std::span<const u8> made, std::span<const u8> jar, const std::string& where, std::map<std::string, u32>& more) {
    const base::ByteBuf a = compound(made), b = compound(jar);
    nbt::Doc mine, own;
    ASSERT_EQ(mine.parse({a.data, a.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone) << where;
    ASSERT_EQ(own.parse({b.data, b.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone) << where;
    const auto of_itself = [](std::string_view name) { return name == "id" || name == "x" || name == "y" || name == "z"; };
    for (const nbt::Tag e : own.root().entries()) {
        if (of_itself(e.name())) continue;
        const nbt::Tag has = mine.root().get(e.name());
        if (!has)
            ++more["the jar's rows alone: " + std::string(e.name()) + " " + snbt(e)];
        else if (!nbt::equal(e, has) && plain(e) != plain(has))
            ++more["not the same: " + std::string(e.name()) + " " + snbt(e) + " | " + snbt(has)];
    }
    for (const nbt::Tag e : mine.root().entries())
        if (!of_itself(e.name()) && !own.root().get(e.name())) ++more["the file alone: " + std::string(e.name()) + " " + snbt(e)];
}

void same_template(const TemplateView& made, const TemplateView& jar, const std::string& name, std::map<std::string, u32>& more) {
    EXPECT_EQ(std::tie(made.size.x, made.size.y, made.size.z), std::tie(jar.size.x, jar.size.y, jar.size.z)) << name;
    ASSERT_EQ(made.palettes.size(), jar.palettes.size()) << name;
    std::map<std::pair<u32, u32>, bool> compared;
    for (usize p = 0; p < jar.palettes.size(); ++p) {
        const std::vector<Seen> mine = blocks_of(made, p), own = blocks_of(jar, p);
        ASSERT_EQ(mine.size(), own.size()) << name;
        for (usize i = 0; i < own.size(); ++i) {
            const Seen &m = mine[i], &o = own[i];
            ASSERT_EQ(std::tie(m.at.x, m.at.y, m.at.z, m.state), std::tie(o.at.x, o.at.y, o.at.z, o.state)) << name << " " << i;
            ASSERT_EQ(m.tag != 0, o.tag != 0) << name << " " << i;
            if (o.tag == 0 || std::exchange(compared[{m.tag, o.tag}], true)) continue;
            const tpl::Tag &a = made.tag(m.tag), &b = jar.tag(o.tag);
            const std::string where = name + ", block " + std::to_string(i);
            ASSERT_EQ(a.kind, b.kind) << where;
            EXPECT_EQ(std::tie(a.draws, a.keeps), std::tie(b.draws, b.keeps)) << where;
            if (b.kind == tpl::TagKind::kBlockEntity || b.kind == tpl::TagKind::kMarker) {
                EXPECT_EQ(made.names[a.name], jar.names[b.name]) << where;
            }
            if (b.kind == tpl::TagKind::kJigsaw) {
                const tpl::Jigsaw &j = made.jigsaws[a.jigsaw], &k = jar.jigsaws[b.jigsaw];
                EXPECT_EQ(made.names[j.name], jar.names[k.name]) << where;
                EXPECT_EQ(made.names[j.target], jar.names[k.target]) << where;
                EXPECT_EQ(made.names[j.pool], jar.names[k.pool]) << where;
                EXPECT_EQ(std::tie(j.rollable, j.state, j.placement_priority, j.selection_priority),
                          std::tie(k.rollable, k.state, k.placement_priority, k.selection_priority))
                    << where;
            }
            // (The jar's rows have a jigsaw's and a structure block's as the file has it: neither stands as it is, but for
            // `/place`.)
            std::map<std::string, u32> of_this;
            same_entries(made.bytes_of(a), jar.bytes_of(b), where, of_this);
            if (b.kind != tpl::TagKind::kBlockEntity) of_this.erase("the file alone: components {}");
            for (const auto& [what, times] : of_this) more[what] += times;
        }
    }
    ASSERT_EQ(made.entities.size(), jar.entities.size()) << name;
    for (usize i = 0; i < jar.entities.size(); ++i) {
        const tpl::Entity &a = made.entities[i], &b = jar.entities[i];
        const std::string where = name + ", entity " + std::to_string(i);
        EXPECT_EQ(std::tie(a.x, a.y, a.z, a.block_x, a.block_y, a.block_z, a.yaw, a.pitch, a.block_pos, a.spawn_bonus),
                  std::tie(b.x, b.y, b.z, b.block_x, b.block_y, b.block_z, b.yaw, b.pitch, b.block_pos, b.spawn_bonus))
            << where;
        EXPECT_EQ(made.names[a.id], jar.names[b.id]) << where;
        same_entries(made.bytes_of(a), jar.bytes_of(b), where, more);
    }
}

// Every template of the jar's written as a file, read as one of a pack's is, and made into rows.
TEST(LoadedTemplates, OfTheJarsTemplatesAreTheJarsRows) {
    std::map<std::string, u32> more;
    u32 count = 0;
    for (u32 id = 0; id < worldgen::template_count(); ++id) {
        if (!worldgen::has_template(id)) continue;
        LooseTemplate jar, again;
        worldgen::take_template(id, jar);
        base::ByteBuf tag;
        server::write_template(jar, tag);
        nbt::Doc doc;
        std::string why;
        ASSERT_EQ(doc.parse({tag.data, tag.len}, nbt::Form::kNamed, {server::template_limits::kWeight, 512}), nbt::Error::kNone);
        ASSERT_TRUE(server::read_template(doc.root(), again, why)) << why;
        const auto made = loaded(again);
        ASSERT_TRUE(made);
        same_template(made->view, worldgen::view_of(id), std::string(worldgen::template_name(id)), more);
        ++count;
    }
    EXPECT_GT(count, 1400u);
    for (const auto& [what, times] : more) ADD_FAILURE() << times << " times " << what;
}

// ...and the files themselves, where there is a jar: STRUCTURE_FILES=<its data/minecraft/structure>, unpacked.
TEST(LoadedTemplates, OfTheJarsFilesAreTheJarsRows) {
    const char* dir = std::getenv("STRUCTURE_FILES");
    if (!dir || !*dir) GTEST_SKIP() << "STRUCTURE_FILES does not say where the jar's files are";
    std::map<std::string, u32> more;
    for (u32 id = 0; id < worldgen::template_count(); ++id) {
        if (!worldgen::has_template(id)) continue;
        const std::string name(worldgen::template_name(id));
        std::ifstream in(std::string(dir) + "/" + name.substr(name.find(':') + 1) + ".nbt", std::ios::binary);
        const std::vector<u8> bytes{std::istreambuf_iterator<char>(in), {}};
        LooseTemplate file;
        nbt::upgrade::Said said;
        std::string why;
        ASSERT_TRUE(server::read_template_file(bytes, file, said, why)) << name << ": " << why;
        EXPECT_TRUE(said.lines().empty()) << name;
        const auto made = loaded(file);
        ASSERT_TRUE(made);
        same_template(made->view, worldgen::view_of(id), name, more);
    }
    // (What a block entity is where nothing is said of it: this version writes it down.)
    const std::set<std::string> unsaid = {"the file alone: Items []",
                                          "the file alone: patterns []",

                                          "the jar's rows alone: is_waxed 0b",
                                          "the jar's rows alone: last_vibration_frequency 0",
                                          "the jar's rows alone: listener {event_delay:0,selector:{tick:-1L}}",
                                          "the jar's rows alone: server_data {}",
                                          "the jar's rows alone: shared_data {}",
                                          "the jar's rows alone: speed_multiplier 1.0f",
                                          "the jar's rows alone: total_brew_time 400",
                                          "the jar's rows alone: total_fuel 20"};
    for (const auto& [what, times] : more)
        if (!unsaid.contains(what)) ADD_FAILURE() << times << " times " << what;
}

// Whichever of the two forms a template's blocks have, the same is placed of it: every template of the jar's as its rows are, as
// it was loaded, and as one that has a block further out than a byte counts.
TEST(LoadedTemplates, ArePlacedAsTheJarsOwn) {
    const worldgen::NoiseWorld world(20261227);
    u32 count = 0;
    usize tags = 0, entities = 0;
    for (u32 id = 0; id < worldgen::template_count(); id += 7) {
        if (!worldgen::has_template(id)) continue;
        LooseTemplate from;
        worldgen::take_template(id, from);
        const auto near = loaded(from);
        // (In every palette, as a file has it.)
        for (auto& palette : from.palettes) palette.insert(palette.begin(), {{400, 0, -400}, blk::kStone, -1});
        const auto far = loaded(from);
        ASSERT_TRUE(near && far);
        ASSERT_EQ(near->view.wide, nullptr);
        ASSERT_NE(far->view.wide, nullptr);

        std::vector<u16> states[3];
        std::vector<std::string> kept[3];
        u64 next[3];
        const TemplateView own = worldgen::view_of(id);
        const TemplateView* const views[3] = {&own, &near->view, &far->view};
        for (u32 i = 0; i < 3; ++i) {
            VoidRegion place(world);
            worldgen::FeatureWork work;
            worldgen::TemplateSettings s;
            s.rotation = id / 7 % 4, s.mirror = id / 28 % 3, s.boxed = true, s.box = {-8, 0, -8, 23, 40, 23};
            worldgen::FeatureRandom random{worldgen::XoroshiroRandom{u64{id}, u64{7}}};
            worldgen::TemplatePlacer(*place.region, work).place(*views[i], {8, 3, 8}, s, random, 2);
            next[i] = static_cast<u64>(random.next_long());
            for (i32 y = 0; y <= 40; ++y)
                for (i32 z = -8; z <= 23; ++z)
                    for (i32 x = -8; x <= 23; ++x) {
                        states[i].push_back(place.region->block(x, y, z));
                        if (place.region->block_entity(x, y, z)) kept[i].push_back(place.tag(x, y, z));
                    }
            for (const auto& chunk : place.owned) kept[i].push_back({chunk->entities.begin(), chunk->entities.end()});
        }
        for (u32 i = 1; i < 3; ++i) {
            EXPECT_EQ(states[i], states[0]) << worldgen::template_name(id) << " " << i;
            EXPECT_EQ(kept[i], kept[0]) << worldgen::template_name(id) << " " << i;
            EXPECT_EQ(next[i], next[0]) << worldgen::template_name(id) << " " << i;
        }
        ++count, tags += kept[0].size() - 9;
        for (usize i = kept[0].size() - 9; i < kept[0].size(); ++i) entities += !kept[0][i].empty();
    }
    EXPECT_GT(count, 200u);
    EXPECT_GT(tags, 300u);
    EXPECT_GT(entities, 5u);
}

std::vector<u8> tag_of(std::string_view snbt) {
    base::ByteBuf bytes;
    nbt::SnbtError err;
    EXPECT_TRUE(nbt::read_snbt_fully(snbt, bytes, err)) << snbt.substr(0, 80);
    return {bytes.data, bytes.data + bytes.len};
}
u16 state_of(std::string_view block) { return static_cast<u16>(world::block_info(world::find_block(block)).default_state); }

// One tag that lies at a block which each palette has another of: what it says is kept once, however many they are.
TEST(LoadedTemplates, KeepATagOnceForAllPalettes) {
    LooseTemplate t;
    t.size = {1, 1, 1};
    t.tags.push_back(tag_of("{note:\"" + std::string(60'000, 'a') + "\"}"));
    const u16 of[] = {state_of("minecraft:chest"),    state_of("minecraft:barrel"), state_of("minecraft:furnace"),
                      state_of("minecraft:campfire"), state_of("minecraft:hopper"), state_of("minecraft:dispenser")};
    for (const u16 state : of) t.palettes.push_back({{{0, 0, 0}, state, 0}});
    const auto made = loaded(t);
    ASSERT_TRUE(made);
    EXPECT_LT(made->bytes.size(), 70'000u);
    EXPECT_EQ(made->tags.size(), std::size(of));
    for (usize p = 0; p < std::size(of); ++p)
        EXPECT_EQ(made->view.bytes_of(made->view.tag(blocks_of(made->view, p)[0].tag)).size(), 60'000u + 9u + 14u) << p;
    std::string why;
    EXPECT_EQ(server::load_template(t, why, 30'000), nullptr);  // (no more than it may come to)
    EXPECT_NE(why, "");
}

// More tags than sixteen bits count, for each palette has other blocks that carry them: every block has its own all the same.
TEST(LoadedTemplates, CountMoreTagsThanAFileHas) {
    constexpr i32 kBlocks = 22'000;
    LooseTemplate t;
    t.size = {200, 1, 200};
    const u16 of[] = {state_of("minecraft:chest"), state_of("minecraft:barrel"), state_of("minecraft:trapped_chest")};
    t.palettes.resize(std::size(of));
    for (i32 i = 0; i < kBlocks; ++i) {
        t.tags.push_back(tag_of("{n:" + std::to_string(i) + "}"));
        for (usize p = 0; p < std::size(of); ++p) t.palettes[p].push_back({{i % 200, 0, i / 200}, of[p], i});
    }
    const auto made = loaded(t);
    ASSERT_TRUE(made);
    ASSERT_EQ(made->tags.size(), usize{3} * kBlocks);
    for (usize p = 0; p < std::size(of); ++p) {
        const std::vector<Seen> all = blocks_of(made->view, p);
        for (i32 i = 0; i < kBlocks; i += 97) {
            const base::ByteBuf its = compound(made->view.bytes_of(made->view.tag(all[static_cast<usize>(i)].tag)));
            nbt::Doc doc;
            ASSERT_EQ(doc.parse({its.data, its.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
            ASSERT_EQ(snbt(doc.root()), "{components:{},n:" + std::to_string(i) + "}") << p;
        }
    }
}

// A template says itself how large it is, whatever blocks it has; and whoever looks at the ground beneath it goes by that.
TEST(LoadedTemplates, AreNoLargerThanIsPlaced) {
    const auto reads = [](const std::string& size) {
        const std::vector<u8> tag =
            tag_of("{size:[" + size + "],palette:[{id:\"minecraft:stone\"}],blocks:[{pos:[0,0,0],state:0}],entities:[]}");
        nbt::Doc doc;
        EXPECT_EQ(doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
        LooseTemplate out;
        std::string why;
        return server::read_template(doc.root(), out, why);
    };
    EXPECT_TRUE(reads("512,1,512"));
    EXPECT_TRUE(reads("0,0,0"));
    EXPECT_FALSE(reads("513,1,1"));
    EXPECT_FALSE(reads("2000000000,1,2000000000"));
    EXPECT_FALSE(reads("1,-2147483648,1"));
}

// EntityType.CODEC takes a name without its namespace: it is a mob that spawns all the same.
TEST(LoadedTemplates, KnowAnEntityByItsPathAlone) {
    LooseTemplate t;
    t.size = {1, 1, 1};
    t.palettes.push_back({{{0, 0, 0}, blk::kStone, -1}});
    t.entities.push_back({0.5, 0.0, 0.5, {0, 0, 0}, tag_of("{id:\"villager\"}")});
    const auto made = loaded(t);
    ASSERT_TRUE(made);
    EXPECT_EQ(made->view.names[made->entities[0].id], "minecraft:villager");
}

// A mob of a template is finalized as it is placed where generation knows its class; else the tag says that the game has to,
// once.
TEST(LoadedTemplates, MobsAreFinalizedHereOrByTheGame) {
    LooseTemplate t;
    t.size = {3, 1, 1};
    t.palettes.push_back({{{0, 0, 0}, blk::kStone, -1}});
    for (const char* id : {"bat", "zombie", "armor_stand"})
        t.entities.push_back({0.5 + static_cast<double>(t.entities.size()),
                              0.0,
                              0.5,
                              {static_cast<i32>(t.entities.size()), 0, 0},
                              tag_of("{id:\"minecraft:" + std::string(id) + "\"}")});
    const auto made = loaded(t);
    ASSERT_TRUE(made);
    const worldgen::NoiseWorld world(20261227);
    VoidRegion place(world);
    worldgen::FeatureWork work;
    worldgen::TemplateSettings s;
    s.finalize_entities = true;
    worldgen::FeatureRandom random{worldgen::XoroshiroRandom{u64{1}, u64{7}}};
    ASSERT_TRUE(worldgen::TemplatePlacer(*place.region, work).place(made->view, {4, 3, 4}, s, random, 2));
    std::map<std::string, std::string> tags;
    for (const auto& chunk : place.owned)
        for (usize at = 0; at < chunk->entities.size();) {
            const u32 len = load_le<u32>(chunk->entities.data() + at);
            nbt::Doc doc;
            ASSERT_EQ(doc.parse({chunk->entities.data() + at + 4, len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
            tags[std::string(doc.root().get("id").str())] = snbt(doc.root());
            at += 4 + usize{len};
        }
    ASSERT_EQ(tags.size(), 3u);
    const auto says = [&](const char* id, std::string_view what) { return tags[id].find(what) != std::string::npos; };
    EXPECT_FALSE(says("minecraft:bat", "finalize_spawn")) << tags["minecraft:bat"];
    EXPECT_TRUE(says("minecraft:bat", "random_spawn_bonus")) << tags["minecraft:bat"];  // (Mob.finalizeSpawn)
    EXPECT_TRUE(says("minecraft:zombie", "finalize_spawn:1b")) << tags["minecraft:zombie"];
    EXPECT_FALSE(says("minecraft:armor_stand", "finalize_spawn")) << tags["minecraft:armor_stand"];
}

}  // namespace
