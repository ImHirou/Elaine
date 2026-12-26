// SPDX-License-Identifier: GPL-3.0-or-later
// ComponentUtils.formatList and its kin: many things as one text, as a command says them.
#pragma once

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include "text/text.hpp"

namespace server {

// formatList(values, separator): the one as it is, or all of them with the separator between.
inline text::Text format_list(std::vector<text::Text> each, const text::Text& separator) {
    if (each.size() == 1) return std::move(each[0]);
    text::Text all;
    for (usize i = 0; i < each.size(); ++i) {
        if (i) all.append(text::Text(separator));
        all.append(std::move(each[i]));
    }
    return all;
}
// ...with DEFAULT_SEPARATOR: grey commas.
inline text::Text format_list(std::vector<text::Text> each) {
    return format_list(std::move(each), text::Text::literal(", ").color(text::Color::kGray));
}
// formatList(Collection<String>): in the order of the alphabet, in green. (String.compareTo, of what is ASCII; two names with a
// letter beyond U+FFFF and one just below that would stand the other way round.)
inline text::Text format_names(std::vector<std::string> names) {
    std::sort(names.begin(), names.end());
    std::vector<text::Text> each;
    each.reserve(names.size());
    for (const std::string& name : names) each.push_back(text::Text::literal(name).color(text::Color::kGreen));
    return format_list(std::move(each));
}

}  // namespace server
