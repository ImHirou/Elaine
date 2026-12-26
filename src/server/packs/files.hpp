// SPDX-License-Identifier: GPL-3.0-or-later
// The files of one data pack, whether it is a folder or a .zip (PathPackResources, FilePackResources): what is in it by name, and
// the bytes of one of them.
//
// Nothing of a pack names a file outside of it. A folder is walked from its root down, no link is followed, and what is
// read is what that walk found. An archive's names are looked up and never opened: a name in one is a key.
//
// Everything in an archive is somebody else's number - a size, a place, a count -, so each is held against the file it stands in,
// and nothing is made larger than kMostFile, or, all of a reading together, than the caller lets it (Allowance).
//
// Any thread: a PackFiles is its owner's own.
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "base/platform.hpp"
#include "base/types.hpp"

namespace server::packs {

struct PackFile {
    std::string path;  // from the pack's root, with '/' between its parts: "data/foo/function/bar.mcfunction"
    // Of an archive's: where its header is, how long it is there and how long when it is unpacked, and whether it is deflated.
    u64 at = 0, packed = 0, size = 0;
    bool deflated = false;
};

// How many bytes may still be read.
struct Allowance {
    u64 left = 0;
};

class PackFiles {
  public:
    static constexpr u64 kMostFile = 64u << 20;       // of one file, unpacked
    static constexpr u64 kMostDirectory = 64u << 20;  // of an archive's list of its files
    static constexpr usize kMostFiles = 250'000;
    static constexpr usize kMostName = 1024;
    static constexpr u32 kDeepest = 64;  // folders in one another

    PackFiles() = default;
    ~PackFiles();
    PackFiles(const PackFiles&) = delete;
    PackFiles& operator=(const PackFiles&) = delete;

    void open_folder(std::string root);
    // False, with `why`: it is no archive that can be read (java.util.zip.ZipFile's constructor throws).
    bool open_archive(const std::string& path, std::string& why);

    // Every file whose path begins with `under` ("data/"), sorted by its path, appended. What cannot be looked at is named in
    // `why`, and the rest is there.
    void list(std::string_view under, std::vector<PackFile>& out, std::string& why) const;
    // The file of that path, at the pack's root (PackResources.getRootResource). False: there is none.
    bool find(std::string_view path, PackFile& out) const;
    bool read(const PackFile& file, Allowance& may, std::string& out, std::string& why) const;

  private:
    bool walk(const std::string& under, u32 deep, std::vector<PackFile>& out, std::string& why) const;

    std::string root_;  // of a folder
    base::File archive_ = base::kNoFile;
    u64 archive_size_ = 0;
    u64 begins_ = 0;               // where in the file the archive begins: something else may stand ahead of it
    std::vector<PackFile> files_;  // of an archive, sorted by path, each once
};

}  // namespace server::packs
