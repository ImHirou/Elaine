// SPDX-License-Identifier: GPL-3.0-or-later
// Packs of files that say nothing but their names, and the registries as they are with some of them on - as the server has them,
// which is what a reader's test is to ask (docs/conventions/data-packs.md, "A kind of its own").
#pragma once

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "../temp_dir.hpp"
#include "base/live.hpp"
#include "proto/gen/current.hpp"
#include "server/packs/numbers.hpp"
#include "server/packs/resources.hpp"

namespace pack_numbers {

namespace reg = proto::reg;
using namespace server::packs;
using Strings = std::vector<std::string>;

// UpscaleFunction along straight lines, of cells as deep as they are wide.
inline std::string in_cells(const std::string& input, i32 xz = 4, i32 y = 8) {
    const auto line = [](i32 size) { return R"({"mode":"interpolate_linear","cell_size":)" + std::to_string(size) + "}"; };
    return R"({"type":"upscale","x":)" + line(xz) + R"(,"y":)" + line(y) + R"(,"z":)" + line(xz) + R"(,"input":)" + input + "}";
}

struct PackNumbers : testing::Test {
    TempDir dir;
    KeptNumbers kept;  // the world's
    std::string err;

    // (Behind whatever a test had: what it leaves in the registries would be wrong in another test, whichever comes next.)
    ~PackNumbers() override {
        for (const reg::Registry& r : std::span(reg::registries, reg::kRegistries))
            EXPECT_EQ(r.count, r.jar) << r.key << " is not what it was";
    }
    // The registries as they are with some packs, for as long as this is there. (One lies upon the other: the first is to be gone
    // ahead of the second, `registries.reset(), registries = run(on)`, or what it takes back is what the second had put there.)
    struct Run {
        base::LiveRows rows;
        base::LiveTables tables;
    };

    // The pack `name`: these files and nothing else, each as "x/jukebox_song/a.json={...}" - or by its path alone, an empty
    // object.
    void put(const std::string& name, const Strings& files, const std::string& filter = {}) const {
        namespace fs = std::filesystem;
        const std::string root = dir.path + "/" + name;
        fs::remove_all(root);
        fs::create_directories(root + "/data");
        std::ofstream(root + "/pack.mcmeta")
            << "{\"pack\":{\"description\":\"\",\"min_format\":121,\"max_format\":121}"
            << (filter.empty() ? "" : ",\"filter\":{\"block\":[{\"path\":\"" + filter + "\"}]}") << "}";
        for (const std::string& file : files) {
            const usize says = file.find('=');
            const fs::path at = root + "/data/" + file.substr(0, says);
            fs::create_directories(at.parent_path());
            std::ofstream(at) << (says == std::string::npos ? "{}" : file.substr(says + 1));
        }
    }
    Resources laid(const Strings& packs) const {
        std::vector<Pack> on(1);
        on[0].id = kVanilla, on[0].source = Pack::kBuiltIn;
        for (const std::string& name : packs) {
            Pack& p = on.emplace_back();
            p.id = "file/" + name, p.path = dir.path + "/" + name;
        }
        return Resources(std::move(on));
    }
    // As the server has them: what the packs bring of a kind that nobody reads is not there.
    std::unique_ptr<Run> run(const Strings& packs) { return run(packs, &takes_entries); }
    // ...and as if every kind were read: of the numbers themselves, and of what the world's files keep of them.
    std::unique_ptr<Run> run_all(const Strings& packs) { return run(packs, nullptr); }

  private:
    std::unique_ptr<Run> run(const Strings& packs, bool (*takes)(std::string_view folder)) {
        auto made = std::make_unique<Run>();
        const Resources all = laid(packs);
        EXPECT_TRUE(make_numbers(packs.empty() ? nullptr : &all, kept, takes, made->rows, err)) << err;
        made->tables.apply(made->rows.patches());
        return made;
    }
};

}  // namespace pack_numbers
