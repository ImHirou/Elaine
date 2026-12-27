// SPDX-License-Identifier: GPL-3.0-or-later
// Worlds that a data pack has a say in, held to what vanilla makes of them, bit for bit: the scripts of mcgen.py worldgen_packs
// (tools/mcgen/extract/WorldgenPacks.java). One is of a pack of our own, tests/unit/data/worldgen_pack.json, which has every type
// of density function, noise, material rule, carver and source of biomes in every way each can be compiled - most of which no
// file of the jar's has -, one of the noise settings of the jar's that no dimension goes by: the amplified, the large biomes, the
// caves, the floating islands.
#include <yyjson.h>

#include <algorithm>
#include <bit>
#include <functional>
#include <map>
#include <memory>

#include "numbers.hpp"
#include "proto/gen/current.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/generation.hpp"
#include "worldgen/density.hpp"
#include "worldgen/generation.hpp"
#include "worldgen/noise.hpp"
#include "worldgen/terrain.hpp"

#include PROTO_GEN_WORLDGEN_HPP

using namespace pack_numbers;
namespace wg = proto::gen::worldgen;

namespace {

constexpr char kPack[] = {
#embed "../data/worldgen_pack.json"
};

struct Script {
    const u8* p;
    const u8* end;

    explicit Script(std::span<const u8> bytes) : p(bytes.data()), end(bytes.data() + bytes.size()) {}
    template <class T>
    T num() {
        if (static_cast<usize>(end - p) < sizeof(T)) return ADD_FAILURE() << "the script is at its end", T{};
        const T v = load_le<T>(p);
        p += sizeof(T);
        return v;
    }
    u8 byte() { return num<u8>(); }
    i32 whole() { return num<i32>(); }
    std::string str() {
        const usize n = std::min(static_cast<usize>(num<u32>()), static_cast<usize>(end - p));
        std::string s(reinterpret_cast<const char*>(p), n);
        p += n;
        return s;
    }
    std::span<const u8> bytes() {
        const usize n = std::min(static_cast<usize>(num<u32>()), static_cast<usize>(end - p));
        p += n;
        return {p - n, n};
    }
};

constexpr u64 kFnv = 0xcbf29ce484222325ull;
u64 fnv(u64 h, u32 v) {
    for (u32 i = 0; i < 4; ++i) h = (h ^ (v >> (8 * i) & 0xFF)) * 0x100000001b3ull;
    return h;
}
// Float.floatToIntBits: every NaN is one.
u32 bits(float v) { return v != v ? 0x7fc00000u : std::bit_cast<u32>(v); }

// The pack of ours, as the server has it while it is on: laid out in a folder, and all of its files read.
struct GenerationPack : PackNumbers {
    void lay() {
        yyjson_doc* const doc = yyjson_read(kPack, sizeof kPack, 0);
        ASSERT_NE(doc, nullptr);
        Strings files;
        usize i, n;
        yyjson_val *path, *value;
        yyjson_obj_foreach(yyjson_doc_get_root(doc), i, n, path, value) {
            const std::string_view at = yyjson_get_str(path);
            if (!at.starts_with("data/")) continue;  // (pack.mcmeta: PackNumbers::put writes its own)
            char* const text = yyjson_val_write(value, 0, nullptr);
            files.push_back(std::string(at.substr(5)) + "=" + text);
            std::free(text);
        }
        yyjson_doc_free(doc);
        put("mine", files);
    }
};

constexpr i32 kShapes[][6] = {{3, 7, 2, 1, 1, 1},  {3, 4, 3, 4, 8, 4}, {4, 1, 4, 4, 1, 4}, {2, 5, 3, 2, 3, 5},
                              {1, 24, 1, 1, 1, 1}, {5, 1, 5, 1, 1, 1}, {1, 1, 1, 1, 1, 1}, {2, 3, 2, 16, 16, 16}};

}  // namespace

// Every file of it is one, as vanilla has it: what our own readers find wrong with it they find wrong themselves.
TEST_F(GenerationPack, EveryFileOfItIsRead) {
    lay();
    const auto registries = run({"mine"});
    const Resources files = laid({"mine"});
    const Numbers numbers;
    Problems problems(files);
    base::LiveRows rows;
    const Compilation lines;
    const Reading reading{files, numbers, problems, lines};
    Generators made(reading, rows);
    for (const auto& w : problems.all()) ADD_FAILURE() << w.folder << " " << w.id << ": " << w.what;
    const Numbers::Of& settings = numbers.of("worldgen/noise_settings");
    for (const std::string_view name : {"mine:every", "mine:old", "mine:odd", "mine:bare"}) {
        std::string why;
        wg::Preset preset = wg::jar::kPresets[0];
        const u32 its = made.settings_of(settings.find(name));
        ASSERT_NE(its, Generators::kNone) << name;
        EXPECT_TRUE(made.preset(its, -64, 384, preset, why)) << name << ": " << why;
    }
}
