// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/record.hpp"

#include <yyjson.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <utility>

#include "proto/identifier.hpp"
#include "proto/registries.hpp"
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

// What `read` makes of a field that need not be there. What is as if it were not there is not written (optionalFieldOf(key,
// otherwise): "Objects.equals(value, defaultValue) ? Optional.empty() : Optional.of(value)").
template <class T, class F>
T Record::unless(std::string_view key, const T& otherwise, F&& read) {
    base::ByteBuf* const out = std::exchange(out_, nullptr);
    const T its = read();
    out_ = out;
    if (good_ && !(its == otherwise)) read();
    return its;
}

i32 Record::int_of(yyjson_val* number) { return low_bits(number); }

Record::Record(const Reading& r, yyjson_val* json, nbt::Tag tag, std::string& why, base::ByteBuf* out)
    : r_(r), json_(json), tag_(tag), why_(why), out_(out) {
    if (!yyjson_is_obj(json_)) no("Not a JSON object: " + shown(json_));
}
Record::Record(const Reading& r, const Element& e, std::string& why) : Record(r, e.json, e.tag, why, e.said) {
    if (out_) out_->clear(), nbt::Writer(*out_).root(nbt::kCompound);
}

bool Record::writes(std::string_view key) {
    if (LIKELY(!out_) || !good_ || std::ranges::find(written_, key) != written_.end()) return false;
    written_.emplace_back(key);
    return true;
}
void Record::as_it_stands(std::string_view key) {
    const nbt::Tag its = LIKELY(!out_) ? nbt::Tag{} : tag_of(key);
    if (!its || !writes(key)) return;
    if (std::string why; !same_to_a_client(its, why)) return void(no(why + " (" + std::string(key) + ")"));
    nbt::Writer(*out_).put_raw(called(key), its.type, its.bytes());
}
void Record::say(std::string_view key, std::span<const u8> tag) {
    if (writes(key) && !tag.empty()) nbt::Writer(*out_).put_raw(called(key), static_cast<nbt::Type>(tag[0]), tag.subspan(1));
}
base::ByteBuf* Record::begins(std::string_view key) {
    if (!writes(key)) return nullptr;
    nbt::Writer(*out_).begin_compound(called(key));
    return out_;
}
base::ByteBuf* Record::begins(std::string_view key, usize count) {
    if (!writes(key)) return nullptr;
    nbt::Writer(*out_).begin_list(called(key), count ? nbt::kCompound : nbt::kEnd, static_cast<u32>(count));
    return out_;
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
    if (its >= least && its <= most) {
        if (writes(key)) nbt::Writer(*out_).put_int(called(key), its);
        return its;
    }
    no("Value " + std::to_string(its) + " outside of range [" + std::to_string(least) + ":" + std::to_string(most) + "] (" +
       std::string(key) + ")");
    return 0;
}
i32 Record::whole_or(std::string_view key, i32 otherwise, i32 least, i32 most) {
    return has(key) ? unless(key, otherwise, [&] { return whole(key, least, most); }) : otherwise;
}

float Record::number(std::string_view key, float least, float most) {
    yyjson_val* const v = needed(key);
    if (!v) return 0.0f;
    if (!yyjson_is_num(v)) return no("Not a number: " + shown(v)), 0.0f;
    // (Number.floatValue: what is beyond a float is infinite, which Codec.FLOAT takes and a range does not. Here the first is the
    // greatest there is: nobody behind a pack has to think of an infinity.)
    const double said = yyjson_get_num(v);
    const bool any = least == -kMostFloat && most == kMostFloat;
    const float its = static_cast<float>(any ? std::clamp(said, -double{kMostFloat}, double{kMostFloat}) : said);
    // (Float.compareTo: a nought with a sign is less than one without.)
    if (its >= least && its <= most && !(its == 0.0f && least == 0.0f && std::signbit(its) && !std::signbit(least))) {
        if (writes(key)) nbt::Writer(*out_).put_float(called(key), its);
        return its;
    }
    no("Value " + shown(its) + " outside of range [" + shown(least) + ":" + shown(most) + "] (" + std::string(key) + ")");
    return 0.0f;
}
float Record::number_or(std::string_view key, float otherwise, float least, float most) {
    return has(key) ? unless(key, otherwise, [&] { return number(key, least, most); }) : otherwise;
}

double Record::real(std::string_view key) {
    yyjson_val* const v = needed(key);
    if (v && !yyjson_is_num(v)) no("Not a number: " + shown(v));
    if (writes(key)) nbt::Writer(*out_).put_double(called(key), yyjson_get_num(v));
    return good_ ? yyjson_get_num(v) : 0.0;
}

Record::Range Record::range(std::string_view key) {
    yyjson_val* const v = needed(key);
    if (!v) return {};
    if (yyjson_is_num(v)) {
        const double at = yyjson_get_num(v);
        if (writes(key)) nbt::Writer(*out_).put_double(called(key), at);
        return {at, at};
    }
    Range out;
    within(key, [&](Record& its) {
        for (const auto& [name, end] : {std::pair{"min", &out.min}, std::pair{"max", &out.max}})
            if (its.has(name)) *end = its.real(name);
        if (out.min > out.max) its.no("Swapped bounds in range: " + shown(v));
    });
    return out;
}

bool Record::flag(std::string_view key) {
    yyjson_val* const v = needed(key);
    if (v && !yyjson_is_bool(v)) no("Not a boolean: " + shown(v));
    if (writes(key)) nbt::Writer(*out_).put_byte(called(key), yyjson_get_bool(v));
    return good_ && yyjson_get_bool(v);
}
bool Record::flag_or(std::string_view key, bool otherwise) {
    return has(key) ? unless(key, otherwise, [&] { return flag(key); }) : otherwise;
}
bool Record::flag_always(std::string_view key, bool otherwise) {
    if (has(key)) return flag(key);
    if (writes(key)) nbt::Writer(*out_).put_byte(called(key), otherwise);
    return otherwise;
}

std::string Record::text(std::string_view key) {
    yyjson_val* const v = needed(key);
    if (v && !yyjson_is_str(v)) no("Not a string: " + shown(v));
    if (writes(key)) nbt::Writer(*out_).put_string(called(key), text_of(v));
    return good_ ? std::string(text_of(v)) : std::string();
}
std::string Record::text_or(std::string_view key, std::string_view otherwise) {
    return has(key) ? unless(key, std::string(otherwise), [&] { return text(key); }) : std::string(otherwise);
}

std::vector<u8> Record::shown_text(std::string_view key) {
    yyjson_val* const v = needed(key);
    base::ByteBuf out;
    if (v && text::transcode(tag_of(key), out) != text::Result::kOk)
        no("Not a text component: " + shown(v) + " (" + std::string(key) + ")");
    say(key, {out.data, out.len});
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
    if (writes(key)) nbt::Writer(*out_).put_string(called(key), full);
    return full;
}
std::string Record::id_or(std::string_view key, std::string_view otherwise) {
    return has(key) ? unless(key, std::string(otherwise), [&] { return id(key); }) : std::string(otherwise);
}

u32 Record::one_of(std::string_view key, std::span<const std::string_view> names) {
    const std::string its = text(key);
    for (u32 i = 0; good_ && i < names.size(); ++i)
        if (names[i] == its) return i;
    no("Unknown element name: " + its + " (" + std::string(key) + ")");
    return 0;
}
u32 Record::one_of_or(std::string_view key, std::span<const std::string_view> names, u32 otherwise) {
    return has(key) ? unless(key, otherwise, [&] { return one_of(key, names); }) : otherwise;
}

u32 Record::entry_of(yyjson_val* value, std::string_view registry) {
    std::string full;
    if (!is_id(value, full)) return no("Not a valid resource location: " + shown(value)), Numbers::kNone;
    const u32 number = r_.numbers.find(registry, full);
    if (number == Numbers::kNone) {
        unbound_ |= good_ && proto::gen::reg::registry_named(registry) != nullptr;
        no("Failed to get element " + full + " from registry minecraft:" + std::string(registry));
    }
    return number;
}
u32 Record::entry(std::string_view key, std::string_view registry) {
    yyjson_val* const v = needed(key);
    if (!v) return Numbers::kNone;
    const u32 number = entry_of(v, registry);
    if (std::string full; is_id(v, full) && writes(key)) nbt::Writer(*out_).put_string(called(key), full);
    return number;
}
u32 Record::entry_or(std::string_view key, std::string_view registry, u32 otherwise) {
    return has(key) ? unless(key, otherwise, [&] { return entry(key, registry); }) : otherwise;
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
    const Both range = its.look("range");  // (lenientOptionalFieldOf: what is no number is none)
    if (yyjson_is_num(range.json)) out.range = its.number("range");
}

std::vector<u32> Record::entries(std::string_view key, std::string_view registry, std::string* named) {
    std::vector<u32> out;
    yyjson_val* const v = needed(key);
    if (!v) return out;
    if (yyjson_is_arr(v)) {
        usize i, n;
        yyjson_val* one;
        std::vector<std::string> names;
        yyjson_arr_foreach(v, i, n, one) {
            const u32 number = entry_of(one, registry);
            if (!good_) return {};
            out.push_back(number);
            if (std::string full; out_ && is_id(one, full)) names.push_back(std::move(full));
        }
        // (ExtraCodecs.compactListCodec: a list of one is that one.)
        if (!writes(key)) return out;
        nbt::Writer w(*out_);
        if (names.size() == 1) return w.put_string(called(key), names[0]), out;
        w.begin_list(called(key), names.empty() ? nbt::kEnd : nbt::kString, static_cast<u32>(names.size()));
        for (const std::string& name : names) w.put_string(name);
        return out;
    }
    if (std::string_view name = text_of(v); yyjson_is_str(v) && name.starts_with('#')) {
        proto::Identifier id;
        if (!proto::parse_identifier(name.substr(1), id)) return no("Not a tag id: " + shown(v)), out;
        const std::string of = "minecraft:" + std::string(registry), full = std::string(id.ns) + ":" + std::string(id.path);
        const proto::Tags::Tag* const tag = r_.tags().find(of, full);
        unbound_ |= good_ && !tag && proto::gen::reg::registry_named(registry) != nullptr;
        if (!tag) return no("Missing tag: '" + full + "' in '" + of + "'"), out;
        if (writes(key)) nbt::Writer(*out_).put_string(called(key), "#" + full);
        if (named) *named = full;
        return tag->members;
    }
    out.push_back(entry_of(v, registry));
    if (std::string full; is_id(v, full) && writes(key)) nbt::Writer(*out_).put_string(called(key), full);
    return good_ ? out : std::vector<u32>();
}
std::vector<u32> Record::entries_or_none(std::string_view key, std::string_view registry, std::string* named) {
    // (HolderSet.direct() is what it is where it is not there: a list of none is not written.)
    if (yyjson_val* const v = field(key); !v || (yyjson_is_arr(v) && yyjson_arr_size(v) == 0)) return {};
    return entries(key, registry, named);
}

std::vector<Record::Both> Record::elements(std::string_view key) {
    std::vector<Both> out = list(key);
    as_it_stands(key);
    return out;
}
std::vector<Record::Both> Record::list(std::string_view key) {
    yyjson_val* const v = needed(key);
    if (!v) return {};
    if (!yyjson_is_arr(v)) return no("Not a json array: " + shown(v)), std::vector<Both>();
    return parts({v, tag_of(key)});
}
bool Record::is_list(yyjson_val* value) { return yyjson_is_arr(value); }
bool Record::is_number(yyjson_val* value) { return yyjson_is_num(value); }
std::vector<Record::Both> Record::parts(const Both& of) {
    std::vector<Both> out;
    yyjson_val* const v = of.json;
    if (!yyjson_is_arr(v)) return out;
    // (The tag of the same list: an element that is no compound where others are lies in one there, under "" - nbt::Tag undoes
    // that as it is walked.)
    std::vector<nbt::Tag> tags;
    if (const nbt::Tag its = of.tag)
        for (const nbt::Tag one : its.elements()) tags.push_back(one);
    usize i, n, at = 0;
    yyjson_val* one;
    // (A null is in no tag's list: to_tag passes over it, and so does this.)
    yyjson_arr_foreach(v, i, n, one) out.push_back({one, yyjson_is_null(one) || at >= tags.size() ? nbt::Tag{} : tags[at++]});
    return out;
}

Record::Members Record::members(std::string_view key) {
    yyjson_val* const v = needed(key);
    if (!v) return {};
    if (!yyjson_is_obj(v)) return no("Not a JSON object: " + shown(v)), Members();
    Members out = members_of({v, tag(key)}, r_.files.may());
    if (r_.files.may().over()) return no(r_.files.may().why()), Members();
    return out;
}

// (The two are gone through side by side: the tag has the same members in the same order, but for the nulls - to_tag -, and to
// look each up by its name would be to go through all of them for each.)
Record::Members Record::members_of(const Both& map, Allowance& may) {
    constexpr u64 kSteps = 20;  // a member read, sorted and kept
    Members out;
    const usize many = yyjson_obj_size(map.json);
    if (!may.step(many * kSteps)) return out;
    out.reserve(many);
    const bool tagged = map.tag.type == nbt::kCompound;
    const nbt::Entries entries = tagged ? map.tag.entries() : nbt::Entries{};
    auto at = entries.begin();
    usize i, n;
    yyjson_val *name, *value;
    yyjson_obj_foreach(map.json, i, n, name, value) {
        nbt::Tag tag;
        if (!yyjson_is_null(value) && at != entries.end()) tag = *at, ++at;
        out.push_back({text_of(name), {value, tag}});
    }
    // Of those that are called the same the first has what the last says.
    std::vector<u32> order(out.size());
    for (u32 k = 0; k < order.size(); ++k) order[k] = k;
    std::ranges::sort(order, [&](u32 a, u32 b) { return out[a].first != out[b].first ? out[a].first < out[b].first : a < b; });
    std::vector<bool> gone(out.size());
    bool any = false;
    for (usize k = 0, first = 0; k < order.size(); ++k) {
        if (out[order[k]].first != out[order[first]].first) first = k;
        if (k == first) continue;
        out[order[first]].second = out[order[k]].second;
        gone[order[k]] = any = true;
    }
    if (any) {
        usize kept = 0;
        for (usize k = 0; k < out.size(); ++k)
            if (!gone[k]) out[kept++] = out[k];
        out.resize(kept);
    }
    return out;
}

}  // namespace server::packs
