// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/functions.hpp"

#include <yyjson.h>

#include <algorithm>
#include <unordered_map>
#include <utility>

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

// What a line costs, in steps of an Allowance, as it was measured: to read it against the commands there are, and by each of its
// bytes.
constexpr u64 kLineSteps = 300, kLineByteSteps = 8;
// ...an entry of a tag, a function put into one, and an edge between two tags looked at.
constexpr u64 kEntrySteps = 30, kHoldSteps = 1, kEdgeSteps = 2;
constexpr usize kMostSaid = 4096;

// Character.isLetterOrDigit, of what a macro's variable is called: a letter that is not ASCII counts as one, whatever it is.
bool good_variable(std::string_view name) {
    return std::all_of(name.begin(), name.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
               static_cast<u8>(c) >= 0x80;
    });
}

// What is kept of a line: the string it is, and what that has elsewhere. (Twice the first while the list of them grows.)
u64 line_bytes(std::string_view line) {
    return 2 * (sizeof(std::string) + sizeof(u32)) + (line.size() > 15 ? line.size() + 17 : 0);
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

bool read_function(std::string_view bytes, const LineCheck& check, Allowance& may, Function& out, std::string& why) {
    const std::string mended(proto::utf16_units(bytes) < 0 ? proto::mend_utf8(bytes) : bytes);
    std::string_view rest = mended, line;
    std::string joined;
    for (u32 number = 1; next_line(rest, line); ++number) {
        const u32 began = number;
        line = trim(line);
        if (!may.step(1 + line.size() / 8)) {
            why = may.why();
            return false;
        }
        if (line.ends_with('\\')) {  // shouldConcatenateNextLine
            joined = line;
            u64 length =
                proto::utf16_length(line);  // (StringBuilder.length() is there to be asked: the whole is not counted again)
            do {
                if (!next_line(rest, line)) {
                    why = "Line continuation at end of file";
                    return false;
                }
                ++number;
                line = trim(line);
                if (!may.step(1 + line.size() / 8)) {
                    why = may.why();
                    return false;
                }
                joined.pop_back();
                joined += line;
                length += proto::utf16_length(line) - 1;
                if (length > kMostLine) return fits(joined, why);  // (it says so)
            } while (joined.ends_with('\\'));
            line = joined;
        }
        if (!fits(line, why)) return false;
        if (line.empty() || line[0] == '#') continue;
        if (!may.step(kLineSteps + kLineByteSteps * line.size()) || !may.keep(line_bytes(line))) {
            why = may.why();
            return false;
        }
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
            out.macro = true;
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
    out.lines.shrink_to_fit(), out.numbers.shrink_to_fit();
    return true;
}

// ---------------------------------------------------------------------------- tags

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

void build_tags(const TagFiles& files, const Library& library, std::span<const std::string> packs, Allowance& may,
                std::vector<FunctionTag>& out, std::vector<std::string>& log) {
    std::vector<const TagFiles::value_type*> tags;
    std::unordered_map<std::string_view, u32> number;
    for (const auto& tag : files) {
        number.emplace(tag.first, static_cast<u32>(tags.size()));
        tags.push_back(&tag);
    }
    Sorter sorter(may, tags.size());
    for (const bool required : {true, false}) {  // (all that are required first: a circle is broken where one is not)
        std::fill(sorter.named.begin(), sorter.named.end(), ~0u);
        for (u32 t = 0; t < tags.size(); ++t)
            for (const TagEntry& e : tags[t]->second) {
                if (!e.tag || e.required != required) continue;
                may.of(e.pack);
                if (!may.step(kEntrySteps)) return;
                if (const auto to = number.find(e.id); to != number.end()) sorter.add(t, to->second);
            }
    }
    std::vector<u32> order;
    sorter.order(order);

    std::vector<std::vector<u32>> held(tags.size());
    std::vector<bool> there(tags.size());
    // Which tag a function, or another tag, was last put into: each is in one once, however often that names it.
    std::vector<u32> holds(library.functions.size(), ~0u), opened(tags.size(), ~0u);
    for (const u32 t : order) {  // tryBuildTag
        std::string missing;
        const auto add = [&](u32 function) {
            if (std::exchange(holds[function], t) == t) return true;
            if (!may.keep(2 * sizeof(u32))) return false;
            held[t].push_back(function);
            return true;
        };
        for (const TagEntry& e : tags[t]->second) {
            may.of(e.pack);
            if (!may.step(kEntrySteps)) return;
            bool found = false;
            if (e.tag) {
                const auto of = number.find(e.id);
                found = of != number.end() && there[of->second];
                if (found && of->second != t && std::exchange(opened[of->second], t) != t) {
                    if (!may.step(kHoldSteps * held[of->second].size())) return;
                    for (const u32 function : held[of->second])
                        if (!add(function)) return;
                }
            } else if (const Function* const f = library.function(e.id)) {
                found = true;
                if (!add(static_cast<u32>(f - library.functions.data()))) return;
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
}

}  // namespace server::packs
