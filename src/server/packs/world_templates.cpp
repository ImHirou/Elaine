// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/world_templates.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <set>
#include <thread>

#include "base/log.hpp"
#include "base/platform.hpp"
#include "server/loaded_template.hpp"
#include "server/templates.hpp"

namespace server::packs {

namespace {

// Eight bytes at a time, each mixed into all that came before: thirty megabytes are three milliseconds. Nobody gains by two files
// that have the same number.
u64 hash_of(std::string_view bytes) {
    constexpr u64 kMix = 0x9e3779b97f4a7c15ull;
    u64 h = bytes.size() * kMix;
    const auto take = [&](u64 word) {
        h = (h ^ word) * kMix;
        h ^= h >> 32;
    };
    usize i = 0;
    for (; i + 8 <= bytes.size(); i += 8) take(load_le<u64>(reinterpret_cast<const u8*>(bytes.data()) + i));
    u64 last = 0;
    for (u32 k = 0; i < bytes.size(); ++i, k += 8) last |= u64{static_cast<u8>(bytes[i])} << k;
    take(last);
    return h;
}

// RFC 1952: the last four bytes of a gzipped file are its length unpacked. (One that unpacks to another is refused as it is
// read.)
u64 length_unpacked(std::string_view gzipped) {
    return gzipped.size() < 18 ? 0 : load_le<u32>(reinterpret_cast<const u8*>(gzipped.data()) + gzipped.size() - 4);
}

bool bytes_of(const TemplateFile& f, std::string& out, std::string& why) {
    if (!f.files) return out = f.bytes, true;
    Allowance may;  // (of this file alone: PackFiles::read bounds one)
    return f.files->read(f.file, may, out, why);
}

// fn(i) for every i under `count`, on so many threads - this one among them.
template <class F>
void side_by_side(usize count, u32 threads, F&& fn) {
    std::atomic<usize> next{0};
    const auto run = [&] {
        for (usize i; (i = next.fetch_add(1, std::memory_order_relaxed)) < count;) fn(i);
    };
    const usize more = std::min<usize>({threads, count, std::max(1u, std::thread::hardware_concurrency())});
    std::vector<std::thread> others;
    for (usize i = 1; i < more; ++i) others.emplace_back(run);
    run();
    for (std::thread& t : others) t.join();
}

// A name out of a pack, for the log: a stranger's, and no line of its own.
std::string plain_text(std::string text) {
    for (char& c : text)
        if (static_cast<u8>(c) < 0x20 || c == 0x7f) c = '?';
    return text;
}

}  // namespace

void look_through(std::span<TemplateFile> files, u32 threads) {
    // (Which are too many goes by their order, whoever reads how fast.)
    u64 all = 0;
    usize many = 0;
    for (; many < files.size(); ++many)
        if ((all += files[many].files ? files[many].files->length(files[many].file) : files[many].bytes.size()) >
            kMostLookedThrough)
            break;
    if (many < files.size())
        LOG_ERROR(
            "The structures of the data packs are more than the %llu MiB that are read of them: %s from %s, and %zu others, are "
            "not placed",
            static_cast<unsigned long long>(kMostLookedThrough >> 20), plain_text(files[many].id).c_str(),
            files[many].from.c_str(), files.size() - many - 1);
    side_by_side(many, threads, [&](usize i) {
        TemplateFile& f = files[i];
        std::string bytes, why;
        f.there = bytes_of(f, bytes, why);
        if (!f.there) {
            LOG_ERROR("Couldn't load structure %s from %s: %s", plain_text(f.id).c_str(), f.from.c_str(), why.c_str());
            return;
        }
        f.hash = hash_of(bytes);
    });
}

std::vector<std::vector<std::string>> pools_named_in(std::span<const TemplateFile> files, u32 threads) {
    std::vector<std::vector<std::string>> out(files.size());
    side_by_side(files.size(), threads, [&](usize i) {
        std::string bytes, why;
        if (!files[i].there || !bytes_of(files[i], bytes, why)) return;
        worldgen::LooseTemplate loose;
        nbt::upgrade::Said said;
        if (!read_template_file({reinterpret_cast<const u8*>(bytes.data()), bytes.size()}, loose, said, why)) return;
        const auto made = load_template(loose, why);
        if (!made) return;
        std::set<std::string_view> names;
        for (const auto& jigsaw : made->jigsaws) names.insert(made->names[jigsaw.pool]);
        out[i].assign(names.begin(), names.end());
    });
    return out;
}

std::unique_ptr<const worldgen::LoadedTemplate> WorldTemplates::load(u32 slot) const {
    const TemplateFile& f = files_[slot];
    auto none = [] { return std::make_unique<const worldgen::LoadedTemplate>(); };
    if (!f.there) return none();  // (which is said)
    std::string bytes, why;
    if (!bytes_of(f, bytes, why)) {
        why = "it was there when the server started, and now: " + why;
    } else if (hash_of(bytes) != f.hash) {
        why = "it is another file than when the server started. Start the server anew";
    } else if (loaded_.load(std::memory_order_relaxed) > kMostLoaded ||
               unpacked_.fetch_add(length_unpacked(bytes), std::memory_order_relaxed) > kMostUnpacked) {
        if (!said_.exchange(true, std::memory_order_relaxed))
            LOG_ERROR(
                "The structures of the data packs come to more than there is room and time for: %s from %s, and what comes after "
                "it, "
                "is not placed",
                plain_text(f.id).c_str(), f.from.c_str());
        return none();
    } else {
        worldgen::LooseTemplate loose;
        nbt::upgrade::Said said;
        if (read_template_file({reinterpret_cast<const u8*>(bytes.data()), bytes.size()}, loose, said, why)) {
            say_not_understood(said, f.id, f.from, telling_, told_);
            if (auto made = load_template(loose, why)) {
                loaded_.fetch_add(made->weighs(), std::memory_order_relaxed);
                return made;
            }
        }
    }
    LOG_ERROR("Couldn't load structure %s from %s: %s. Nothing of it is placed", plain_text(f.id).c_str(), f.from.c_str(),
              why.c_str());
    return none();
}

}  // namespace server::packs
