// SPDX-License-Identifier: GPL-3.0-or-later
// JSON as the older versions had texts in their tags: a string. Read as Gson's JsonReader reads it, leniently or strictly
// (LenientJsonParser, StrictJsonParser), into the tag that JsonOps.convertTo makes of it for NbtOps; written as
// GsonHelper.toStableString writes it. Strings are a tag's on both sides: modified UTF-8.
#pragma once

#include <string>

#include "nbt/upgrade/tags.hpp"

namespace nbt::upgrade {

struct Json {
    bool good = false;    // it is JSON, all of it
    bool null = false;    // ...namely null, which an empty string is as well
    bool as_tag = false;  // ...and has a tag: no null in it, no number out of BigDecimal's reach
    Tree tag;             // (where there is a null in it, that is not there)
};
Json parse_json(sv text, bool strict = false);

// LegacyComponentDataFixUtils
bool is_strict_json(const Tree& text);
inline constexpr sv kEmptyText = R"({"text":""})";  // EMPTY_CONTENTS
std::string json_object(sv name, sv value);         // {"translate":"..."}: createTranslatableComponentJson
std::string translation_of(const Tree* text);       // extractTranslationString; "" for none
// ExtraDataFixUtils.getPlainTranslationKey: of a text that is a tag, and nothing but a key.
sv plain_translation_of(const Tree* text);

// toStableString: names in order, no blanks. Cut short where it is longer than a string of a tag may be.
std::string stable_json(const Tree& t);

}  // namespace nbt::upgrade
