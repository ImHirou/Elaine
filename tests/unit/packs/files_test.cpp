// SPDX-License-Identifier: GPL-3.0-or-later
// A pack's files (server/packs/files.hpp): archives made here byte by byte, by APPNOTE.TXT's layouts - good ones, and every
// number in them wrong once -, and a folder.
#include "server/packs/files.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "../temp_dir.hpp"

using namespace server::packs;

namespace {

using Bytes = std::vector<u8>;

Bytes operator+(Bytes a, const Bytes& b) {
    a.insert(a.end(), b.begin(), b.end());
    return a;
}
Bytes le16(u32 v) { return {static_cast<u8>(v), static_cast<u8>(v >> 8)}; }
Bytes le32(u32 v) { return le16(v & 0xffff) + le16(v >> 16); }
Bytes le64(u64 v) { return le32(static_cast<u32>(v)) + le32(static_cast<u32>(v >> 32)); }
Bytes raw(std::string_view s) { return {s.begin(), s.end()}; }

const std::string kSaid = "say one\nsay two\nsay one\nsay two\n";
// ...as zlib deflates it.
const Bytes kSaidDeflated = {0x2b, 0x4e, 0xac, 0x54, 0xc8, 0xcf, 0x4b, 0xe5, 0x2a, 0x06,
                             0xd2, 0x25, 0xe5, 0xf9, 0x60, 0x1a, 0x99, 0x0f, 0x00};

struct Entry {
    std::string name;
    Bytes data;    // as it stands in the archive
    u32 size = 0;  // unpacked
    u32 method = 0;
    u32 flags = 0;
    u32 packed_said = ~0u;  // what the list says it takes, where that is not so
    u32 at_said = ~0u;
    Bytes extra = {};
};

Bytes local_of(const Entry& e) {
    return le32(0x04034b50) + le16(20) + le16(e.flags) + le16(e.method) + le16(0) + le16(0) + le32(0) +
           le32(static_cast<u32>(e.data.size())) + le32(e.size) + le16(static_cast<u32>(e.name.size())) + le16(3) + raw(e.name) +
           Bytes{1, 2, 3} + e.data;  // (an extra field of its own, which the list does not have)
}
Bytes central_of(const Entry& e, u32 at) {
    return le32(0x02014b50) + le16(20) + le16(20) + le16(e.flags) + le16(e.method) + le16(0) + le16(0) + le32(0) +
           le32(e.packed_said != ~0u ? e.packed_said : static_cast<u32>(e.data.size())) + le32(e.size) +
           le16(static_cast<u32>(e.name.size())) + le16(static_cast<u32>(e.extra.size())) + le16(0) + le16(0) + le16(0) +
           le32(0) + le32(e.at_said != ~0u ? e.at_said : at) + raw(e.name) + e.extra;
}
Bytes end_of(u32 count, u32 size, u32 at, std::string_view comment = {}) {
    return le32(0x06054b50) + le16(0) + le16(0) + le16(count) + le16(count) + le32(size) + le32(at) +
           le16(static_cast<u32>(comment.size())) + raw(comment);
}
Bytes archive(const std::vector<Entry>& entries, std::string_view comment = {}) {
    Bytes out, list;
    for (const Entry& e : entries) {
        list = list + central_of(e, static_cast<u32>(out.size()));
        out = out + local_of(e);
    }
    const u32 at = static_cast<u32>(out.size());
    return out + list + end_of(static_cast<u32>(entries.size()), static_cast<u32>(list.size()), at, comment);
}

struct PackFilesTest : testing::Test {
    TempDir dir;
    std::string why;
    Allowance may;

    std::string put(const Bytes& bytes) {
        const std::string path = dir.path + "/pack.zip";
        std::ofstream(path, std::ios::binary)
            .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        return path;
    }
    std::string text(const PackFiles& files, const char* path, u64 most = 1 << 20) {
        PackFile f;
        std::string out;
        Allowance left(nullptr, {most, most, Allowance::kMost[Allowance::kSteps]});
        why.clear();
        if (!files.find(path, f)) return "(none)";
        return files.read(f, left, out, why) ? out : "(unread)";
    }
};

}  // namespace

TEST_F(PackFilesTest, AnArchiveIsReadStoredAndDeflated) {
    const std::string path = put(archive({{"pack.mcmeta", raw("{}"), 2},
                                          {"data/", {}, 0},
                                          {"data/a/function/x.mcfunction", kSaidDeflated, 32, 8},
                                          {"data/a/function/empty.mcfunction", {}, 0}}));
    PackFiles files;
    ASSERT_TRUE(files.open_archive(path, may, why)) << why;
    EXPECT_EQ(text(files, "pack.mcmeta"), "{}");
    EXPECT_EQ(text(files, "data/a/function/x.mcfunction"), kSaid);
    EXPECT_EQ(text(files, "data/a/function/empty.mcfunction"), "");
    EXPECT_EQ(text(files, "data/"), "(none)");  // a folder is no file
    std::vector<PackFile> listed;
    files.list("data/", may, listed, why);
    ASSERT_EQ(listed.size(), 2u);
    EXPECT_EQ(listed[0].path, "data/a/function/empty.mcfunction");
    EXPECT_EQ(listed[1].path, "data/a/function/x.mcfunction");
    listed.clear();
    files.list("other/", may, listed, why);
    EXPECT_TRUE(listed.empty());
}

TEST_F(PackFilesTest, OfTwoOfOneNameTheLastIsFound) {
    PackFiles files;
    ASSERT_TRUE(files.open_archive(put(archive({{"a", raw("one"), 3}, {"b", raw("b"), 1}, {"a", raw("two"), 3}})), may, why))
        << why;
    EXPECT_EQ(text(files, "a"), "two");
}

TEST_F(PackFilesTest, TheEndIsFoundBehindACommentAndAheadOfNothing) {
    // A comment that has the sign of an end in it, and something else ahead of the archive.
    const std::string comment = "a comment with PK\x05\x06 in it, and more than twenty-two bytes behind that";
    PackFiles files;
    ASSERT_TRUE(files.open_archive(put(raw("#!/bin/sh\nexit\n") + archive({{"a", raw("one"), 3}}, comment)), may, why)) << why;
    EXPECT_EQ(text(files, "a"), "one");
}

TEST_F(PackFilesTest, NumbersThatHaveNoRoomStandInAnEndOfTheirOwn) {
    // zip64: sizes and place in the extra field, the count and the list's place in the end of 64 bits.
    Entry e{"a", raw("one"), 0xffffffff};
    const Bytes local = local_of({"a", raw("one"), 3});
    e.packed_said = e.at_said = 0xffffffff;
    e.extra = le16(0x5455) + le16(1) + Bytes{0} + le16(1) + le16(24) + le64(3) + le64(3) + le64(0);
    const Bytes list = central_of(e, 0);
    const Bytes end64 = le32(0x06064b50) + le64(44) + le16(45) + le16(45) + le32(0) + le32(0) + le64(1) + le64(1) +
                        le64(list.size()) + le64(local.size());
    const Bytes locator = le32(0x07064b50) + le32(0) + le64(local.size() + list.size()) + le32(1);
    PackFiles files;
    ASSERT_TRUE(files.open_archive(put(local + list + end64 + locator + end_of(0xffff, 0xffffffff, 0xffffffff)), may, why))
        << why;
    EXPECT_EQ(text(files, "a"), "one");
}

TEST_F(PackFilesTest, WhatIsNoArchiveIsRefused) {
    const Bytes good = archive({{"a", raw("one"), 3}, {"b", raw("two"), 3}});
    const auto refused = [&](const Bytes& bytes) {
        PackFiles files;
        why.clear();
        return !files.open_archive(put(bytes), may, why) && !why.empty();
    };
    EXPECT_FALSE(refused(good));
    EXPECT_TRUE(refused({}));
    EXPECT_TRUE(refused(raw("no archive, and longer than the end of one is")));
    EXPECT_TRUE(refused(Bytes(good.begin(), good.end() - 1)));    // its end is cut off
    EXPECT_TRUE(refused(Bytes(good.begin() + 40, good.end())));   // ...its beginning: the list lies ahead of the file
    EXPECT_TRUE(refused(end_of(1, 0xfffffff0, 0)));               // a list longer than all of it
    EXPECT_TRUE(refused(end_of(1, 0, 0xfffffff0)));               // ...or behind its end
    EXPECT_TRUE(refused(archive({{"a", raw("one"), 3, 0, 1}})));  // encrypted
    EXPECT_TRUE(refused(archive({{"a", raw("one"), 3, 12}})));    // bzip2
    Entry e{"a", raw("one"), 3};
    e.name = "abc";
    Bytes list = central_of(e, 0);
    list[28] = 200;  // a name that ends behind the list
    EXPECT_TRUE(refused(local_of(e) + list + end_of(1, static_cast<u32>(list.size()), static_cast<u32>(local_of(e).size()))));
    list = central_of(e, 0) + Bytes(20, 0);  // something behind the last that is no entry
    EXPECT_TRUE(refused(local_of(e) + list + end_of(1, static_cast<u32>(list.size()), static_cast<u32>(local_of(e).size()))));
}

TEST_F(PackFilesTest, AFileThatIsNotWhatTheListSaysIsNotRead) {
    Entry lies_of_size{"size", kSaidDeflated, 31, 8}, bomb{"bomb", kSaidDeflated, 0xfffffffe, 8}, stored{"stored", raw("one"), 4},
        far{"far", raw("one"), 3}, outside{"outside", raw("one"), 3}, garbage{"garbage", raw("no deflated bytes"), 9, 8};
    far.at_said = 7;                 // no header stands there
    outside.packed_said = 0xffffff;  // it ends behind the file
    outside.size = 0xffffff;
    PackFiles files;
    ASSERT_TRUE(
        files.open_archive(put(archive({lies_of_size, bomb, stored, far, outside, garbage, {"good", raw("one"), 3}})), may, why))
        << why;
    for (const char* name : {"size", "bomb", "stored", "far", "outside", "garbage"}) {
        EXPECT_EQ(text(files, name), "(unread)") << name;
        EXPECT_FALSE(why.empty()) << name;
    }
    EXPECT_EQ(text(files, "good"), "one");
    EXPECT_EQ(text(files, "good", 2), "(unread)");  // more than may still be read
}

// A name that would leave the pack is none.
TEST_F(PackFilesTest, ANameThatLeavesThePackIsNotThere) {
    PackFiles files;
    ASSERT_TRUE(files.open_archive(put(archive({{"../a", raw("one"), 3},
                                                {"/a", raw("one"), 3},
                                                {"data/../../a", raw("one"), 3},
                                                {"data\\a", raw("one"), 3},
                                                {"data//a", raw("one"), 3},
                                                {"data/./a", raw("one"), 3},
                                                {"data/..a", raw("one"), 3}})),
                                   may, why))
        << why;
    std::vector<PackFile> listed;
    files.list("", may, listed, why);
    ASSERT_EQ(listed.size(), 1u);
    EXPECT_EQ(listed[0].path, "data/..a");
}

TEST_F(PackFilesTest, AFolderIsWalkedAndNoLinkFollowed) {
    namespace fs = std::filesystem;
    fs::create_directories(dir.path + "/pack/data/a/function/deep");
    std::ofstream(dir.path + "/pack/pack.mcmeta") << "{}";
    std::ofstream(dir.path + "/pack/data/a/function/x.mcfunction") << kSaid;
    std::ofstream(dir.path + "/pack/data/a/function/deep/y.mcfunction") << "";
    std::ofstream(dir.path + "/secret") << "secret";
    std::error_code ec;
    fs::create_symlink(dir.path + "/secret", dir.path + "/pack/data/a/function/linked.mcfunction", ec);
    fs::create_directory_symlink(dir.path, dir.path + "/pack/data/a/function/all", ec);
    PackFiles files;
    files.open_folder(dir.path + "/pack");
    std::vector<PackFile> listed;
    files.list("data/", may, listed, why);
    EXPECT_EQ(why, "");
    ASSERT_EQ(listed.size(), 2u);
    EXPECT_EQ(listed[0].path, "data/a/function/deep/y.mcfunction");
    EXPECT_EQ(listed[1].path, "data/a/function/x.mcfunction");
    EXPECT_EQ(text(files, "data/a/function/x.mcfunction"), kSaid);
    EXPECT_EQ(text(files, "pack.mcmeta"), "{}");
    EXPECT_EQ(text(files, "data/a/function/linked.mcfunction"), "(none)");
    EXPECT_EQ(text(files, "other"), "(none)");
}

// ---- what a pack may cost (Allowance)

// Any number of entries may say that they are one and the same run of bytes, each a byte long: what is read of each counts, and
// is asked for before it is read.
TEST_F(PackFilesTest, WhatLiesInTheArchiveCountsForEachThatNamesIt) {
    constexpr u32 kPacked = 1 << 20;
    Bytes bytes = local_of({"a", Bytes(kPacked), 1, 8}), list;
    const u32 at = static_cast<u32>(bytes.size());
    for (u32 i = 0; i < 40; ++i) {
        Entry e{"data/" + std::to_string(i), {}, 1, 8};
        e.packed_said = kPacked, e.at_said = 0;
        list = list + central_of(e, 0);
    }
    bytes = bytes + list + end_of(40, static_cast<u32>(list.size()), at);
    PackFiles files;
    ASSERT_TRUE(files.open_archive(put(bytes), may, why)) << why;
    std::vector<PackFile> all;
    files.list("data/", may, all, why);
    ASSERT_EQ(all.size(), 40u);
    Allowance ten(nullptr, {10 * (kPacked + 1), 1 << 20, 1'000'000});
    u32 read = 0;
    for (const PackFile& f : all) {
        std::string out;
        EXPECT_FALSE(files.read(f, ten, out, why));  // (it is no such thing)
        read += !ten.over();
    }
    EXPECT_EQ(read, 10u);
    EXPECT_LE(ten.taken(Allowance::kRead), 10u * (kPacked + 1));
    EXPECT_NE(why.find("MiB that are read of data packs"), std::string::npos) << why;
}

TEST_F(PackFilesTest, WhoeverGivesUpReadsNoFurther) {
    std::vector<Entry> entries;
    for (u32 i = 0; i < 100; ++i) entries.push_back({"data/" + std::to_string(i), raw("one"), 3});
    std::atomic<bool> give_up{false};
    Allowance until(&give_up);
    PackFiles files;
    ASSERT_TRUE(files.open_archive(put(archive(entries)), until, why)) << why;
    give_up = true;
    std::vector<PackFile> listed;
    files.list("data/", until, listed, why);
    EXPECT_TRUE(listed.empty());
    EXPECT_EQ(why, "the server stops");
    PackFiles again;
    EXPECT_FALSE(again.open_archive(dir.path + "/pack.zip", until, why));
}

// A folder of a pack that is a link leads out of it, wherever on the way it is.
TEST_F(PackFilesTest, NoFolderOnTheWayIsALink) {
    namespace fs = std::filesystem;
    fs::create_directories(dir.path + "/elsewhere/data/x/function");
    std::ofstream(dir.path + "/elsewhere/data/x/function/f.mcfunction") << kSaid;
    fs::create_directories(dir.path + "/pack");
    std::error_code ec;
    fs::create_directory_symlink(dir.path + "/elsewhere", dir.path + "/pack/over", ec);
    if (ec) GTEST_SKIP() << ec.message();
    PackFiles files;
    files.open_folder(dir.path + "/pack");
    std::vector<PackFile> listed;
    files.list("over/data/", may, listed, why);
    EXPECT_TRUE(listed.empty());
}
