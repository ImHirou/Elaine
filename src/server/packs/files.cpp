// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/files.hpp"

#include <algorithm>
#include <filesystem>

#include "server/packs/own.hpp"
#include "world/region.hpp"

namespace server::packs {

namespace fs = std::filesystem;

namespace {

// APPNOTE.TXT's records, whose numbers are little-endian.
constexpr u32 kLocalSign = 0x04034b50, kCentralSign = 0x02014b50, kEndSign = 0x06054b50, kEnd64Sign = 0x06064b50,
              kLocator64Sign = 0x07064b50;
constexpr usize kLocal = 30, kCentral = 46, kEnd = 22, kEnd64 = 56, kLocator64 = 20;
constexpr usize kMostComment = 0xffff;

// In steps of an Allowance, as they were measured: an entry of an archive's list read, sorted and looked at; one of a folder; a
// file opened, asked for its length and closed.
constexpr u64 kEntrySteps = 150, kWalkSteps = 500, kOpenSteps = 1000;

u16 le16(const u8* p) { return static_cast<u16>(p[0] | p[1] << 8); }
u32 le32(const u8* p) { return static_cast<u32>(le16(p)) | static_cast<u32>(le16(p + 2)) << 16; }
u64 le64(const u8* p) { return static_cast<u64>(le32(p)) | static_cast<u64>(le32(p + 4)) << 32; }

// A path that stays below where it begins: no part of it is empty, "." or "..", and none has a '\'.
bool stays_within(std::string_view path) {
    if (path.empty() || path.size() > PackFiles::kMostName || path.find('\\') != std::string_view::npos ||
        path.find('\0') != std::string_view::npos)
        return false;
    for (;;) {
        const usize slash = path.find('/');
        const std::string_view part = path.substr(0, slash);
        if (part.empty() || part == "." || part == "..") return false;
        if (slash == std::string_view::npos) return true;
        path.remove_prefix(slash + 1);
    }
}

bool by_path(const PackFile& a, const PackFile& b) { return a.path < b.path; }

}  // namespace

PackFiles::PackFiles() = default;

PackFiles::~PackFiles() {
    if (archive_ >= 0) base::close_file(archive_);
}

void PackFiles::open_folder(std::string root) { root_ = std::move(root); }

void PackFiles::open_own(bool (*jars)(std::string_view folder)) {
    own_ = std::make_unique<OwnPack>();
    for (const OwnKind& kind : own_->kinds()) own_has_.push_back(!jars || jars(kind.folder));
}

// ZipFile.Source.initCEN: the archive's end says where the list of its files is; the list is read whole, and kept.
bool PackFiles::open_archive(const std::string& path, Allowance& may, std::string& why) {
    archive_ = base::open_file(path.c_str(), base::kOpenRead);
    if (archive_ < 0) {
        why = base::file_error();
        return false;
    }
    const i64 size = base::file_size(archive_);
    if (size < static_cast<i64>(kEnd)) {
        why = "zip END header not found";
        return false;
    }
    archive_size_ = static_cast<u64>(size);
    // The end is the last thing in the file but for a comment, in which its sign may stand as well: the last place where what it
    // says is so.
    std::vector<u8> tail(static_cast<usize>(std::min<u64>(archive_size_, kEnd + kMostComment + kLocator64)));
    const u64 tail_at = archive_size_ - tail.size();
    if (!base::pread_all(archive_, tail.data(), tail.size(), tail_at)) {
        why = base::file_error();
        return false;
    }
    u64 count = 0, list_size = 0, list_at = 0;
    bool found = false;
    why = "zip END header not found";
    for (usize i = tail.size() - kEnd + 1; !found && i-- > 0;) {
        const u8* const p = tail.data() + i;
        if (le32(p) != kEndSign || i + kEnd + le16(p + 20) > tail.size()) continue;
        u64 ends_at = tail_at + i;  // where the list ends
        count = le16(p + 10), list_size = le32(p + 12), list_at = le32(p + 16);
        if ((count == 0xffff || list_size == 0xffffffff || list_at == 0xffffffff) && i >= kLocator64 &&
            le32(p - kLocator64) == kLocator64Sign) {
            // (Numbers that have no room there are in an end of their own, ahead of this one.)
            u8 end[kEnd64];
            const u64 at = ends_at - kLocator64 - kEnd64;
            if (ends_at >= kLocator64 + kEnd64 && base::pread_all(archive_, end, sizeof end, at) && le32(end) == kEnd64Sign) {
                count = le64(end + 32), list_size = le64(end + 40), list_at = le64(end + 48);
                ends_at = at;
            }
        }
        if (list_size > ends_at || list_at > ends_at - list_size) {
            why = "invalid END header (bad central directory size or offset)";
            continue;
        }
        begins_ = ends_at - list_size - list_at;
        found = true;
    }
    if (!found) return false;
    why.clear();
    if (list_size > kMostDirectory || count > kMostFiles) {
        why = "it has more files than are read of one pack: " + std::to_string(count);
        return false;
    }
    if (!may.step(kOpenSteps) || !may.read(list_size)) {
        why = may.why();
        return false;
    }
    std::vector<u8> list(static_cast<usize>(list_size));
    if (!list.empty() && !base::pread_all(archive_, list.data(), list.size(), begins_ + list_at)) {
        why = base::file_error();
        return false;
    }
    usize at = 0;
    while (at < list.size()) {
        const u8* const p = list.data() + at;
        const usize left = list.size() - at;
        if (left < kCentral || le32(p) != kCentralSign) {
            why = "invalid CEN header (bad signature)";
            return false;
        }
        const usize name = le16(p + 28), extra = le16(p + 30), comment = le16(p + 32);
        if (name + extra + comment > left - kCentral) {
            why = "invalid CEN header (bad header size)";
            return false;
        }
        const u16 method = le16(p + 10);
        if (le16(p + 8) & 1) {
            why = "invalid CEN header (encrypted entry)";
            return false;
        }
        if (method != 0 && method != 8) {
            why = "invalid CEN header (bad compression method: " + std::to_string(method) + ")";
            return false;
        }
        if (!may.step(kEntrySteps) || !may.keep(sizeof(PackFile) + name)) {
            why = may.why();
            return false;
        }
        PackFile f;
        f.path.assign(reinterpret_cast<const char*>(p) + kCentral, name);
        f.deflated = method == 8;
        f.packed = le32(p + 20), f.size = le32(p + 24), f.at = le32(p + 42);
        // The zip64 extra field: those of the three that had no room, in this order.
        for (usize e = 0; e + 4 <= extra;) {
            const u8* const field = p + kCentral + name + e;
            const usize length = le16(field + 2);
            if (length > extra - e - 4) break;
            if (le16(field) == 1) {
                usize taken = 0;
                for (u64* const n : {&f.size, &f.packed, &f.at}) {
                    if (*n != 0xffffffff || taken + 8 > length) continue;
                    *n = le64(field + 4 + taken);
                    taken += 8;
                }
            }
            e += 4 + length;
        }
        at += kCentral + name + extra + comment;
        // (A folder has an entry of its own, whose name ends with a '/'.)
        if (f.path.ends_with('/') || !stays_within(f.path)) continue;
        // (How many there are is what is counted here: an archive of more than 65535 says any number at its end.)
        if (files_.size() == kMostFiles) {
            why = "it has more files than are read of one pack: " + std::to_string(kMostFiles);
            return false;
        }
        files_.push_back(std::move(f));
    }
    // Of two of one name the last is the one that is found (ZipFile.Source.getEntryPos: the last that was put into the table).
    std::stable_sort(files_.begin(), files_.end(), by_path);
    usize kept = 0;
    for (usize i = 0; i < files_.size(); ++i) {
        if (i + 1 < files_.size() && files_[i].path == files_[i + 1].path) continue;
        if (kept != i) files_[kept] = std::move(files_[i]);
        ++kept;
    }
    files_.resize(kept);
    return true;
}

// Files.find(targetPath, MAX, isRegularFile) without FOLLOW_LINKS: a link is no regular file, and no folder that is gone into.
bool PackFiles::walk(const std::string& under, u32 deep, Allowance& may, std::vector<PackFile>& out, std::string& why) const {
    std::error_code ec;
    const fs::path folder = root_ + "/" + under;
    fs::directory_iterator it(folder, ec);
    if (ec) {
        why = "Failed to list path " + folder.string() + ": " + ec.message();
        return true;
    }
    for (const fs::directory_iterator end; it != end; it.increment(ec)) {
        if (ec) break;
        const std::string path = under + it->path().filename().string();
        if (!may.step(kWalkSteps) || !may.keep(sizeof(PackFile) + path.size())) {
            why = may.why();
            return false;
        }
        std::error_code of_it;
        const fs::file_status what = it->symlink_status(of_it);
        if (of_it) continue;
        if (fs::is_regular_file(what)) {
            if (path.size() > kMostName) continue;
            if (out.size() == kMostFiles) {
                why = "it has more files than are read of one pack: " + std::to_string(kMostFiles);
                return false;
            }
            out.push_back({path});
        } else if (fs::is_directory(what) && deep < kDeepest) {
            if (!walk(path + "/", deep + 1, may, out, why)) return false;
        }
    }
    return true;
}

void PackFiles::list(std::string_view under, Allowance& may, std::vector<PackFile>& out, std::string& why) const {
    if (own_) {
        for (u64 k = 0; k < own_->kinds().size(); ++k) {
            if (!own_has_[k]) continue;
            const OwnKind& kind = own_->kinds()[k];
            const std::string folder = "data/minecraft/" + std::string(kind.folder) + "/";
            for (u64 f = 0; f < kind.names.size(); ++f) {
                const std::string_view name = kind.names[f].substr(kind.names[f].find(':') + 1);
                PackFile& file = out.emplace_back();
                file.path.reserve(folder.size() + name.size() + kind.ending.size());
                file.path.append(folder).append(name).append(kind.ending);
                file.at = k, file.packed = f;
                if (!file.path.starts_with(under)) out.pop_back();
            }
        }
        return;
    }
    if (texts_) {
        for (u64 i = 0; i < texts_->size(); ++i)
            if ((*texts_)[i].first.starts_with(under)) out.push_back({(*texts_)[i].first, i});
        return;
    }
    if (archive_ < 0) {
        // Each folder on the way there is one, and no link to one: what lies behind a link is not the pack's.
        for (usize end = under.find('/'); end != std::string_view::npos; end = under.find('/', end + 1)) {
            std::error_code ec;
            if (!may.step(kWalkSteps) ||
                !fs::is_directory(fs::symlink_status(root_ + "/" + std::string(under.substr(0, end)), ec)))
                return;
        }
        const usize from = out.size();
        walk(std::string(under), 0, may, out, why);
        std::sort(out.begin() + static_cast<std::ptrdiff_t>(from), out.end(), by_path);
        return;
    }
    auto at = std::lower_bound(files_.begin(), files_.end(), under,
                               [](const PackFile& f, std::string_view path) { return f.path < path; });
    for (; at != files_.end() && at->path.starts_with(under); ++at) {
        if (!may.step(kEntrySteps)) {
            why = may.why();
            return;
        }
        out.push_back(*at);
    }
}

bool PackFiles::find(std::string_view path, PackFile& out) const {
    if (own_ || texts_) return false;  // (what is at its root is asked for so, and there is nothing)
    if (archive_ < 0) {
        std::error_code ec;
        if (!fs::is_regular_file(fs::symlink_status(root_ + "/" + std::string(path), ec))) return false;
        out = {std::string(path)};
        return true;
    }
    const auto at = std::lower_bound(files_.begin(), files_.end(), path,
                                     [](const PackFile& f, std::string_view name) { return f.path < name; });
    if (at == files_.end() || at->path != path) return false;
    out = *at;
    return true;
}

u64 PackFiles::length(const PackFile& file) const {
    if (archive_ >= 0) return file.packed;
    if (texts_) return (*texts_)[file.at].second.size();
    std::error_code ec;
    const auto size = fs::file_size(root_ + "/" + file.path, ec);
    return ec ? 0 : static_cast<u64>(size);
}

bool PackFiles::read(const PackFile& file, Allowance& may, std::string& out, std::string& why, u64 most) const {
    const auto no = [&](std::string what) {
        why = std::move(what);
        return false;
    };
    const auto takes = [&](u64 size) {
        if (size > most) return no("a file of " + std::to_string(size) + " bytes is not read");
        if (!may.read(size)) return no(may.why());
        out.resize(static_cast<usize>(size));
        return true;
    };
    if (!may.step(kOpenSteps)) return no(may.why());
    if (own_) {
        const u32 kind = static_cast<u32>(file.at);
        if (own_->kinds()[kind].rows) return no("what it holds is in the program's tables");
        const std::string_view text = own_->text(kind, static_cast<u32>(file.packed));
        if (!takes(text.size())) return false;
        std::copy(text.begin(), text.end(), out.begin());
        return true;
    }
    if (texts_) {
        const std::string& text = (*texts_)[file.at].second;
        return takes(text.size()) && (out = text, true);
    }
    if (archive_ < 0) {
        const base::File f = base::open_file((root_ + "/" + file.path).c_str(), base::kOpenRead);
        if (f < 0) return no(base::file_error());
        const i64 size = base::file_size(f);
        bool ok = size >= 0 ? takes(static_cast<u64>(size)) : no(base::file_error());
        if (ok && size > 0 && !base::pread_all(f, reinterpret_cast<u8*>(out.data()), out.size(), 0))
            ok = no("it could not be read");
        base::close_file(f);
        return ok;
    }
    u8 local[kLocal];
    const u64 whole = archive_size_ - begins_;  // (every place is counted from where the archive begins)
    if (file.at > whole || whole - file.at < kLocal || !base::pread_all(archive_, local, sizeof local, begins_ + file.at) ||
        le32(local) != kLocalSign)
        return no("ZipFile invalid LOC header (bad signature)");
    const u64 at = file.at + kLocal + le16(local + 26) + le16(local + 28);
    if (at > whole || file.packed > whole - at) return no("it ends behind the archive's end");
    if (!file.deflated && file.packed != file.size) return no("it is stored, and of another length than it says");
    if (file.packed > most) return no("a file of " + std::to_string(file.packed) + " bytes is not read");
    if (!takes(file.size)) return false;
    if (file.size == 0) return true;
    if (!file.deflated) {
        if (!base::pread_all(archive_, reinterpret_cast<u8*>(out.data()), out.size(), begins_ + at))
            return no("it could not be read");
        return true;
    }
    if (!may.read(file.packed)) return no(may.why());  // (any number of files may say that they are one and the same)
    std::vector<u8> packed(static_cast<usize>(file.packed));
    if (packed.empty() || !base::pread_all(archive_, packed.data(), packed.size(), begins_ + at) ||
        !world::inflate_bytes(packed, reinterpret_cast<u8*>(out.data()), out.size()))
        return no("it does not unpack to what the archive says of it");
    return true;
}

}  // namespace server::packs
