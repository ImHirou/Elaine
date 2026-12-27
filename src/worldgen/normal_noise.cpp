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

// computeNormalizationFactor(targetAmplitude, octaves)
double factor_of(const std::vector<Octave>& octaves) {
    double sum = 0.0, lost = 0.0, variance = 0.0;
    for (const Octave& o : octaves) {
        // (DoubleStream.sum keeps what each step loses: Collectors.sumWithCompensation.)
        const double more = std::fabs(o.amplitude) - lost, now = sum + more;
        lost = (now - sum) - more;
        sum = now;
        const double deviation = 0.2702247831245211 * std::fabs(o.amplitude);
        variance += deviation * deviation;
    }
    const double target = sum - lost, input = std::sqrt(variance);
    return input == 0.0 ? 0.0 : target * kTargetDeviation / (input * std::sqrt(2.0));
}

// computeParityNormalizationFactor
double parity_factor(const NoiseParameters& p) {
    i32 least = INT32_MAX, most = INT32_MIN;
    for (i32 i = 0; i < p.octave_count; ++i)
        if (modifier(p, i) != 0.0) least = std::min(least, i), most = std::max(most, i);
    const double expected = 0.1 * (1.0 + 1.0 / static_cast<double>(most - least + 1));
    return p.base_amplitude * 0.5 * kTargetDeviation / expected;
}

}  // namespace

std::vector<Layer> noise_layers(const NoiseParameters& of, i64 seed) {
    const std::vector<Octave> octaves = octaves_of(of);
    double factor = factor_of(octaves);
    if (of.normalize == NoiseParameters::kLegacy && factor != 0.0) factor = parity_factor(of);
    LegacyRandom random(seed);
    const LegacyPositional first = random.fork_positional(), second = random.fork_positional();
    std::vector<Layer> out;
    for (const Octave& o : octaves) {
        const std::string name = "octave_" + std::to_string(o.index);
        const float value = static_cast<float>(factor * o.amplitude);
        for (const auto& [from, frequency] : {std::pair{first, o.frequency}, {second, o.frequency * kInputFactor}}) {
            Layer& layer = out.emplace_back();
            LegacyRandom its = from.from_hash_of(name);
            layer.noise.fudge_y_scale = 0.0;
            layer.noise.seed(its);
            layer.frequency = frequency, layer.amplitude = value;
        }
    }
    return out;
}

}  // namespace worldgen
