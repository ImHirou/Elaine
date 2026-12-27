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
//
// **As it is read it is written**: of an entry that a client is told of (Element::said) each question appends what the field's
// codec writes for what was read - a whole number as an int, a name in full, a text as vanilla writes one, and nothing where it
// is as if it were not there. So a client is told what vanilla tells it, and nobody has to do anything for that. What is taken as
// it stands (json, tag, elements) is told as it stands - unless whoever reads it says how it is written (say) -, and what nobody
// asks for is not told: **a reader asks for every field its codec has**.
#pragma once

#include <cfloat>
#include <cmath>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/types.hpp"
#include "nbt/nbt.hpp"
#include "server/packs/reading.hpp"

namespace server::packs {

inline constexpr float kMostFloat = FLT_MAX, kAboveNought = FLT_TRUE_MIN;  // (ExtraCodecs.POSITIVE_FLOAT begins behind 0)

class Record {
  public:
    // Of a file.
    Record(const Reading& r, const Element& e, std::string& why);
    // Of what stands within one: the same as JSON and as a tag. `out`: where what is read is written, the entries of a compound
    // and its end.
    Record(const Reading& r, yyjson_val* json, nbt::Tag tag, std::string& why, base::ByteBuf* out = nullptr);
    // Around what is none, where a codec takes a list by itself for what is else a record of one: it has no field, and what is
    // read within it is as good as it is.
    Record(const Reading& r, std::string& why) : r_(r), json_(nullptr), why_(why) {}
    ~Record() {
        if (out_) nbt::Writer(*out_).end_compound();
    }
    Record(const Record&) = delete;
    Record& operator=(const Record&) = delete;

    // What stands somewhere, as JSON and as the tag of that.
    struct Both {
        yyjson_val* json;
        nbt::Tag tag;
    };

    bool good() const { return good_; }
    // Whatever else is wrong with it. (False, for `return record.no("...")`.)
    bool no(std::string what);

    // What was wrong is the name of an entry, or of a tag, that a registry has not of which packs add to: no codec's mistake, but
    // one that vanilla finds when it has read all of them ("Unbound values in registry {}"), and that nothing passes over - as
    // some lists do over an element that is none (Codec.promotePartial).
    bool unbound() const { return unbound_; }
    void names_nothing() { unbound_ = true; }  // (whoever has read a part of this with a Record of its own hands that on)

    bool has(std::string_view key) const { return field(key) != nullptr; }
    // A client is told of this field under another name than it has in the file: of a map whose keys are identifiers, in full.
    void spelled(std::string_view key, std::string_view as) { spelled_ = {key, as}; }

    // Codec.INT, Codec.intRange(least, most)
    i32 whole(std::string_view key, i32 least = INT32_MIN, i32 most = INT32_MAX);
    i32 whole_or(std::string_view key, i32 otherwise, i32 least = INT32_MIN, i32 most = INT32_MAX);
    // Codec.FLOAT, Codec.floatRange(least, most)
    float number(std::string_view key, float least = -kMostFloat, float most = kMostFloat);
    float number_or(std::string_view key, float otherwise, float least = -kMostFloat, float most = kMostFloat);
    // Codec.DOUBLE
    double real(std::string_view key);
    // MinMaxBounds.Doubles.CODEC: a number, or {min, max}, of which either may be left out - then there is no end on that side.
    struct Range {
        double min = -std::numeric_limits<double>::infinity(), max = std::numeric_limits<double>::infinity();
    };
    Range range(std::string_view key);
    // Codec.BOOL
    bool flag(std::string_view key);
    bool flag_or(std::string_view key, bool otherwise);
    bool flag_always(std::string_view key, bool otherwise);  // ExtraCodecs.optionalAlwaysPresentFieldOf: written as it is, too
    // Codec.STRING
    std::string text(std::string_view key);
    std::string text_or(std::string_view key, std::string_view otherwise);
    // ComponentSerialization.CODEC: a text, whatever may be shown to a client, as the tag that vanilla writes for it. (Whoever
    // has no use for it asks whether it is one.)
    std::vector<u8> shown_text(std::string_view key);
    std::vector<u8> shown_text_or_none(std::string_view key);
    // Identifier.CODEC: in full, "minecraft:stone" for "stone".
    std::string id(std::string_view key);
    std::string id_or(std::string_view key, std::string_view otherwise);
    // StringRepresentable.fromEnum: the place among `names`.
    u32 one_of(std::string_view key, std::span<const std::string_view> names);
    u32 one_of_or(std::string_view key, std::span<const std::string_view> names, u32 otherwise);
    // RegistryCodecs.holder(registry): the number of an entry, by its name ("block", "worldgen/biome": Numbers::of).
    u32 entry(std::string_view key, std::string_view registry);
    u32 entry_or(std::string_view key, std::string_view registry, u32 otherwise);
    // RegistryCodecs.holder(registry, codec): **an entry's name, or one that is written out where it stands** - fn(record) for
    // that, and it has no number: kNone. Which of the two a field takes is in the codec, and a pack has what is its own either
    // way.
    template <class F>
    u32 holder(std::string_view key, std::string_view registry, F&& written_out) {
        yyjson_val* const its = needed(key);
        if (!its) return Numbers::kNone;
        if (std::string full; is_id(its, full)) {
            const u32 number = entry_of(its, registry);
            if (writes(key)) nbt::Writer(*out_).put_string(called(key), full);
            return number;
        }
        inside(its, tag_of(key), written_out, begins(key));
        return Numbers::kNone;
    }
    template <class F>
    u32 holder_or(std::string_view key, std::string_view registry, u32 otherwise, F&& written_out) {
        return has(key) ? holder(key, registry, written_out) : otherwise;
    }
    // SoundEvent.CODEC, which is one of those: a sound of the program's by its number, or - which is how a pack has a sound of
    // its own - any by the name that a client's resource pack knows it under, and how far it is heard if that is said.
    struct Sound {
        u32 number = Numbers::kNone;  // of sound_event; kNone: `name` it is
        std::string name;
        std::optional<float> range;
    };
    Sound sound(std::string_view key);
    Sound sound_of(const Both& at);  // ...of an element of a list
    // RegistryCodecs.holderSet: "#" and a tag's name, an entry's name, or a list of them. In its order. `tag`: is given the name
    // where it is one - whoever keeps what is read once has to go by what that holds later.
    std::vector<u32> entries(std::string_view key, std::string_view registry, std::string* tag = nullptr);
    std::vector<u32> entries_or_none(std::string_view key, std::string_view registry, std::string* tag = nullptr);

    // fn(record) for what stands in a field that is a record of its own; what is wrong within is wrong with this.
    template <class F>
    void within(std::string_view key, F&& fn) {
        if (yyjson_val* const its = needed(key)) inside(its, tag_of(key), fn, begins(key));
    }
    template <class F>
    void within_if_there(std::string_view key, F&& fn) {
        if (has(key)) within(key, fn);
    }
    // fn(record) for each element of a list of records. (An element that is none is wrong.)
    template <class F>
    void each(std::string_view key, F&& fn) {
        const std::vector<Both> all = list(key);
        base::ByteBuf* const out = begins(key, all.size());
        for (const Both& one : all) {
            if (!good_) return;
            inside(one.json, one.tag, fn, out);
        }
    }
    // ExtraCodecs.compactListCodec of records: a list of them, or one alone - as which a list of one is written.
    template <class F>
    void each_or_one(std::string_view key, F&& fn) {
        yyjson_val* const its = needed(key);
        if (!its) return;
        if (is_record(its)) return inside(its, tag_of(key), fn, begins(key));
        const std::vector<Both> all = list(key);
        base::ByteBuf* const out = all.size() == 1 ? begins(key) : begins(key, all.size());
        for (const Both& one : all) {
            if (!good_) return;
            inside(one.json, one.tag, fn, out);
        }
    }
    // The elements of a list as they are, for whatever else they may be; nothing where it is no list. (One that is null has no
    // tag, for there is none for that.)
    std::vector<Both> elements(std::string_view key);
    // The members of a map whose names are data, as a map has them: each name once, where it first stands in the file, with what
    // was last said of it (JsonObject.add). Nothing where it is no map. **One that is null is there** (JsonOps.getMap(..).entries
    // hands it on, and only `get` hides it): as a null, without a tag, which no codec takes.
    using Members = std::vector<std::pair<std::string_view, Both>>;
    Members members(std::string_view key);
    // ...of what stands somewhere (look): of more of them than are gone through for a pack there is none, and Allowance::over.
    static Members members_of(const Both& map, Allowance& may);
    // A field as it stands, for what is read by somebody else's reader - a predicate, a text, a stack: they read tags. Null, or
    // no tag: it is not there. (A client is told of it as it stands.)
    yyjson_val* json(std::string_view key) { return as_it_stands(key), field(key); }
    nbt::Tag tag(std::string_view key) { return as_it_stands(key), tag_of(key); }
    // ...and of one that is told otherwise than it stands: what its codec writes for it, the type and the payload; nothing: it is
    // as if it were not there. To be said ahead of json, tag and elements, or looked at by `look`.
    void say(std::string_view key, std::span<const u8> tag);
    Both look(std::string_view key) const { return {field(key), tag_of(key)}; }
    nbt::Tag tag() const { return tag_; }  // ...the record itself
    Both itself() const { return {json_, tag_}; }

    // ---- the same of a value that is no field: an element of a list, a member of a map whose names are data
    static bool is_id(yyjson_val* value, std::string& full);  // false: it is no identifier
    static bool is_record(yyjson_val* value);                 // an object, whatever stands in it
    static bool is_list(yyjson_val* value);
    static bool is_number(yyjson_val* value);
    static std::vector<Both> parts(const Both& list);  // the elements of one, which is no field; nothing of what is none
    static i32 int_of(yyjson_val* number);             // Codec.INT, of what is a number: 1.5 is 1
    // An entry's number; Numbers::kNone, and it is said: it is none.
    u32 entry_of(yyjson_val* value, std::string_view registry);
    template <class F>
    u32 holder_of(const Both& at, std::string_view registry, F&& written_out) {  // (holder, of an element)
        if (std::string full; is_id(at.json, full)) return entry_of(at.json, registry);
        inside(at.json, at.tag, written_out, nullptr);
        return Numbers::kNone;
    }
    // fn(record) for an element, or for a field that may be another thing as well, that is a record.
    template <class F>
    void record_of(const Both& at, F&& fn) {
        inside(at.json, at.tag, fn, nullptr);
    }

  private:
    static void written_sound(Record& its, Sound& out);  // SoundEvent.DIRECT_CODEC
    yyjson_val* field(std::string_view key) const;
    nbt::Tag tag_of(std::string_view key) const { return has(key) && tag_.type == nbt::kCompound ? tag_.get(key) : nbt::Tag{}; }
    std::vector<Both> list(std::string_view key);
    // Whether this field is to be written now: a client is told, all is right so far, and it is not written yet.
    bool writes(std::string_view key);
    template <class T, class F>
    T unless(std::string_view key, const T& otherwise, F&& read);
    void as_it_stands(std::string_view key);
    // A compound of that name, or a list of so many of them, is open: where its entries go. Null: nothing is written.
    base::ByteBuf* begins(std::string_view key);
    base::ByteBuf* begins(std::string_view key, usize count);
    std::string_view called(std::string_view key) const { return LIKELY(key != spelled_.first) ? key : spelled_.second; }
    yyjson_val* needed(std::string_view key);  // null, and it is said, where it is not there
    template <class F>
    void inside(yyjson_val* json, nbt::Tag tag, F&& fn, base::ByteBuf* out) {
        Record its(r_, json, tag, why_, out);
        if (its.good_) fn(its);
        good_ = its.good_, unbound_ |= its.unbound_;
    }

    const Reading& r_;
    yyjson_val* json_;
    nbt::Tag tag_;
    std::string& why_;
    bool good_ = true, unbound_ = false;
    base::ByteBuf* out_ = nullptr;  // null: nobody is told of it
    std::vector<std::string> written_;
    std::pair<std::string_view, std::string_view> spelled_;
};

}  // namespace server::packs
