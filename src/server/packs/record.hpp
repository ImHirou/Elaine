// SPDX-License-Identifier: GPL-3.0-or-later
// A record as its codec reads one out of a pack's file (RecordCodecBuilder over JsonOps, DFU 10.0.21): field by field, each by
// its name, with what may stand there.
//
//     Record song(r, e, why);
//     const float seconds = song.number("length_in_seconds", kAboveNought, kMostFloat);
//     const i32 signal = song.whole("comparator_output", 0, 15);
//     if (!song.good()) return false;
//
// The first field that is not as it has to be is said in `why`; from then on good() is false, and whatever is asked is answered
// with nothing: a reader asks for all it needs and looks once. What vanilla takes is taken, and nothing else is: `true` is no
// number, nor is "5", 1.5 is the int 1, and a field that is null is not there.
//
// Each question is there twice: `whole` is a field that has to be there (fieldOf), `whole_or` one that need not
// (optionalFieldOf(key, otherwise)) - what is there and is wrong is wrong all the same.
#pragma once

#include <cfloat>
#include <cmath>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "base/types.hpp"
#include "nbt/nbt.hpp"
#include "server/packs/reading.hpp"

namespace server::packs {

inline constexpr float kMostFloat = FLT_MAX, kAboveNought = FLT_TRUE_MIN;  // (ExtraCodecs.POSITIVE_FLOAT begins behind 0)

class Record {
  public:
    // Of a file.
    Record(const Reading& r, const Element& e, std::string& why) : Record(r, e.json, e.tag, why) {}
    // Of what stands within one: the same as JSON and as a tag.
    Record(const Reading& r, yyjson_val* json, nbt::Tag tag, std::string& why);
    Record(const Record&) = delete;
    Record& operator=(const Record&) = delete;

    bool good() const { return good_; }
    // Whatever else is wrong with it. (False, for `return record.no("...")`.)
    bool no(std::string what);

    bool has(std::string_view key) const { return field(key) != nullptr; }

    // Codec.INT, Codec.intRange(least, most)
    i32 whole(std::string_view key, i32 least = INT32_MIN, i32 most = INT32_MAX);
    i32 whole_or(std::string_view key, i32 otherwise, i32 least = INT32_MIN, i32 most = INT32_MAX);
    // Codec.FLOAT, Codec.floatRange(least, most)
    float number(std::string_view key, float least = -kMostFloat, float most = kMostFloat);
    float number_or(std::string_view key, float otherwise, float least = -kMostFloat, float most = kMostFloat);
    // Codec.BOOL
    bool flag(std::string_view key);
    bool flag_or(std::string_view key, bool otherwise);
    // Codec.STRING
    std::string text(std::string_view key);
    std::string text_or(std::string_view key, std::string_view otherwise);
    // Identifier.CODEC: in full, "minecraft:stone" for "stone".
    std::string id(std::string_view key);
    std::string id_or(std::string_view key, std::string_view otherwise);
    // StringRepresentable.fromEnum: the place among `names`.
    u32 one_of(std::string_view key, std::span<const std::string_view> names);
    u32 one_of_or(std::string_view key, std::span<const std::string_view> names, u32 otherwise);
    // Registry.holderByNameCodec: the number of an entry, by its name ("block", "worldgen/biome": Numbers::of).
    u32 entry(std::string_view key, std::string_view registry);
    u32 entry_or(std::string_view key, std::string_view registry, u32 otherwise);
    // RegistryCodecs.homogeneousList: "#" and a tag's name, an entry's name, or a list of them. In its order.
    std::vector<u32> entries(std::string_view key, std::string_view registry);
    std::vector<u32> entries_or_none(std::string_view key, std::string_view registry);

    // fn(record) for what stands in a field that is a record of its own; what is wrong within is wrong with this.
    template <class F>
    void within(std::string_view key, F&& fn) {
        if (yyjson_val* const its = needed(key)) inside(its, tag_.type == nbt::kCompound ? tag_.get(key) : nbt::Tag{}, fn);
    }
    template <class F>
    void within_if_there(std::string_view key, F&& fn) {
        if (has(key)) within(key, fn);
    }
    // fn(record) for each element of a list of records. (An element that is none is wrong.)
    template <class F>
    void each(std::string_view key, F&& fn) {
        for (const Both& one : elements(key)) {
            if (!good_) return;
            inside(one.json, one.tag, fn);
        }
    }
    // The elements of a list as they are, for whatever else they may be; nothing where it is no list.
    struct Both {
        yyjson_val* json;
        nbt::Tag tag;
    };
    std::vector<Both> elements(std::string_view key);
    // A field as it stands, for what is read by somebody else's reader - a predicate, a text, a stack: they read tags. Null, or
    // no tag: it is not there.
    yyjson_val* json(std::string_view key) const { return field(key); }
    nbt::Tag tag(std::string_view key) const { return has(key) && tag_.type == nbt::kCompound ? tag_.get(key) : nbt::Tag{}; }

    // ---- the same of a value that is no field: an element of a list, a member of a map whose names are data
    static bool is_id(yyjson_val* value, std::string& full);  // false: it is no identifier
    // An entry's number; Numbers::kNone, and it is said: it is none.
    u32 entry_of(yyjson_val* value, std::string_view registry);

  private:
    yyjson_val* field(std::string_view key) const;
    yyjson_val* needed(std::string_view key);  // null, and it is said, where it is not there
    template <class F>
    void inside(yyjson_val* json, nbt::Tag tag, F&& fn) {
        Record its(r_, json, tag, why_);
        if (its.good_) fn(its);
        good_ = its.good_;
    }

    const Reading& r_;
    yyjson_val* json_;
    nbt::Tag tag_;
    std::string& why_;
    bool good_ = true;
};

}  // namespace server::packs
