// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/json.hpp"

#include <yyjson.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iterator>
#include <utility>
#include <vector>

#include "nbt/snbt.hpp"
#include "server/access.hpp"

namespace server::packs {

namespace {

constexpr u32 kDeepest = nbt::kTrusted.depth;

// The type a value comes to, without writing it: a list needs that of all its elements first. kEnd: null, which is left out.
nbt::Type type_of(yyjson_val* v) {
    switch (yyjson_get_type(v)) {
        case YYJSON_TYPE_OBJ: return nbt::kCompound;
        case YYJSON_TYPE_ARR: return nbt::kList;
        case YYJSON_TYPE_STR: return nbt::kString;
        case YYJSON_TYPE_BOOL: return nbt::kByte;
        case YYJSON_TYPE_NUM: break;
        default: return nbt::kEnd;
    }
    i64 whole = 0;
    if (yyjson_is_sint(v)) {
        whole = yyjson_get_sint(v);
    } else if (yyjson_is_uint(v) && yyjson_get_uint(v) <= static_cast<u64>(INT64_MAX)) {
        whole = static_cast<i64>(yyjson_get_uint(v));
    } else {
        // "BigDecimal.longValueExact()", which 1.0 and 1e3 have too
        const double d = yyjson_get_num(v);
        if (!(d == std::floor(d) && d >= -9223372036854775808.0 && d < 9223372036854775808.0))
            return static_cast<double>(static_cast<float>(d)) == d ? nbt::kFloat : nbt::kDouble;
        whole = static_cast<i64>(d);
    }
    if (whole == static_cast<i8>(whole)) return nbt::kByte;
    if (whole == static_cast<i16>(whole)) return nbt::kShort;
    return whole == static_cast<i32>(whole) ? nbt::kInt : nbt::kLong;
}
i64 whole_of(yyjson_val* v) {
    if (yyjson_is_bool(v)) return yyjson_get_bool(v);
    if (yyjson_is_sint(v)) return yyjson_get_sint(v);
    if (yyjson_is_uint(v)) return static_cast<i64>(yyjson_get_uint(v));
    return static_cast<i64>(yyjson_get_real(v));
}

bool put(nbt::Writer& w, yyjson_val* v, nbt::Type type, u32 deep, std::string& why) {
    switch (type) {
        case nbt::kByte: w.put_byte(static_cast<i8>(whole_of(v))); return true;
        case nbt::kShort: w.put_short(static_cast<i16>(whole_of(v))); return true;
        case nbt::kInt: w.put_int(static_cast<i32>(whole_of(v))); return true;
        case nbt::kLong: w.put_long(whole_of(v)); return true;
        case nbt::kFloat: w.put_float(static_cast<float>(yyjson_get_num(v))); return true;
        case nbt::kDouble: w.put_double(yyjson_get_num(v)); return true;
        case nbt::kString: w.put_string(text_of(v)); return true;
        default: break;
    }
    if (deep >= kDeepest) {
        why = "it goes deeper than " + std::to_string(kDeepest) + " lists and objects in one another";
        return false;
    }
    if (type == nbt::kCompound) {
        usize i, n;
        yyjson_val *key, *member;
        yyjson_obj_foreach(v, i, n, key, member) {
            const nbt::Type of = type_of(member);
            if (of == nbt::kEnd) continue;
            const std::string_view name = text_of(key);
            if (name.size() > nbt::kMaxStringBytes / 2) {  // (as Java's modified UTF-8 it may be longer)
                why = "a name in it is too long";
                return false;
            }
            base::ByteBuf mutf8(name.size() * 2 + 2);
            nbt::Writer(mutf8).put_string(name);
            w.entry(of, {reinterpret_cast<const char*>(mutf8.data) + 2, mutf8.len - 2});
            if (!put(w, member, of, deep + 1, why)) return false;
        }
        w.end_compound();
        return true;
    }
    // ListTag.write: elements of one type as they are, of several each as a compound - {"": x}, but for one that is a compound
    // and would not be taken for such a one itself.
    usize i, n;
    yyjson_val* element;
    nbt::Type all = nbt::kEnd;
    u32 count = 0;
    yyjson_arr_foreach(v, i, n, element) {
        const nbt::Type of = type_of(element);
        if (of == nbt::kEnd) continue;
        all = count == 0 || all == of ? of : nbt::kCompound;
        ++count;
    }
    w.begin_list(all, count);
    yyjson_arr_foreach(v, i, n, element) {
        const nbt::Type of = type_of(element);
        if (of == nbt::kEnd) continue;
        const bool wrapped =
            all == nbt::kCompound && (of != nbt::kCompound || (yyjson_obj_size(element) == 1 && yyjson_obj_getn(element, "", 0)));
        if (!wrapped) {
            if (!put(w, element, of, deep + 1, why)) return false;
            continue;
        }
        w.entry(of, "");
        if (!put(w, element, of, deep + 1, why)) return false;
        w.end_compound();
    }
    return true;
}

// What of a component a tag is: its fields are written in the order of its codec, whatever order they were typed in; what is
// nobody's codec's - a payload, an item's data - as it lies there.
enum class Part : u8 { kText, kEvent, kRaw };

// ComponentSerialization's: the contents (each its own fields in this order), `extra`, Style.Serializer.MAP_CODEC. And of what a
// click or a hover does what is particular to it, then the `action` (KeyDispatchCodec.encode).
constexpr std::string_view kFields[] = {
    "text",       "translate",     "keybind",    "score",       "selector",    "nbt",          "interpret", "plain",
    "atlas",      "sprite",        "player",     "hat",         "fallback",    "with",         "separator", "block",
    "entity",     "storage",       "source",     "extra",       "color",       "shadow_color", "bold",      "italic",
    "underlined", "strikethrough", "obfuscated", "click_event", "hover_event", "insertion",    "font",      "id",
    "count",      "components",    "uuid",       "name",        "objective",   "value",        "url",       "path",
    "command",    "page",          "dialog",     "payload",     "action",
};
usize place_of(std::string_view field) {
    return static_cast<usize>(std::find(std::begin(kFields), std::end(kFields), field) - std::begin(kFields));
}
Part part_of(Part of, std::string_view field) {
    if (of == Part::kText) {
        if (field == "click_event" || field == "hover_event" || field == "score") return Part::kEvent;
        if (field == "extra" || field == "with" || field == "separator" || field == "fallback") return Part::kText;
    }
    return of == Part::kEvent && (field == "value" || field == "name") ? Part::kText : Part::kRaw;
}

void write(yyjson_mut_doc* doc, nbt::Tag tag, yyjson_mut_val*& out, Part of, u32 deep) {
    switch (tag.type) {
        case nbt::kByte:
            out = tag.as_int() == 0 || tag.as_int() == 1 ? yyjson_mut_bool(doc, tag.as_int() != 0)
                                                         : yyjson_mut_sint(doc, tag.as_int());
            return;
        case nbt::kShort:
        case nbt::kInt:
        case nbt::kLong: out = yyjson_mut_sint(doc, tag.as_long()); return;
        case nbt::kFloat:
        case nbt::kDouble: {
            const double d = tag.as_double();
            out = yyjson_mut_real(doc, std::isfinite(d) ? d : 0.0);
            return;
        }
        case nbt::kString: {
            const std::string text = nbt::to_utf8(tag.str());
            out = yyjson_mut_strncpy(doc, text.data(), text.size());
            return;
        }
        default: break;
    }
    if (tag.type == nbt::kCompound) {
        out = yyjson_mut_obj(doc);
        if (deep >= kDeepest) return;
        std::vector<std::pair<std::string, nbt::Tag>> fields;
        for (const nbt::Tag entry : tag.entries()) fields.emplace_back(nbt::to_utf8(entry.name()), entry);
        if (of != Part::kRaw)
            std::stable_sort(fields.begin(), fields.end(),
                             [](const auto& a, const auto& b) { return place_of(a.first) < place_of(b.first); });
        for (const auto& [name, entry] : fields) {
            yyjson_mut_val* value = nullptr;
            write(doc, entry, value, part_of(of, name), deep + 1);
            yyjson_mut_obj_add(out, yyjson_mut_strncpy(doc, name.data(), name.size()), value);
        }
        return;
    }
    out = yyjson_mut_arr(doc);
    if (deep >= kDeepest || !tag.collection()) return;
    for (const nbt::Tag element : tag.elements()) {
        yyjson_mut_val* value = nullptr;
        write(doc, element, value, of, deep + 1);
        yyjson_mut_arr_append(out, value);
    }
}

// JsonWriter.string, of a writer that is not html-safe.
void quote(std::string_view text, std::string& out) {
    out += '"';
    for (usize i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (static_cast<u8>(c) < 0x20) {
            constexpr std::string_view kNamed = "\b\t\n\f\r", kNames = "btnfr", kHex = "0123456789abcdef";
            out += '\\';
            if (const usize at = kNamed.find(c); at != std::string_view::npos) {
                out += kNames[at];
            } else {
                out += "u00";
                out += kHex[static_cast<u8>(c) >> 4];
                out += kHex[static_cast<u8>(c) & 15];
            }
        } else if (const std::string_view three = text.substr(i, 3); three == "\u2028" || three == "\u2029") {
            out += three == "\u2028" ? "\\u2028" : "\\u2029";
            i += 2;
        } else {
            out += c;
        }
    }
    out += '"';
}

void write_indented(yyjson_val* v, u32 deep, std::string& out) {
    const auto line = [&](u32 of) {
        out += '\n';
        out.append(usize{of} * 2, ' ');
    };
    usize i, n;
    if (yyjson_is_str(v)) return quote(text_of(v), out);
    if (yyjson_is_obj(v)) {
        yyjson_val *key, *value;
        out += '{';
        yyjson_obj_foreach(v, i, n, key, value) {
            if (i != 0) out += ',';
            line(deep + 1);
            quote(text_of(key), out);
            out += ": ";
            write_indented(value, deep + 1, out);
        }
        if (yyjson_obj_size(v) != 0) line(deep);
        out += '}';
        return;
    }
    if (yyjson_is_arr(v)) {
        yyjson_val* element;
        out += '[';
        yyjson_arr_foreach(v, i, n, element) {
            if (i != 0) out += ',';
            line(deep + 1);
            write_indented(element, deep + 1, out);
        }
        if (yyjson_arr_size(v) != 0) line(deep);
        out += ']';
        return;
    }
    usize length = 0;
    char* const text = yyjson_val_write(v, YYJSON_WRITE_NOFLAG, &length);
    if (text) out.append(text, length);
    std::free(text);
}

}  // namespace

Json::~Json() { yyjson_doc_free(doc_); }

bool Json::parse(std::string_view bytes, std::string& why, bool first, usize most) {
    yyjson_doc_free(doc_);
    doc_ = nullptr;
    if (bytes.size() > most) {
        why = "JSON of " + std::to_string(bytes.size()) + " bytes is not read";
        return false;
    }
    text_ = file_text(bytes);
    yyjson_read_err err{};
    doc_ = yyjson_read_opts(text_.data(), text_.size(), first ? YYJSON_READ_STOP_WHEN_DONE : YYJSON_READ_NOFLAG, nullptr, &err);
    if (doc_) return true;
    why = err.msg ? err.msg : "it is no JSON";
    const std::string_view before = std::string_view(text_).substr(0, err.pos);
    const usize line = before.find_last_of('\n');
    why += " at line " + std::to_string(std::count(before.begin(), before.end(), '\n') + 1) + " column " +
           std::to_string(before.size() - (line == std::string_view::npos ? 0 : line + 1) + 1);
    return false;
}

yyjson_val* Json::root() const { return yyjson_doc_get_root(doc_); }

std::string_view text_of(yyjson_val* string) {
    return yyjson_is_str(string) ? std::string_view(yyjson_get_str(string), yyjson_get_len(string)) : std::string_view();
}

yyjson_val* section_of(yyjson_val* object, std::string_view name) {
    yyjson_val *found = nullptr, *key, *value;
    usize i, n;
    yyjson_obj_foreach(object, i, n, key, value) {
        if (text_of(key) == name) found = value;
    }
    return found;
}

yyjson_val* member(yyjson_val* object, std::string_view name) {
    yyjson_val* const found = section_of(object, name);
    return yyjson_is_null(found) ? nullptr : found;
}

bool to_tag(yyjson_val* value, base::ByteBuf& out, std::string& why) {
    const nbt::Type type = type_of(value);
    if (type == nbt::kEnd) {
        why = "there is nothing in it";
        return false;
    }
    nbt::Writer w(out);
    w.root(type);
    return put(w, value, type, 0, why);
}

static std::string written(nbt::Tag tag, Part of) {
    yyjson_mut_doc* doc = yyjson_mut_doc_new(nullptr);
    yyjson_mut_val* root = nullptr;
    write(doc, tag, root, of, 0);
    char* text = yyjson_mut_val_write(root, YYJSON_WRITE_NOFLAG, nullptr);
    std::string out = text ? text : "\"\"";
    std::free(text);
    yyjson_mut_doc_free(doc);
    return out;
}
std::string component_json(nbt::Tag tag) { return written(tag, Part::kText); }
std::string json_of(nbt::Tag tag) { return written(tag, Part::kRaw); }

std::string minified(yyjson_val* value) {
    usize length = 0;
    char* const text = yyjson_val_write(value, YYJSON_WRITE_NOFLAG, &length);
    std::string out = text ? std::string(text, length) : "null";
    std::free(text);
    return out;
}

std::string indented(std::string_view json) {
    Json read;
    std::string out, why;
    if (read.parse(json, why)) write_indented(read.root(), 0, out);
    return out;
}

}  // namespace server::packs
