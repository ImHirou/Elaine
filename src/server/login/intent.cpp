// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/login/intent.hpp"

#include "base/types.hpp"

namespace server {

namespace {

constexpr std::string_view kId = "_id";  // ServerConnectionDetails.KEY_ID

// What is in front of the next `mark`, taken off `rest` with it. False: there is nothing left, not so much as an empty one.
bool next_part(std::string_view& rest, bool& more, char mark, std::string_view& part) {
    if (!more) return false;
    const usize at = rest.find(mark);
    part = rest.substr(0, at);
    more = at != std::string_view::npos;
    if (more) rest.remove_prefix(at + 1);
    return true;
}

int hex_digit(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

// java.net.URLDecoder.decode, in UTF-8. False: it throws. (Integer.parseInt takes a sign and the digits of other scripts between
// a '%' and what it stands for, and URLEncoder writes neither: here it is a mistake.)
bool url_decode(std::string_view in, std::string& out) {
    out.clear();
    for (usize i = 0; i < in.size(); ++i) {
        if (in[i] != '%') {
            out += in[i] == '+' ? ' ' : in[i];
            continue;
        }
        if (in.size() - i < 3) return false;
        const int high = hex_digit(in[i + 1]), low = hex_digit(in[i + 2]);
        if (high < 0 || low < 0) return false;
        out += static_cast<char>(high << 4 | low);
        i += 2;
    }
    return true;
}

std::string_view without_blanks(std::string_view s) {
    constexpr std::string_view kBlanks = " \t\n\v\f\r";
    const usize first = s.find_first_not_of(kBlanks);
    if (first == std::string_view::npos) return {};
    return s.substr(first, s.find_last_not_of(kBlanks) - first + 1);
}

}  // namespace

bool intent_property(std::string_view host, std::string_view key, std::string& value) {
    const usize query = host.find('?');
    if (query == std::string_view::npos || query + 1 == host.size()) return false;
    std::string_view rest = host.substr(query + 1), property;
    std::string name, said;
    bool found = false;
    for (bool more = true; next_part(rest, more, '&', property);) {  // QueryProperties.asMap: "buildKeepingLast"
        const usize equals = property.find('=');
        const bool has_value = equals != std::string_view::npos;
        if (!url_decode(property.substr(0, equals), name)) return false;
        if (!url_decode(has_value ? property.substr(equals + 1) : std::string_view(), said)) return false;
        if (name != key) continue;
        value = said;
        found = true;
    }
    return found;
}

bool accepts_connection(std::string_view ids, std::string_view host) {
    if (ids.empty()) return true;
    std::string said;
    if (!intent_property(host, kId, said)) return false;
    std::string_view id;
    for (bool more = true; next_part(ids, more, ',', id);) {
        id = without_blanks(id);
        if (!id.empty() && id == said) return true;
    }
    return false;
}

}  // namespace server
