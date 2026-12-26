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
#include "server/commands/command.hpp"
#include "server/commands/storages.hpp"

namespace {

using nbt::Edit;
using server::Storages;
using server::StoredTag;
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

nbt::Path path(std::string_view text) {
    nbt::Path p;
    server::cmd::Error err;
    u32 cursor = 0;
    EXPECT_TRUE(server::cmd::parse_nbt_path(text, cursor, p, err)) << text << ": " << err.message.plain();
    EXPECT_EQ(cursor, text.size()) << text;
    return p;
}

std::string shown(const Edit& e) {
    base::ByteBuf out;
    e.write(out);
    nbt::Doc doc;
    EXPECT_EQ(doc.parse({out.data, out.len}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
    EXPECT_EQ(doc.size(), out.len);
    std::string s;
    nbt::print_snbt(doc.root(), s);
    return s;
}

// "<count> <the tag then>", or "<what went wrong> <the tag then>".
std::string outcome(const Edit& e, i32 n) {
    static constexpr std::string_view kWords[] = {
        "", "nothing found: ", "too deep", "no list: ", "no object: ", "no index ", "no path", "too large"};
    std::string s;
    if (e.fault() == Fault::kNone)
        s = std::to_string(n);
    else
        s = std::string(kWords[static_cast<u32>(e.fault())]) + e.words();
    if (e.fault() == Fault::kInvalidIndex) s += std::to_string(e.index());
    return s + " " + shown(e);
}
std::string set(std::string_view root, std::string_view at, std::string_view value) {
    const Snbt r(root), v(value);
    const nbt::Path p = path(at);
    Edit e(r.tag());
    const i32 n = e.set(p, v.tag());
    EXPECT_TRUE(e.touched() || shown(e) == shown(Edit(r.tag()))) << root << " " << at;
    return outcome(e, n);
}
// `values`: a list, whose elements are what goes in.
std::string insert(std::string_view root, std::string_view at, i32 index, std::string_view values) {
    const Snbt r(root), v(values);
    std::vector<nbt::Tag> all;
    for (const nbt::Tag t : v.tag().elements()) all.push_back(t);
    const nbt::Path p = path(at);
    Edit e(r.tag());
    return outcome(e, e.insert(p, index, all));
}
std::string merge(std::string_view root, std::string_view at, std::string_view values) {
    const Snbt r(root), v(values);
    std::vector<nbt::Tag> all;
    for (const nbt::Tag t : v.tag().elements()) all.push_back(t);
    const nbt::Path p = path(at);
    Edit e(r.tag());
    return outcome(e, e.merge(p, all));
}
std::string remove(std::string_view root, std::string_view at) {
    const Snbt r(root);
    const nbt::Path p = path(at);
    Edit e(r.tag());
    return outcome(e, e.remove(p));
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
        Edit e(root.tag());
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
        Edit e(r.tag());
        EXPECT_EQ(e.insert(p, index, all), 1);
        base::ByteBuf out;
        e.write(out);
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
    Edit e(one.tag());
    EXPECT_EQ(e.remove(p), 1);
    base::ByteBuf out;
    e.write(out);
    EXPECT_EQ(Bytes(out.data, out.data + out.len), root(10, compound({l("a", 0, {})})));
}

// Ours: `x[] set` of a long value to a long list is their product, and ends before the memory does.
TEST(DataPath, HasAnEnd) {
    std::string list = "[0b";
    for (u32 i = 1; i < 5000; ++i) list += ",0b";
    const Snbt root("{a:" + list + "]}"), value("\"" + std::string(5000, 'x') + "\"");
    const nbt::Path p = path("a[]");
    Edit e(root.tag());
    EXPECT_EQ(e.set(p, value.tag()), 0);
    EXPECT_EQ(e.fault(), Fault::kTooLarge);
    EXPECT_FALSE(e.touched());
    // What an error says of a tag is no longer than a string of one may be.
    std::string many = "[1";
    for (u32 n = 0; n < 20000; ++n) many += ",1";
    const Snbt long_one(many + "]");
    const std::string said = nbt::said_of(long_one.tag());
    EXPECT_EQ(said.size(), 32003u);
    EXPECT_TRUE(said.ends_with("1,1,...") || said.ends_with(",1...")) << said.substr(31990);
}

// ---------------------------------------------------------------------------- storages

Storages::Kept stored(const nbt_bytes::Bytes& payload) {
    base::ByteBuf b;
    const nbt_bytes::Bytes whole = nbt_bytes::root(10, payload);
    b.append(whole.data(), whole.size());
    return StoredTag::of(std::move(b));
}
std::string text_of(const Storages::Kept& kept) {
    if (!kept) return "none";
    std::string s;
    nbt::print_snbt(kept->root(), s);
    return s;
}
std::vector<u8> file_of(Storages& s) {
    s.unsaved();
    base::ByteBuf out;
    EXPECT_TRUE(s.save(out));
    return {out.data, out.data + out.len};
}

TEST(Storages, AreKeptByTheirNames) {
    using namespace nbt_bytes;
    Storages s;
    EXPECT_EQ(s.get("a:b"), nullptr);
    EXPECT_TRUE(s.keys().empty());
    EXPECT_EQ(s.put("a:b", nullptr, stored(compound({i("x", 1)}))), Storages::Put::kDone);
    const Storages::Kept one = s.get("a:b");
    EXPECT_EQ(text_of(one), "{x:1}");
    // What was there when it was worked out is there no more: it is worked out again.
    EXPECT_EQ(s.put("a:b", nullptr, stored(compound({i("x", 2)}))), Storages::Put::kChanged);
    EXPECT_EQ(s.put("a:b", one, stored(compound({i("x", 2)}))), Storages::Put::kDone);
    EXPECT_EQ(text_of(s.get("a:b")), "{x:2}");
    EXPECT_EQ(text_of(one), "{x:1}");  // (who had it has it still)
    EXPECT_EQ(s.put("minecraft:", nullptr, stored(compound({i("y", 1)}))), Storages::Put::kDone);
    EXPECT_EQ(s.keys(), (std::vector<std::string>{"a:b", "minecraft:"}));
    // "if (contents.isEmpty()) this.storage.remove(id)"
    EXPECT_EQ(s.put("a:b", s.get("a:b"), stored(compound({}))), Storages::Put::kDone);
    EXPECT_EQ(s.get("a:b"), nullptr);
    EXPECT_EQ(s.keys(), std::vector<std::string>{"minecraft:"});
    // What is no compound is no storage.
    base::ByteBuf number;
    const Bytes five = root(3, be32(5));
    number.append(five.data(), five.size());
    EXPECT_EQ(StoredTag::of(std::move(number)), nullptr);
}

TEST(Storages, HaveAnEnd) {
    using namespace nbt_bytes;
    const auto large = [](usize bytes) {
        return stored(entry(7, "a", be32(static_cast<u32>(bytes)) + Bytes(bytes, 0)) + Bytes{0});
    };
    Storages s;
    EXPECT_EQ(s.put("a:one", nullptr, large(Storages::kMostOfOne)), Storages::Put::kTooLarge);
    const usize most = Storages::kMostOfOne - 64;
    for (const char* id : {"a:1", "a:2", "a:3"}) EXPECT_EQ(s.put(id, nullptr, large(most)), Storages::Put::kDone);
    EXPECT_EQ(s.put("a:4", nullptr, large(most)), Storages::Put::kTooLarge);
    EXPECT_EQ(s.get("a:4"), nullptr);
    // One that grows less, or goes, always may.
    EXPECT_EQ(s.put("a:1", s.get("a:1"), nullptr), Storages::Put::kDone);
    EXPECT_EQ(s.put("a:4", nullptr, large(most)), Storages::Put::kDone);
}

// storages.bin, byte for byte; and it is written only where something is another.
TEST(Storages, TheFile) {
    using namespace nbt_bytes;
    Storages s;
    base::ByteBuf out;
    EXPECT_FALSE(s.save(out));
    const Bytes first = compound({i("x", 1)}), second = compound({nbt_bytes::s("y", "z")});
    ASSERT_EQ(s.put("b:c/d", nullptr, stored(first)), Storages::Put::kDone);
    ASSERT_EQ(s.put("a:b", nullptr, stored(second)), Storages::Put::kDone);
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
    EXPECT_EQ(text_of(again.get("b:c/d")), "{x:1}");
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
    EXPECT_EQ(text_of(s.get("pack:p/q")), "{x:1}");
    EXPECT_EQ(s.keys(), std::vector<std::string>{"pack:p/q"});
    EXPECT_EQ(s.import("Bad", doc.root()), 3u);
}

}  // namespace
