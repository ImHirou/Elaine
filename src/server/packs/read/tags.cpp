// SPDX-License-Identifier: GPL-3.0-or-later
// `tags/<registry>/*.json`: the tags of every registry (TagLoader.loadTagsForExistingRegistries, loadTagsForRegistry) - but those
// of functions, which are the functions' own (read/functions.cpp). docs/conventions/data-packs.md, "Tags".
#include <algorithm>
#include <utility>

#include "base/log.hpp"
#include "proto/gen/current.hpp"
#include "server/packs/kinds.hpp"
#include "server/packs/library.hpp"
#include "server/packs/numbers.hpp"
#include "server/packs/of_the_start.hpp"
#include "server/packs/tags.hpp"

namespace server::packs {

namespace {

namespace reg = proto::reg;
using Tag = proto::Tags::Tag;

// The jar's tags of a registry of which this run lacks some entries: one that names an entry which a filter has taken is no tag
// ("Couldn't load tag {} as it is missing following references" - so is one that names such a tag, and it holds that entry as
// well), and one whose file is wrong is in none.
std::vector<Tag> with_what_there_is(std::span<const Tag> all, const reg::Registry& r) {
    std::vector<Tag> out;
    for (const Tag& t : all) {
        if (!std::ranges::all_of(t.members, [&](u32 n) { return reg::carried(r, n); })) continue;
        Tag& kept = out.emplace_back(t);
        std::erase_if(kept.members, [&](u32 n) { return !reg::has(r, n); });
    }
    return out;
}

// What the files say of one registry's.
std::vector<Tag> read_registry(const Resources& files, const std::string& registry, const Numbers::Of& entries) {
    const TagFiles said = load_tags(files, "tags/" + registry);
    // (Of a kind that this server does not read yet a pack's entries are nowhere: a tag that names one goes without it, for it is
    // no mistake of the pack's, and the tag may be one that all the game goes by.)
    const bool unread = reg::registry_named(registry) && !takes_entries(registry);
    const auto number = [&](std::string_view id) {
        if (const u32 its = entries.find(id); its != Numbers::kNone) return its;
        const usize colon = id.find(':');
        const bool left_out =
            entries.wrong(id) ||
            (unread && !files.stack(id.substr(0, colon), registry + "/" + std::string(id.substr(colon + 1)) + ".json").empty());
        return left_out ? kLeftOutEntry : kNoSuchEntry;
    };
    std::vector<std::string> log;
    std::vector<Tag> out;
    if (files.may().over()) return out;
    for (ResolvedTag& t : resolve_tags(said, number, entries.count(), names_of_packs(files), files.may(), log))
        out.push_back({std::move(t.id), std::move(t.holds)});
    for (const std::string& line : log) LOG_ERROR("%s", line.c_str());
    return out;
}

// Whether these, in the order they were read, are what a set of tags has.
bool same(std::span<const proto::Tags::Registry> all, const std::vector<proto::Tags::Registry>& of) {
    return all.size() == of.size() && std::ranges::all_of(all, [&](const proto::Tags::Registry& r) {
               const auto its = std::ranges::lower_bound(of, r.key, {}, &proto::Tags::Registry::key);
               return its != of.end() && *its == r;
           });
}

// The tags that there were before `now` and are none of it, with what they held: proto::Tags::Use::kWalked. Of those that
// something which is read once can name - the jar's, and what there was as the server started -, so that there is an end of them.
std::vector<proto::Tags::Registry> what_is_gone(std::span<const proto::Tags::Registry> now, const proto::Tags& was) {
    const std::shared_ptr<const proto::Tags> started = of_the_start().tags;
    const auto named = [&](std::string_view registry, std::string_view name) {
        return proto::Tags::of_the_jar().find(registry, name) || (started && started->find(registry, name));
    };
    std::vector<proto::Tags::Registry> out;
    for (const std::string_view name : Numbers::registries()) {
        const std::string key = "minecraft:" + std::string(name);
        const auto its = std::ranges::find(now, key, &proto::Tags::Registry::key);
        const auto is_there = [&](const Tag& t) {
            return its != now.end() && std::ranges::binary_search(its->tags, t.name, {}, &Tag::name);
        };
        std::vector<Tag> gone;
        for (const std::span<const Tag> before : {was.of(key), was.gone_of(key)})
            for (const Tag& t : before)
                if (!is_there(t) && named(key, t.name)) gone.push_back(t);
        if (!gone.empty()) out.push_back({key, std::move(gone)});
    }
    return out;
}

}  // namespace

std::shared_ptr<const proto::Tags> read_tags(const Resources* files, const Numbers& numbers, const Library* last, bool whole) {
    const proto::Tags& jars = proto::Tags::of_the_jar();
    const proto::Tags& was = last && last->tags ? *last->tags : jars;
    std::vector<proto::Tags::Registry> all;
    bool another = false;
    for (const std::string_view name : Numbers::registries()) {
        const std::string registry(name), key = "minecraft:" + registry;
        const std::span<const Tag> own = jars.of(key);
        const reg::Registry* const r = reg::registry_named(registry);
        std::vector<Tag> its;
        if (files && (whole || files->touched("tags/" + registry))) {
            its = read_registry(*files, registry, numbers.of(registry));
        } else if (UNLIKELY(r && r->absent)) {
            its = with_what_there_is(own, *r);
        } else {
            its.assign(own.begin(), own.end());
        }
        // (TagLoader.loadPendingTags: "if (!tags.tags().isEmpty())" - of a registry that is left with none at a reload the tags
        // stay what they were: a filter has taken all, or the pack is gone that brought the only ones, as of effects and sounds.)
        if (last && its.empty()) its.assign(was.of(key).begin(), was.of(key).end());
        another |= !std::ranges::equal(its, own);
        if (!its.empty()) all.push_back({key, std::move(its)});
    }
    if (last && last->tags && same(all, last->tags->all())) return last->tags;
    std::vector<proto::Tags::Registry> gone = last ? what_is_gone(all, was) : std::vector<proto::Tags::Registry>();
    // (As the jar has them again - but for what a tag held that a pack brought as the server started, and which nobody has now.)
    if (!another && gone.empty()) return nullptr;
    return std::make_shared<const proto::Tags>(std::move(all), std::move(gone));
}

}  // namespace server::packs
