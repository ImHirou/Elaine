// SPDX-License-Identifier: GPL-3.0-or-later
// JSON, as a data pack's files are written in it, and the tag that it stands for.
//
// Vanilla reads a pack's files with one codec for JSON and for tags; what reads a tag here - a predicate, a loot table, what
// somebody types - is given the tag that the JSON comes to (JsonOps.convertTo over NbtOps, DFU 10.0.21): true and false are
// bytes, a number is the smallest of byte, short, int and long that has it, else a float where that is it to the bit, else a
// double.
#pragma once

#include <string>
#include <string_view>

#include "base/buf.hpp"
#include "base/types.hpp"
#include "nbt/nbt.hpp"

struct yyjson_doc;
struct yyjson_val;

namespace server::packs {

// A document that was read, freed with this.
class Json {
  public:
    Json() = default;
    ~Json();
    Json(const Json&) = delete;
    Json& operator=(const Json&) = delete;

    // StrictJsonParser.parse, of a file's bytes: JSON and nothing else - no comments, one value, and nothing behind it. `first`:
    // whatever stands behind the first value is not looked at (GsonHelper.parse, which reads pack.mcmeta). What is no UTF-8 is
    // U+FFFD, and a byte order mark is skipped, as Gson does. One of more than `most` bytes is not read: what is made of it
    // meanwhile - its values, its tag - is some twenty times as much.
    static constexpr usize kMostOfAPack = 8u << 20;
    bool parse(std::string_view bytes, std::string& why, bool first = false, usize most = kMostOfAPack);
    yyjson_val* root() const;

  private:
    std::string text_;
    yyjson_doc* doc_ = nullptr;
};

// An object's member of that name - of two that are called the same the last, which is what a map keeps; one that is null is as
// if it were not there (JsonOps.getMap). Null: there is none.
yyjson_val* member(yyjson_val* object, std::string_view name);
// ...one that is null is there, as a null (JsonObject.get: the sections of a pack.mcmeta).
yyjson_val* section_of(yyjson_val* object, std::string_view name);
std::string_view text_of(yyjson_val* string);

// The tag, in the network form (type, payload), appended. False, with `why`: it goes deeper than a tag may, or is null.
bool to_tag(yyjson_val* value, base::ByteBuf& out, std::string& why);

// ...and the way back, for a text component that is written to a file (NbtOps.convertTo over JsonOps): a byte that is 0 or 1 is
// written as false or true - a component's bytes are its style's flags, and those have to be a boolean where JSON is read. Its
// fields stand in the order in which its codec writes them.
std::string component_json(nbt::Tag tag);

// ...of any other tag that a codec has written: its fields as they stand there, and a byte that is 0 or 1 a boolean as well, for
// whatever is a flag has to be one.
std::string json_of(nbt::Tag tag);
// A value as it was read, with no blank in it; "null" of none.
std::string minified(yyjson_val* value);

// Gson's JsonWriter with an indent of two blanks (setIndent("  ")): a member and an element a line, nothing behind the last.
std::string indented(std::string_view json);

}  // namespace server::packs
