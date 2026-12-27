// SPDX-License-Identifier: GPL-3.0-or-later
// The slots of packs' templates (worldgen::PackTemplates, server/packs/world_templates.cpp): filled by whoever comes to one
// first, and never with another file than the one that was there when the server started.
#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "../temp_dir.hpp"
#include "server/packs/world_templates.hpp"
#include "server/templates.hpp"
#include "world/region.hpp"

namespace {

using server::packs::TemplateFile;
using server::packs::WorldTemplates;

struct WorldTemplatesOfAPack : testing::Test {
    TempDir dir;
    std::shared_ptr<server::packs::PackFiles> files = std::make_shared<server::packs::PackFiles>();

    // A template that is `n` blocks high.
    static std::string of(i32 n) {
        worldgen::LooseTemplate t;
        t.size = {1, n, 1};
        t.palettes.emplace_back();
        for (i32 y = 0; y < n; ++y) t.palettes[0].push_back({{0, y, 0}, static_cast<u16>(proto::gen::block::kStone), -1});
        base::ByteBuf raw;
        server::write_template(t, raw);
        std::vector<u8> bytes;
        world::deflate_gzip({raw.data, raw.len}, bytes);
        return {bytes.begin(), bytes.end()};
    }
    void put(const std::string& name, const std::string& bytes) const {
        const std::filesystem::path at = dir.path + "/data/x/structure/" + name + ".nbt";
        std::filesystem::create_directories(at.parent_path());
        std::ofstream(at, std::ios::binary) << bytes;
    }
    std::unique_ptr<WorldTemplates> those(const std::vector<std::string>& names, u32 threads = 3,
                                          const server::packs::TemplateLimits& most = {}) {
        files->open_folder(dir.path);
        std::vector<TemplateFile> all;
        for (const std::string& name : names) {
            TemplateFile& f = all.emplace_back();
            f.id = "x:" + name, f.from = "a test", f.files = files;
            EXPECT_TRUE(files->find("data/x/structure/" + name + ".nbt", f.file)) << name;
        }
        server::packs::read_templates_of(all, threads, most);
        return std::make_unique<WorldTemplates>(std::move(all), 0);
    }
};

// Eight threads at once, each through all of them in an order of its own: every one is handed the same thing for the same slot,
// for good. (What holds this to the letter is the thread sanitizer: nobody reads half of one.)
TEST_F(WorldTemplatesOfAPack, AreFilledOnceWhoeverAsks) {
    constexpr u32 kFiles = 24, kThreads = 8;
    std::vector<std::string> names;
    for (u32 i = 0; i < kFiles; ++i) put(names.emplace_back("t" + std::to_string(i)), of(static_cast<i32>(i) + 1));
    for (u32 round = 0; round < 8; ++round) {
        const auto all = those(names);
        ASSERT_EQ(all->slots(), kFiles);
        std::vector<std::vector<const worldgen::LoadedTemplate*>> seen(kThreads,
                                                                       std::vector<const worldgen::LoadedTemplate*>(kFiles));
        std::vector<i64> blocks(kThreads);
        std::vector<std::thread> threads;
        for (u32 t = 0; t < kThreads; ++t)
            threads.emplace_back([&, t] {
                for (u32 k = 0; k < kFiles; ++k) {
                    const u32 slot = t % 2 ? (k * 7 + t / 2) % kFiles : (kFiles - 1 - k);  // (half of them all at the same)
                    const worldgen::LoadedTemplate& its = all->get(slot);
                    seen[t][slot] = &its;
                    its.view.each_block(its.view.palettes[0],
                                        [&](worldgen::Pos at, u16 state, u32) { blocks[t] += at.y + state; });
                }
            });
        for (std::thread& t : threads) t.join();
        for (u32 t = 1; t < kThreads; ++t) EXPECT_EQ(seen[t], seen[0]);
        for (u32 t = 1; t < kThreads; ++t) EXPECT_EQ(blocks[t], blocks[0]);
        for (u32 i = 0; i < kFiles; ++i) EXPECT_EQ(all->get(i).view.size.y, static_cast<i32>(i) + 1);
    }
}

// A chunk that is made in an hour is what it would have been now: whatever has become of the files, they are what they were when
// the server started. And what was no template then is none.
TEST_F(WorldTemplatesOfAPack, AreWhatTheirFilesWereAtTheStart) {
    for (const char* name : {"kept", "other", "gone"}) put(name, of(5));
    put("broken", "no template");
    const auto all = those({"kept", "other", "gone", "broken"});
    put("other", of(6));
    std::filesystem::remove(dir.path + "/data/x/structure/gone.nbt");
    put("broken", of(7));
    for (const u32 slot : {0u, 1u, 2u}) EXPECT_EQ(all->get(slot).view.size.y, 5) << slot;
    EXPECT_TRUE(all->get(3).view.palettes.empty());
    EXPECT_EQ(all->get(3).view.size.y, 0);
}

// Which ones are too many goes by their order - and not by which is asked for first, or how many ask: a chunk would come out one
// way today and another tomorrow.
TEST_F(WorldTemplatesOfAPack, WhichAreTooManyIsSaidAtTheStart) {
    std::vector<std::string> names;
    for (u32 i = 0; i < 6; ++i) put(names.emplace_back("t" + std::to_string(i)), of(20));
    const auto whole = those(names);
    const u64 length = whole->files()[0].bytes.size(), unpacked = whole->files()[0].unpacked;
    ASSERT_GT(unpacked, length);
    for (const server::packs::TemplateLimits& most :
         {server::packs::TemplateLimits{.kept = length * 4, .unpacked = ~u64{0}}, {.kept = ~u64{0}, .unpacked = unpacked * 4}})
        for (const bool from_behind : {false, true})
            for (const u32 threads : {1u, 4u}) {
                const auto all = those(names, threads, most);
                for (u32 k = 0; k < 6; ++k) (void)all->get(from_behind ? 5 - k : k);
                for (u32 i = 0; i < 6; ++i) EXPECT_EQ(all->get(i).view.palettes.empty(), i >= 4) << i << " " << from_behind;
            }
}

// A file of some kilobytes may say a thousand palettes, each of which is all of its blocks once more: that is more than one of
// its length may come to. (One with as many as the game's own have is not.)
TEST_F(WorldTemplatesOfAPack, AFileComesToWhatItsLengthAllows) {
    const auto with = [](u32 palettes, i32 blocks) {
        worldgen::LooseTemplate t;
        t.size = {1, blocks, 1};
        t.palettes.resize(palettes);
        for (u32 p = 0; p < palettes; ++p)
            for (i32 y = 0; y < blocks; ++y)
                t.palettes[p].push_back({{0, y, 0}, static_cast<u16>(proto::gen::block::kStone), -1});
        base::ByteBuf raw;
        server::write_template(t, raw);
        std::vector<u8> bytes;
        world::deflate_gzip({raw.data, raw.len}, bytes);
        return std::string(bytes.begin(), bytes.end());
    };
    put("eight", with(8, 400)), put("thousand", with(1000, 400));
    const auto all = those({"eight", "thousand"});
    EXPECT_EQ(all->get(0).view.palettes.size(), 8u);
    EXPECT_TRUE(all->get(1).view.palettes.empty());
}

// The number that a world keeps of a file is the same however many threads have read, and another for another file.
TEST_F(WorldTemplatesOfAPack, HaveANumberEach) {
    put("a", of(3)), put("b", of(3)), put("c", of(4));
    const auto one = those({"a", "b", "c"}, 1), many = those({"a", "b", "c"}, 4);
    for (u32 i = 0; i < 3; ++i) EXPECT_EQ(one->files()[i].hash, many->files()[i].hash);
    EXPECT_EQ(one->files()[0].hash, one->files()[1].hash);
    EXPECT_NE(one->files()[0].hash, one->files()[2].hash);
}

}  // namespace
