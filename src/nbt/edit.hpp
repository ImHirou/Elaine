// SPDX-License-Identifier: GPL-3.0-or-later
// A tag that is changed along a path: what `/data modify` and `/data remove`, and `/execute store` do to one
// (NbtPathArgument.NbtPath: getOrCreate, set, insert, remove; DataCommands: merge).
//
// The tag stays the bytes it was read from (nbt::Doc) but for what a path leads through: that is opened - a compound's
// entries, a list's elements, each a node of its own - and what hangs off it on the other sides is a view still, copied
// whole as the result is written. So a change costs what stands beside its path, and a memcpy of the rest.
//
// Vanilla changes the tag it has in its hands, and a change that fails half way has been half done: what was made on the way to
// what is not there stays made. Of an entity or a block nobody sees that - what it saved as is thrown away -, of a storage
// everybody does: that is its own tag. So whoever changes a storage writes it back after a failure too (`touched`).
//
// Vanilla's own of an end that is ours: how much one change may add (kMostAdded) and how many elements a list that is opened may
// have (kMostNodes). `[]` of a long list set to a long value is their product.
#pragma once

#include <deque>
#include <string>
#include <string_view>
#include <vector>

#include "base/buf.hpp"
#include "nbt/nbt.hpp"
#include "nbt/ops.hpp"

namespace nbt {

// NbtPath.isTooDeep: does something in `tag`, which stands `depth` deep, stand 512 deep?
bool too_deep(Tag tag, u32 depth);

class Edit {
  public:
    static constexpr usize kMostAdded = 16u << 20;  // bytes
    static constexpr usize kMostNodes = 1u << 20;

    enum class Fault : u8 {
        kNone,
        kNothingFound,    // arguments.nbtpath.nothing_found: `words` is the path up to the node that found nothing
        kTooDeep,         // arguments.nbtpath.too_deep
        kExpectedList,    // commands.data.modify.expected_list: `words` is the tag that is none, as text
        kExpectedObject,  // commands.data.modify.expected_object: likewise
        kInvalidIndex,    // commands.data.modify.invalid_index: `index`
        kNoPath,          // the path has no node: vanilla's own code fails over it (an ArrayIndexOutOfBoundsException)
        kTooLarge,        // more than kMostAdded or kMostNodes: ours
    };

    // `root` - any tag, a compound of /data's - and every tag that is handed in later outlive this.
    explicit Edit(Tag root) { root_.tag = root; }
    Edit(const Edit&) = delete;
    Edit& operator=(const Edit&) = delete;

    // Each returns how much it changed, as vanilla counts it; 0 with a fault: that is why - else nothing changed.
    i32 set(const Path& path, Tag value);
    i32 insert(const Path& path, i32 index, const std::vector<Tag>& values);  // -1: behind the last
    i32 merge(const Path& path, const std::vector<Tag>& values);  // `modify ... merge`: all of them laid over each target
    i32 remove(const Path& path);

    Fault fault() const { return fault_; }
    const std::string& words() const { return words_; }
    i32 index() const { return index_; }
    // Something is other than it was - be it that the change came to nothing in the end.
    bool touched() const { return touched_; }

    // The tag as it is now: its type and its payload (the network form).
    void write(base::ByteBuf& out) const;

  private:
    struct Node {
        std::string_view name;  // of a compound's entry
        Tag tag;                // as it stands in some Doc, while it is not open; its type in any case
        bool open = false;
        std::vector<Node> in{};
    };
    struct Made {  // a tag that was made here
        base::ByteBuf bytes;
        Doc doc;
    };

    i32 fail(Fault why, std::string words = {}, i32 index = 0);
    bool grow(usize bytes);  // false: it is too much
    bool open(Node& n);
    Tag pattern_of(const Path::Node& node);
    Tag empty(Type type);
    Tag keep(Made& made);
    static Node* child(Node& compound, std::string_view name);
    bool add(Node& parent, std::string_view name, Tag value);
    bool numbers_of(const Node& array, std::vector<Tag>& out);
    bool put_numbers(Node& array, const std::vector<Tag>& numbers);
    // Node.getTag and getOrCreateTag (`make`: what is made where there is nothing; no tag: nothing is). False: a fault.
    bool step(const Path::Node& node, Node& parent, Tag make, std::vector<Node*>& out);
    bool parents(const Path& path, std::vector<Node*>& out);      // getOrCreateParents
    i32 set_in(const Path::Node& node, Node& parent, Tag value);  // Node.setTag
    i32 remove_in(const Path::Node& node, Node& parent);          // Node.removeTag
    static void write(const Node& n, base::ByteBuf& out);

    Node root_;
    std::deque<Node> loose_;  // elements of an array: what a path finds of one is a copy
    std::deque<Made> made_;
    Fault fault_ = Fault::kNone;
    std::string words_;
    i32 index_ = 0;
    bool touched_ = false;
    usize added_ = 0, nodes_ = 0;
};

// Tag.toString of what an error names: no longer than a string of a tag may be.
std::string said_of(Tag tag);

}  // namespace nbt
