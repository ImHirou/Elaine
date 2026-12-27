// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/read/noises.hpp"

#include <yyjson.h>

#include <algorithm>
#include <cmath>
#include <span>
#include <string_view>

#include "worldgen/random.hpp"

namespace server::packs {

namespace wg = proto::gen::worldgen;
using worldgen::NoiseParameters;

namespace {

constexpr std::string_view kFolder = "worldgen/noise";
constexpr double kMostAmplitude = 1000000.0;
constexpr i32 kMostOctave = 32;
constexpr usize kMostLayers = 0xFFFF;  // (a row says by a u16 where its layers begin)

double within(Record& its, std::string_view key, double least, double most) {
    const double v = its.real(key);
    if (its.good() && !(v >= least && v <= most))
        its.no("Value " + std::to_string(v) + " outside of range [" + std::to_string(least) + ":" + std::to_string(most) + "] (" +
               std::string(key) + ")");
    return v;
}

}  // namespace

bool read_noise_parameters(Record& its, NoiseParameters& out) {
    if (its.has("base_amplitude")) out.base_amplitude = within(its, "base_amplitude", 9.999999747378752E-6, kMostAmplitude);
    out.base_octave = its.whole("base_octave", -kMostOctave, kMostOctave);
    out.octave_count = its.whole_or("octave_count", 1, 1, NoiseParameters::kMostOctaves);
    // NormalNoise.Normalization.CODEC: a boolean, or "legacy".
    if (yyjson_val* const v = its.look("normalize").json) {
        if (yyjson_is_bool(v))
            out.normalize = yyjson_get_bool(v) ? NoiseParameters::kEnabled : NoiseParameters::kDisabled;
        else if (yyjson_is_str(v) && text_of(v) == "legacy")
            out.normalize = NoiseParameters::kLegacy;
        else
            its.no("Not a boolean, and not \"legacy\" (normalize)");
    }
    if (its.has("amplitude_modifiers")) {
        const std::vector<Record::Both> all = its.elements("amplitude_modifiers");
        if (its.good() && all.size() > static_cast<usize>(NoiseParameters::kMostOctaves))
            its.no("List is too long: " + std::to_string(all.size()) + ", expected range [0-32]");
        for (const Record::Both& one : all) {
            const double v = yyjson_is_num(one.json) ? yyjson_get_num(one.json) : -1.0;
            if (its.good() && !(v >= 0.0 && v <= kMostAmplitude))
                its.no("An amplitude modifier is no number, or outside of range [0.0:1000000.0]");
            out.amplitudes.push_back(v);
        }
        if (its.good() && !out.amplitudes.empty() && out.amplitudes.size() != static_cast<usize>(out.octave_count))
            its.no("Expected " + std::to_string(out.octave_count) + " amplitude modifiers, got " +
                   std::to_string(out.amplitudes.size()));
    }
    return its.good();
}

NoiseRows read_noises(const Reading& r, base::LiveRows& hold) {
    const Numbers::Of& entries = r.numbers.of(kFolder);
    NoiseRows out;
    // (What a noise is whose file is wrong or gone: none. A row of the jar's stays for whoever names it by a constant.)
    out.noises = r.rows<wg::Noise>(kFolder, wg::jar::kNoises);
    out.layers.assign(std::begin(wg::jar::kNoiseLayers), std::end(wg::jar::kNoiseLayers));
    out.ranges.assign(out.noises.size(), worldgen::Interval::none());
    std::vector<std::string> names;  // of what packs add
    names.reserve(out.noises.size());
    for (u32 i = 0; i < out.noises.size(); ++i) names.emplace_back(entries.name(i));
    const std::span<const std::string> held = hold.hold(std::move(names));
    r.each(kFolder, [&](const Element& e, std::string& why) {
        Record its(r, e.json, nbt::Tag{}, why);
        NoiseParameters p;
        if (!its.good() || !read_noise_parameters(its, p)) return false;
        const u32 number = entries.find(e.id);
        const std::vector<wg::NoiseLayer> made = worldgen::layer_rows(p);
        wg::Noise row{};
        row.name = held[number];
        const worldgen::Seed128 hash = worldgen::seed_from_hash_of(row.name);
        row.hash = {hash.lo, hash.hi};
        row.base_octave = static_cast<i8>(p.base_octave), row.octave_count = static_cast<u8>(p.octave_count);
        const auto put = [&](const std::vector<wg::NoiseLayer>& layers, u16& first, u16& count) {
            if (layers.size() > kMostLayers - std::min(kMostLayers, out.layers.size()) ||
                !r.files.may().keep(1024 * layers.size()))
                return why = "The noises come to more than 65535 layers", false;
            first = static_cast<u16>(out.layers.size()), count = static_cast<u16>(layers.size());
            out.layers.insert(out.layers.end(), layers.begin(), layers.end());
            return true;
        };
        // RandomState's CompileContext.createNoiseSampler: "if (key == Noises.TEMPERATURE_NETHER) ... VEGETATION_NETHER".
        constexpr u32 kNether[] = {wg::noise::kNetherTemperature, wg::noise::kNetherVegetation};
        for (u32 i = 0; i < 2; ++i)
            if (number == kNether[i]) {
                std::string wrong;
                const std::vector<wg::NoiseLayer> old = worldgen::legacy_nether_rows(p, wrong);
                row.legacy_nether = static_cast<u8>(i + 1);
                out.nether_wrong[i] = std::move(wrong);
                if (!put(old, row.first_layer, row.layers) || !put(made, row.plain_layer, row.plain_layers)) return false;
            }
        if (!row.legacy_nether && !put(made, row.first_layer, row.layers)) return false;
        out.noises[number] = row;
        out.ranges[number] = worldgen::range_of(p);
        return true;
    });
    return out;
}

}  // namespace server::packs
