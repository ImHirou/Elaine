// SPDX-License-Identifier: GPL-3.0-or-later
// A tag that is changed along a path: what `/data modify` and `/data remove`, and `/execute store` do to one
// (NbtPathArgument.NbtPath: getOrCreate, set, insert, remove; DataCommands: merge).
//
// It is changed where it lies (nbt::Tree), as vanilla changes the one it has in its hands: a change costs the way to it, what it
// puts there and what it takes from there. And one that fails half way has been half done, as in vanilla: what was made on the
// way to what is not there stays made. Of an entity or a block nobody sees that - what it saved as is thrown away -, of a storage
// everybody does.
//
// Ours is an end of how large a tag may grow, and where a change comes to that nothing of it has been done: every step is noted
// as it is taken, and taken back. What was replaced or taken out lives as long as the Edit does: whoever holds a lock over the
// tree lets go of it first.
#pragma once

#include <deque>
#include <string>
#include <string_view>
#include <vector>

#include "base/buf.hpp"
#include "nbt/nbt.hpp"
#include "nbt/ops.hpp"
#include "nbt/tree.hpp"

namespace nbt {

// NbtPath.isTooDeep: does something in `tag`, which stands `depth` deep, stand 512 deep?
bool too_deep(Tag tag, u32 depth);

class Edit {
  public:
    static constexpr usize kMost = 16u << 20;  // what a tag may weigh (Tree::weight): ours

    enum class Fault : u8 {
        kNone,
        kNothingFound,    // arguments.nbtpath.nothing_found: `words` is the path up to the node that found nothing
        kTooDeep,         // arguments.nbtpath.too_deep
        kExpectedList,    // commands.data.modify.expected_list: `words` is the tag that is none, as text
        kExpectedObject,  // commands.data.modify.expected_object: likewise
        kInvalidIndex,    // commands.data.modify.invalid_index: `index`
        kNoPath,          // the path has no node: vanilla's own code fails over it (an ArrayIndexOutOfBoundsException)
        kTooLarge,        // it would weigh more than it may: ours, and the tag is what it was
    };

    // One change is made with an Edit. `root` is a compound that weighs `weighs`, and may come to weigh `most`.
    Edit() = default;
    void begin(Tree& root, usize weighs, usize most = kMost);
    Edit(const Edit&) = delete;
    Edit& operator=(const Edit&) = delete;

    // Each returns how much it changed, as vanilla counts it; 0 with a fault: that is why - else nothing changed.
    i32 set(const Path& path, Tag value);
    i32 insert(const Path& path, i32 index, const std::vector<Tag>& values);  // -1: behind the last
    i32 merge(const Path& path, const std::vector<Tag>& values);  // `modify ... merge`: all of them laid over each target
    i32 remove(const Path& path);

    Fault fault() const { return fault_; }
    std::string words() const;
    i32 index() const { return index_; }
    // Something is other than it was - be it that the change came to nothing in the end.
    bool touched() const { return touched_; }
    usize weighs() const { return weighs_; }  // as it is now

  private:
    struct Step {  // what was done, and how it is undone
        enum Kind : u8 {
            kAdded,   // `n` from `at` on in the row `in`
            kPut,     // `was` stood at `at` in the row `in`
            kNumber,  // `was` stood at `in`, in an array
        } kind;
        Type of;  // of the row
        void* in;
        u32 at, n;
        Tree was;
    };

    i32 fail(Fault why, i32 index = 0);
    i32 about(Fault why, const Tree& tag);  // ...with the tag that is none
    i32 done(i32 changed);                  // what a change returns: with a fault of ours all is as it was
    bool grow(usize more, usize less);      // false: it would be too much
    // (Each says how much it weighs: false, and nothing is done, where that is too much.)
    bool replace(const Spot& at, Tag with);
    bool add(Tree& parent, std::string_view name, Tree&& value, usize weighs, std::vector<Spot>* out = nullptr);
    bool add(Tree& parent, std::string_view name, Tag value, std::vector<Spot>* out = nullptr);
    // Node.getOrCreateTag. `make`: what is made where there is nothing - an empty one.
    bool step(const Path::Node& node, const Spot& parent, Type make, std::vector<Spot>& out);
    bool parents(const Path& path, std::vector<Spot>& out);             // getOrCreateParents
    i32 set_in(const Path::Node& node, const Spot& parent, Tag value);  // Node.setTag
    i32 remove_in(const Path::Node& node, const Spot& parent);          // Node.removeTag
    bool put_numbers(const Spot& array, u32 at, u32 gone, const std::vector<Tag>& numbers);
    bool lay_over(Tree& into, Tag from, bool& changed);

    Tree* root_ = nullptr;
    usize weighed_ = 0, weighs_ = 0, most_ = kMost;
    std::vector<Step> steps_;
    std::vector<Tree> gone_;  // what was taken out (what does that adds nothing, and is never taken back)
    std::deque<Tree> loose_;  // elements of an array: what a path finds of one is a copy
    Fault fault_ = Fault::kNone;
    std::string words_;
    base::ByteBuf about_;  // the tag that is said in words, if it is asked for: it may be large
    i32 index_ = 0;
    bool touched_ = false;
};

// Tag.toString of what an error names: no longer than a string of a tag may be.
std::string said_of(Tag tag);

}  // namespace nbt
