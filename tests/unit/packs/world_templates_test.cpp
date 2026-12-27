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
    std::unique_ptr<WorldTemplates> those(const std::vector<std::string>& names, u32 threads = 3) {
        files->open_folder(dir.path);
        std::vector<TemplateFile> all;
        for (const std::string& name : names) {
            TemplateFile& f = all.emplace_back();
            f.id = "x:" + name, f.from = "a test", f.files = files;
            EXPECT_TRUE(files->find("data/x/structure/" + name + ".nbt", f.file)) << name;
        }
        server::packs::look_through(all, threads);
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

// A chunk that is made in an hour is to be what it would have been now. So a file that was written over is none: not the new one,
// and not half of either. What was read before stays.
TEST_F(WorldTemplatesOfAPack, AFileThatIsAnotherLaterIsNone) {
    for (const char* name : {"kept", "read", "other", "gone"}) put(name, of(5));
    put("broken", "no template");
    const auto all = those({"kept", "read", "other", "gone", "broken"});
    EXPECT_EQ(all->get(1).view.size.y, 5);
    put("read", of(6)), put("other", of(6));
    std::filesystem::remove(dir.path + "/data/x/structure/gone.nbt");
    EXPECT_EQ(all->get(0).view.size.y, 5);
    EXPECT_EQ(all->get(1).view.size.y, 5);
    for (const u32 slot : {2u, 3u, 4u}) {
        EXPECT_TRUE(all->get(slot).view.palettes.empty()) << slot;
        EXPECT_EQ(all->get(slot).view.size.y, 0) << slot;
    }
    put("other", of(5));  // (and what is there again is too late: a slot does not change)
    EXPECT_TRUE(all->get(2).view.palettes.empty());
}

// The number that a world keeps of a file is the same however many threads have read, and another for another file.
TEST_F(WorldTemplatesOfAPack, HaveANumberEach) {
    put("a", of(3)), put("b", of(3)), put("c", of(4));
    const auto one = those({"a", "b", "c"}, 1), many = those({"a", "b", "c"}, 4);
    for (u32 i = 0; i < 3; ++i) EXPECT_EQ(one->files()[i].hash, many->files()[i].hash);
    EXPECT_EQ(one->files()[0].hash, one->files()[1].hash);
    EXPECT_NE(one->files()[0].hash, one->files()[2].hash);
    EXPECT_GT(one->files()[0].unpacks_to, 0u);
}

}  // namespace
