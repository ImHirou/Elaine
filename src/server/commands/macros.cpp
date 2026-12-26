// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/commands/macros.hpp"

#include <algorithm>

#include "base/java_number.hpp"
#include "nbt/snbt.hpp"
#include "proto/wire.hpp"

namespace server::macros {

namespace {

// StringTemplate.isValidVariableName: "Character.isLetterOrDigit(c) || c == '_'". (What is no ASCII is taken for a letter.)
bool good_name(std::string_view name) {
    return std::all_of(name.begin(), name.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
               static_cast<u8>(c) >= 0x80;
    });
}

}  // namespace

bool read(std::string_view line, std::vector<std::string>& parameters, Template& out) {
    out = {};
    usize start = 0;
    for (usize at = line.find('$'); at != std::string_view::npos;) {
        if (at + 1 >= line.size() || line[at + 1] != '(') {
            at = line.find('$', at + 1);
            continue;
        }
        const usize end = line.find(')', at + 1);
        if (end == std::string_view::npos) return false;
        const std::string_view name = line.substr(at + 2, end - at - 2);
        if (!good_name(name)) return false;
        out.segments.emplace_back(line.substr(start, at - start));
        const auto known = std::find(parameters.begin(), parameters.end(), name);
        out.variables.push_back(static_cast<u32>(known - parameters.begin()));
        if (known == parameters.end()) parameters.emplace_back(name);
        start = end + 1;
        at = line.find('$', start);
    }
    if (start == 0) return false;
    if (start != line.size()) out.segments.emplace_back(line.substr(start));
    return true;
}

bool fill(const Template& line, const std::vector<std::string>& values, std::string& out) {
    out.clear();
    for (usize i = 0; i < line.segments.size(); ++i) {
        out += line.segments[i];
        if (i < line.variables.size()) out += values[line.variables[i]];
        if (UNLIKELY(out.size() > kMostLine) && proto::utf16_length(out) > kMostLine)
            return false;  // (a unit is a byte at least)
    }
    return true;
}

std::string text_of(nbt::Tag tag) {
    switch (tag.type) {
        case nbt::kFloat:
        case nbt::kDouble: return base::java_decimal(tag.as_double());
        case nbt::kByte:
        case nbt::kShort:
        case nbt::kInt:
        case nbt::kLong: return std::to_string(tag.as_long());
        case nbt::kString: return nbt::to_utf8(tag.str());
        default: break;
    }
    std::string out;
    nbt::print_snbt(tag, out);
    return out;
}

i32 hash_of(const std::vector<std::string>& parameters) {
    u32 all = 1;
    for (const std::string& name : parameters) {
        u32 one = 0;  // String.hashCode, by UTF-16 units
        for (usize i = 0; i < name.size();) {
            const u8 first = static_cast<u8>(name[i]);
            const usize n = first < 0x80 ? 1 : first < 0xE0 ? 2 : first < 0xF0 ? 3 : 4;
            u32 c = n == 1 ? first : first & (0x7Fu >> n);
            for (usize k = 1; k < n && i + k < name.size(); ++k) c = c << 6 | (static_cast<u8>(name[i + k]) & 0x3Fu);
            if (c >= 0x10000) one = one * 31 + (0xD800 + ((c - 0x10000) >> 10)), c = 0xDC00 + (c & 0x3FF);
            one = one * 31 + c;
            i += n;
        }
        all = all * 31 + one;
    }
    return static_cast<i32>(all);
}

}  // namespace server::macros
