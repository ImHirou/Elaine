// SPDX-License-Identifier: GPL-3.0-or-later
// A tag that is changed where it lies: vanilla's CompoundTag and ListTag, as objects. What the server keeps and commands go on
// changing - a command storage - is one of these, so that a change costs the way to what is changed and not the size of what
// stands around it. Everything else reads a tag where it lies in its bytes (nbt/nbt.hpp).
//
// A Tree is sixteen bytes and owns what hangs off it: a number, and a string of up to fourteen bytes, lie in it; a longer
// string and an array are a block of their own; a list is a row of Trees; a compound a row of names and Trees in the order they
// were put - and, once there are more than a few, a table over them, so a name is found in one step however many there are (packs
// keep a player's things under the player's UUID). An entry that is taken out leaves its place empty until there are more such
// places than entries. A Tree may be moved by its bytes, and the rows are.
#pragma once

#include <cstring>
#include <deque>
#include <span>
#include <string_view>
#include <vector>

#include "base/buf.hpp"
#include "nbt/nbt.hpp"
#include "nbt/ops.hpp"

namespace nbt {

class Tree {
  public:
    struct Entry;
    struct Fields;  // of a compound: the row of its entries
    struct Items;   // of a list: the row of its elements

    Tree() = default;  // no tag
    // As vanilla has it in its hands once it has read it: wrappers are off, of a name that comes twice the last value stands in
    // the place of the first. `weighs` grows by what it weighs (below).
    Tree(Tag tag, usize& weighs);
    static Tree empty(Type type);                      // {} or []
    static Tree number(Type type, const u8* payload);  // of any type that is one
    static Tree string(std::string_view mutf8);        // of kMaxStringBytes at the most
    static Tree array(Type type, u32 count);           // of noughts
    Tree(Tree&& o) noexcept {
        std::memcpy(b_, o.b_, sizeof b_);
        o.b_[0] = kEnd;
    }
    Tree& operator=(Tree&& o) noexcept {
        if (this != &o) {
            drop();
            std::memcpy(b_, o.b_, sizeof b_);
            o.b_[0] = kEnd;
        }
        return *this;
    }
    ~Tree() { drop(); }

    Type type() const { return static_cast<Type>(b_[0]); }
    explicit operator bool() const { return type() != kEnd; }
    bool numeric() const { return type() >= kByte && type() <= kDouble; }
    bool array() const { return type() == kByteArray || type() == kIntArray || type() == kLongArray; }
    bool collection() const { return type() == kList || array(); }

    double as_double() const { return number::as_double(type(), b_ + 8); }
    const u8* number_bytes() const { return b_ + 8; }  // a number's payload
    std::string_view str() const;                      // kString: modified UTF-8
    u32 size() const;                                  // entries of a compound, elements of a list or an array

    // What a list, a compound holds. Null where nothing was ever put in.
    const Items* items() const { return type() == kList ? static_cast<const Items*>(far()) : nullptr; }
    const Fields* fields() const { return type() == kCompound ? static_cast<const Fields*>(far()) : nullptr; }
    Items& own_items();
    Fields& own_fields();
    Tree* get(std::string_view name) const;  // kCompound: the entry of that name
    // An array: the type of its numbers, and where they lie, big-endian.
    Type element_type() const { return type() == kByteArray ? kByte : type() == kIntArray ? kInt : kLong; }
    u8* numbers() const;

    // How long it is at the most once it is written (write): each element of a list with what a list of several types wraps it in
    // (kWrap), so that what one weighs does not hang on its neighbours, and a sum can be kept as it is changed.
    static constexpr usize kWrap = 4;
    static usize of_name(std::string_view name) { return 3 + name.size(); }  // ...an entry, beside its value
    usize weight() const;
    // Its payload, as vanilla writes it: ListTag.write - of one type while its elements agree, else compounds, in which what is
    // none, and what would be taken for a wrapper, is wrapped.
    void write(base::ByteBuf& out) const;
    bool write(base::ByteBuf& out, usize most) const;  // false: it is longer than that, and `out` has a part of it
    // ...as much of it as NbtUtils.toPrettyComponent shows: of an array a hundred and twenty-nine numbers, of which it says that
    // there are more. False: it is longer than `most` even so.
    bool write_shown(base::ByteBuf& out, usize most) const;

  private:
    friend struct Items;
    friend struct Fields;
    static constexpr u8 kFar = 0xFF;    // a string that lies in a block of its own
    static constexpr usize kNear = 14;  // ...or, up to this long, behind its type and its length
    void* far() const {
        void* p;
        std::memcpy(&p, b_ + 8, sizeof p);
        return p;
    }
    void set_far(void* p) { std::memcpy(b_ + 8, &p, sizeof p); }
    void drop() {
        if (b_[0] >= kByteArray) drop_far();
    }
    void drop_far();

    alignas(8) u8 b_[16] = {};
};

struct Tree::Items {
    Tree* at = nullptr;
    u32 size = 0, cap = 0;

    Items() = default;
    Items(const Items&) = delete;
    Items& operator=(const Items&) = delete;
    ~Items();
    // Room for `n` from `where` on; each is no tag yet.
    Tree* open(u32 where, u32 n);
    // What stands there goes: with `into`, there.
    void take(u32 where, u32 n, std::vector<Tree>* into);
    std::span<Tree> all() const { return {at, size}; }
};

// An entry's name, and what it is found by: sixteen bytes, like a Tree - up to ten of a name in them.
struct Tree::Entry {
    alignas(8) u8 name_[16];
    Tree value;  // no tag: there was one, and it was taken out

    u32 hash() const { return load_le<u32>(name_); }
    std::string_view name() const {
        const u32 n = load_le<u16>(name_ + 4);
        if (n <= kNear) return {reinterpret_cast<const char*>(name_) + 6, n};
        const char* p;
        std::memcpy(&p, name_ + 8, sizeof p);
        return {p, n};
    }
    static constexpr u32 kNear = 10;
};

struct Tree::Fields {
    static constexpr u32 kFew = 16;  // up to so many are looked through
    Entry* at = nullptr;
    u32 size = 0, cap = 0;  // with the places that are empty
    u32 live = 0;
    u32* table = nullptr;  // positions, by hash: open addressing
    u32 mask = 0, used = 0;

    Fields() = default;
    Fields(const Fields&) = delete;
    Fields& operator=(const Fields&) = delete;
    ~Fields();
    static u32 hash_of(std::string_view name);
    u32 find(std::string_view name) const;         // its position, or kNone
    u32 add(std::string_view name, Tree&& value);  // of a name that is not there
    void pop();                                    // the last that was added, as if it had not been
    Tree take(u32 where);                          // positions may be others then
    std::span<Entry> all() const { return {at, size}; }
    static constexpr u32 kNone = ~0u;

  private:
    void index();
};

// ---------------------------------------------------------------------------- comparing, finding

// Tag.equals and NbtUtils.compareNbt (nbt/ops.hpp), of a tag that is changed. `left`: how many tags may still be looked at, for
// whoever has to come to an end; nothing matches when there are none.
bool equal(Tag a, const Tree& b);
bool matches(Tag expected, const Tree& actual, bool partial_lists, u64* left = nullptr);

// A tag that a path came to, and where it stands: in the row of a list or a compound that it is the `at`th of. A number of an
// array is a copy, and stands nowhere.
struct Spot {
    Tree* tag = nullptr;
    void* in = nullptr;  // Tree::Items or Tree::Fields...
    Type of = kEnd;      // ...by whether it is a list or a compound
    u32 at = 0;
};
// Node.getTag: what the node names under `parent`. `loose` holds the numbers of arrays.
void look(const Path::Node& node, Tag pattern, const Spot& parent, std::deque<Tree>& loose, std::vector<Spot>& out,
          u64* left = nullptr);
// NbtPath.get (nbt::find, of a Tree): what it finds is what stands there, and nothing of it is copied but the numbers of arrays.
bool find(const Path& path, const Tree& root, std::vector<Spot>& out, std::deque<Tree>& loose, std::string_view& missing,
          u64* left = nullptr);

// A pattern of a path, read.
struct Pattern {
    Doc doc;
    Tag tag;
    explicit Pattern(const Path::Node& node) {
        if (!node.pattern.empty() && doc.parse(node.pattern, Form::kNameless, kTrusted) == Error::kNone) tag = doc.root();
    }
};

}  // namespace nbt
