// SPDX-License-Identifier: GPL-3.0-or-later
// What vanilla does with two tags: compare them, lay one over the other - and NBT paths, the
// "Items[{Slot:0b}].id" of `/data`. All of it reads tags where they lie (nbt::Tag); what makes a
// new tag writes it out.
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "base/buf.hpp"
#include "nbt/nbt.hpp"

namespace nbt {

// The entries of a compound by their names, for who asks for one after another: Tag::get walks the compound, and
// a loop over its entries that asks "is this the last of its name?" walks it once an entry. That is nothing for the
// handful an item or a block entity has, and a second for the twenty-seven thousand that fit the two mebibytes a
// client's tag may weigh. So a compound of a few is still walked, with nothing made for it, and the entries of a
// larger one are sorted by name, once (sorted and not hashed: no names make it slow).
//
// Of a name that comes twice a map keeps the place of the first entry and the value of the last (HashMap.put).
class ByName {
  public:
    // `asked`: how many names it will be asked for, where that is not each of its own: for a few it is walked, however large.
    explicit ByName(Tag compound, u32 asked = ~0u);
    Tag get(std::string_view name) const;                                    // Tag::get: the last entry of that name, or no tag
    Tag first(std::string_view name) const;                                  // ...and the first
    bool kept(Tag entry) const { return get(entry.name()).at == entry.at; }  // of its name, the map holds this one
    u32 count() const;                                                       // how many names there are

  private:
    static constexpr u32 kFew = 16;
    std::string_view name_of(u32 at) const { return Tag{compound_.doc, at, kCompound, false}.name(); }
    Tag entry(u32 at) const { return {compound_.doc, at, static_cast<Type>(compound_.doc->node(at).type), false}; }

    Tag compound_;
    std::vector<u32> sorted_;  // the records of its entries, by name and, of one name, as they came; empty: it is walked
};

// Work that has an end: `left` tags may still be looked at, null for any number. True: there are no more.
inline bool spent(u64* left, u64 n = 1) {
    if (LIKELY(!left)) return false;
    *left = *left > n ? *left - n : 0;
    return *left == 0;
}

// Tag.equals: the same type and the same value - compounds as maps, floats as Float.equals
// compares them (NaN is NaN, 0.0 is not -0.0).
bool equal(Tag a, Tag b);

// NbtUtils.compareNbt: does `actual` hold what `expected` asks for? A compound may hold more
// than is asked; with `partial_lists` a list may too, in any order (and an empty list asks for
// an empty one). No `expected` asks for nothing. `left`: how many tags may still be looked at, for whoever has to come to an
// end - a text that anybody may write is resolved -; nothing matches when there are none.
bool matches(Tag expected, Tag actual, bool partial_lists, u64* left = nullptr);

// CompoundTag.merge: `from` put over `into`, entry by entry - compounds that both have are
// merged in turn, anything else is replaced. Appends the payload of the resulting compound.
void merge(Tag into, Tag from, base::ByteBuf& out);

// String.length() of a string of a Doc: UTF-16 units.
u32 utf16_length(std::string_view mutf8);

// The entries of a compound in the order CompoundTag.keySet() hands them out: that of a
// HashMap<String, Tag> which was put the entries in the order they stand here - bucket by
// bucket of String.hashCode, a bucket in the order of arrival. (A bucket of eight and more
// becomes a tree in Java and may come out otherwise; no tag of vanilla's has such names.)
void map_order(Tag compound, std::vector<Tag>& out);

// The payload of `tag` as vanilla writes the tag it holds: every compound in it with its
// entries in map_order(), lists as ListTag.write writes them. For a tag that a client compares
// byte for byte - a component inside a text component - where Doc::write's sorted names will not do.
void write_map_order(Tag tag, base::ByteBuf& out);

// NbtPathArgument.NbtPath, read: a list of nodes, each naming some of the tags the one before
// it found.
struct Path {
    struct Node {
        enum Kind : u8 {
            kChild,         // name          the entry of that name
            kMatchObject,   // name{...}     ...if it holds what the pattern asks
            kMatchRoot,     // {...}         the tag itself, if it does (first node only)
            kIndex,         // [3], [-1]     an element of a list or an array, from the end if negative
            kAll,           // []            all of them
            kMatchElement,  // [{...}]       the elements of a list that hold what the pattern asks
        } kind = kChild;
        std::string name;  // modified UTF-8
        i32 index = 0;
        std::vector<u8> pattern;  // a compound, in the network form
        u32 end = 0;              // where the node ends in the path as typed
    };
    std::string text;  // as typed (NbtPath.asString)
    std::vector<Node> nodes;
};

// NbtPath.get: the tags `path` names under `root`, in order. False if a node found nothing:
// `missing` is then the beginning of the path up to and with that node - what
// "arguments.nbtpath.nothing_found" names. The tags are views into root's Doc. `left`: as of matches; nothing is found when
// there are none.
bool find(const Path& path, Tag root, std::vector<Tag>& out, std::string_view& missing, u64* left = nullptr);

}  // namespace nbt
