// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/budget.hpp"

#include <algorithm>
#include <unordered_map>
#include <utility>
#include <vector>

#include "worldgen/aquifer.hpp"
#include "worldgen/climate.hpp"

namespace worldgen {

namespace wg = proto::gen::worldgen;
using wg::ConditionOp;
using wg::RuleOp;

namespace {

// What a chunk asks a function for, by the shape of the question.
enum class Asked : u8 { kBlocks, kCells, kLayer, kAround, kPlace };

// The rule of a surface in one biome, gone through as a block of stone goes through it that nothing else is said of: every rule
// and every condition, but for those behind one that always has a block.
class OfARule {
  public:
    // Rows, as often as one is come to, for all the biomes there are: how long the going through may take itself.
    static constexpr u64 kMostSteps = 1 << 25;

    // `gaps`: of each vein of the preset's, what its filler_gap costs at a place.
    OfARule(const Rows& rows, const wg::Preset& preset, u64 blocks, std::span<const u64> gaps)
        : rows_(rows), preset_(preset), blocks_(blocks), gaps_(gaps), named_(rows.layers.size() + 1) {}

    u64 in(i32 biome) {
        spent_ = 0, biome_ = biome;
        ++pass_;
        rule(preset_.material_root);
        return spent_;
    }
    bool too_many() const { return steps_ > kMostSteps; }

  private:
    enum class Said : u8 { kNo, kYes, kPerhaps };

    bool goes_on() const { return steps_ <= kMostSteps && spent_ <= Budget::kMostOfAChunk; }
    void of_each_block(u64 ns) { spent_ += ns * blocks_; }

    // Whether it has a block for every block: nobody asks what stands behind it.
    bool rule(u32 at) {
        ++steps_, of_each_block(1);
        if (!goes_on()) return true;
        const wg::MaterialRule& r = rows_.rules[at];
        switch (r.op) {
            case RuleOp::kBlock: return true;
            case RuleOp::kBandlands: return of_each_block(5), true;
            // (Two draws or three, and the gap where the richness has it.)
            case RuleOp::kOreVein: return of_each_block(60 + gaps_[r.a - preset_.first_vein]), false;
            case RuleOp::kCondition: {
                const Said said = condition(r.a);
                return said != Said::kNo && rule(r.b) && said == Said::kYes;
            }
            case RuleOp::kSequence:
                for (u32 i = 0; i < r.b; ++i)
                    if (rule(rows_.children[usize{r.a} + i])) return true;
                return false;
        }
        return false;
    }
    Said condition(u32 at) {
        ++steps_, of_each_block(2);
        if (!goes_on()) return Said::kNo;
        const wg::MaterialCondition& c = rows_.conditions[at];
        switch (c.op) {
            case ConditionOp::kBiome: {
                if (biome_ < 0) return Said::kPerhaps;
                const auto its = rows_.condition_biomes.subspan(static_cast<u32>(c.i0), static_cast<u32>(c.i1));
                steps_ += its.size() / 16;
                return std::ranges::find(its, biome_) != its.end() ? Said::kYes : Said::kNo;
            }
            case ConditionOp::kNoiseThreshold: {
                // Once a column, or once a block, however often it is named. (One of the nether's in its old form stands behind
                // those of the registry.)
                const usize noise = std::min(static_cast<usize>(c.i0), named_.size() - 1);
                const u64 one = 25 * u64{noise < rows_.layers.size() ? rows_.layers[noise] : 32} + 10;
                u32& last = named_[noise].in[c.flag != 0];
                if (std::exchange(last, pass_) != pass_) spent_ += one * (c.flag ? blocks_ : 256);
                return Said::kPerhaps;
            }
            case ConditionOp::kVerticalGradient: return of_each_block(25), Said::kPerhaps;
            case ConditionOp::kTemperature: return of_each_block(40), Said::kPerhaps;
            case ConditionOp::kNot: {
                const Said said = condition(static_cast<u32>(c.i0));
                return said == Said::kPerhaps ? said : said == Said::kYes ? Said::kNo : Said::kYes;
            }
            default: return Said::kPerhaps;
        }
    }

    struct Named {
        u32 in[2] = {};  // the last pass that asked: of columns, of blocks
    };
    const Rows& rows_;
    const wg::Preset& preset_;
    const u64 blocks_;
    const std::span<const u64> gaps_;
    std::vector<Named> named_;
    u64 spent_ = 0, steps_ = 0;
    i32 biome_ = -1;
    u32 pass_ = 0;
};

}  // namespace

std::string in_ms(u64 nanoseconds) { return std::to_string((nanoseconds + 999'999) / 1'000'000) + " ms"; }

std::string_view Budget::dearest() const {
    const std::pair<u64, std::string_view> all[] = {{density, "final_density"},     {climate, "noise_router"},
                                                    {level, "chunk_surface_level"}, {aquifers, "aquifers"},
                                                    {veins, "material_rule"},       {rules, "material_rule"}};
    return std::ranges::max_element(all)->second;
}

bool reckon(const wg::Preset& p, const Rows& rows, Costs& costs, Budget& out, std::string& why) {
    out = {};
    const i32 height = std::max(p.height, 16);
    const u64 blocks = 256 * static_cast<u64>(height);
    // (A function may be asked for by many, a vein's by ten thousand: what it takes is found once.)
    std::unordered_map<u64, u64> known;
    const auto pay = [&](u64& into, Asked how, u32 node, u64 times, std::string_view what) {
        const auto [at, is_new] = known.try_emplace(u64{node} << 8 | static_cast<u64>(how), 0);
        // In the middle of the world and at two of its ends: a cell that is wider than a chunk lies about it as it may.
        constexpr i32 kPlaces[][2] = {{0, 0}, {29'999'952, -29'999'952}, {-30'000'000, 29'999'984}};
        for (const auto& [x, z] : kPlaces) {
            if (!is_new) break;
            const Volume chunk{16, height, 16, x, p.min_y, z};
            bool there = false;
            switch (how) {
                case Asked::kBlocks: there = costs.over(node, chunk, why); break;
                case Asked::kCells:
                    there = costs.over(node, {6, std::max(p.level_height, 16) / 4, 6, x - 4, p.level_min_y, z - 4, 4, 4, 4}, why);
                    break;
                case Asked::kLayer: there = costs.over(node, {16, 1, 16, x, 0, z}, why); break;
                case Asked::kAround: there = costs.over(node, Aquifer::around(chunk), why); break;
                case Asked::kPlace: there = costs.at(node, x + 1, p.min_y + 3, z + 1, why); break;
            }
            if (!there) return why += " (" + std::string(what) + ")", false;
            at->second = std::max(at->second, costs.last());
        }
        into += at->second * times;
        return true;
    };
    using enum Asked;
    if (!pay(out.density, kBlocks, p.final_density, 1, "final_density")) return false;
    // (A carver asks for the climate of a chunk's corner, a structure for that of the place where it would stand.)
    for (const u32 node : {p.temperature, p.vegetation, p.continents, p.erosion, p.depth, p.ridges})
        if (!pay(out.climate, kCells, node, 1, "noise_router") || !pay(out.climate, kPlace, node, 40, "noise_router"))
            return false;
    if (!pay(out.level, kLayer, p.chunk_surface_level, 1, "chunk_surface_level") ||
        !pay(out.level, kPlace, p.chunk_surface_level, 16, "chunk_surface_level"))
        return false;
    if (p.aquifers) {
        // The points of a chunk's cells and of those around, each with thirteen places near it whose level it asks; and an open
        // block now and then what stands between two.
        const wg::Aquifers& a = p.aquifer;
        const u64 cells = 9 * (static_cast<u64>(height) / 12 + 3);
        if (!pay(out.aquifers, kAround, a.surface_level, 1, "aquifers") ||
            !pay(out.aquifers, kPlace, a.surface_level, 600, "aquifers") ||
            !pay(out.aquifers, kPlace, a.barrier, blocks / 4, "aquifers"))
            return false;
        for (const u32 node : {a.floodedness, a.spread, a.lava, a.exclusion})
            if (!pay(out.aquifers, kPlace, node, cells, "aquifers")) return false;
    }
    // Vanilla samples every vein over every chunk, whether anybody comes to ask or not, and keeps what they are.
    if (2 * u64{p.veins} * blocks > Costs::kMostHeld)
        return why = "It has " + std::to_string(p.veins) + " ore veins, and there is room for " +
                     std::to_string(Costs::kMostHeld / (2 * blocks)) + " (material_rule)",
               false;
    std::vector<u64> gaps(p.veins);
    for (u32 i = 0; i < p.veins; ++i) {
        const wg::OreVein& v = rows.veins[usize{p.first_vein} + i];
        if (!pay(out.veins, kBlocks, v.density, 1, "material_rule") || !pay(out.veins, kBlocks, v.richness, 1, "material_rule") ||
            !pay(gaps[i], kPlace, v.filler_gap, 1, "material_rule"))
            return false;
    }
    // In the biome that has most to say. (Of a source that is not known: as if it had all of them at once.)
    OfARule rule(rows, p, blocks, gaps);
    if (rows.biomes.empty()) out.rules = rule.in(-1);
    for (const u16 biome : rows.biomes) out.rules = std::max(out.rules, rule.in(biome));
    if (rule.too_many()) return why = "Its surface has too many rules for so many biomes (material_rule)", false;
    if (out.chunk() > Budget::kMostOfAChunk)
        return why = "A chunk of it may take " + in_ms(out.chunk()) + ", and a server has " + in_ms(Budget::kMostOfAChunk) +
                     " (" + std::string(out.dearest()) + ")",
               false;
    // Where the world begins is looked for at some places, one after the other (climate.cpp, spawn_origin); and each point is
    // held against what its functions come to there.
    u64 once = 5 * rows.spawns.size();
    for (const u16 node : asked_to_begin(rows.spawns, costs.bounds()))
        if (!pay(once, kPlace, node, 1, "spawn_target")) return false;
    out.beginning = once * kPlacesToBegin;
    if (out.beginning > Budget::kMostOfTheStart)
        return why = "To find where it begins may take " + in_ms(out.beginning) + ", and a start has " +
                     in_ms(Budget::kMostOfTheStart) + " (spawn_target)",
               false;
    return true;
}

}  // namespace worldgen
