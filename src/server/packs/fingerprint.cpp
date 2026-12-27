// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/fingerprint.hpp"

#include <cstdio>
#include <string_view>

#include "server/packs/kinds.hpp"

namespace server::packs {

namespace {

// FNV-1a, 64 bits: nobody gains by two packs that have the same.
struct Hash {
    u64 is = 0xcbf29ce484222325ull;
    void add(std::string_view text) {
        for (const char c : text) is = (is ^ static_cast<u8>(c)) * 0x100000001b3ull;
        is = (is ^ 0xff) * 0x100000001b3ull;  // (where one ends: no text has that byte)
    }
};

}  // namespace

std::string fingerprint(const Reading& r) {
    constexpr std::string_view kTags = "tags/worldgen";
    Hash hash;
    bool any = false;
    std::string bytes, why;
    for (const Kind& kind : kinds()) {
        if (!kind.refuses || !kind.read() || !r.wants(kind.folder)) continue;
        any = true;
        hash.add(kind.folder);
        r.files.each(kind.folder, kind.ending, [&](const std::string& id, std::span<const Resources::Resource> stack) {
            hash.add(id);
            if (r.files.own(stack.back())) return;
            if (r.files.read(stack.back(), bytes, why)) hash.add(bytes);
        });
        for (const std::string_view tag : r.changed_tags_of(kind.folder)) {
            hash.add(tag);
            for (const std::string_view registry : Numbers::registries())
                if (const proto::Tags::Tag* const its = r.tags().find("minecraft:" + std::string(registry), tag))
                    for (const u32 member : its->members) hash.add(r.numbers.of(registry).name(member));
        }
    }
    // (What the packs' own files name by a tag of theirs is one of these.)
    if (any)
        r.files.each_file([&](std::string_view space, std::string_view path, std::span<const Resources::Resource> stack) {
            if (!path.starts_with(kTags)) return;
            for (const Resources::Resource& file : stack) {
                if (r.files.own(file) || !r.files.read(file, bytes, why)) continue;
                hash.add(space), hash.add(path), hash.add(bytes);
            }
        });
    if (!any) return {};
    char text[17];
    std::snprintf(text, sizeof text, "%016llx", static_cast<unsigned long long>(hash.is));
    return text;
}

}  // namespace server::packs
