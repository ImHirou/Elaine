// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/tags.hpp"

#include <yyjson.h>

#include <algorithm>
#include <iterator>
#include <unordered_map>
#include <utility>

#include "base/log.hpp"
#include "proto/identifier.hpp"
#include "server/packs/json.hpp"

namespace server::packs {

namespace {
// What an entry of a tag costs, in steps of an Allowance; one put into a tag; an edge between two tags looked at.
constexpr u64 kEntrySteps = 30, kHoldSteps = 1, kEdgeSteps = 2;
constexpr usize kMostSaid = 4096;
}  // namespace

std::string TagEntry::shown() const { return (tag ? "#" : "") + id + (required ? "" : "?"); }

bool read_tag(std::string_view bytes, Allowance& may, bool& replaces, std::vector<TagEntry>& out, bool& began, std::string& why) {
    out.clear();
    replaces = began = false;
    Json json;
    if (!json.parse(bytes, why)) {
        // (A file of nothing is JsonNull to Gson, which is a document: the tag is there, and this adds nothing to it.)
        if (bytes.starts_with("\xEF\xBB\xBF")) bytes.remove_prefix(3);
        began = bytes.find_first_not_of(" \t\r\n") == std::string_view::npos;
        return false;
    }
    began = true;
    // ExtraCodecs.TAG_OR_ELEMENT_ID: "foo:bar", or "#foo:bar"
    const auto named = [&](yyjson_val* v, TagEntry& to) {
        std::string_view name = text_of(v);
        to.tag = name.starts_with('#');
        if (to.tag) name.remove_prefix(1);
        proto::Identifier id;
        if (!yyjson_is_str(v) || !proto::parse_identifier(name, id)) {
            why = "Not a valid resource location: " + std::string(name);
            return false;
        }
        to.id = std::string(id.ns) + ":" + std::string(id.path);
        return true;
    };
    yyjson_val* const values = member(json.root(), "values");
    if (!yyjson_is_arr(values)) {
        why = "No key values";
        return false;
    }
    usize i, n;
    yyjson_val* one;
    yyjson_arr_foreach(values, i, n, one) {
        if (!may.step(kEntrySteps) || !may.keep(2 * sizeof(TagEntry))) {
            why = may.why();
            return false;
        }
        TagEntry& entry = out.emplace_back();
        yyjson_val* id = one;
        if (yyjson_is_obj(one)) {
            yyjson_val* const required = member(one, "required");
            if (required && !yyjson_is_bool(required)) {
                why = "'required' is true or false";
                return false;
            }
            entry.required = !required || yyjson_get_bool(required);
            id = member(one, "id");
        }
        if (!named(id, entry)) return false;
        if (entry.id.size() > 15 && !may.keep(entry.id.size() + 17)) {
            why = may.why();
            return false;
        }
    }
    yyjson_val* const replace = member(json.root(), "replace");
    if (replace && !yyjson_is_bool(replace)) {
        why = "'replace' is true or false";
        return false;
    }
    replaces = yyjson_get_bool(replace);
    return true;
}

namespace {

// DependencySorter: a tag is built behind those it names. One that would close a circle is not waited for - and is not there when
// it is asked for, which a tag that needs it does not survive.
struct Sorter {
    Allowance& may;
    std::vector<std::vector<u32>> needs;  // by tag, each once
    // Which look at a tag was the last that came by it: that of reaches(), and that of the tag it was named by.
    std::vector<u32> looked, named;
    std::vector<u32> open;
    u32 look = 0;

    Sorter(Allowance& allowance, usize tags) : may(allowance), needs(tags), looked(tags, 0), named(tags, ~0u) {}

    // Whether `from` is needed by `to`, at any distance (isCyclic).
    bool reaches(u32 to, u32 from) {
        ++look;
        open.assign(1, to);
        looked[to] = look;
        while (!open.empty()) {
            const u32 at = open.back();
            open.pop_back();
            for (const u32 next : needs[at]) {
                if (!may.step(kEdgeSteps) || next == from) return true;
                if (looked[next] != look) looked[next] = look, open.push_back(next);
            }
        }
        return false;
    }
    void add(u32 from, u32 to) {
        // (What it is named by twice it needs once.)
        if (from == to || std::exchange(named[to], from) == from || !may.step(kEdgeSteps)) return;
        if (!reaches(to, from)) needs[from].push_back(to);
    }
    // Each behind what it needs, in the order they are asked for.
    void order(std::vector<u32>& out) {
        std::vector<bool> seen(needs.size());
        std::vector<std::pair<u32, usize>> on_the_way;
        for (u32 top = 0; top < needs.size(); ++top) {
            if (seen[top]) continue;
            seen[top] = true;
            on_the_way.push_back({top, 0});
            while (!on_the_way.empty()) {
                auto& [at, next] = on_the_way.back();
                if (next == needs[at].size()) {
                    out.push_back(at);
                    on_the_way.pop_back();
                } else if (const u32 to = needs[at][next++]; !seen[to]) {
                    seen[to] = true;
                    on_the_way.push_back({to, 0});
                }
            }
        }
    }
};

}  // namespace

TagFiles load_tags(const Resources& files, std::string_view folder) {
    TagFiles tags;
    Allowance& may = files.may();
    std::string bytes;
    files.each(folder, ".json", [&](const std::string& id, std::span<const Resources::Resource> stack) {
        for (const Resources::Resource& of : stack) {
            std::string why;
            std::vector<TagEntry> entries;
            bool replaces = false, began = false;
            const bool ok =
                files.read(of, bytes, why) && may.step(2 * bytes.size()) && read_tag(bytes, may, replaces, entries, began, why);
            if (may.over()) return;
            if (!ok)
                LOG_ERROR("Couldn't read tag list %s from %s in data pack %s: %s", id.c_str(), of.file.path.c_str(),
                          files.pack_of(of).id.c_str(), why.c_str());
            if (!ok && !began) continue;
            std::vector<TagEntry>& all_of_it = tags[id];
            if (!ok) continue;
            if (replaces) all_of_it.clear();
            for (TagEntry& e : entries) e.pack = of.pack;
            if (all_of_it.empty())
                all_of_it = std::move(entries);
            else
                all_of_it.insert(all_of_it.end(), std::make_move_iterator(entries.begin()),
                                 std::make_move_iterator(entries.end()));
        }
    });
    return tags;
}

std::vector<std::string> names_of_packs(const Resources& files) {
    std::vector<std::string> names;
    for (const Pack& p : files.packs()) names.push_back(p.id);
    return names;
}

std::vector<ResolvedTag> resolve_tags(const TagFiles& files, const std::function<u32(std::string_view id)>& number, u32 count,
                                      std::span<const std::string> packs, Allowance& may, std::vector<std::string>& log) {
    std::vector<ResolvedTag> out;
    std::vector<const TagFiles::value_type*> tags;
    std::unordered_map<std::string_view, u32> place;
    for (const auto& tag : files) {
        place.emplace(tag.first, static_cast<u32>(tags.size()));
        tags.push_back(&tag);
    }
    Sorter sorter(may, tags.size());
    for (const bool required : {true, false}) {  // (all that are required first: a circle is broken where one is not)
        std::fill(sorter.named.begin(), sorter.named.end(), ~0u);
        for (u32 t = 0; t < tags.size(); ++t)
            for (const TagEntry& e : tags[t]->second) {
                if (!e.tag || e.required != required) continue;
                may.of(e.pack);
                if (!may.step(kEntrySteps)) return out;
                if (const auto to = place.find(e.id); to != place.end()) sorter.add(t, to->second);
            }
    }
    std::vector<u32> order;
    sorter.order(order);

    std::vector<std::vector<u32>> held(tags.size());
    std::vector<bool> there(tags.size());
    // Which tag an entry, or another tag, was last put into: each is in one once, however often that names it.
    std::vector<u32> holds(count, ~0u), opened(tags.size(), ~0u);
    for (const u32 t : order) {  // tryBuildTag
        std::string missing;
        const auto add = [&](u32 entry) {
            if (std::exchange(holds[entry], t) == t) return true;
            if (!may.keep(2 * sizeof(u32))) return false;
            held[t].push_back(entry);
            return true;
        };
        for (const TagEntry& e : tags[t]->second) {
            may.of(e.pack);
            if (!may.step(kEntrySteps)) return out;
            bool found = false;
            if (e.tag) {
                const auto of = place.find(e.id);
                found = of != place.end() && there[of->second];
                if (found && of->second != t && std::exchange(opened[of->second], t) != t) {
                    if (!may.step(kHoldSteps * held[of->second].size())) return out;
                    for (const u32 entry : held[of->second])
                        if (!add(entry)) return out;
                }
            } else if (const u32 entry = number(e.id); entry != kNoSuchEntry) {
                found = true;
                if (entry != kLeftOutEntry && !add(entry)) return out;
            }
            if (found || !e.required) continue;
            if (missing.size() > kMostSaid) continue;  // (a line of the log is no longer)
            if (!missing.empty()) missing += ", ";
            missing += e.shown() + " (from " + (e.pack < packs.size() ? packs[e.pack] : std::string("?")) + ")";
        }
        there[t] = missing.empty();
        if (there[t]) continue;
        std::vector<u32>().swap(held[t]);
        log.push_back("Couldn't load tag " + tags[t]->first + " as it is missing following references: " + missing);
    }
    for (u32 t = 0; t < tags.size(); ++t)
        if (there[t]) out.push_back({tags[t]->first, std::move(held[t])});
    return out;
}

}  // namespace server::packs
