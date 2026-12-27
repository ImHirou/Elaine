// SPDX-License-Identifier: GPL-3.0-or-later
// The files of one data pack, whether it is a folder, a .zip or the program's own (PathPackResources, FilePackResources,
// VanillaPackResources): what is in it by name, and the bytes of one of them.
//
// Nothing of a pack names a file outside of it. A folder is walked from its root down, no link is followed, and what is
// read is what that walk found. An archive's names are looked up and never opened: a name in one is a key.
//
// Everything in an archive is somebody else's number - a size, a place, a count -, so each is held against the file it stands in,
// and nothing is made larger than kMostFile, or, all of a reading together, than the caller lets it (Allowance: what is asked for
// is refused with its reason where that is over).
//
// Any thread: a PackFiles is its owner's own.
#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/platform.hpp"
#include "base/types.hpp"
#include "server/packs/allowance.hpp"

namespace server::packs {

class OwnPack;  // server/packs/own.hpp

struct PackFile {
    std::string path;  // from the pack's root, with '/' between its parts: "data/foo/function/bar.mcfunction"
    // Of an archive's: where its header is, how long it is there and how long when it is unpacked, and whether it is deflated.
    // Of the program's own: which kind it is of (`at`), and which of its files (`packed`).
    u64 at = 0, packed = 0, size = 0;
    bool deflated = false;
};

class PackFiles {
  public:
    static constexpr u64 kMostFile = 16u << 20;       // of one file, as it lies there and unpacked
    static constexpr u64 kMostMeta = 1u << 20;        // ...of a pack.mcmeta
    static constexpr u64 kMostDirectory = 32u << 20;  // of an archive's list of its files
    static constexpr usize kMostFiles = 250'000;
    static constexpr usize kMostName = 1024;
    static constexpr u32 kDeepest = 64;  // folders in one another

    PackFiles();
    ~PackFiles();
    PackFiles(const PackFiles&) = delete;
    PackFiles& operator=(const PackFiles&) = delete;

    void open_folder(std::string root);
    // False, with `why`: it is no archive that can be read (java.util.zip.ZipFile's constructor throws).
    bool open_archive(const std::string& path, Allowance& may, std::string& why);
    // The jar's own data pack, and in it those of its kinds that `jars` says yes of (null: all). (It has no pack.mcmeta here:
    // what that says is built_in's, repository.cpp.)
    void open_own(bool (*jars)(std::string_view folder));
    // Files that somebody has kept of packs that were read before, as they were: paths and what stands in each.
    using Texts = std::vector<std::pair<std::string, std::string>>;
    void open_texts(Texts files) { texts_ = std::move(files); }
    const OwnPack* own() const { return own_.get(); }           // null: it is another
    bool has_of_own(u32 kind) const { return own_has_[kind]; }  // ...by the place among its kinds

    // Every file whose path begins with `under` ("data/"), sorted by its path, appended. What cannot be looked at is named in
    // `why`, and the rest is there.
    void list(std::string_view under, Allowance& may, std::vector<PackFile>& out, std::string& why) const;
    // The file of that path, at the pack's root (PackResources.getRootResource). False: there is none.
    bool find(std::string_view path, PackFile& out) const;
    // `most`: how large it may be, there and unpacked. (Of the program's own a structure cannot be read: OwnKind::rows.)
    bool read(const PackFile& file, Allowance& may, std::string& out, std::string& why, u64 most = kMostFile) const;

    // How long it is as it lies there; nought: that cannot be told.
    u64 length(const PackFile& file) const;

  private:
    bool walk(const std::string& under, u32 deep, Allowance& may, std::vector<PackFile>& out, std::string& why) const;

    std::string root_;  // of a folder
    base::File archive_ = base::kNoFile;
    u64 archive_size_ = 0;
    u64 begins_ = 0;               // where in the file the archive begins: something else may stand ahead of it
    std::vector<PackFile> files_;  // of an archive, sorted by path, each once
    std::unique_ptr<OwnPack> own_;
    std::vector<bool> own_has_;
    std::optional<Texts> texts_;
};

}  // namespace server::packs
