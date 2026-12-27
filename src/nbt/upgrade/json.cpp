// SPDX-License-Identifier: GPL-3.0-or-later
#include "nbt/upgrade/json.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <vector>

#include "base/java_number.hpp"

namespace nbt::upgrade {

namespace {

constexpr u32 kNestingLimit = 255;      // JsonReader.DEFAULT_NESTING_LIMIT
constexpr usize kLongestNumber = 1024;  // (what fills its buffer is no number to peekNumber)

void put_unit(std::string& s, u32 unit) {  // DataOutput.writeUTF, of one char
    if (unit != 0 && unit < 0x80) {
        s += static_cast<char>(unit);
    } else if (unit < 0x800) {
        s += static_cast<char>(0xC0 | unit >> 6);
        s += static_cast<char>(0x80 | (unit & 0x3F));
    } else {
        s += static_cast<char>(0xE0 | unit >> 12);
        s += static_cast<char>(0x80 | (unit >> 6 & 0x3F));
        s += static_cast<char>(0x80 | (unit & 0x3F));
    }
}

// JsonReader, and JsonOps.convertTo of what it reads.
class Reader {
  public:
    Reader(sv text, bool strict) : p_(text.data()), end_(p_ + text.size()), strict_(strict) {}

    Json read() {
        Json to;
        if (!strict_ && sv(p_, end_).starts_with(")]}'\n")) p_ += 5;  // consumeNonExecutePrefix
        const int c = next();
        if (c == kNothing) {  // (Streams.parse: a document that is empty is a null)
            to.good = to.null = !bad_;
            return to;
        }
        if (c == kWrong) return to;
        to.tag = value(static_cast<char>(c), 0);
        const bool nothing = null_ && !to.tag;
        // (JsonParser.parseReader: "Did not consume the entire document." - the reader is lenient no more by then; of a null it
        // does not ask)
        if (!bad_ && !nothing) {
            strict_ = true;
            if (next() != kNothing) bad_ = true;
        }
        to.good = !bad_;
        to.null = nothing;
        to.as_tag = to.good && !null_ && !no_tag_;
        return to;
    }

  private:
    static constexpr int kNothing = -1, kWrong = -2;

    Tree fail() {
        bad_ = true;
        return {};
    }
    // nextNonWhitespace: it is taken.
    int next() {
        while (p_ != end_) {
            const char c = *p_++;
            if (c == '\n' || c == ' ' || c == '\r' || c == '\t') continue;
            if (c == '/') {
                if (p_ == end_) return c;
                if (strict_) return bad_ = true, kWrong;
                if (*p_ == '*') {
                    const usize to = sv(p_ + 1, end_).find("*/");
                    if (to == sv::npos) return bad_ = true, kWrong;
                    p_ += 1 + to + 2;
                    continue;
                }
                if (*p_ != '/') return c;
                line();
                continue;
            }
            if (c == '#') {
                if (strict_) return bad_ = true, kWrong;
                line();
                continue;
            }
            return static_cast<u8>(c);
        }
        return kNothing;
    }
    void line() {
        while (p_ != end_) {
            const char c = *p_++;
            if (c == '\n' || c == '\r') return;
        }
    }
    static bool ends_literal(char c) { return sv("\t\n\f\r ,:[]{}#/;=\\").find(c) != sv::npos; }

    std::string quoted(char quote) {
        std::string s;
        while (p_ != end_) {
            const char c = *p_++;
            if (strict_ && static_cast<u8>(c) < 0x20) break;
            if (c == quote) return s;
            if (c != '\\') {
                s += c;
                continue;
            }
            if (p_ == end_) break;
            const char e = *p_++;
            switch (e) {
                case 'u': {
                    u32 unit = 0;
                    if (end_ - p_ < 4) return bad_ = true, s;
                    const auto [to, err] = std::from_chars(p_, p_ + 4, unit, 16);
                    if (err != std::errc() || to != p_ + 4) return bad_ = true, s;
                    p_ += 4;
                    put_unit(s, unit);
                    break;
                }
                case 't': s += '\t'; break;
                case 'b': s += '\b'; break;
                case 'n': s += '\n'; break;
                case 'r': s += '\r'; break;
                case 'f': s += '\f'; break;
                case '\n':
                case '\'':
                    if (strict_) return bad_ = true, s;
                    [[fallthrough]];
                case '"':
                case '/':
                case '\\': s += e; break;
                default: return bad_ = true, s;
            }
        }
        bad_ = true;
        return s;
    }
    sv unquoted() {
        const char* const from = p_;
        while (p_ != end_ && !ends_literal(*p_)) ++p_;
        return {from, p_};
    }
    static Tree string(const std::string& s) { return text(s); }

    // JsonOps.convertTo: "value = primitive.getAsBigDecimal(); l = value.longValueExact()", and the smallest type that holds it.
    Tree number(sv s) {
        const bool minus = s[0] == '-';
        usize i = minus;
        std::string digits;
        i64 scale = 0;
        for (; i < s.size() && s[i] != 'e' && s[i] != 'E'; ++i) {
            if (s[i] == '.')
                scale = static_cast<i64>(s.size());  // (marks the point; the digits behind it are counted below)
            else
                digits += s[i];
        }
        if (scale != 0) scale = static_cast<i64>(i - s.find('.') - 1);
        if (i < s.size()) {
            i64 power = 0;
            const char* const from = s.data() + i + 1 + (s[i + 1] == '+');
            if (std::from_chars(from, s.data() + s.size(), power).ec != std::errc() || std::abs(power) > INT32_MAX)
                return fail_tag();
            scale -= power;
        }
        // NumberLimits.parseBigDecimal: "Number has unsupported scale"
        if (scale <= -10000 || scale >= 10000) return fail_tag();
        double d = 0;
        const char* const from = s.data();
        if (std::from_chars(from, from + s.size(), d).ec == std::errc::result_out_of_range) {
            // (a number too large is infinite, one too small is nought; which it was from_chars does not say)
            const usize first = digits.find_first_not_of('0');
            const bool large = first != sv::npos && static_cast<i64>(digits.size() - first) - scale > 0;
            d = large ? HUGE_VAL : 0.0;
            if (minus) d = -d;
        }
        // Is it whole? What is behind the point is noughts.
        while (scale > 0 && !digits.empty() && digits.back() == '0') digits.pop_back(), --scale;
        const usize first = digits.find_first_not_of('0');
        if (first == sv::npos) return of_byte(0);
        digits.erase(0, first);
        if (scale <= 0 && static_cast<i64>(digits.size()) - scale <= 19) {
            digits.append(static_cast<usize>(-scale), '0');
            if (minus) digits.insert(digits.begin(), '-');
            i64 l = 0;
            if (std::from_chars(digits.data(), digits.data() + digits.size(), l).ec == std::errc()) {
                if (l == static_cast<i8>(l)) return of_byte(static_cast<i8>(l));
                if (l == static_cast<i16>(l)) {
                    u8 b[2];
                    store_be16(b, static_cast<u16>(l));
                    return Tree::number(kShort, b);
                }
                if (l == static_cast<i32>(l)) return of_int(static_cast<i32>(l));
                return of_long(l);
            }
        }
        const float f =
            std::abs(d) > 3.4028235677973366e38 ? static_cast<float>(std::copysign(HUGE_VAL, d)) : static_cast<float>(d);
        return static_cast<double>(f) == d ? of_float(f) : of_double(d);
    }
    Tree fail_tag() {
        no_tag_ = true;
        return {};
    }

    // peekNumber: "-?(0|[1-9][0-9]*)(\.[0-9]+)?([eE][+-]?[0-9]+)?"
    static bool is_number(sv s) {
        usize i = 0;
        const auto digits = [&] {
            const usize from = i;
            while (i < s.size() && s[i] >= '0' && s[i] <= '9') ++i;
            return i - from;
        };
        if (i < s.size() && s[i] == '-') ++i;
        const usize whole = i;
        const usize n = digits();
        if (n == 0 || (n > 1 && s[whole] == '0')) return false;
        if (i < s.size() && s[i] == '.') {
            ++i;
            if (digits() == 0) return false;
        }
        if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
            ++i;
            if (i < s.size() && (s[i] == '+' || s[i] == '-')) ++i;
            if (digits() == 0) return false;
        }
        return i == s.size() && s.size() < kLongestNumber;
    }
    bool keyword(sv s, sv word) const {
        if (s.size() != word.size()) return false;
        for (usize i = 0; i < s.size(); ++i)
            if (s[i] != word[i] && (strict_ || s[i] != word[i] - 'a' + 'A')) return false;
        return true;
    }

    // A value whose first character was taken.
    Tree value(char c, u32 depth) {
        switch (c) {
            case '\'':
                if (strict_) return fail();
                [[fallthrough]];
            case '"': return string(quoted(c));
            case '[': return array(depth);
            case '{': return object(depth);
            case ',':
            case ';':
            case ']':
            case '}':
            case ':':
            case '=':
            case '\\':
            case '/':
            case '\f': return fail();
            default: break;
        }
        --p_;
        const sv s = unquoted();
        // (What ends a literal of these is only looked at leniently: "true=" is no true to a strict reader.)
        if (strict_ && p_ != end_ && sv("#/;=\\").find(*p_) != sv::npos) return fail();
        if (keyword(s, "true")) return of_bool(true);
        if (keyword(s, "false")) return of_bool(false);
        if (keyword(s, "null")) {
            null_ = true;
            return {};
        }
        if (is_number(s)) return number(s);
        if (strict_) return fail();
        return text(s);
    }

    Tree array(u32 depth) {
        if (depth >= kNestingLimit) return fail();
        Tree to = list();
        for (bool first = true; !bad_; first = false) {
            int c = next();
            if (c < 0) return fail();
            if (!first) {
                if (c == ']') return to;
                if (c != ',' && (c != ';' || strict_)) return fail();
                c = next();
                if (c < 0) return fail();
            } else if (c == ']') {
                return to;
            }
            if (c == ',' || c == ';' || c == ']') {  // (nothing between two commas is a null)
                if (strict_) return fail();
                --p_;
                null_ = true;
                continue;
            }
            push(to, value(static_cast<char>(c), depth + 1));
        }
        return to;
    }

    Tree object(u32 depth) {
        if (depth >= kNestingLimit) return fail();
        Tree to = map();
        for (bool first = true; !bad_; first = false) {
            int c = next();
            if (c < 0) return fail();
            if (!first) {
                if (c == '}') return to;
                if (c != ',' && (c != ';' || strict_)) return fail();
                c = next();
                if (c < 0) return fail();
            } else if (c == '}') {
                return to;
            }
            std::string name;
            if (c == '"' || (c == '\'' && !strict_)) {
                name = quoted(static_cast<char>(c));
            } else {
                --p_;
                if (strict_ || ends_literal(static_cast<char>(c))) return fail();
                name = unquoted();
            }
            c = bad_ ? kWrong : next();
            if (c == '=' && !strict_) {
                if (p_ != end_ && *p_ == '>') ++p_;
            } else if (c != ':') {
                return fail();
            }
            c = next();
            if (c < 0) return fail();
            Tree v = value(static_cast<char>(c), depth + 1);
            if (name.size() <= kMaxStringBytes) set(to, name, std::move(v));
        }
        return to;
    }

    const char* p_;
    const char* const end_;
    bool strict_;
    bool bad_ = false, null_ = false, no_tag_ = false;
};

void put_quoted(std::string& s, sv v) {  // JsonWriter.string
    s += '"';
    for (usize i = 0; i < v.size(); ++i) {
        const u8 c = static_cast<u8>(v[i]);
        const auto escaped = [&](u32 unit) {
            constexpr char kHex[] = "0123456789abcdef";
            s += "\\u";
            for (int at = 12; at >= 0; at -= 4) s += kHex[unit >> at & 15];
        };
        switch (c) {
            case '"': s += "\\\""; break;
            case '\\': s += "\\\\"; break;
            case '\t': s += "\\t"; break;
            case '\b': s += "\\b"; break;
            case '\n': s += "\\n"; break;
            case '\r': s += "\\r"; break;
            case '\f': s += "\\f"; break;
            default:
                if (c < 0x20) {
                    escaped(c);
                } else if (c == 0xC0 && i + 1 < v.size()) {  // (nought, as a tag has it)
                    escaped(0);
                    ++i;
                } else if (c == 0xE2 && i + 2 < v.size() && static_cast<u8>(v[i + 1]) == 0x80 &&
                           (static_cast<u8>(v[i + 2]) & 0xFE) == 0xA8) {
                    escaped(0x2000 | (static_cast<u32>(static_cast<u8>(v[i + 2])) & 0x3F));
                    i += 2;
                } else {
                    s += static_cast<char>(c);
                }
        }
    }
    s += '"';
}

void put_number(std::string& s, Type type, const u8* at) {
    switch (type) {
        case kFloat: s += base::java_float(number::as_float(type, at)); break;
        case kDouble: s += base::java_double(number::as_double(type, at)); break;
        default: s += std::to_string(number::as_long(type, at)); break;
    }
}

// NbtOps.convertTo(JsonOps), written.
void put_stable(std::string& s, const Tree& t) {
    if (s.size() > kMaxStringBytes) return;
    switch (t.type()) {
        case kEnd: s += "null"; break;
        case kString: put_quoted(s, t.str()); break;
        case kByteArray:
        case kIntArray:
        case kLongArray: {
            const Type of = t.element_type();
            s += '[';
            for (u32 i = 0; i < t.size() && s.size() <= kMaxStringBytes; ++i) {
                if (i) s += ',';
                put_number(s, of, t.numbers() + usize{i} * kFixedSize[of]);
            }
            s += ']';
            break;
        }
        case kList: {
            s += '[';
            bool first = true;
            if (t.items())
                for (const Tree& e : t.items()->all()) {
                    if (!first) s += ',';
                    first = false;
                    put_stable(s, e);
                }
            s += ']';
            break;
        }
        case kCompound: {
            if (const Tree* const aside = get(t, kAside); aside && !aside->numeric()) return put_stable(s, *aside);
            std::vector<const Tree::Entry*> all;
            if (t.fields())
                for (const Tree::Entry& e : t.fields()->all())
                    if (e.value && e.name() != kAside) all.push_back(&e);
            std::ranges::sort(all, {}, [](const Tree::Entry* e) { return e->name(); });
            s += '{';
            for (usize i = 0; i < all.size(); ++i) {
                if (i) s += ',';
                put_quoted(s, all[i]->name());
                s += ':';
                put_stable(s, all[i]->value);
            }
            s += '}';
            break;
        }
        default: put_number(s, t.type(), t.number_bytes()); break;
    }
}

}  // namespace

Json parse_json(sv text, bool strict) { return Reader(text, strict).read(); }

bool is_strict_json(const Tree& text) { return is_text(&text) && parse_json(text.str(), true).good; }

std::string json_object(sv name, sv value) {
    std::string s = "{";
    put_quoted(s, name);
    s += ':';
    put_quoted(s, value);
    return s += '}';
}

std::string translation_of(const Tree* text) {
    if (!is_text(text) || text->str().find("translate") == sv::npos) return {};
    const Json json = parse_json(text->str());
    return json.good ? std::string(text_or(get(json.tag, "translate"))) : std::string();
}

sv plain_translation_of(const Tree* text) {
    return text && text->type() == kCompound && text->size() == 1 ? text_or(get(*text, "translate")) : sv();
}

std::string stable_json(const Tree& t) {
    std::string s;
    put_stable(s, t);
    return s;
}

}  // namespace nbt::upgrade
