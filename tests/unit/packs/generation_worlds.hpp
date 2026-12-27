// SPDX-License-Identifier: GPL-3.0-or-later
// Worlds of noise that packs of a test say, made as the server makes its own: every file read, the rows in their places, a preset
// for each world that is asked for.
#pragma once

#include <gtest/gtest.h>
#include <yyjson.h>

#include <string>
#include <string_view>

#include "numbers.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/carvers.hpp"
#include "server/packs/read/feature_rows.hpp"
#include "server/packs/read/generation.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/read/world_rows.hpp"
#include "worldgen/generation.hpp"

#include PROTO_GEN_WORLDGEN_HPP

namespace generation_worlds {

namespace wg = proto::gen::worldgen;
using namespace pack_numbers;

inline constexpr char kOverworldsBiomes[] = R"({"type":"multi_noise","preset":"overworld"})";

struct Parsed {
    yyjson_doc* const doc;

    explicit Parsed(std::string_view text) : doc(yyjson_read(text.data(), text.size(), 0)) { EXPECT_NE(doc, nullptr) << text; }
    ~Parsed() { yyjson_doc_free(doc); }
    Parsed(const Parsed&) = delete;
    Parsed& operator=(const Parsed&) = delete;
    yyjson_val* root() const { return yyjson_doc_get_root(doc); }
};

// The worlds of a pack - or of the jar alone -, a preset each and all of their rows in place, as long as this is there.
struct Worlds {
    std::unique_ptr<PackNumbers::Run> registries;
    const Resources all;
    const Numbers numbers;
    Problems problems;
    const Compilation lines;
    const Reading reading;
    Once once;
    Generators& made;
    base::LiveTables tables;

    Worlds(PackNumbers& of, const Strings& packs)
        : registries(of.run(packs)),
          all(of.laid(packs)),
          problems(all),
          reading{all, numbers, problems, lines},
          made(Generators::of(reading, once)) {
        read_carvers(reading, once), read_biomes(reading, once);
        for (const auto& w : problems.all()) ADD_FAILURE() << w.folder << " " << w.id << ": " << w.what;
    }
    // A preset of the overworld's of the jar's, with what `generator` says instead: {"settings": ..., "biome_source": ...}.
    // ~0u: there is none, with `why`.
    u32 add(const std::string& generator, i32 min_y, i32 height, std::string& why) {
        const Parsed json(generator);
        wg::Preset preset = wg::jar::kPresets[wg::preset::kOverworld];
        Record in(reading, json.root(), nbt::Tag{}, why);
        const u32 settings = made.settings(in, "settings");
        if (settings == Generators::kNone || !made.sources.source(in, "biome_source", preset) ||
            !made.preset(settings, min_y, height, preset, why))
            return ~0u;
        made.presets.push_back(preset);
        return static_cast<u32>(made.presets.size() - 1);
    }
    void put() {
        made.put(once.rows);
        if (once.features) once.features->put(once.rows);
        if (once.carvers) once.carvers->put(once.rows);
        if (once.world) once.world->done();
        tables.apply(once.rows.patches());
    }
};

}  // namespace generation_worlds
