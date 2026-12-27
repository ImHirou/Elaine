// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/functions.hpp"

#include <algorithm>
#include <utility>

#include "proto/wire.hpp"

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

void build_tags(const TagFiles& files, Functions& made, std::span<const std::string> packs, Allowance& may,
                std::vector<std::string>& log) {
    const auto place = [&](std::string_view id) {
        const Function* const f = made.function(id);
        return f ? static_cast<u32>(f - made.all.data()) : kNoSuchEntry;
    };
    for (ResolvedTag& t : resolve_tags(files, place, static_cast<u32>(made.all.size()), packs, may, log))
        made.tags.push_back({std::move(t.id), std::move(t.holds)});
}

}  // namespace server::packs
