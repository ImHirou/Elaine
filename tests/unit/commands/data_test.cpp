// SPDX-License-Identifier: GPL-3.0-or-later
// What `/data` does to a tag along a path (nbt/edit.hpp: NbtPathArgument.NbtPath and its nodes, DataCommands), and the command
// storages with their file (server/commands/storages.hpp). Every outcome is read off the 26.3 jar's methods, by hand.
#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

#include "../nbt_bytes.hpp"
#include "nbt/edit.hpp"
#include "nbt/snbt.hpp"
#include "nbt/tree.hpp"
#include "server/commands/command.hpp"
#include "server/commands/storages.hpp"

namespace {

using nbt::Edit;
using server::Storages;
using Fault = Edit::Fault;

// A tag out of its text (the reader has tests of its own: snbt_test.cpp).
struct Snbt {
    base::ByteBuf bytes;
    nbt::Doc doc;
    explicit Snbt(std::string_view text) {
        nbt::SnbtError err;
        EXPECT_TRUE(nbt::read_snbt_fully(text, bytes, err)) << text << ": " << err.key << err.arg;
        EXPECT_EQ(doc.parse({bytes.data, bytes.len}), nbt::Error::kNone) << text;
    }
    nbt::Tag tag() const { return doc.root(); }
};
// ...as it is changed: by one edit.
struct Changed {
    nbt::Tree tree;
    Edit edit;
    explicit Changed(nbt::Tag tag, usize most = Edit::kMost) {
        usize weighs = 0;
        tree = nbt::Tree(tag, weighs);
        EXPECT_EQ(weighs, tree.weight());
        edit.begin(tree, weighs, most);
    }
};

nbt::Path path(std::string_view text) {
    nbt::Path p;
    server::cmd::Error err;
    u32 cursor = 0;
    EXPECT_TRUE(server::cmd::parse_nbt_path(text, cursor, p, err)) << text << ": " << err.message.plain();
    EXPECT_EQ(cursor, text.size()) << text;
    return p;
}

std::string shown(const nbt::Tree& tree) {
    base::ByteBuf out;
    nbt::Writer(out).root(tree.type());
    tree.write(out);
    EXPECT_GE(tree.weight() + 1, out.len);
    nbt::Doc doc;
    EXPECT_EQ(doc.parse({out.data, out.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
    EXPECT_EQ(doc.size(), out.len);
    std::string s;
    nbt::print_snbt(doc.root(), s);
    return s;
}

// "<count> <the tag then>", or "<what went wrong> <the tag then>".
std::string outcome(const Changed& c, i32 n) {
    const Edit& e = c.edit;
    static constexpr std::string_view kWords[] = {
        "", "nothing found: ", "too deep", "no list: ", "no object: ", "no index ", "no path", "too large"};
    std::string s;
    if (e.fault() == Fault::kNone)
        s = std::to_string(n);
    else
        s = std::string(kWords[static_cast<u32>(e.fault())]) + e.words();
    if (e.fault() == Fault::kInvalidIndex) s += std::to_string(e.index());
    EXPECT_EQ(e.weighs(), c.tree.weight()) << shown(c.tree);  // (counted as it was changed)
    return s + " " + shown(c.tree);
}
std::string set(std::string_view root, std::string_view at, std::string_view value) {
    const Snbt r(root), v(value);
    const nbt::Path p = path(at);
    Changed c(r.tag());
    const i32 n = c.edit.set(p, v.tag());
    EXPECT_TRUE(c.edit.touched() || shown(c.tree) == shown(Changed(r.tag()).tree)) << root << " " << at;
    return outcome(c, n);
}
// `values`: a list, whose elements are what goes in.
std::string insert(std::string_view root, std::string_view at, i32 index, std::string_view values) {
    const Snbt r(root), v(values);
    std::vector<nbt::Tag> all;
    for (const nbt::Tag t : v.tag().elements()) all.push_back(t);
    const nbt::Path p = path(at);
    Changed c(r.tag());
    return outcome(c, c.edit.insert(p, index, all));
}
std::string merge(std::string_view root, std::string_view at, std::string_view values) {
    const Snbt r(root), v(values);
    std::vector<nbt::Tag> all;
    for (const nbt::Tag t : v.tag().elements()) all.push_back(t);
    const nbt::Path p = path(at);
    Changed c(r.tag());
    return outcome(c, c.edit.merge(p, all));
}
std::string remove(std::string_view root, std::string_view at) {
    const Snbt r(root);
    const nbt::Path p = path(at);
    Changed c(r.tag());
    return outcome(c, c.edit.remove(p));
}

// CompoundChildNode.setTag: "compound.put(name, newValue)", and one was changed unless it equals what was there - as a Tag: a
// byte of 1 is no int of 1. What the path leads through is made (getOrCreateTag with the next one's createPreferredParentTag).
TEST(DataPath, SetsAnEntry) {
    EXPECT_EQ(set("{}", "a", "1"), "1 {a:1}");
    EXPECT_EQ(set("{a:1,b:2}", "a", "\"x\""), "1 {a:\"x\",b:2}");
    EXPECT_EQ(set("{a:1}", "a", "1"), "0 {a:1}");
    EXPECT_EQ(set("{a:1}", "a", "1b"), "1 {a:1b}");
    EXPECT_EQ(set("{}", "a.b.c", "1"), "1 {a:{b:{c:1}}}");
    EXPECT_EQ(set("{a:{x:1}}", "a.b.c", "1"), "1 {a:{b:{c:1},x:1}}");
    // What stands in the way is no compound: nothing under it is found, or changed.
    EXPECT_EQ(set("{a:1}", "a.b", "2"), "0 {a:1}");
    EXPECT_EQ(set("{a:1}", "a.b.c", "2"), "nothing found: a.b {a:1}");
    EXPECT_EQ(set("{a:[1]}", "a.b", "2"), "0 {a:[1]}");
}

// IndexedElementNode: of what is there alone, from the end if it is below nought; of an array only a number, made one of its.
TEST(DataPath, SetsAnElement) {
    EXPECT_EQ(set("{a:[1,2,3]}", "a[0]", "9"), "1 {a:[9,2,3]}");
    EXPECT_EQ(set("{a:[1,2,3]}", "a[-1]", "9"), "1 {a:[1,2,9]}");
    EXPECT_EQ(set("{a:[1,2,3]}", "a[-4]", "9"), "0 {a:[1,2,3]}");
    EXPECT_EQ(set("{a:[1,2,3]}", "a[3]", "9"), "0 {a:[1,2,3]}");
    EXPECT_EQ(set("{a:[1,2,3]}", "a[2147483647]", "9"), "0 {a:[1,2,3]}");
    EXPECT_EQ(set("{a:[1,2,3]}", "a[-2147483648]", "9"), "0 {a:[1,2,3]}");
    EXPECT_EQ(set("{a:[1,2]}", "a[1]", "\"x\""), "1 {a:[1,\"x\"]}");
    EXPECT_EQ(set("{a:[{b:1},{b:2}]}", "a[1].b", "3"), "1 {a:[{b:1},{b:3}]}");
    EXPECT_EQ(set("{a:[I;1,2,3]}", "a[1]", "9.9d"), "1 {a:[I;1,9,3]}");
    EXPECT_EQ(set("{a:[B;1b,2b]}", "a[0]", "300"), "1 {a:[B;44B,2B]}");
    EXPECT_EQ(set("{a:[L;1L]}", "a[0]", "7b"), "1 {a:[L;7L]}");
    EXPECT_EQ(set("{a:[I;1]}", "a[0]", "\"x\""), "0 {a:[I;1]}");
    // "if (newValue.equals(previousValue)) return 0": an int of 1 is, a byte of 1 is not - and one was changed.
    EXPECT_EQ(set("{a:[I;1]}", "a[0]", "1"), "0 {a:[I;1]}");
    EXPECT_EQ(set("{a:[I;1]}", "a[0]", "1b"), "1 {a:[I;1]}");
    // What the path leads through is made though nothing is in it: a list, which has no first element.
    EXPECT_EQ(set("{}", "a[0]", "1"), "0 {a:[]}");
    EXPECT_EQ(set("{}", "a[0].b", "1"), "nothing found: a[0] {a:[]}");
}

// AllElementsNode.setTag: a list that is empty gets one; else each is the value, and those are counted that were not.
TEST(DataPath, SetsAllElements) {
    EXPECT_EQ(set("{a:[]}", "a[]", "1"), "1 {a:[1]}");
    EXPECT_EQ(set("{}", "a[]", "1"), "1 {a:[1]}");
    EXPECT_EQ(set("{a:[1,2,3]}", "a[]", "1"), "2 {a:[1,1,1]}");
    EXPECT_EQ(set("{a:[1,1]}", "a[]", "1"), "0 {a:[1,1]}");
    EXPECT_EQ(set("{a:[I;1,2]}", "a[]", "5"), "2 {a:[I;5,5]}");
    EXPECT_EQ(set("{a:[I;]}", "a[]", "5"), "1 {a:[I;5]}");
    // "list.clear(); if (!list.addTag(0, newValue)) return 0;" - and it is empty.
    EXPECT_EQ(set("{a:[I;1,2]}", "a[]", "\"x\""), "0 {a:[I;]}");
    // "list.addTag(0, toAdd.get()); return 1;" - whether or not it took it.
    EXPECT_EQ(set("{a:[I;]}", "a[]", "\"x\""), "1 {a:[I;]}");
    EXPECT_EQ(set("{a:[{b:1},{b:2},{}]}", "a[].b", "2"), "2 {a:[{b:2},{b:2},{b:2}]}");
    EXPECT_EQ(set("{a:[]}", "a[].b", "2"), "1 {a:[{b:2}]}");
    EXPECT_EQ(set("{a:[[1],[2,3]]}", "a[][]", "4"), "3 {a:[[4],[4,4]]}");
}

// MatchElementNode, MatchObjectNode, MatchRootObjectNode: what holds what the pattern asks for; where nothing does the pattern
// itself is put there, on the way - and as the last node nothing is but into an empty list.
TEST(DataPath, SetsWhatMatches) {
    EXPECT_EQ(set("{a:[{s:0,v:1},{s:1,v:1}]}", "a[{s:1}].v", "5"), "1 {a:[{s:0,v:1},{s:1,v:5}]}");
    EXPECT_EQ(set("{a:[{s:0}]}", "a[{s:1}].v", "5"), "1 {a:[{s:0},{s:1,v:5}]}");
    EXPECT_EQ(set("{}", "a[{s:1}].v", "5"), "1 {a:[{s:1,v:5}]}");
    EXPECT_EQ(set("{a:[{s:1},{s:2},{s:1,t:1}]}", "a[{s:1}]", "{n:1}"), "2 {a:[{n:1},{s:2},{n:1}]}");
    EXPECT_EQ(set("{a:[{s:2}]}", "a[{s:1}]", "{n:1}"), "0 {a:[{s:2}]}");
    EXPECT_EQ(set("{a:[]}", "a[{s:1}]", "{n:1}"), "1 {a:[{n:1}]}");
    EXPECT_EQ(set("{a:[I;1]}", "a[{s:1}]", "{n:1}"), "0 {a:[I;1]}");  // "parent instanceof ListTag"
    EXPECT_EQ(set("{a:{x:1}}", "a{x:1}.y", "2"), "1 {a:{x:1,y:2}}");
    EXPECT_EQ(set("{a:{x:2}}", "a{x:1}.y", "2"), "nothing found: a{x:1} {a:{x:2}}");
    EXPECT_EQ(set("{}", "a{x:1}.y", "2"), "1 {a:{x:1,y:2}}");
    EXPECT_EQ(set("{a:{x:1}}", "a{x:1}", "3"), "1 {a:3}");
    EXPECT_EQ(set("{}", "a{x:1}", "3"), "0 {}");  // (setTag asks the predicate of null)
    EXPECT_EQ(set("{a:1}", "{a:1}.b", "2"), "1 {a:1,b:2}");
    EXPECT_EQ(set("{a:1}", "{a:2}.b", "2"), "nothing found: {a:2} {a:1}");
    EXPECT_EQ(set("{a:1}", "{a:1}", "2"), "0 {a:1}");  // "return 0"
}

// NbtPath.insert: "index < 0 ? targetList.size() + index + 1 : index", each behind the one before it.
TEST(DataPath, Inserts) {
    EXPECT_EQ(insert("{a:[1,2]}", "a", 0, "[9]"), "1 {a:[9,1,2]}");
    EXPECT_EQ(insert("{a:[1,2]}", "a", -1, "[9,8]"), "1 {a:[1,2,9,8]}");
    EXPECT_EQ(insert("{a:[1,2]}", "a", 1, "[9,8]"), "1 {a:[1,9,8,2]}");
    EXPECT_EQ(insert("{a:[1,2]}", "a", -2, "[9,8]"), "1 {a:[1,9,8,2]}");
    EXPECT_EQ(insert("{}", "a.b", -1, "[1]"), "1 {a:{b:[1]}}");
    EXPECT_EQ(insert("{a:[1]}", "a", -1, "[\"x\",{b:1}]"), "1 {a:[1,\"x\",{b:1}]}");
    EXPECT_EQ(insert("{a:[I;1]}", "a", -1, "[2b,3L]"), "1 {a:[I;1,2,3]}");
    EXPECT_EQ(insert("{a:[[1],[2]]}", "a[]", -1, "[3]"), "2 {a:[[1,3],[2,3]]}");
    // ERROR_INVALID_INDEX names the index that was worked out.
    EXPECT_EQ(insert("{a:[1,2]}", "a", 3, "[9]"), "no index 3 {a:[1,2]}");
    EXPECT_EQ(insert("{a:[1,2]}", "a", -4, "[9]"), "no index -1 {a:[1,2]}");
    EXPECT_EQ(insert("{a:[1,2]}", "a", -2147483648, "[9]"), "no index -2147483645 {a:[1,2]}");
    // An array takes numbers alone, and asks for the index behind that: "if (tag instanceof NumericTag)".
    EXPECT_EQ(insert("{a:[I;1]}", "a", 7, "[\"x\"]"), "0 {a:[I;1]}");
    EXPECT_EQ(insert("{a:[I;1]}", "a", 7, "[1]"), "no index 7 {a:[I;1]}");
    EXPECT_EQ(insert("{a:1}", "a", 0, "[9]"), "no list: 1 {a:1}");
    // Half done: the first of the two took it.
    EXPECT_EQ(insert("{a:[[],[1,2]]}", "a[]", 1, "[9]"), "no index 1 {a:[[],[1,2]]}");
    EXPECT_EQ(insert("{a:[[1],\"x\"]}", "a[]", 0, "[9]"), "no list: \"x\" {a:[[9,1],\"x\"]}");
    // None to put in: the list is made all the same, and nothing was changed.
    EXPECT_EQ(insert("{}", "a", -1, "[]"), "0 {a:[]}");
}

// `modify <path> merge`: the sources laid over one another, then over each target; those are counted that are another then.
TEST(DataPath, Merges) {
    EXPECT_EQ(merge("{a:{x:1,y:{z:1}}}", "a", "[{y:{w:2}},{x:3}]"), "1 {a:{x:3,y:{w:2,z:1}}}");
    EXPECT_EQ(merge("{a:{x:1}}", "a", "[{x:1}]"), "0 {a:{x:1}}");
    EXPECT_EQ(merge("{}", "a.b", "[{x:1}]"), "1 {a:{b:{x:1}}}");
    EXPECT_EQ(merge("{a:[{x:1},{x:2}]}", "a[]", "[{x:2}]"), "1 {a:[{x:2},{x:2}]}");
    EXPECT_EQ(merge("{a:1}", "{}", "[{b:2}]"), "1 {a:1,b:2}");
    EXPECT_EQ(merge("{a:1}", "a", "[{b:2}]"), "no object: 1 {a:1}");
    EXPECT_EQ(merge("{a:1}", "b", "[[1,2]]"), "no object: [1,2] {a:1}");  // (before anything is made)
    EXPECT_EQ(merge("{a:1}", "b", "[{}]"), "0 {a:1,b:{}}");
}

// NbtPath.remove.
TEST(DataPath, Removes) {
    EXPECT_EQ(remove("{a:1,b:2}", "a"), "1 {b:2}");
    EXPECT_EQ(remove("{a:1}", "b"), "0 {a:1}");
    EXPECT_EQ(remove("{a:1}", "b.c"), "0 {a:1}");
    EXPECT_EQ(remove("{a:[1,2,3]}", "a[1]"), "1 {a:[1,3]}");
    EXPECT_EQ(remove("{a:[1,2,3]}", "a[-1]"), "1 {a:[1,2]}");
    EXPECT_EQ(remove("{a:[1,2,3]}", "a[3]"), "0 {a:[1,2,3]}");
    EXPECT_EQ(remove("{a:[1,2,3]}", "a[]"), "3 {a:[]}");
    EXPECT_EQ(remove("{a:[]}", "a[]"), "0 {a:[]}");
    EXPECT_EQ(remove("{a:[L;1L,2L]}", "a[0]"), "1 {a:[L;2L]}");
    EXPECT_EQ(remove("{a:[L;1L,2L]}", "a[]"), "2 {a:[L;]}");
    EXPECT_EQ(remove("{a:[{s:1},{s:2},{s:1}]}", "a[{s:1}]"), "2 {a:[{s:2}]}");
    EXPECT_EQ(remove("{a:[{b:1},{c:1},{b:2}]}", "a[].b"), "2 {a:[{},{c:1},{}]}");
    EXPECT_EQ(remove("{a:{x:1}}", "a{x:1}"), "1 {}");
    EXPECT_EQ(remove("{a:{x:1}}", "a{x:2}"), "0 {a:{x:1}}");
    EXPECT_EQ(remove("{a:1}", "{a:1}"), "0 {a:1}");
    EXPECT_EQ(remove("{a:1,b:2}", "{a:1}.b"), "1 {a:1}");
}

// A path without a node ("data get entity @s  1": two spaces) is where vanilla's own code fails.
TEST(DataPath, OfNoNode) {
    const nbt::Path none = path("");
    const Snbt root("{a:1}");
    for (const i32 how : {0, 1, 2, 3}) {
        Changed c(root.tag());
        Edit& e = c.edit;
        EXPECT_EQ(how == 0   ? e.set(none, root.tag())
                  : how == 1 ? e.insert(none, 0, {root.tag()})
                  : how == 2 ? e.merge(none, {root.tag()})
                             : e.remove(none),
                  0);
        EXPECT_EQ(e.fault(), Fault::kNoPath);
        EXPECT_FALSE(e.touched());
    }
}

// "nodeToOriginalPosition.put(node, ...)": AllElementsNode is one object, so of two of them in a path both end where the last
// does - in what an error names alone.
TEST(DataPath, EveryAllIsOne) {
    EXPECT_EQ(set("{a:1}", "a[].b[].c", "1"), "nothing found: a[].b[] {a:1}");
    const Snbt root("{a:1}");
    std::vector<nbt::Tag> found;
    std::string_view missing;
    const nbt::Path p = path("a[].b[].c");
    EXPECT_FALSE(nbt::find(p, root.tag(), found, missing));
    EXPECT_EQ(missing, "a[].b[]");
}

// NbtPath.isTooDeep: "depth >= 512", of the value where the path puts it - an element of a list one further down than the list.
TEST(DataPath, NoDeeperThanATag) {
    const auto nested = [](u32 n) {
        std::string s;
        for (u32 i = 0; i < n; ++i) s += "{a:";
        s += "1";
        return s += std::string(n, '}');
    };
    const auto deep = [&](u32 n, u32 depth) {
        const Snbt v(nested(n));
        return nbt::too_deep(v.tag(), depth);
    };
    EXPECT_FALSE(deep(500, 11));  // (the number stands 511 deep)
    EXPECT_TRUE(deep(500, 12));
    const Snbt list("[1,2]"), none("[]");
    EXPECT_TRUE(nbt::too_deep(list.tag(), 511));
    EXPECT_FALSE(nbt::too_deep(none.tag(), 511));
    EXPECT_EQ(set("{}", "a.b", nested(510)), "too deep {}");
    EXPECT_EQ(set("{}", "a.b", nested(509)).substr(0, 5), "1 {a:");
    EXPECT_EQ(merge("{}", "a", "[1]").substr(0, 9), "no object");
}

// ListTag.write: one type while they agree, compounds as soon as they do not - what is none, and what would be taken for a
// wrapper, in {"": x} - and TAG_End for none. By hand, the bytes.
TEST(DataPath, WritesListsAsVanillaDoes) {
    using namespace nbt_bytes;
    // `values`: a list's payload.
    const auto bytes = [](std::string_view root, std::string_view at, i32 index, const Bytes& values) {
        const Snbt r(root);
        const Bytes list = nbt_bytes::root(9, values);
        nbt::Doc v;
        EXPECT_EQ(v.parse(list), nbt::Error::kNone);
        std::vector<nbt::Tag> all;
        for (const nbt::Tag t : v.root().elements()) all.push_back(t);
        const nbt::Path p = path(at);
        Changed c(r.tag());
        EXPECT_EQ(c.edit.insert(p, index, all), 1);
        base::ByteBuf out;
        nbt::Writer(out).root(c.tree.type());
        c.tree.write(out);
        return Bytes(out.data, out.data + out.len);
    };
    EXPECT_EQ(bytes("{a:[1]}", "a", -1, list(3, {be32(2)})), root(10, compound({l("a", 3, {be32(1), be32(2)})})));
    EXPECT_EQ(bytes("{a:[1]}", "a", -1, list(8, {str("x")})),
              root(10, compound({l("a", 10, {compound({i("", 1)}), compound({s("", "x")})})})));
    EXPECT_EQ(bytes("{a:[{b:1}]}", "a", -1, list(10, {compound({c("", {i("", 2)})})})),
              root(10, compound({l("a", 10, {compound({i("b", 1)}), compound({c("", {i("", 2)})})})})));
    EXPECT_EQ(bytes("{a:[]}", "a", 0, list(10, {compound({i("b", 1)})})),
              root(10, compound({l("a", 10, {compound({i("b", 1)})})})));
    const Snbt one("{a:[1]}");
    const nbt::Path p = path("a[0]");
    Changed c(one.tag());
    EXPECT_EQ(c.edit.remove(p), 1);
    base::ByteBuf out;
    nbt::Writer(out).root(c.tree.type());
    c.tree.write(out);
    EXPECT_EQ(Bytes(out.data, out.data + out.len), root(10, compound({l("a", 0, {})})));
}

// Ours: `x[] set` of a long value to a long list is their product, and ends before the memory does - with all of it as it was.
TEST(DataPath, HasAnEnd) {
    std::string list = "[0b";
    for (u32 i = 1; i < 5000; ++i) list += ",0b";
    const Snbt root("{a:" + list + "]}"), value("\"" + std::string(5000, 'x') + "\"");
    const nbt::Path p = path("a[]");
    Changed c(root.tag());
    EXPECT_EQ(c.edit.set(p, value.tag()), 0);
    EXPECT_EQ(c.edit.fault(), Fault::kTooLarge);
    EXPECT_FALSE(c.edit.touched());
    EXPECT_TRUE(nbt::equal(root.tag(), c.tree));
    // What an error says of a tag is no longer than a string of one may be.
    std::string many = "[1";
    for (u32 n = 0; n < 20000; ++n) many += ",1";
    const Snbt long_one(many + "]");
    const std::string said = nbt::said_of(long_one.tag());
    EXPECT_EQ(said.size(), 32003u);
    EXPECT_TRUE(said.ends_with("1,1,...") || said.ends_with(",1...")) << said.substr(31990);
}

// Whatever was done before it came to that is taken back: what was made on the way, put, inserted, merged, a number of an array.
TEST(DataPath, OurEndLeavesNothingHalfDone) {
    const auto ends = [](std::string_view root, auto&& run) {
        const Snbt r(root);
        usize weighs = 0;
        const nbt::Tree as_it_was(r.tag(), weighs);
        u32 ended = 0;
        for (usize most = weighs; most < weighs + 400; ++most) {
            Changed c(r.tag(), most);
            const i32 n = run(c.edit);
            if (c.edit.fault() == Fault::kNone) {
                EXPECT_GT(n, 0);
                EXPECT_LE(c.tree.weight(), most);
                return ended;
            }
            EXPECT_EQ(c.edit.fault(), Fault::kTooLarge);
            EXPECT_EQ(n, 0);
            EXPECT_FALSE(c.edit.touched());
            EXPECT_EQ(c.edit.weighs(), weighs);
            EXPECT_EQ(shown(c.tree), shown(as_it_was)) << most;
            ++ended;
        }
        ADD_FAILURE() << root << ": it never came to be";
        return ended;
    };
    const Snbt text("\"0123456789\""), object("{b:{c:1,d:'some more'},e:[1,2,3]}"), number("7L");
    EXPECT_GT(ends("{}", [&](Edit& e) { return e.set(path("a.b[{s:1}].c"), text.tag()); }), 30u);
    EXPECT_GT(ends("{a:[1b,2b,3b]}", [&](Edit& e) { return e.set(path("a[]"), text.tag()); }), 20u);
    EXPECT_GT(ends("{a:[{s:1},{s:2},{s:1,t:1}]}", [&](Edit& e) { return e.set(path("a[{s:1}]"), object.tag()); }), 50u);
    EXPECT_GT(ends("{a:[{},{x:1b},{x:2}]}", [&](Edit& e) { return e.set(path("a[].x"), text.tag()); }), 20u);
    EXPECT_GT(ends("{a:[[1],[B;1b,2b],[5]]}", [&](Edit& e) { return e.set(path("a[][0]"), number.tag()); }), 6u);
    EXPECT_GT(ends("{a:[[1],[I;1],[]]}", [&](Edit& e) { return e.insert(path("a[]"), -1, {number.tag(), number.tag()}); }), 40u);
    EXPECT_GT(ends("{a:[{},{b:{c:2}},{b:3}]}", [&](Edit& e) { return e.merge(path("a[]"), {object.tag()}); }), 50u);
}

// A compound of many finds each by its name, whatever went and came between; an entry that is put again stands last (HashMap.put
// of a key that was taken out).
TEST(DataPath, OfManyNames) {
    const Snbt none("{}");
    Changed c(none.tag());
    nbt::Tree tree = std::move(c.tree);
    usize weighs = 1;
    const auto change = [&](auto&& run) {
        Edit e;
        e.begin(tree, weighs);
        const i32 n = run(e);
        weighs = e.weighs();
        EXPECT_EQ(e.fault(), Fault::kNone);
        return n;
    };
    const auto name = [](u32 i) { return (i % 3 == 0 ? "a_name_of_some_length_" : "k") + std::to_string(i); };
    std::vector<bool> there(3000);
    u32 seed = 1;
    for (u32 step = 0; step < 20000; ++step) {
        seed = seed * 1103515245 + 12345;
        const u32 i = (seed >> 8) % 3000;
        const nbt::Path p = path(name(i));
        const Snbt value(std::to_string(step));
        if (seed >> 30 != 0) {
            EXPECT_EQ(change([&](Edit& e) { return e.remove(p); }), there[i]) << i;
            there[i] = false;
        } else {
            EXPECT_EQ(change([&](Edit& e) { return e.set(p, value.tag()); }), 1);
            there[i] = true;
        }
    }
    u32 live = 0;
    for (u32 i = 0; i < 3000; ++i) {
        live += there[i];
        EXPECT_EQ(tree.get(name(i)) != nullptr, there[i]) << i;
    }
    EXPECT_EQ(tree.size(), live);
    EXPECT_EQ(weighs, tree.weight());
    EXPECT_GE(shown(tree).size(), live * 4);
    // Put again, it is the last.
    const Snbt three("{x:1,y:2,z:3}");
    Changed again(three.tag());
    EXPECT_EQ(again.edit.remove(path("x")), 1);
    Edit e;
    e.begin(again.tree, again.tree.weight());
    const Snbt four("4");
    EXPECT_EQ(e.set(path("x"), four.tag()), 1);
    EXPECT_EQ(again.tree.fields()->all().back().name(), "x");
}

// NbtPath.get, of what is changed: the same as of what lies in its bytes.
TEST(DataPath, FindsInATreeWhatItFindsInBytes) {
    const Snbt root(
        "{a:[{s:1,v:'a string that is long "
        "enough'},{s:2},{s:1}],i:[I;1,2,3],b:[B;1b],n:{x:{y:1.5d},z:3},e:[],l:[[1,2],[3]],t:'x'}");
    usize weighs = 0;
    const nbt::Tree tree(root.tag(), weighs);
    EXPECT_TRUE(nbt::equal(root.tag(), tree));
    for (const char* at :
         {"a",          "a[]",       "a[0]",      "a[-1].s", "a[3]",  "a[{s:1}]", "a[{s:1}].v", "a[{s:9}]",
          "a[{}]",      "i",         "i[]",       "i[1]",    "i[-4]", "b[0]",     "n.x.y",      "n{x:{y:1.5d}}.x",
          "n{x:{y:1}}", "{t:'x'}.t", "{t:'y'}.t", "e",       "e[]",   "l[][]",    "l[][1]",     "t.x",
          "t[0]",       "n.z",       "nope"}) {
        const nbt::Path p = path(at);
        std::vector<nbt::Tag> tags;
        std::vector<nbt::Spot> spots;
        std::deque<nbt::Tree> loose;
        std::string_view missing, missed;
        EXPECT_EQ(nbt::find(p, root.tag(), tags, missing), nbt::find(p, tree, spots, loose, missed)) << at;
        EXPECT_EQ(missing, missed) << at;
        ASSERT_EQ(tags.size(), spots.size()) << at;
        for (usize i = 0; i < tags.size(); ++i) EXPECT_TRUE(nbt::equal(tags[i], *spots[i].tag)) << at << " " << i;
        // Who has only so much to spend comes to an end.
        for (u64 n = 0; n < 12; ++n) {
            u64 left = n, also = n;
            tags.clear();
            nbt::find(p, root.tag(), tags, missing, &left);
            nbt::find(p, tree, spots, loose, missed, &also);
            EXPECT_LE(tags.size(), n) << at;
            EXPECT_LE(spots.size(), n) << at;
        }
    }
}

// A copy that may be so long and no longer, behind what the buffer has already; ~0 is no end.
TEST(DataPath, WritesNoMoreThanItMay) {
    const Snbt root("{a:'0123456789',b:[1,2,3]}");
    usize weighs = 0;
    const nbt::Tree tree(root.tag(), weighs);
    base::ByteBuf whole;
    tree.write(whole);
    for (const usize before : {0, 1, 100})
        for (const usize most :
             {usize{0}, usize{whole.len} - 1, usize{whole.len}, usize{whole.len} + 1, ~usize{0} - 1, ~usize{0}}) {
            base::ByteBuf out;
            for (usize i = 0; i < before; ++i) out.append("x", 1);
            EXPECT_EQ(tree.write(out, most), most >= whole.len) << before << " " << most;
            if (most >= whole.len) {
                EXPECT_EQ(std::string(out.data + before, out.data + out.len), std::string(whole.data, whole.data + whole.len));
            }
            out.clear();
            for (usize i = 0; i < before; ++i) out.append("x", 1);
            EXPECT_EQ(tree.write_shown(out, most), most >= whole.len) << before << " " << most;
        }
}

// What is read out of a tag is a copy, and may go into the same one: into what it was read from, beside it, over what holds it.
TEST(DataPath, IsSourceAndTargetAtOnce) {
    const auto from_itself = [](std::string_view root, std::string_view source, std::string_view target, auto&& run) {
        const Snbt r(root);
        Changed c(r.tag());
        std::vector<nbt::Spot> spots;
        std::deque<nbt::Tree> loose;
        std::string_view missing;
        EXPECT_TRUE(nbt::find(path(source), c.tree, spots, loose, missing)) << source;
        // As Game::DataAccess::read copies them: a list, each wrapped.
        base::ByteBuf bytes;
        nbt::Writer w(bytes);
        w.root(nbt::kList);
        w.begin_list(nbt::kCompound, static_cast<u32>(spots.size()));
        for (const nbt::Spot& s : spots) {
            w.entry(s.tag->type(), {});
            EXPECT_TRUE(s.tag->write(bytes, ~usize{0}));
            w.end_compound();
        }
        nbt::Doc doc;
        EXPECT_EQ(doc.parse({bytes.data, bytes.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
        std::vector<nbt::Tag> tags;
        for (const nbt::Tag t : doc.root().elements()) tags.push_back(t);
        EXPECT_EQ(tags.size(), spots.size());
        return outcome(c, run(c.edit, path(target), tags));
    };
    const auto sets = [](Edit& e, const nbt::Path& p, const std::vector<nbt::Tag>& tags) { return e.set(p, tags.back()); };
    const auto appends = [](Edit& e, const nbt::Path& p, const std::vector<nbt::Tag>& tags) { return e.insert(p, -1, tags); };
    const auto merges = [](Edit& e, const nbt::Path& p, const std::vector<nbt::Tag>& tags) { return e.merge(p, tags); };
    EXPECT_EQ(from_itself("{b:{c:[1,2]}}", "b.c[-1]", "e.f", sets), "1 {b:{c:[1,2]},e:{f:2}}");
    EXPECT_EQ(from_itself("{b:{c:[1,2]}}", "b.c", "b", sets), "1 {b:[1,2]}");                      // over what holds it
    EXPECT_EQ(from_itself("{b:{c:[1,2]}}", "b", "b.c", sets), "1 {b:{c:{c:[1,2]}}}");              // into itself
    EXPECT_EQ(from_itself("{b:{c:[1,2]}}", "{}", "b.c[0]", sets), "1 {b:{c:[{b:{c:[1,2]}},2]}}");  // all of it, deep in it
    EXPECT_EQ(from_itself("{l:[{s:1}]}", "l[]", "l", appends), "1 {l:[{s:1},{s:1}]}");
    EXPECT_EQ(from_itself("{l:[1,{s:1},'x']}", "l[]", "l", appends), "1 {l:[1,{s:1},\"x\",1,{s:1},\"x\"]}");
    EXPECT_EQ(from_itself("{l:[I;1,2]}", "l[]", "l", appends), "1 {l:[I;1,2,1,2]}");
    EXPECT_EQ(from_itself("{a:{b:{x:1}}}", "a", "a.b", merges), "1 {a:{b:{b:{x:1},x:1}}}");
}

// ---------------------------------------------------------------------------- storages

struct Stored {
    nbt_bytes::Bytes bytes;
    nbt::Doc doc;
    explicit Stored(const nbt_bytes::Bytes& payload) : bytes(nbt_bytes::root(10, payload)) {
        EXPECT_EQ(doc.parse(bytes, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
    }
};
bool put(Storages& s, std::string_view id, const nbt_bytes::Bytes& payload) { return s.put(id, Stored(payload).doc.root()); }
std::string text_of(Storages& s, std::string_view id) {
    const Storages::Look at = s.look(id);
    return at.tag ? shown(*at.tag) : "none";
}
std::vector<u8> file_of(Storages& s) {
    s.unsaved();
    base::ByteBuf out;
    EXPECT_TRUE(s.save(out));
    return {out.data, out.data + out.len};
}
i32 set(Storages& s, std::string_view id, std::string_view at, std::string_view value, bool anyway = false) {
    const Snbt v(value);
    const nbt::Path p = path(at);
    Edit e;
    return s.change(id, e, anyway, [&](Edit& edit) { return edit.set(p, v.tag()); });
}
i32 remove(Storages& s, std::string_view id, std::string_view at) {
    const nbt::Path p = path(at);
    Edit e;
    return s.change(id, e, false, [&](Edit& edit) { return edit.remove(p); });
}

TEST(Storages, AreKeptByTheirNames) {
    using namespace nbt_bytes;
    Storages s;
    EXPECT_EQ(text_of(s, "a:b"), "none");
    EXPECT_TRUE(s.keys().empty());
    EXPECT_TRUE(put(s, "a:b", compound({i("x", 1)})));
    EXPECT_EQ(text_of(s, "a:b"), "{x:1}");
    EXPECT_TRUE(put(s, "a:b", compound({i("x", 2)})));
    EXPECT_EQ(text_of(s, "a:b"), "{x:2}");
    EXPECT_TRUE(put(s, "minecraft:", compound({i("y", 1)})));
    EXPECT_EQ(s.keys(), (std::vector<std::string>{"a:b", "minecraft:"}));
    // "if (contents.isEmpty()) this.storage.remove(id)"
    EXPECT_TRUE(put(s, "a:b", compound({})));
    EXPECT_EQ(text_of(s, "a:b"), "none");
    EXPECT_EQ(s.keys(), std::vector<std::string>{"minecraft:"});
    // What is no compound is no storage.
    const Bytes five = root(3, be32(5));
    nbt::Doc number;
    ASSERT_EQ(number.parse(five), nbt::Error::kNone);
    EXPECT_FALSE(s.put("a:b", number.root()));
}

// CommandStorage.get, a change, CommandStorage.set.
TEST(Storages, AreChangedWhereTheyLie) {
    Storages s;
    EXPECT_EQ(set(s, "a:b", "x.y", "1"), 1);
    EXPECT_EQ(text_of(s, "a:b"), "{x:{y:1}}");
    EXPECT_EQ(set(s, "a:b", "x.y", "1"), 0);
    // A change that comes to nothing leaves what it made, of a storage that is there: that is its own tag...
    EXPECT_EQ(set(s, "a:b", "l[0]", "1"), 0);
    EXPECT_EQ(text_of(s, "a:b"), "{l:[],x:{y:1}}");
    // ...and one that nobody has written is nobody's - but to whoever sets it all the same (ExecuteCommand.storeData).
    EXPECT_EQ(set(s, "a:c", "l[0]", "1"), 0);
    EXPECT_EQ(text_of(s, "a:c"), "none");
    EXPECT_EQ(set(s, "a:c", "l[0]", "1", true), 0);
    EXPECT_EQ(text_of(s, "a:c"), "{l:[]}");
    EXPECT_EQ(set(s, "a:d", "l[0].x", "1", true), 0);  // (an error is not set)
    EXPECT_EQ(text_of(s, "a:d"), "none");
    EXPECT_EQ(s.keys(), (std::vector<std::string>{"a:b", "a:c"}));
    // What is taken out of it down to nothing is none.
    EXPECT_EQ(remove(s, "a:c", "l"), 1);
    EXPECT_EQ(s.keys(), std::vector<std::string>{"a:b"});
    base::ByteBuf out;
    EXPECT_TRUE(s.save(out));
    EXPECT_FALSE(s.save(out));
    EXPECT_EQ(remove(s, "a:b", "nope"), 0);
    EXPECT_FALSE(s.save(out));  // (nothing was touched)
    EXPECT_EQ(set(s, "a:b", "m[0]", "1"), 0);
    EXPECT_TRUE(s.save(out));  // (it was)
}

TEST(Storages, HaveAnEnd) {
    using namespace nbt_bytes;
    const auto large = [](usize bytes) { return entry(7, "a", be32(static_cast<u32>(bytes)) + Bytes(bytes, 0)) + Bytes{0}; };
    Storages s;
    EXPECT_FALSE(put(s, "a:one", large(Storages::kMostOfOne)));
    const usize most = Storages::kMostOfOne - 64;
    for (const char* id : {"a:1", "a:2", "a:3"}) EXPECT_TRUE(put(s, id, large(most)));
    EXPECT_FALSE(put(s, "a:4", large(most)));
    EXPECT_EQ(text_of(s, "a:4"), "none");
    // What a change adds counts as well, to the one and to all of them; and it is what it was.
    const std::string text = "\"" + std::string(100, 'x') + "\"";
    Edit e;
    const Snbt v(text);
    const nbt::Path p = path("b.c");
    EXPECT_EQ(s.change("a:1", e, false, [&](Edit& edit) { return edit.set(p, v.tag()); }), 0);
    EXPECT_EQ(e.fault(), Fault::kTooLarge);
    {
        const Storages::Look one = s.look("a:1");
        EXPECT_EQ(one.tag->size(), 1u);
    }
    EXPECT_EQ(set(s, "a:4", "b", text), 1);
    EXPECT_EQ(set(s, "a:4", "c", text), 0);
    EXPECT_EQ(set(s, "a:4", "b", "1"), 1);
    // One that grows less, or goes, always may.
    EXPECT_EQ(remove(s, "a:1", "a"), 1);
    EXPECT_TRUE(put(s, "a:4", large(most - 64)));
}

// storages.bin, byte for byte; and it is written only where something is another.
TEST(Storages, TheFile) {
    using namespace nbt_bytes;
    Storages s;
    base::ByteBuf out;
    EXPECT_FALSE(s.save(out));
    const Bytes first = compound({i("x", 1)}), second = compound({nbt_bytes::s("y", "z")});
    ASSERT_TRUE(put(s, "b:c/d", first));
    ASSERT_TRUE(put(s, "a:b", second));
    ASSERT_TRUE(s.save(out));
    const auto part = [](const Bytes& bytes) { return Bytes{static_cast<u8>(bytes.size())} + bytes; };
    const Bytes file = Bytes{1, 2} + part(raw("a:b")) + part(root(10, second)) + part(raw("b:c/d")) + part(root(10, first));
    EXPECT_EQ(Bytes(out.data, out.data + out.len), file);
    EXPECT_FALSE(s.save(out));
    s.unsaved();
    EXPECT_TRUE(s.save(out));

    Storages again;
    ASSERT_TRUE(again.read(file));
    // CommandStorage.keys: a namespace is opened when somebody names it.
    EXPECT_TRUE(again.keys().empty());
    again.unsaved();
    base::ByteBuf unasked;
    EXPECT_TRUE(again.save(unasked));
    EXPECT_TRUE(again.keys().empty());  // (writing them is not asking)
    EXPECT_EQ(text_of(again, "b:c/d"), "{x:1}");
    EXPECT_EQ(again.keys(), std::vector<std::string>{"b:c/d"});
    EXPECT_EQ(file_of(again), file);

    // Cut off anywhere, longer than it says, of another version, with a name or a tag that is none: refused, and nothing taken.
    for (usize n = 0; n < file.size(); ++n) EXPECT_FALSE(again.read({file.data(), n})) << n;
    EXPECT_FALSE(again.read(file + Bytes{0}));
    EXPECT_FALSE(again.read(Bytes{2, 0}));
    EXPECT_FALSE(again.read(Bytes{1, 1} + part(raw("A:b")) + part(root(10, first))));
    EXPECT_FALSE(again.read(Bytes{1, 1} + part(raw("a:b")) + part(root(3, be32(1)))));
    EXPECT_FALSE(again.read(Bytes{1, 1} + part(raw("a:b")) + Bytes{0xFF, 0xFF, 0xFF, 0xFF, 0x0F}));
    EXPECT_EQ(file_of(again), file);
}

// CommandStorage.Container.CODEC, of a vanilla world.
TEST(Storages, AVanillaWorldsAreTakenOver) {
    using namespace nbt_bytes;
    const Bytes data = root(10, compound({c("contents", {c("p/q", {i("x", 1)}), i("no", 1), c("NO", {i("x", 1)})})}));
    nbt::Doc doc;
    ASSERT_EQ(doc.parse(data), nbt::Error::kNone);
    Storages s;
    EXPECT_EQ(s.import("pack", doc.root()), 2u);
    EXPECT_EQ(text_of(s, "pack:p/q"), "{x:1}");
    EXPECT_EQ(s.keys(), std::vector<std::string>{"pack:p/q"});
    EXPECT_EQ(s.import("Bad", doc.root()), 3u);
}

}  // namespace
