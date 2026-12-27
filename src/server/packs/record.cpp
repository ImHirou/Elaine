// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/record.hpp"

#include <yyjson.h>

#include <cstdio>
#include <cstdlib>

#include "proto/identifier.hpp"
#include "proto/tags.hpp"
#include "server/packs/json.hpp"
#include "text/component.hpp"

namespace server::packs {

namespace {

std::string shown(yyjson_val* v) {
    char* const text = yyjson_val_write(v, 0, nullptr);
    std::string out = text ? text : "null";
    std::free(text);
    if (out.size() > 120) out.resize(120), out += "...";
    return out;
}
std::string shown(float v) {
    char text[32];
    std::snprintf(text, sizeof text, "%g", static_cast<double>(v));
    return text;
}

// Number.intValue of what Gson has read (LazilyParsedNumber): the low 32 bits of a whole number, and of any other what stands
// before its point.
i32 low_bits(yyjson_val* v) {
    if (yyjson_is_uint(v)) return static_cast<i32>(yyjson_get_uint(v));
    if (yyjson_is_sint(v)) return static_cast<i32>(yyjson_get_sint(v));
    const double d = std::fmod(std::trunc(yyjson_get_real(v)), 4294967296.0);
    return static_cast<i32>(static_cast<i64>(d));
}

}  // namespace

i32 Record::int_of(yyjson_val* number) { return low_bits(number); }

Record::Record(const Reading& r, yyjson_val* json, nbt::Tag tag, std::string& why) : r_(r), json_(json), tag_(tag), why_(why) {
    if (!yyjson_is_obj(json_)) no("Not a JSON object: " + shown(json_));
}

bool Record::no(std::string what) {
    if (good_) why_ = std::move(what);
    return good_ = false;
}

yyjson_val* Record::field(std::string_view key) const { return good_ ? member(json_, key) : nullptr; }
yyjson_val* Record::needed(std::string_view key) {
    yyjson_val* const its = field(key);
    if (!its) no("No key " + std::string(key) + " in " + shown(json_));
    return its;
}

i32 Record::whole(std::string_view key, i32 least, i32 most) {
    yyjson_val* const v = needed(key);
    if (!v) return 0;
    if (!yyjson_is_num(v)) return no("Not a number: " + shown(v)), 0;
    const i32 its = int_of(v);
    if (its >= least && its <= most) return its;
    no("Value " + std::to_string(its) + " outside of range [" + std::to_string(least) + ":" + std::to_string(most) + "] (" +
       std::string(key) + ")");
    return 0;
}
i32 Record::whole_or(std::string_view key, i32 otherwise, i32 least, i32 most) {
    return has(key) ? whole(key, least, most) : otherwise;
}

float Record::number(std::string_view key, float least, float most) {
    yyjson_val* const v = needed(key);
    if (!v) return 0.0f;
    if (!yyjson_is_num(v)) return no("Not a number: " + shown(v)), 0.0f;
    const float its = static_cast<float>(yyjson_get_num(v));
    // (Float.compareTo: a nought with a sign is less than one without.)
    if (its >= least && its <= most && !(its == 0.0f && least == 0.0f && std::signbit(its) && !std::signbit(least))) return its;
    no("Value " + shown(its) + " outside of range [" + shown(least) + ":" + shown(most) + "] (" + std::string(key) + ")");
    return 0.0f;
}
float Record::number_or(std::string_view key, float otherwise, float least, float most) {
    return has(key) ? number(key, least, most) : otherwise;
}

double Record::real(std::string_view key) {
    yyjson_val* const v = needed(key);
    if (v && !yyjson_is_num(v)) no("Not a number: " + shown(v));
    return good_ ? yyjson_get_num(v) : 0.0;
}

Record::Range Record::range(std::string_view key) {
    yyjson_val* const v = needed(key);
    if (!v) return {};
    if (yyjson_is_num(v)) return {yyjson_get_num(v), yyjson_get_num(v)};
    Range out;
    within(key, [&](Record& its) {
        for (const auto& [name, end] : {std::pair{"min", &out.min}, std::pair{"max", &out.max}})
            if (yyjson_val* const at = its.json(name); at && !yyjson_is_num(at))
                its.no("Not a number: " + shown(at));
            else if (at)
                *end = yyjson_get_num(at);
        if (out.min > out.max) its.no("Swapped bounds in range: " + shown(v));
    });
    return out;
}

bool Record::flag(std::string_view key) {
    yyjson_val* const v = needed(key);
    if (v && !yyjson_is_bool(v)) no("Not a boolean: " + shown(v));
    return good_ && yyjson_get_bool(v);
}
bool Record::flag_or(std::string_view key, bool otherwise) { return has(key) ? flag(key) : otherwise; }

std::string Record::text(std::string_view key) {
    yyjson_val* const v = needed(key);
    if (v && !yyjson_is_str(v)) no("Not a string: " + shown(v));
    return good_ ? std::string(text_of(v)) : std::string();
}
std::string Record::text_or(std::string_view key, std::string_view otherwise) {
    return has(key) ? text(key) : std::string(otherwise);
}

std::vector<u8> Record::shown_text(std::string_view key) {
    yyjson_val* const v = needed(key);
    base::ByteBuf out;
    if (v && text::transcode(tag(key), out) != text::Result::kOk)
        no("Not a text component: " + shown(v) + " (" + std::string(key) + ")");
    return good_ ? std::vector<u8>(out.data, out.data + out.len) : std::vector<u8>();
}
std::vector<u8> Record::shown_text_or_none(std::string_view key) { return has(key) ? shown_text(key) : std::vector<u8>(); }

bool Record::is_id(yyjson_val* value, std::string& full) {
    proto::Identifier id;
    if (!yyjson_is_str(value) || !proto::parse_identifier(text_of(value), id)) return false;
    full.assign(id.ns).append(":").append(id.path);
    return true;
}
bool Record::is_record(yyjson_val* value) { return yyjson_is_obj(value); }
std::string Record::id(std::string_view key) {
    std::string full;
    if (yyjson_val* const v = needed(key); v && !is_id(v, full)) no("Not a valid resource location: " + shown(v));
    return full;
}
std::string Record::id_or(std::string_view key, std::string_view otherwise) {
    return has(key) ? id(key) : std::string(otherwise);
}

u32 Record::one_of(std::string_view key, std::span<const std::string_view> names) {
    const std::string its = text(key);
    for (u32 i = 0; good_ && i < names.size(); ++i)
        if (names[i] == its) return i;
    no("Unknown element name:" + its + " (" + std::string(key) + ")");
    return 0;
}
u32 Record::one_of_or(std::string_view key, std::span<const std::string_view> names, u32 otherwise) {
    return has(key) ? one_of(key, names) : otherwise;
}

u32 Record::entry_of(yyjson_val* value, std::string_view registry) {
    std::string full;
    if (!is_id(value, full)) return no("Not a valid resource location: " + shown(value)), Numbers::kNone;
    const u32 number = r_.numbers.find(registry, full);
    if (number == Numbers::kNone) no("Failed to get element " + full + " from registry minecraft:" + std::string(registry));
    return number;
}
u32 Record::entry(std::string_view key, std::string_view registry) {
    yyjson_val* const v = needed(key);
    return v ? entry_of(v, registry) : Numbers::kNone;
}
u32 Record::entry_or(std::string_view key, std::string_view registry, u32 otherwise) {
    return has(key) ? entry(key, registry) : otherwise;
}

Record::Sound Record::sound(std::string_view key) {
    Sound out;
    out.number = holder(key, "sound_event", [&](Record& its) { written_sound(its, out); });
    return out;
}
Record::Sound Record::sound_of(const Both& at) {
    Sound out;
    out.number = holder_of(at, "sound_event", [&](Record& its) { written_sound(its, out); });
    return out;
}
void Record::written_sound(Record& its, Sound& out) {
    out.name = its.id("sound_id");
    yyjson_val* const range = its.json("range");  // (lenientOptionalFieldOf: what is no number is none)
    if (yyjson_is_num(range)) out.range = static_cast<float>(yyjson_get_num(range));
}

std::vector<u32> Record::entries(std::string_view key, std::string_view registry) {
    std::vector<u32> out;
    yyjson_val* const v = needed(key);
    if (!v) return out;
    if (yyjson_is_arr(v)) {
        usize i, n;
        yyjson_val* one;
        yyjson_arr_foreach(v, i, n, one) {
            const u32 number = entry_of(one, registry);
            if (!good_) return {};
            out.push_back(number);
        }
        return out;
    }
    if (std::string_view name = text_of(v); yyjson_is_str(v) && name.starts_with('#')) {
        proto::Identifier id;
        if (!proto::parse_identifier(name.substr(1), id)) return no("Not a tag id: " + shown(v)), out;
        const std::string of = "minecraft:" + std::string(registry), full = std::string(id.ns) + ":" + std::string(id.path);
        const proto::Tags::Tag* const tag = r_.tags().find(of, full);
        if (!tag) return no("Missing tag: '" + full + "' in '" + of + "'"), out;
        return tag->members;
    }
    out.push_back(entry_of(v, registry));
    return good_ ? out : std::vector<u32>();
}
std::vector<u32> Record::entries_or_none(std::string_view key, std::string_view registry) {
    return has(key) ? entries(key, registry) : std::vector<u32>();
}

std::vector<Record::Both> Record::elements(std::string_view key) {
    std::vector<Both> out;
    yyjson_val* const v = needed(key);
    if (!v) return out;
    if (!yyjson_is_arr(v)) return no("Not a json array: " + shown(v)), out;
    // (The tag of the same list: an element that is no compound where others are lies in one there, under "" - nbt::Tag undoes
    // that as it is walked.)
    std::vector<nbt::Tag> tags;
    if (const nbt::Tag list = tag(key))
        for (const nbt::Tag one : list.elements()) tags.push_back(one);
    usize i, n, at = 0;
    yyjson_val* one;
    // (A null is in no tag's list: to_tag passes over it, and so does this.)
    yyjson_arr_foreach(v, i, n, one) out.push_back({one, yyjson_is_null(one) || at >= tags.size() ? nbt::Tag{} : tags[at++]});
    return out;
}

std::vector<std::pair<std::string_view, Record::Both>> Record::members(std::string_view key) {
    std::vector<std::pair<std::string_view, Both>> out;
    yyjson_val* const v = needed(key);
    if (!v) return out;
    if (!yyjson_is_obj(v)) return no("Not a JSON object: " + shown(v)), out;
    const nbt::Tag map = tag(key);
    usize i, n;
    yyjson_val *name, *value;
    yyjson_obj_foreach(v, i, n, name, value) {
        const std::string_view called = text_of(name);
        out.push_back({called, {value, map.type == nbt::kCompound ? map.get(called) : nbt::Tag{}}});
    }
    return out;
}

}  // namespace server::packs
