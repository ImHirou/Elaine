// SPDX-License-Identifier: GPL-3.0-or-later
// The files of the structure templates that packs - or the world's own folder `generated/` - give world generation: read as the
// server starts and kept as they are, gzipped; what stands in one is made of it when a chunk first needs it
// (worldgen::PackTemplates).
//
// A chunk is a function of the seed and its place (AGENTS.md, rule 12), and so is what every file is: nothing is asked of a disk
// once the server runs, whatever somebody lays there meanwhile. Which of them are too many is decided here as well, by their
// order, and not by who comes to one first. (All of the largest pack looked at is 34 MiB of files, 390 unpacked, 80 as rows.)
#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <set>
#include <span>
#include <string>
#include <vector>

#include "server/packs/files.hpp"
#include "worldgen/template_view.hpp"

namespace server::packs {

struct TemplateFile {
    std::string id;    // "x:foo/bar"
    std::string from;  // whose it is, for the log: "the data pack file/foo.zip"
    // Where it lies until it is read; null: it is read (one of the world's own).
    std::shared_ptr<const PackFiles> files;
    PackFile file;

    std::string bytes;  // of the file; empty: there is none that could be read, or it is one too many
    u64 hash = 0;       // of those
    u64 unpacked = 0;   // by its own word how long it is unpacked. (What unpacks to another is refused as it is unpacked.)
};

// So many threads at the most: a start is no time to have all the cores of a machine.
inline constexpr u32 kTemplateReaders = 4;
// So much of all of them together: as they lie there, which is kept, and unpacked, which each takes once when it is needed. An
// archive may say of a thousand names that they are the same sixteen megabytes, and of a megabyte that it is a thousand.
struct TemplateLimits {
    u64 kept = u64{256} << 20, unpacked = u64{4} << 30;
};

// Reads every one, and fills in the last three. What cannot be read, and what is too much, is said in the log.
void read_templates_of(std::span<TemplateFile> files, u32 threads = kTemplateReaders, const TemplateLimits& most = {});

class WorldTemplates final : public worldgen::PackTemplates {
  public:
    WorldTemplates(std::vector<TemplateFile> files, u32 pools)
        : PackTemplates(static_cast<u32>(files.size()), pools), files_(std::move(files)) {}
    std::span<const TemplateFile> files() const { return files_; }

    // The rows of one may be so many times as long as its file is unpacked: a file says a palette in a few bytes, and each is all
    // the blocks once more. (The jar's own with their eight palettes are less than once.)
    static constexpr u64 kMostRows = 4, kFewRows = 1u << 18;

  protected:
    std::unique_ptr<const worldgen::LoadedTemplate> load(u32 slot) const override;

  private:
    std::vector<TemplateFile> files_;
    // What of older files was not understood is said once a pack and kind (say_not_understood). A cold path: a slot is filled
    // once.
    mutable std::mutex telling_;
    mutable std::set<std::string> told_;
};

}  // namespace server::packs
