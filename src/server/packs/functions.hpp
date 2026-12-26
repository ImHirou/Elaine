// SPDX-License-Identifier: GPL-3.0-or-later
// A data pack's functions as they stand in their files, and the tags of them (CommandFunction.fromLines, StringTemplate,
// TagFile, TagEntry, TagLoader, DependencySorter).
#pragma once

#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "base/types.hpp"
#include "server/packs/allowance.hpp"
#include "server/packs/library.hpp"

namespace server::packs {

inline constexpr u32 kMostLine = 2'000'000;  // of one line, in UTF-16 units: CommandFunction.checkCommandLineLength

// Whether a line is a command: Commands.validateParseResults. False, with `why` as the source of it would be told.
struct LineCheck {
    bool (*good)(void* ctx, std::string_view line, std::string& why) = nullptr;
    void* ctx = nullptr;
};

// The lines of a file, without its comments and what is blank, and what a backslash at a line's end continues made one. Each is
// held against `check`; one that begins with a '$' - a macro's, which keeps that - against StringTemplate's rules. False, with
// `why` in vanilla's words: the function is not there.
bool read_function(std::string_view bytes, const LineCheck& check, Allowance& may, Function& out, std::string& why);

// StringTemplate.fromString of a macro's line, without its '$': "say $(what)". False, with `why`.
bool good_template(std::string_view line, std::string& why);

// A tag's file.
struct TagEntry {
    std::string id;  // in full, without the '#'
    u32 pack = 0;    // whose file said it: its place among those that are read
    bool tag = false, required = true;
    std::string shown() const;  // "#foo:bar?"
};
// False, with `why`. `began`: it is JSON - vanilla knows of the tag from there on, whatever is wrong with what it says.
bool read_tag(std::string_view bytes, Allowance& may, bool& replaces, std::vector<TagEntry>& out, bool& began, std::string& why);

// TagLoader.build: of every tag what it holds, tags in it opened, each function once and in the order it is first named. A tag
// that names something that is not there and has to be is no tag, and `log` says what it misses. `packs`: what the packs are
// called, by TagEntry::pack. Where `may` runs out these are not all.
using TagFiles = std::map<std::string, std::vector<TagEntry>>;
void build_tags(const TagFiles& files, const Library& library, std::span<const std::string> packs, Allowance& may,
                std::vector<FunctionTag>& out, std::vector<std::string>& log);

}  // namespace server::packs
