// SPDX-License-Identifier: GPL-3.0-or-later
// What cannot be read is not lost for that (docs/conventions/what-is-kept-on-disk.md, "What cannot be read"): a chunk of a
// version of the game that is not known stays in its region, one that is broken goes into a file of its own before anything is
// written in its place.
#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include "base/buf.hpp"
#include "base/workers.hpp"
#include "proto/gen/current.hpp"
#include "proto/registries.hpp"
#include "server/save/player_data.hpp"
#include "temp_dir.hpp"
#include "world/chunk_io.hpp"
#include "world/generator.hpp"
#include "world/region.hpp"
#include "world/store.hpp"

namespace {

using namespace world;
using Bytes = std::vector<u8>;

constexpr Layout kWorld{-64, -4, 24, true};

struct Store {
    FlatGenerator gen{-64, 24, FlatGenerator::default_layers(), proto::reg::worldgen_biome::kPlains};
    base::Workers workers{2};
    ChunkStore store;
    explicit Store(const std::string& dir, bool writes = true) : store(workers, kWorld, gen, dir, false, writes) {}
    std::unique_ptr<LoadedChunk> load(i32 cx, i32 cz) {
        store.load(cx, cz);
        for (u32 i = 0; i < 20 && store.loaded().empty(); ++i) workers.drain();
        if (store.loaded().empty()) return nullptr;
        std::unique_ptr<LoadedChunk> lc(store.loaded().back());
        store.loaded().clear();
        return lc;
    }
    void save(const LoadedChunk& lc) {
        base::ByteBuf out;
        encode_chunk(lc.chunk, lc.parts, out, -4);
        store.save(lc.chunk.x, lc.chunk.z, {out.data, out.len});
        store.finish();
    }
};

// A chunk of gold from the bottom up, as this server writes it.
Bytes gold(i32 cx, i32 cz) {
    FlatGenerator gen(-64, 24, {{block_info(find_block("minecraft:gold_block")).default_state, 16}},
                      proto::reg::worldgen_biome::kPlains);
    LoadedChunk lc;
    std::string err;
    EXPECT_TRUE(load_chunk({}, cx, cz, kWorld, gen, lc, err)) << err;
    base::ByteBuf out;
    encode_chunk(lc.chunk, {}, out, -4);
    return {out.data, out.data + out.len};
}

void put(const std::string& dir, i32 cx, i32 cz, const Bytes& bytes) {
    Store s(dir);
    s.store.save(cx, cz, bytes);
    s.store.finish();
    ASSERT_EQ(s.store.failures(), 0u);
}

// What the region of the chunk has of it.
Bytes in_region(const std::string& dir, i32 cx, i32 cz) {
    RegionFile f;
    std::string err;
    EXPECT_TRUE(f.open(dir + "/r." + std::to_string(cx >> 5) + "." + std::to_string(cz >> 5) + ".rgn", false, err)) << err;
    Bytes raw;
    EXPECT_TRUE(region_read(f.fd, f.table[(cz & 31) << 5 | (cx & 31)], raw, err)) << err;
    return raw;
}

std::vector<std::string> aside(const std::string& dir) {
    std::vector<std::string> out;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(dir + "/unreadable", ec), end; !ec && it != end; it.increment(ec))
        out.push_back(it->path().filename().string());
    std::sort(out.begin(), out.end());
    return out;
}
Bytes slurp(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}

bool is_gold(const LoadedChunk& lc) {
    return lc.chunk.sections[0].get(0, 15, 0) == block_info(find_block("minecraft:gold_block")).default_state;
}

TEST(Unread, AChunkOfAVersionThatIsNotKnownStaysWhereItIs) {
    // One that is to come, one there never was a release of; and a chunk that is laid out as nobody knows yet.
    const auto is = [](i32 version, u8 form) {
        Bytes b = gold(3, 5);
        b[0] = form, b[2] = static_cast<u8>(version), b[3] = static_cast<u8>(version >> 8);
        return b;
    };
    const u8 form = gold(3, 5)[0];
    for (const Bytes& newer :
         {is(proto::gen::kWorldVersion + 5000, form), is(5100, form), is(proto::gen::kWorldVersion, form + 1)}) {
        EXPECT_TRUE(of_unknown_version(newer));
        TempDir dir;
        put(dir.path, 3, 5, newer);
        for (u32 again = 0; again < 2; ++again) {
            Store s(dir.path);
            const auto lc = s.load(3, 5);
            ASSERT_NE(lc, nullptr);
            EXPECT_FALSE(is_gold(*lc));
            s.save(*lc);
            const auto beside = s.load(4, 5);  // (the next is written as ever)
            ASSERT_NE(beside, nullptr);
            s.save(*beside);
            EXPECT_EQ(s.store.failures(), 0u);
        }
        EXPECT_EQ(in_region(dir.path, 3, 5), newer);
        EXPECT_FALSE(in_region(dir.path, 4, 5).empty());
        EXPECT_TRUE(aside(dir.path).empty());
    }
    EXPECT_FALSE(of_unknown_version(gold(3, 5)));
    EXPECT_FALSE(of_unknown_version({}));
    EXPECT_FALSE(
        of_unknown_version(Bytes{5, 4, 0xff, 0xff, 0xff}));  // (of a form that said no version: the bytes are another thing's)
}

TEST(Unread, ABrokenChunkIsPutAsideBeforeItIsWrittenOver) {
    TempDir dir;
    Bytes broken = gold(3, 5);
    broken.resize(broken.size() - 9);
    put(dir.path, 3, 5, broken);
    std::string name;
    {
        Store s(dir.path);
        const auto lc = s.load(3, 5);
        ASSERT_NE(lc, nullptr);
        EXPECT_FALSE(is_gold(*lc));
        const std::vector<std::string> files = aside(dir.path);  // (it is there before the chunk is)
        ASSERT_EQ(files.size(), 1u);
        name = files[0];
        EXPECT_TRUE(name.starts_with("chunk.3.5.")) << name;
        EXPECT_EQ(slurp(dir.path + "/unreadable/" + name), broken);
        ASSERT_NE(s.load(3, 5), nullptr);  // (as it was not written yet: the same once more)
        EXPECT_EQ(aside(dir.path).size(), 1u);
        s.save(*lc);
    }
    EXPECT_NE(in_region(dir.path, 3, 5), broken);
    Store s(dir.path);
    const auto lc = s.load(3, 5);
    ASSERT_NE(lc, nullptr);
    EXPECT_FALSE(lc->fresh);
    EXPECT_EQ(aside(dir.path), std::vector<std::string>{name});
}

TEST(Unread, OneThatDoesNotInflateIsPutAsideAsItLies) {
    TempDir dir;
    put(dir.path, 3, 5, gold(3, 5));
    Bytes lies;
    {
        const std::string path = dir.path + "/r.0.0.rgn";
        RegionFile f;
        std::string err;
        ASSERT_TRUE(f.open(path, false, err)) << err;
        const RegionEntry e = f.table[5 << 5 | 3];
        std::fstream file(path, std::ios::binary | std::ios::in | std::ios::out);
        file.seekp(static_cast<std::streamoff>(e.sector) * kRegionSector + 7);
        file.put('\x5a'), file.put('\x5a');
        file.close();
        ASSERT_TRUE(region_stored(f.fd, e, lies, err)) << err;
        ASSERT_EQ(lies.size(), e.bytes);
    }
    Store s(dir.path);
    const auto lc = s.load(3, 5);
    ASSERT_NE(lc, nullptr);
    s.save(*lc);
    const std::vector<std::string> files = aside(dir.path);
    ASSERT_EQ(files.size(), 1u);
    EXPECT_TRUE(files[0].starts_with("chunk-deflated.3.5.")) << files[0];
    EXPECT_EQ(slurp(dir.path + "/unreadable/" + files[0]), lies);
}

// Where nothing can be put aside - something else has the folder's name - nothing is written over.
TEST(Unread, WhatCannotBePutAsideIsNotWrittenOver) {
    TempDir dir;
    Bytes broken = gold(3, 5);
    broken.resize(broken.size() - 9);
    put(dir.path, 3, 5, broken);
    put(dir.path, 4, 5, gold(4, 5));
    std::ofstream(dir.path + "/unreadable") << "no folder";
    {
        Store s(dir.path);
        const auto lc = s.load(3, 5);
        ASSERT_NE(lc, nullptr);
        s.save(*lc);
        // ...and so with a part of one that was read.
        const auto whole = s.load(4, 5);
        ASSERT_NE(whole, nullptr);
        EXPECT_TRUE(is_gold(*whole));
        s.store.put_aside(4, 5, "entities", Bytes{1, 2, 3});
        const auto other = s.load(5, 5);
        ASSERT_NE(other, nullptr);
        base::ByteBuf out;
        encode_chunk(other->chunk, other->parts, out, -4);
        store_le<i32>(out.data + 4, 4);  // (a chunk of dirt, that says it is that one)
        s.store.save(4, 5, {out.data, out.len});
        s.store.finish();
        EXPECT_EQ(s.store.waiting(), 0u);
    }
    EXPECT_EQ(in_region(dir.path, 3, 5), broken);
    EXPECT_EQ(in_region(dir.path, 4, 5), gold(4, 5));
}

TEST(Unread, APartOfAChunkIsPutAsideOnce) {
    TempDir dir;
    const Bytes part{9, 20, 16, 1, 2, 3};
    {
        Store s(dir.path);
        s.store.put_aside(-3, 70, "entities", part);
        s.store.put_aside(-3, 70, "entities", part);
        s.store.put_aside(-3, 70, "block-entities", part);
        s.store.finish();
        EXPECT_EQ(s.store.failures(), 0u);
    }
    const std::vector<std::string> files = aside(dir.path);
    ASSERT_EQ(files.size(), 2u);
    EXPECT_TRUE(files[0].starts_with("block-entities.-3.70.")) << files[0];
    EXPECT_TRUE(files[1].starts_with("entities.-3.70.")) << files[1];
    EXPECT_EQ(slurp(dir.path + "/unreadable/" + files[1]), part);
    // A world that is only read is only read.
    TempDir other;
    Store reads(other.path, false);
    reads.store.put_aside(1, 1, "entities", part);
    reads.store.finish();
    EXPECT_TRUE(aside(other.path).empty());
}

TEST(Unread, APlayersFileSaysThatItIsNewer) {
    const auto of = [](u32 form, u32 version) {
        return Bytes{static_cast<u8>(form), 0, static_cast<u8>(version >> 8), static_cast<u8>(version), 0, 0};
    };
    constexpr u32 kForm = server::record::kPlayerVersion, kNow = proto::gen::kWorldVersion;
    EXPECT_FALSE(server::player_is_newer(of(kForm, kNow)));
    EXPECT_FALSE(server::player_is_newer(of(kForm, 5023)));
    EXPECT_TRUE(server::player_is_newer(of(kForm, kNow + 1)));
    EXPECT_TRUE(server::player_is_newer(of(kForm + 1, 5023)));
    EXPECT_FALSE(server::player_is_newer(of(22, 0xffff)));  // (one of before: what stands there is no version)
    EXPECT_FALSE(server::player_is_newer({}));
    EXPECT_FALSE(server::player_is_newer(Bytes{static_cast<u8>(kForm), 0, 0xff}));  // (cut short: broken)
}

}  // namespace
