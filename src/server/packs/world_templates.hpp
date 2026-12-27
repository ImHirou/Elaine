// SPDX-License-Identifier: GPL-3.0-or-later
// The files of the structure templates that packs - or the world's own folder `generated/` - give world generation: where each
// lies, what it was as the server started, and one of them read when a chunk first needs it (worldgen::PackTemplates).
//
// A chunk is a function of the seed and its place (AGENTS.md, rule 12), so a file has to be the same whenever it is read. All of
// them are read once as the server starts, on several threads, and nothing is kept of that but a number each: of a file that
// says another one later nothing is placed, and the log says so. The numbers go into the word that a world keeps of its packs
// (fingerprint.hpp) as well.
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
    // Where it lies; null: it is `bytes`, which were read as the server started and are kept (the world's own, which a game may
    // write anew while it runs: StructureTemplateManager.save).
    std::shared_ptr<const PackFiles> files;
    PackFile file;
    std::string bytes;

    bool there = false;  // it could be read then
    u64 hash = 0;        // of what lies there: gzipped
};

// So many threads at the most: a start is no time to have all the cores of a machine.
inline constexpr u32 kTemplateReaders = 4;

// So much of all of them together, as they lie there. (The largest pack looked at has 34 MiB. An archive may say of a thousand
// names that they are the same sixteen megabytes.)
inline constexpr u64 kMostLookedThrough = u64{1} << 30;

// Fills in the last two of each. One that cannot be read is said in the log.
void look_through(std::span<TemplateFile> files, u32 threads = kTemplateReaders);
// The pools that the jigsaws of each name, by names, each once: every file is read whole for it. (Asked only where a pool names
// what this server does not place: Pools::lacks_from.)
std::vector<std::vector<std::string>> pools_named_in(std::span<const TemplateFile> files, u32 threads = kTemplateReaders);

class WorldTemplates final : public worldgen::PackTemplates {
  public:
    WorldTemplates(std::vector<TemplateFile> files, u32 pools)
        : PackTemplates(static_cast<u32>(files.size()), pools), files_(std::move(files)) {}
    std::span<const TemplateFile> files() const { return files_; }

    // Of all that are read together, as rows and as they are unpacked for it: a stranger's files may say of themselves what they
    // like. Beyond it a template is one without a block, and the log says so. (All of the largest pack looked at is 80 MiB of
    // rows, and 390 unpacked.)
    static constexpr u64 kMostLoaded = u64{4} << 30, kMostUnpacked = u64{32} << 30;

  protected:
    std::unique_ptr<const worldgen::LoadedTemplate> load(u32 slot) const override;

  private:
    std::vector<TemplateFile> files_;
    mutable std::atomic<u64> loaded_{0}, unpacked_{0};
    mutable std::atomic<bool> said_{false};
    mutable std::mutex telling_;  // what of older files was not understood (say_not_understood)
    mutable std::set<std::string> told_;
};

}  // namespace server::packs
