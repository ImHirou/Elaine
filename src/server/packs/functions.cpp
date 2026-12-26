// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/functions.hpp"

#include <yyjson.h>

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

#include "proto/identifier.hpp"
#include "proto/wire.hpp"
#include "server/packs/json.hpp"

namespace server::packs {

// ---------------------------------------------------------------------------- functions

namespace {

// String.trim: everything up to U+0020 goes, at both ends.
std::string_view trim(std::string_view s) {
    while (!s.empty() && static_cast<u8>(s.front()) <= ' ') s.remove_prefix(1);
    while (!s.empty() && static_cast<u8>(s.back()) <= ' ') s.remove_suffix(1);
    return s;
}

bool fits(std::string_view line, std::string& why) {
    if (LIKELY(line.size() <= kMostLine)) return true;  // (a unit is a byte at the least)
    const u32 length = proto::utf16_length(line);
    if (length <= kMostLine) return true;
    why = "Command too long: " + std::to_string(length) +
          " characters, contents: " + std::string(proto::mend_utf8(line.substr(0, 512))) + "...";
    return false;
}

// Character.isLetterOrDigit, of what a macro's variable is called: a letter that is not ASCII counts as one, whatever it is.
bool good_variable(std::string_view name) {
    return std::all_of(name.begin(), name.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
               static_cast<u8>(c) >= 0x80;
    });
}

// The next line of a file, as BufferedReader.readLine has it: "\n", "\r" and "\r\n" end one, and there is none behind the last.
bool next_line(std::string_view& rest, std::string_view& line) {
    if (rest.empty()) return false;
    const usize end = rest.find_first_of("\r\n");
    line = rest.substr(0, end);
    if (end == std::string_view::npos) {
        rest = {};
        return true;
    }
    rest.remove_prefix(end + (rest.substr(end).starts_with("\r\n") ? 2 : 1));
    return true;
}

}  // namespace

bool good_template(std::string_view line, std::string& why) {
    usize start = 0;
    for (usize at = line.find('$'); at != std::string_view::npos;) {
        if (at + 1 >= line.size() || line[at + 1] != '(') {
            at = line.find('$', at + 1);
            continue;
        }
        const usize end = line.find(')', at + 1);
        if (end == std::string_view::npos) {
            why = "Unterminated macro variable";
            return false;
        }
        const std::string_view name = line.substr(at + 2, end - at - 2);
        if (!good_variable(name)) {
            why = "Invalid macro variable name '" + std::string(name) + "'";
            return false;
        }
        start = end + 1;
        at = line.find('$', start);
    }
    if (start == 0) why = "No variables in macro";
    return start != 0;
}

bool read_function(std::string_view bytes, const LineCheck& check, Function& out, std::string& why) {
    const std::string mended(proto::utf16_units(bytes) < 0 ? proto::mend_utf8(bytes) : bytes);
    std::string_view rest = mended, line;
    std::string joined;
    for (u32 number = 1; next_line(rest, line); ++number) {
        const u32 began = number;
        line = trim(line);
        if (line.ends_with('\\')) {  // shouldConcatenateNextLine
            joined = line;
            do {
                if (!next_line(rest, line)) {
                    why = "Line continuation at end of file";
                    return false;
                }
                ++number;
                joined.pop_back();
                joined += trim(line);
                if (!fits(joined, why)) return false;
            } while (joined.ends_with('\\'));
            line = joined;
        }
        if (!fits(line, why)) return false;
        if (line.empty() || line[0] == '#') continue;
        const std::string on_line = " on line " + std::to_string(began);
        if (line[0] == '/') {
            why = "Unknown or invalid command '" + std::string(line) + "'" + on_line;
            if (line.starts_with("//")) {
                why += " (if you intended to make a comment, use '#' not '//')";
                return false;
            }
            std::string_view name = line.substr(1);
            usize end = 0;
            while (end < name.size() &&
                   ((name[end] >= '0' && name[end] <= '9') || (name[end] >= 'A' && name[end] <= 'Z') ||
                    (name[end] >= 'a' && name[end] <= 'z') || std::string_view("_-.+").find(name[end]) != std::string_view::npos))
                ++end;  // StringReader.readUnquotedString
            why += " (did you mean '" + std::string(name.substr(0, end)) + "'? Do not use a preceding forwards slash.)";
            return false;
        }
        if (line[0] == '$') {
            if (std::string wrong; !good_template(line.substr(1), wrong)) {
                why = "Can't parse function line " + std::to_string(began) + ": '" + std::string(line.substr(1)) + "': " + wrong;
                return false;
            }
        } else if (std::string wrong; check.good && !check.good(check.ctx, line, wrong)) {
            why = "Whilst parsing command" + on_line + ": " + wrong;
            return false;
        }
        out.lines.emplace_back(line);
        out.numbers.push_back(began);
    }
    return true;
}

bool is_macro(const Function& function) {
    return std::any_of(function.lines.begin(), function.lines.end(),
                       [](const std::string& line) { return line.starts_with('$'); });
}

// ---------------------------------------------------------------------------- tags

std::string TagEntry::shown() const { return (tag ? "#" : "") + id + (required ? "" : "?"); }

bool read_tag(std::string_view bytes, bool& replaces, std::vector<TagEntry>& out, bool& began, std::string& why) {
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
    std::vector<std::vector<u32>> needs;  // by tag
    // What all the looking for circles may cost: tags that name one another by the ten thousand are nobody's.
    u64 steps = 50'000'000;

    // Whether `from` is needed by `to`, at any distance (isCyclic).
    bool reaches(u32 to, u32 from) {
        std::vector<bool> seen(needs.size());
        std::vector<u32> open{to};
        seen[to] = true;
        while (!open.empty()) {
            const u32 at = open.back();
            open.pop_back();
            for (const u32 next : needs[at]) {
                if (steps == 0 || next == from) return true;
                --steps;
                if (!seen[next]) seen[next] = true, open.push_back(next);
            }
        }
        return false;
    }
    void add(u32 from, u32 to) {
        if (from != to && !reaches(to, from)) needs[from].push_back(to);
    }
    // Each behind what it needs, in the order they are asked for.
    void order(std::vector<u32>& out) {
        std::vector<bool> seen(needs.size());
        std::vector<std::pair<u32, usize>> open;
        for (u32 top = 0; top < needs.size(); ++top) {
            if (seen[top]) continue;
            seen[top] = true;
            open.push_back({top, 0});
            while (!open.empty()) {
                auto& [at, next] = open.back();
                if (next == needs[at].size()) {
                    out.push_back(at);
                    open.pop_back();
                } else if (const u32 to = needs[at][next++]; !seen[to]) {
                    seen[to] = true;
                    open.push_back({to, 0});
                }
            }
        }
    }
};

}  // namespace

void build_tags(const TagFiles& files, const Library& library, std::vector<FunctionTag>& out, std::vector<std::string>& log) {
    std::vector<const TagFiles::value_type*> tags;
    std::unordered_map<std::string_view, u32> number;
    for (const auto& tag : files) {
        number.emplace(tag.first, static_cast<u32>(tags.size()));
        tags.push_back(&tag);
    }
    Sorter sorter;
    sorter.needs.resize(tags.size());
    for (const bool required : {true, false})  // (all that are required first: a circle is broken where one is not)
        for (u32 t = 0; t < tags.size(); ++t)
            for (const TagEntry& e : tags[t]->second)
                if (e.tag && e.required == required)
                    if (const auto to = number.find(e.id); to != number.end()) sorter.add(t, to->second);
    std::vector<u32> order;
    sorter.order(order);

    std::vector<std::vector<u32>> held(tags.size());
    std::vector<bool> there(tags.size());
    constexpr usize kMostHeld = 10'000'000;  // of all of them: a tag may hold every function, and be one of thousands that do
    usize all_held = 0;
    for (const u32 t : order) {  // tryBuildTag
        std::unordered_set<u32> seen;
        std::string missing;
        const auto add = [&](u32 function) {
            if (seen.insert(function).second) held[t].push_back(function);
        };
        for (const TagEntry& e : tags[t]->second) {
            bool found = false;
            if (e.tag) {
                const auto of = number.find(e.id);
                found = of != number.end() && there[of->second];
                if (found && of->second != t)
                    for (const u32 function : held[of->second]) add(function);
            } else if (const Function* const f = library.function(e.id)) {
                found = true;
                add(static_cast<u32>(f - library.functions.data()));
            }
            if (found || !e.required) continue;
            if (!missing.empty()) missing += ", ";
            missing += e.shown() + " (from " + e.pack + ")";
        }
        all_held += held[t].size();
        if (all_held > kMostHeld) missing = "(the tags of these packs hold more functions than are kept)";
        there[t] = missing.empty();
        if (!there[t])
            log.push_back("Couldn't load tag " + tags[t]->first + " as it is missing following references: " + missing);
    }
    for (u32 t = 0; t < tags.size(); ++t)
        if (there[t]) out.push_back({tags[t]->first, std::move(held[t])});
}

}  // namespace server::packs
