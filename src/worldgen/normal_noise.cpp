// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/normal_noise.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace worldgen {

namespace {

constexpr double kTargetDeviation = 0.3333333333333333;
constexpr double kInputFactor = 1.0181268882175227;

struct Octave {
    i32 index;
    double frequency, amplitude;
};

double modifier(const NoiseParameters& p, i32 i) { return p.amplitudes.empty() ? 1.0 : p.amplitudes[static_cast<usize>(i)]; }

// buildOctaves. (Its powers of two and of a half are exact.)
std::vector<Octave> octaves_of(const NoiseParameters& p) {
    double frequency = std::ldexp(1.0, p.base_octave), amplitude = p.base_amplitude;
    if (p.normalize != NoiseParameters::kDisabled)
        amplitude *= std::ldexp(1.0, p.octave_count - 1) / (std::ldexp(1.0, p.octave_count) - 1.0);
    std::vector<Octave> out;
    for (i32 i = 0; i < p.octave_count; ++i) {
        if (const double by = modifier(p, i); by != 0.0) out.push_back({p.base_octave + i, frequency, amplitude * by});
        frequency *= 2.0, amplitude *= 0.5;
    }
    return out;
}

// What all of them come to at the most: "octaves.stream().mapToDouble(OctaveInfo::absAmplitude).sum()". (DoubleStream.sum keeps
// what each step loses: Collectors.sumWithCompensation.)
double target_of(const std::vector<Octave>& octaves) {
    double sum = 0.0, lost = 0.0;
    for (const Octave& o : octaves) {
        const double more = std::fabs(o.amplitude) - lost, now = sum + more;
        lost = (now - sum) - more;
        sum = now;
    }
    return sum - lost;
}

// computeNormalizationFactor(targetAmplitude, octaves)
double factor_of(const std::vector<Octave>& octaves) {
    double variance = 0.0;
    for (const Octave& o : octaves) {
        const double deviation = 0.2702247831245211 * std::fabs(o.amplitude);
        variance += deviation * deviation;
    }
    const double input = std::sqrt(variance);
    return input == 0.0 ? 0.0 : target_of(octaves) * kTargetDeviation / (input * std::sqrt(2.0));
}

// computeParityNormalizationFactor
double parity_factor(const NoiseParameters& p) {
    i32 least = INT32_MAX, most = INT32_MIN;
    for (i32 i = 0; i < p.octave_count; ++i)
        if (modifier(p, i) != 0.0) least = std::min(least, i), most = std::max(most, i);
    const double expected = 0.1 * (1.0 + 1.0 / static_cast<double>(most - least + 1));
    return p.base_amplitude * 0.5 * kTargetDeviation / expected;
}

// NormalNoise.normalizationFactor
double normalization(const NoiseParameters& p, const std::vector<Octave>& octaves) {
    const double factor = factor_of(octaves);
    return p.normalize == NoiseParameters::kLegacy && factor != 0.0 ? parity_factor(p) : factor;
}

}  // namespace

std::vector<proto::gen::worldgen::NoiseLayer> layer_rows(const NoiseParameters& of) {
    const std::vector<Octave> octaves = octaves_of(of);
    const double factor = normalization(of, octaves);
    std::vector<proto::gen::worldgen::NoiseLayer> out;
    for (const Octave& o : octaves) {
        const float value = static_cast<float>(factor * o.amplitude);
        out.push_back({o.frequency, value, static_cast<i8>(o.index), 0});
        out.push_back({o.frequency * kInputFactor, value, static_cast<i8>(o.index), 1});
    }
    return out;
}

std::vector<Layer> noise_layers(const NoiseParameters& of, i64 seed) {
    LegacyRandom random(seed);
    const LegacyPositional first = random.fork_positional(), second = random.fork_positional();
    std::vector<Layer> out;
    for (const proto::gen::worldgen::NoiseLayer& row : layer_rows(of)) {
        Layer& layer = out.emplace_back();
        LegacyRandom its = (row.second ? second : first).from_hash_of("octave_" + std::to_string(row.octave));
        layer.noise.fudge_y_scale = 0.0;
        layer.noise.seed(its);
        layer.frequency = row.frequency, layer.amplitude = row.amplitude;
    }
    return out;
}

std::vector<proto::gen::worldgen::NoiseLayer> legacy_nether_rows(const NoiseParameters& of, std::string& why) {
    // LegacyFbmInitializer.createForLegacyNetherBiome: the octaves up to nought, the highest drawn first - what it stacks them in
    // is the other order.
    const i32 zero = -of.base_octave;
    i32 wanted = 0, had = 0;
    for (i32 i = 0; i < of.octave_count; ++i) wanted += modifier(of, i) != 0.0, had += i <= zero && modifier(of, i) != 0.0;
    if (had != wanted)
        return why = "Failed to create correct number of noise levels for given non-zero amplitudes",
               std::vector<proto::gen::worldgen::NoiseLayer>();
    if (zero < of.octave_count - 1)
        return why = "Positive octaves are temporarily disabled", std::vector<proto::gen::worldgen::NoiseLayer>();
    // "(float) (this.normalizationFactor * this.parameters.baseAmplitude())", and of a layer NoiseStack.Builder.addStack's
    // product.
    const float value = static_cast<float>(normalization(of, octaves_of(of)) * of.base_amplitude);
    std::vector<proto::gen::worldgen::NoiseLayer> out;
    for (const u8 second : {u8{0}, u8{1}}) {
        double frequency = std::ldexp(1.0, -zero),
               amplitude = std::ldexp(1.0, of.octave_count - 1) / (std::ldexp(1.0, of.octave_count) - 1.0);
        for (i32 i = 0; i < of.octave_count; ++i) {
            if (modifier(of, i) != 0.0)
                out.push_back({frequency * (second ? kInputFactor : 1.0), static_cast<float>(amplitude * modifier(of, i)) * value,
                               static_cast<i8>(of.base_octave + i), second});
            frequency *= 2.0, amplitude /= 2.0;
        }
    }
    return out;
}

Interval range_of(const NoiseParameters& of) {
    const std::vector<Octave> octaves = octaves_of(of);
    double target = target_of(octaves);
    if (const double factor = factor_of(octaves); of.normalize == NoiseParameters::kLegacy && factor != 0.0)
        target *= parity_factor(of) / factor;
    Intervals i;
    return i.of_symmetric(static_cast<float>(target * kTargetDeviation * 6.0));
}

}  // namespace worldgen
