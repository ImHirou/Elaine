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

void read_templates_of(std::span<TemplateFile> files, u32 threads, const TemplateLimits& most) {
    // (What is too much goes by their order, whoever reads how fast.)
    const auto too_much = [&](usize first, const char* of) {
        LOG_ERROR(
            "The structures of the data packs are more than this server keeps of them, %s: %s from %s, and %zu others, are not "
            "placed",
            of, plain_text(files[first].id).c_str(), files[first].from.c_str(), files.size() - first - 1);
    };
    u64 all = 0;
    usize many = 0;
    for (; many < files.size(); ++many)
        if ((all += files[many].files ? files[many].files->length(files[many].file) : files[many].bytes.size()) > most.kept)
            break;
    if (many < files.size()) too_much(many, "as they lie there");
    for (usize i = many; i < files.size(); ++i) files[i].bytes = {}, files[i].files.reset();
    side_by_side(many, threads, [&](usize i) {
        TemplateFile& f = files[i];
        std::string why;
        Allowance may;  // (of this file alone: PackFiles::read bounds one)
        if (f.files && !f.files->read(f.file, may, f.bytes, why)) {
            LOG_ERROR("Couldn't load structure %s from %s: %s", plain_text(f.id).c_str(), f.from.c_str(), why.c_str());
            f.bytes = {};
        }
        f.files.reset();  // (nobody asks for it again)
        f.bytes.shrink_to_fit();
        f.hash = hash_of(f.bytes), f.unpacked = length_unpacked(f.bytes);
    });
    all = 0;
    for (usize i = 0; i < many; ++i) {
        all += files[i].unpacked;
        if (all <= most.unpacked) continue;
        too_much(i, "unpacked");
        for (; i < many; ++i) files[i].bytes = {};
    }
}

std::unique_ptr<const worldgen::LoadedTemplate> WorldTemplates::load(u32 slot) const {
    const TemplateFile& f = files_[slot];
    if (f.bytes.empty()) return std::make_unique<const worldgen::LoadedTemplate>();  // (why is said)
    worldgen::LooseTemplate loose;
    nbt::upgrade::Said said;
    std::string why;
    if (read_template_file({reinterpret_cast<const u8*>(f.bytes.data()), f.bytes.size()}, loose, said, why)) {
        say_not_understood(said, f.id, f.from, telling_, told_);
        if (auto made = load_template(loose, why, f.unpacked * kMostRows + kFewRows)) {
            worldgen::turn_jigsaws(*made, words);
            return made;
        }
    }
    LOG_ERROR("Couldn't load structure %s from %s: %s. Nothing of it is placed", plain_text(f.id).c_str(), f.from.c_str(),
              why.c_str());
    return std::make_unique<const worldgen::LoadedTemplate>();
}

}  // namespace server::packs
