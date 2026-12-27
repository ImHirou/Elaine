// SPDX-License-Identifier: GPL-3.0-or-later
#include "proto/tags.hpp"

#include <algorithm>
#include <atomic>
#include <cstdlib>

#include "base/buf.hpp"
#include "proto/registries.hpp"
#include "proto/static_data.hpp"
#include "proto/wire.hpp"

namespace proto {

constinit thread_local const Tags* t_tags = nullptr;

namespace {

// Registries as update_tags has them: [varint n] and n x ([key][varint tags] and as many [name][varint n][n x varint]).
void read(std::span<const u8> bytes, std::vector<Tags::Registry>& out) {
    Reader r(bytes);
    for (u32 registries = r.varint(); registries-- && r.ok;) {
        Tags::Registry& to = out.emplace_back();
        to.key = r.str(~0u);
        const u32 tags = r.varint();
        to.tags.resize(r.ok ? tags : 0);
        for (Tags::Tag& tag : to.tags) {
            tag.name = r.str(~0u);
            tag.members.resize(std::min<usize>(r.varint(), r.remaining()));
            for (u32& member : tag.members) member = r.varint();
        }
    }
    if (!r.ok || r.remaining() != 0) std::abort();  // generated data is corrupt
}

void sort(std::vector<Tags::Registry>& all) {
    std::sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.key < b.key; });
    for (Tags::Registry& r : all)
        std::sort(r.tags.begin(), r.tags.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
}

// RegistrySynchronization.networkSafeRegistries: those of the program (RegistryLayer.STATIC), and of those a pack may add to the
// ones that are synchronized.
bool told(const Tags::Registry& r) {
    const gen::reg::Registry* const added_to = gen::reg::registry_named(r.key);
    return !added_to || added_to->told;
}

}  // namespace

Tags::Tags(std::vector<Registry> all, std::vector<Registry> gone) : all_(std::move(all)), gone_(std::move(gone)) {
    static constinit std::atomic<u64> made{0};  // (whichever thread reads packs)
    number_ = made.fetch_add(1, std::memory_order_relaxed) + 1;
    sort(all_), sort(gone_);
    base::ByteBuf out;
    const auto varint = [&](usize n) { out.commit(put_varint(out.reserve(kVarIntMaxBytes), static_cast<u32>(n))); };
    const auto string = [&](std::string_view s) { out.commit(put_str(out.reserve(kVarIntMaxBytes + s.size()), s)); };
    const auto has = [](const Registry& r) { return !r.tags.empty() && told(r); };
    varint(static_cast<usize>(std::count_if(all_.begin(), all_.end(), has)));
    for (const Registry& r : all_) {
        if (!has(r)) continue;
        string(r.key), varint(r.tags.size());
        for (const Tag& tag : r.tags) {
            string(tag.name), varint(tag.members.size());
            u8* p = out.reserve(kVarIntMaxBytes * tag.members.size());
            for (const u32 member : tag.members) p = put_varint(p, member);
            out.commit(p);
        }
    }
    made_.assign(out.data, out.data + out.len);
    body_ = made_;
}

const Tags& Tags::of_the_jar() {
    static const Tags& jars = [] -> const Tags& {
        Tags& made = *new Tags;  // (never taken down: a thread that ends late may still ask)
        made.body_ = tags_body();
        read(made.body_, made.all_);
        read(tags_not_told(), made.all_);
        sort(made.all_);
        return made;
    }();
    return jars;
}

std::span<const Tags::Tag> Tags::in(const std::vector<Registry>& all, std::string_view registry) {
    const auto at =
        std::lower_bound(all.begin(), all.end(), registry, [](const Registry& r, std::string_view key) { return r.key < key; });
    return at != all.end() && at->key == registry ? std::span<const Tag>(at->tags) : std::span<const Tag>();
}
const Tags::Tag* Tags::find(std::span<const Tag> all, std::string_view name) {
    const auto at = std::lower_bound(all.begin(), all.end(), name, [](const Tag& t, std::string_view n) { return t.name < n; });
    return at != all.end() && at->name == name ? &*at : nullptr;
}

std::span<const Tags::Tag> Tags::of(std::string_view registry) const { return in(all_, registry); }
const Tags::Tag* Tags::find(std::string_view registry, std::string_view name) const { return find(of(registry), name); }
const Tags::Tag* Tags::find(std::string_view registry, std::string_view name, Use use) const {
    const Tag* const its = find(registry, name);
    return its || use == Use::kAsked || gone_.empty() ? its : find(in(gone_, registry), name);
}

}  // namespace proto
