// SPDX-License-Identifier: GPL-3.0-or-later
// `--pack <a pack's folder or archive>`, any number of them, for a dump that asks world generation without a server: the tables
// are what they are to a server that starts with those packs on, in that order (server/packs/start.hpp).
#pragma once

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "server/packs/start.hpp"
#include "server/save/world_info.hpp"
#include "server/settings.hpp"

class PacksOf {
  public:
    // Takes its own out of the arguments. What cannot be read ends the program, as it would a server.
    PacksOf(int& argc, char** argv) {
        namespace fs = std::filesystem;
        std::vector<std::string> packs;
        int kept = 1;
        for (int i = 1; i < argc; ++i) {
            if (std::strcmp(argv[i], "--pack") == 0 && i + 1 < argc)
                packs.emplace_back(argv[++i]);
            else
                argv[kept++] = argv[i];
        }
        argc = kept;
        if (packs.empty()) return;
        std::string made = (fs::temp_directory_path() / "packs-of-XXXXXX").string();
        if (!mkdtemp(made.data())) fail("no temporary directory");
        dir_ = made;
        fs::create_directories(dir_ + "/datapacks");
        for (const std::string& pack : packs) {
            std::error_code ec;
            fs::path from(pack);
            if (!from.has_filename()) from = from.parent_path();
            fs::copy(from, fs::path(dir_) / "datapacks" / from.filename(), fs::copy_options::recursive, ec);
            if (ec) fail(pack + ": " + ec.message());
        }
        server::Settings settings;
        settings.level_name = dir_;
        world_ = std::make_unique<server::WorldInfo>();
        std::string err;
        if (!server::packs::find_packs(settings, *world_, err) || !server::packs::read_packs(*world_, nullptr, err)) fail(err);
    }
    ~PacksOf() {
        std::error_code ec;
        if (!dir_.empty()) std::filesystem::remove_all(dir_, ec);
    }
    PacksOf(const PacksOf&) = delete;
    PacksOf& operator=(const PacksOf&) = delete;

    bool any() const { return !dir_.empty(); }

  private:
    [[noreturn]] void fail(const std::string& why) {
        std::fprintf(stderr, "the packs cannot be read: %s\n", why.c_str());
        std::error_code ec;
        if (!dir_.empty()) std::filesystem::remove_all(dir_, ec);
        std::exit(1);
    }

    std::string dir_;
    std::unique_ptr<server::WorldInfo> world_;  // (it holds the rows)
};
