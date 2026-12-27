// SPDX-License-Identifier: GPL-3.0-or-later
// The files of tags, whatever they are tags of (TagFile, TagEntry, TagLoader, DependencySorter): what all packs together say of
// each, and what it holds then. Functions have theirs (read/functions.cpp), and every registry has (read/tags.cpp).
//
// A tag's files lie over one another, and all of them count, from the last on that says `replace`. What one names is an entry or
// another tag, and it has to be there, unless the file says that it need not: else the whole tag is none.
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "base/types.hpp"
#include "server/packs/allowance.hpp"
#include "server/packs/resources.hpp"

namespace proto {
class Tags;
}

namespace server::packs {

struct Library;
class Numbers;

struct TagEntry {
    std::string id;  // in full, without the '#'
    u32 pack = 0;    // whose file said it: its place among those that are read
    bool tag = false, required = true;
    std::string shown() const;  // "#foo:bar?"
};
// One file. False, with `why`. `began`: it is JSON - vanilla knows of the tag from there on, whatever is wrong with what it says.
bool read_tag(std::string_view bytes, Allowance& may, bool& replaces, std::vector<TagEntry>& out, bool& began, std::string& why);

using TagFiles = std::map<std::string, std::vector<TagEntry>>;  // by the tag's identifier
// TagLoader.load: what the files under `folder` ("tags/block") say. A file that is none is said in the log, and what the others
// say of the tag stands. (Where files.may() is over these are not all.)
TagFiles load_tags(const Resources& files, std::string_view folder);
std::vector<std::string> names_of_packs(const Resources& files);  // by TagEntry::pack

// TagLoader.build: of every tag what it holds, tags in it opened, each entry once and in the order it is first named.
struct ResolvedTag {
    std::string id;
    std::vector<u32> holds;
};
inline constexpr u32 kNoSuchEntry = ~0u;   // a tag that has to have it is none
inline constexpr u32 kLeftOutEntry = ~1u;  // it is there, and nobody can have it: the tag goes without
// `number`: of an entry by its identifier, less than `count`, or one of the two above. A tag that names something that is not
// there and has to be is no tag, and `log` says what it misses. `packs`: what the packs are called. In the order of `files`;
// where `may` runs out these are not all.
std::vector<ResolvedTag> resolve_tags(const TagFiles& files, const std::function<u32(std::string_view id)>& number, u32 count,
                                      std::span<const std::string> packs, Allowance& may, std::vector<std::string>& log);

// ---- of every registry (read/tags.cpp)

// The tags as they are with these packs and with the entries that this run has of each registry. `files` null: no pack is on.
// `last`: what a reload comes after; null: the server starts. Null: they are the jar's, all of them; the last one's object where
// they are what those were. What is wrong with one is said in the log, and it is none: nothing fails of it, as in vanilla. (Where
// files->may() is over these are not all.) `whole`: the jar's files are read though no pack touches them (the oracle).
std::shared_ptr<const proto::Tags> read_tags(const Resources* files, const Numbers& numbers, const Library* last,
                                             bool whole = false);

}  // namespace server::packs
