// SPDX-License-Identifier: GPL-3.0-or-later
// A directory of a test's own under the system's place for temporary files, gone with the object.
#pragma once

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <random>
#include <string>

struct TempDir {
    std::string path;
    TempDir() {
        std::random_device rd;
        const std::filesystem::path base = std::filesystem::temp_directory_path();
        for (;;) {
            char name[32];
            std::snprintf(name, sizeof name, "unit-test-%08x%08x", static_cast<unsigned>(rd()), static_cast<unsigned>(rd()));
            std::error_code ec;
            if (std::filesystem::create_directory(base / name, ec)) {
                path = (base / name).generic_string();
                return;
            }
            if (ec) std::abort();  // (false without an error: the name is taken, try another)
        }
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};
