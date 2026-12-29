// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/material.hpp"

#include <immintrin.h>

#include <algorithm>
#include <bit>
#include <cstring>
#include <limits>
#include <optional>
#include <vector>

#include "world/block.hpp"

namespace worldgen {

namespace wg = proto::gen::worldgen;
namespace sf = wg::surface;
using wg::ConditionOp;
using wg::RuleOp;

namespace {

constexpr u32 kNothing = 0xFFFFFFFFu;  // a rule that gives no block (RuleEvaluator.tryApply: null)
constexpr i32 kNoWater = std::numeric_limits<i32>::min();
constexpr i32 kWayBelowMinY = -32512;  // DimensionType.WAY_BELOW_MIN_Y
// (What the surface's own additions - the badlands' pillars, the icebergs - ask about: the overworld's water.)
constexpr u16 kWater = wg::jar::kPresets[wg::preset::kOverworld].default_fluid;

bool is_air(u16 state) { return world::is_air(state); }
bool has_fluid(u16 state) { return world::flags_of(state) & world::state::kHasFluid; }
// Ground (NoiseColumn.isSolid), by what the quick ways have it as: neither air nor a fluid.
bool is_stone(u16 state) { return !is_air(state) && !has_fluid(state); }
bool is_water(u16 state) { return world::block_of(state) == world::block_of(kWater); }
// Whether the terrain's own block can give way to it and nobody has to be told: both of the heightmaps count it, and nothing of
// it flows.
bool like_stone(u16 state) {
    constexpr u8 kBoth = wg::kWorldSurfaceWg | wg::kOceanFloorWg;
    return is_stone(state) && (wg::kHeightmaps[state] & kBoth) == kBoth;
}

// Mth.map: where `value` lies between two numbers, taken between two others.
double map(double value, double from_min, double from_max, double to_min, double to_max) {
    return lerp((value - from_min) / (from_max - from_min), to_min, to_max);
}

// Biome's own noises (Biome.TEMPERATURE_NOISE, FROZEN_TEMPERATURE_NOISE, BIOME_INFO_NOISE): the
// same in every world.
struct BiomeNoises {
    Simplex frozen[3];
    Simplex info;
    Simplex temperature;

    BiomeNoises() {
        WorldgenRandom<LegacyRandom> a{LegacyRandom(3456)};
        for (Simplex& s : frozen) s.seed(a);
        WorldgenRandom<LegacyRandom> b{LegacyRandom(2345)};
        info.seed(b);
        WorldgenRandom<LegacyRandom> c{LegacyRandom(1234)};
        temperature.seed(c);
    }
    // NoiseStack.get(x, y) of the three: at 1, 1/2 and 1/4 of the frequency.
    float frozen_temperature(double x, double z) const {
        float value = 0.0f;
        value = value + 0.14285715f * frozen[0].get(x * 1.0, z * 1.0);
        value = value + 0.2857143f * frozen[1].get(x * 0.5, z * 0.5);
        value = value + 0.5714286f * frozen[2].get(x * 0.25, z * 0.25);
        return value;
    }
};
const BiomeNoises& biome_noises() {
    static const BiomeNoises noises;
    return noises;
}

// TemperatureModifier.modifyTemperature: a biome's own temperature - but a frozen biome
// (TemperatureModifier.FROZEN) is 0.2 in patches, whatever it is else.
float modified_temperature(u16 biome, i32 x, i32 z) {
    const wg::BiomeTemperature& b = wg::kBiomeTemperature[biome];
    float temperature = b.temperature;
    if (b.frozen) {
        const BiomeNoises& n = biome_noises();
        const double large =
            static_cast<double>(n.frozen_temperature(static_cast<double>(x) * 0.05, static_cast<double>(z) * 0.05) * 7.0f);
        const double edge = static_cast<double>(n.info.get(static_cast<double>(x) * 0.2, static_cast<double>(z) * 0.2));
        if (large + edge < 0.3) {
            const double small = static_cast<double>(n.info.get(static_cast<double>(x) * 0.09, static_cast<double>(z) * 0.09));
            if (small < 0.8) temperature = 0.2f;
        }
    }
    return temperature;
}

// Biome.shouldMeltFrozenOceanIcebergSlightly at the sea's level: is the biome's temperature
// there above 0.1?
bool melts_iceberg_slightly(u16 biome, i32 x, i32 z) { return modified_temperature(biome, x, z) > 0.1f; }

// ---- the rule, taken apart
//
// A rule is a tree of conditions with a block at the end of each branch, and gives the first block it comes to. Gone through in
// that order it is a list, in which a condition says how much to leave out if it does not hold - and what is asked most, which
// biome the block is in and whether it lies over the level the surface is built down to, is the same for whole stretches of a
// chunk. So there is a list for each biome, over that level and under it, with those questions answered: of the overworld's two
// hundred conditions some fifteen are left of a surface, and four below.
struct Step {
    enum class Op : u8 { kIf, kBlock, kBands, kOreVein, kEnd };
    Op op = Op::kEnd;
    ConditionOp condition = ConditionOp::kNot;  // kIf (never kNot itself: that is `inverted`)
    bool inverted = false;
    u8 flag = 0;        // the condition's
    u16 otherwise = 0;  // kIf: how many steps on, where it does not hold
    u16 what = 0;       // the block, or the vein
    i32 i0 = 0, i1 = 0, i2 = 0;
    double d0 = 0.0, d1 = 0.0;
    bool operator==(const Step&) const = default;
};

struct Rule {
    std::vector<Step> steps;
    // How many blocks down it matters where the stone ends (a ceiling's conditions), and how many blocks into the stone it
    // matters that it began above (a floor's): so many, and as many more as the surface is deep if one of them counts that.
    i32 ceiling = 0, floor = 0;
    bool ceiling_by_depth = false, floor_by_depth = false;
    // Nothing but gradients of height and ore veins - and at its end what the noise has laid there already, which is how the
    // jar's end -: what the depths are made by, in bulk (Depths). And nothing but those and noises: what can be asked of a block
    // of the depths without the column over it. (Either way of blocks that are as good as the stone they are laid in, for whoever
    // lays them there looks no further.)
    bool plain = true, placed = true;
    // A noise it asks for at the block itself (one of them), by its place in Rules::noises; ~0u: none.
    u32 block_noise = ~0u;
};

// What has been asked of a noise is remembered beside the bits that say so for the first so many of a preset's rule
// (Rules::noises): more than the jar's ask for. Of those beyond them it is remembered where they were asked (Context::Last).
constexpr u32 kRemembered = 64;

struct Rules {
    std::vector<Rule> rules;
    // The noises that are asked of a column or a block: a step (Step::i2) and what is remembered of one go by the place here.
    enum : u32 { kSecondary, kBandsOffset };
    std::vector<u16> noises{static_cast<u16>(wg::noise::kSurfaceSecondary), static_cast<u16>(wg::noise::kClayBandsOffset)};
    // By biome, as all that follows but `whole` and `levelled`. Empty: there are too many rules, or too many biomes, to have a
    // list for each (the jar's come to some hundred thousand; a list is made by going through all of them).
    static constexpr u64 kMostByBiome = 1 << 24;
    std::vector<u16> over, under;
    std::vector<u16> inner;  // what is left of `over` for a block that lies further into the stone than its floor
    u16 whole;               // with nothing answered: for a block whose biome is not to be asked before the rule comes to it
    bool levelled;           // whether there is an over and an under
    // Of a preset whose surface goes all the way down (the nether): the heights from one to the other between which a block that
    // lies further into the stone than its floor and its ceiling count is left as it is. None: from over to.
    std::vector<i32> still_from, still_to;

    explicit Rules(const wg::Preset& preset) : ground_(preset.default_block) {
        const u32 root = preset.material_root;
        levelled = asks_level(root);
        whole = add(root, -1, Known::kOpen);
        const u32 biomes = std::size(wg::kBiomeTemperature);
        // (Three lists a biome, and each is looked for among all there are.)
        if (u64{rules[whole].steps.size()} * biomes * 3 > kMostByBiome) return;
        still_from.assign(biomes, 0), still_to.assign(biomes, -1);
        for (u32 b = 0; b < biomes; ++b) {
            over.push_back(add(root, static_cast<i32>(b), Known::kYes));
            under.push_back(levelled ? add(root, static_cast<i32>(b), Known::kNo) : over[b]);
            inner.push_back(add(root, static_cast<i32>(b), Known::kYes, kFloors));
            if (!levelled) find_still(preset, b);
        }
    }

  private:
    const u16 ground_;  // what the noise lays where it is solid (fill_from_noise)
    enum class Known : u8 { kNo, kYes, kOpen };
    // What a block is known to lie further into the stone than: what the conditions of floors count, of ceilings, or of both.
    enum Inside : u8 { kAnywhere = 0, kFloors = 1, kCeilings = 2 };

    static bool asks_level(u32 rule) {
        const wg::MaterialRule& r = wg::kMaterialRules[rule];
        if (r.op == RuleOp::kSequence) {
            for (u32 i = 0; i < r.b; ++i)
                if (asks_level(wg::kRuleChildren[r.a + i])) return true;
        } else if (r.op == RuleOp::kCondition) {
            u32 c = r.a;
            while (wg::kMaterialConditions[c].op == ConditionOp::kNot) c = static_cast<u32>(wg::kMaterialConditions[c].i0);
            return wg::kMaterialConditions[c].op == ConditionOp::kAbovePreliminarySurface || asks_level(r.b);
        }
        return false;
    }
    static Known known(const wg::MaterialCondition& c, i32 biome, Known above, u8 inside) {
        if (c.op == ConditionOp::kAbovePreliminarySurface) return above;
        if (c.op == ConditionOp::kStoneDepth && (inside & (c.flag & 2 ? kCeilings : kFloors))) return Known::kNo;
        if (c.op != ConditionOp::kBiome || biome < 0) return Known::kOpen;
        for (i32 i = 0; i < c.i1; ++i)
            if (wg::kConditionBiomes[c.i0 + i] == biome) return Known::kYes;
        return Known::kNo;
    }
    // Appends a rule's steps. False: it always gives a block, and what comes after it is never come to.
    static bool compile(u32 rule, i32 biome, Known above, u8 inside, std::vector<Step>& out) {
        const wg::MaterialRule& r = wg::kMaterialRules[rule];
        Step s;
        switch (r.op) {
            case RuleOp::kSequence:
                for (u32 i = 0; i < r.b; ++i)
                    if (!compile(wg::kRuleChildren[r.a + i], biome, above, inside, out)) return false;
                return true;
            case RuleOp::kCondition: {
                u32 at = r.a;
                for (; wg::kMaterialConditions[at].op == ConditionOp::kNot; s.inverted = !s.inverted)
                    at = static_cast<u32>(wg::kMaterialConditions[at].i0);
                const wg::MaterialCondition& c = wg::kMaterialConditions[at];
                const Known answer = known(c, biome, above, inside);
                if (answer != Known::kOpen)
                    return (answer == Known::kYes) == s.inverted || compile(r.b, biome, above, inside, out);
                s.op = Step::Op::kIf;
                s.condition = c.op;
                s.flag = c.flag;
                s.i0 = c.i0, s.i1 = c.i1, s.i2 = c.i2;
                s.d0 = c.d0, s.d1 = c.d1;
                const usize step = out.size();
                out.push_back(s);
                compile(r.b, biome, above, inside, out);
                if (out.size() == step + 1)
                    out.pop_back();  // (nothing hangs on it)
                else
                    out[step].otherwise = static_cast<u16>(out.size() - step);
                return true;
            }
            case RuleOp::kBlock: s.op = Step::Op::kBlock; break;
            case RuleOp::kBandlands: s.op = Step::Op::kBands; break;
            case RuleOp::kOreVein: s.op = Step::Op::kOreVein; break;
        }
        s.what = static_cast<u16>(r.a);
        out.push_back(s);
        return r.op == RuleOp::kOreVein;
    }
    // What a rule makes of a block at a height when nothing is known of it but that: whether it is sure to stay what it is.
    static bool stays(const std::vector<Step>& steps, i32 y, u16 stone) {
        for (const Step* s = steps.data();;) {
            if (s->op == Step::Op::kEnd) return true;
            if (s->op != Step::Op::kIf) return s->op == Step::Op::kBlock && s->what == stone;
            bool holds;
            if (s->condition == ConditionOp::kVerticalGradient && (y <= s->i0 || y >= s->i1))
                holds = y <= s->i0;
            else if (s->condition == ConditionOp::kYAbove && !s->flag && s->i1 == 0)
                holds = y >= s->i0;
            else
                return false;
            s += holds != s->inverted ? 1 : s->otherwise;
        }
    }
    void find_still(const wg::Preset& preset, u32 biome) {
        std::vector<Step> steps;
        if (compile(preset.material_root, static_cast<i32>(biome), Known::kYes, kFloors | kCeilings, steps)) steps.push_back({});
        // (The longest stretch of such heights.)
        const i32 end = preset.min_y + preset.height;
        for (i32 y = preset.min_y, from = y; y < end; ++y) {
            if (!stays(steps, y, preset.default_block))
                from = y + 1;
            else if (y - from > still_to[biome] - still_from[biome])
                still_from[biome] = from, still_to[biome] = y;
        }
    }
    u16 add(u32 root, i32 biome, Known above, u8 inside = kAnywhere) {
        Rule made;
        if (compile(root, biome, above, inside, made.steps)) made.steps.push_back({});
        for (Step& s : made.steps) {
            if (s.op != Step::Op::kIf || s.condition != ConditionOp::kNoiseThreshold) continue;
            const auto at = std::find(noises.begin(), noises.end(), static_cast<u16>(s.i0));
            s.i2 = static_cast<i32>(at - noises.begin());
            if (at == noises.end()) noises.push_back(static_cast<u16>(s.i0));
        }
        for (usize i = 0; i < rules.size(); ++i)
            if (rules[i].steps == made.steps) return static_cast<u16>(i);
        for (const Step& s : made.steps) {
            const bool gradient = s.op == Step::Op::kIf && s.condition == ConditionOp::kVerticalGradient && !s.inverted &&
                                  s.otherwise == 2 && (&s)[1].op == Step::Op::kBlock && like_stone((&s)[1].what);
            const bool of_gradient = s.op == Step::Op::kBlock && &s != made.steps.data() && (&s)[-1].op == Step::Op::kIf;
            const bool vein = s.op == Step::Op::kOreVein && like_stone(wg::kOreVeins[s.what].ore) &&
                              like_stone(wg::kOreVeins[s.what].raw_ore) && like_stone(wg::kOreVeins[s.what].filler);
            const bool as_it_is = s.op == Step::Op::kBlock && &s == &made.steps.back() && s.what == ground_;
            made.plain &= gradient || of_gradient || vein || as_it_is || s.op == Step::Op::kEnd;
            switch (s.op) {
                case Step::Op::kIf:
                    made.placed &= s.condition == ConditionOp::kVerticalGradient || s.condition == ConditionOp::kNoiseThreshold;
                    break;
                case Step::Op::kBlock: made.placed &= like_stone(s.what); break;
                case Step::Op::kOreVein: made.placed &= vein; break;
                case Step::Op::kBands:
                case Step::Op::kEnd: break;
            }
            if (s.op == Step::Op::kIf && s.condition == ConditionOp::kNoiseThreshold && s.flag)
                made.block_noise = static_cast<u32>(s.i2);
            if (s.op == Step::Op::kIf && s.condition == ConditionOp::kStoneDepth) {
                // (A secondary depth is drawn from a noise, and no more than about its most: some room for that.)
                i32& reach = s.flag & 2 ? made.ceiling : made.floor;
                const i64 of = i64{1} + s.i0 + std::max(i64{2} * s.i1, -i64{s.i1});
                reach = std::max(reach, static_cast<i32>(std::min(of, i64{1} << 30)));
                (s.flag & 2 ? made.ceiling_by_depth : made.floor_by_depth) |= (s.flag & 1) != 0;
            }
        }
        rules.push_back(std::move(made));
        return static_cast<u16>(rules.size() - 1);
    }
};

}  // namespace

struct SurfaceRules : Rules {
    using Rules::Rules;
};
std::shared_ptr<const SurfaceRules> make_surface_rules(const wg::Preset& preset) {
    return std::make_shared<const SurfaceRules>(preset);
}
bool lists_by_biome(const SurfaceRules& rules) { return !rules.over.empty(); }
Deep deep_under(const NoiseWorld& world, u16 biome) {
    const Rules& rules = *world.generation().surface;
    if (rules.under.empty() || !rules.levelled || world.cells().veins.empty()) return Deep::kBlockByBlock;
    const Rule& rule = rules.rules[rules.under[biome]];
    return rule.plain ? Deep::kInBulk : rule.placed ? Deep::kAskedInBulk : Deep::kBlockByBlock;
}

namespace {

// ---- the ore veins

// OreVeinRule for a block whose vein's density is above nothing: by chance it is of the vein - its ore (now and then raw) where
// the richness and the gap allow, else its filler. `richness`: asked if it comes to that.
template <class Richness, class Gap>
u32 ore_vein(const NoiseWorld& world, const wg::OreVein& vein, i32 x, i32 y, i32 z, float density, Richness&& richness,
             Gap&& gap) {
    WorldRandom r = world.random(wg::random_name::kOre).at(x, y, z);
    if (r.next_float() > density) return kNothing;
    if (r.next_float() < richness() && gap() < 0.0f) return r.next_float() < vein.raw_ore_chance ? vein.raw_ore : vein.ore;
    return vein.filler;
}

// The veins of a chunk by cells (cells.hpp): their densities are sampled for the whole chunk in vanilla, and are above nothing
// in few places - a cell's bounds say where that can be.
class ChunkVeins {
  public:
    // `from`, `to`: the heights of the blocks that vanilla samples together (ChunkSurface). `beside`: some that are asked about
    // may lie outside of that.
    ChunkVeins(NoiseChunk& chunk, i32 from, i32 to, bool beside)
        : plans_(chunk.world().cells()),
          slabs_(chunk.area().slabs),
          first_(chunk.world().preset().first_vein),
          shift_xz_(std::countr_zero(static_cast<u32>(plans_.cell_xz))),
          shift_y_(std::countr_zero(static_cast<u32>(plans_.cell_y))),
          min_x_(chunk.volume().min_x),
          min_y_(chunk.volume().min_y),
          min_z_(chunk.volume().min_z),
          from_(from),
          to_(to),
          beside_(beside),
          of_(plans_.veins.size()) {
        ChunkCells::Bounds bounds[ChunkCells::kMostColumns];
        for (usize vein = 0; vein < of_.size(); ++vein) {
            Vein& of = of_[vein];
            of.some.resize(slabs_.size() * ChunkCells::kMostColumns);
            for (usize slab = 0; slab < slabs_.size(); ++slab) {
                ChunkCells& cells = slabs_[slab].cells;
                u64 every[ChunkCells::kMostColumns];
                std::fill_n(every, cells.columns(), (u64{1} << cells.cells()) - 1);
                cells.bounds(plans_.veins[vein].density, every, bounds);
                const i32 floor = static_cast<i32>(slab) * CellPlans::kSlab;
                for (i32 c = 0; c < cells.columns(); ++c) {
                    u64 some = 0;
                    for (i32 i = 0; i < cells.cells(); ++i) some |= u64{bounds[c].most[i] > 0.0f} << i;
                    of.some[slab * ChunkCells::kMostColumns + static_cast<usize>(c)] = some;
                    if (some) {
                        of.low = std::min(of.low, (floor + std::countr_zero(some)) << shift_y_);
                        of.high = std::max(of.high, (floor + 64 - std::countl_zero(some)) << shift_y_);
                    }
                }
            }
        }
    }

    // The pieces of the chunk's columns; and a vein's cells in a column of one of them, in which its density can be above
    // nothing. (`which`: its row of kOreVeins.)
    usize slabs() const { return slabs_.size(); }
    ChunkCells& cells(usize slab) const { return slabs_[slab].cells; }
    u64 some(u32 which, usize slab, i32 column) const {
        return of_[which - first_].some[slab * ChunkCells::kMostColumns + static_cast<usize>(column)];
    }
    // The densities of one of those cells, and the richness: a cell's, by (y * size_xz + z) * size_xz + x.
    const float* density(u32 which, usize slab, i32 column, i32 cell) const {
        return cells(slab).values(plans_.veins[which - first_].density, column, cell);
    }
    const float* richness(u32 which, usize slab, i32 column, i32 cell) const {
        return cells(slab).values(plans_.veins[which - first_].richness, column, cell);
    }
    // The rule for a block of the chunk.
    u32 at(const NoiseWorld& world, Sampler& sampler, u32 which, i32 x, i32 y, i32 z) const {
        if (UNLIKELY(beside_) && (y < from_ || y >= to_)) {
            const wg::OreVein& v = wg::kOreVeins[which];
            const float d = sampler.value(v.density, x, y, z);
            if (!(d > 0.0f)) return kNothing;
            return ore_vein(
                world, v, x, y, z, d, [&] { return sampler.value(v.richness, x, y, z); },
                [&] { return sampler.value(v.filler_gap, x, y, z); });
        }
        const Vein& of = of_[which - first_];
        const i32 dy = y - min_y_;
        if (dy < of.low || dy >= of.high) return kNothing;
        const i32 dx = x - min_x_, dz = z - min_z_, in_xz = plans_.cell_xz - 1, in_y = plans_.cell_y - 1;
        const i32 column = (dx >> shift_xz_) + (dz >> shift_xz_) * (16 >> shift_xz_);
        i32 cell = dy >> shift_y_;
        usize slab = 0;
        if (UNLIKELY(cell >= CellPlans::kSlab)) slab = static_cast<usize>(cell / CellPlans::kSlab), cell %= CellPlans::kSlab;
        if (!(some(which, slab, column) >> cell & 1)) return kNothing;
        const i32 in_cell = ((dy & in_y) << shift_xz_ | (dz & in_xz)) << shift_xz_ | (dx & in_xz);
        const float d = density(which, slab, column, cell)[in_cell];
        if (!(d > 0.0f)) return kNothing;
        const wg::OreVein& v = wg::kOreVeins[which];
        return ore_vein(
            world, v, x, y, z, d, [&] { return richness(which, slab, column, cell)[in_cell]; },
            [&] { return sampler.value(v.filler_gap, x, y, z); });
    }

  private:
    struct Vein {
        std::vector<u64> some;          // by piece, then by column of cells
        i32 low = INT32_MAX, high = 0;  // the heights they lie between, from the lowest block up
    };
    const CellPlans& plans_;
    std::vector<TerrainArea::Slab>& slabs_;
    u32 first_;
    i32 shift_xz_, shift_y_;  // (a cell is four blocks a side, or eight)
    i32 min_x_, min_y_, min_z_, from_, to_;
    bool beside_;
    std::vector<Vein> of_;
};

// "Mth.floor(preliminarySurfaceLevel) + this.surfaceDepth - 8"
i32 min_surface_level_of(float level, i32 depth) { return java_sub(java_add(java_floor(level), depth), 8); }

// What vanilla's MaterialRuleContext has sampled ahead: of every vein its density and its richness, at each block it expects to
// be asked about (getDensitiesInChunk) - as the rule is compiled, whether anybody comes to ask or not -, and how high the ground
// is before its noise, as the first asks (getMinSurfaceLevel).
class Sampled {
  public:
    Sampled(const NoiseWorld& world, Sampler& sampler, const Volume& expected)
        : volume_(expected), flat_{expected.size_x, 1, expected.size_z, expected.min_x, 0, expected.min_z} {
        const wg::Preset& p = world.preset();
        for (u32 i = 0; i < p.veins; ++i)
            for (const u32 node : {wg::kOreVeins[p.first_vein + i].density, wg::kOreVeins[p.first_vein + i].richness}) {
                if (std::ranges::find(ahead_, node, &Ahead::node) != ahead_.end()) continue;  // (densityGetterCache)
                // ("is2d": one that no height has a say in, by what it is made of.)
                Ahead& its = ahead_.emplace_back(node, world.noises().bounds().level(node));
                const Volume& over = its.flat ? flat_ : volume_;
                its.values.resize(over.size());
                sampler.volume(node, its.values.data(), over);
            }
    }
    // PrefillableDensityGetter.get: a density or a richness, or how far a gap is, which is another's now and then. (A block
    // beside those that were expected - of a pillar over the highest of the noise - is sampled by itself.)
    float at(Sampler& sampler, u32 node, i32 x, i32 y, i32 z) const {
        if (const auto its = std::ranges::find(ahead_, node, &Ahead::node); its != ahead_.end())
            if (const i32 index = its->flat ? flat_.index_of_block(x, 0, z) : volume_.index_of_block(x, y, z); LIKELY(index >= 0))
                return its->values[static_cast<usize>(index)];
        return sampler.value(node, x, y, z);
    }
    float level(const NoiseWorld& world, Sampler& sampler, i32 x, i32 z) const {
        if (!known_) known_ = true, sampler.volume(world.preset().chunk_surface_level, level_, flat_);
        return level_[(x - volume_.min_x) + (z - volume_.min_z) * volume_.size_x];
    }

  private:
    struct Ahead {
        u32 node;
        bool flat;
        std::vector<float> values;
    };
    const Volume volume_, flat_;
    std::vector<Ahead> ahead_;
    mutable bool known_ = false;
    mutable float level_[256];
};

// The noises a chunk's columns are asked for, a number a column: found for eight columns in a row when the first of them asks -
// the others are of the same biome, as a rule, and ask the same.
class ColumnNoises {
  public:
    ColumnNoises(const Noises& noises, i32 min_x, i32 min_z) : noises_(noises), min_x_(min_x), min_z_(min_z) {}

    // `which`: the noise's place in Rules::noises; `id`: its number.
    float at(u32 which, u32 id, i32 x, i32 z) {
        const auto here = [&] { return noises_[id].get(static_cast<double>(x), 0.0, static_cast<double>(z)); };
        if (UNLIKELY(which >= kRemembered)) return here();
        const u32 cx = static_cast<u32>(x - min_x_), cz = static_cast<u32>(z - min_z_), row = cx << 1 | cz >> 3;
        u8& slot = slot_[which];
        if (UNLIKELY(slot == 0)) {
            if (used_ == kMost) return here();
            slot = static_cast<u8>(++used_);
        }
        const u32 of = slot - 1u;
        float* const values = &values_[of][row << 3];
        if (!(known_[of] >> row & 1)) {
            known_[of] |= 1u << row;
            alignas(32) double px[8], pz[8];
            static constexpr double kGround[8] = {};
            for (i32 i = 0; i < 8; ++i) px[i] = static_cast<double>(x), pz[i] = static_cast<double>((z & ~7) + i);
            noises_[id].get_points(values, px, kGround, pz, 8);
        }
        return values[cz & 7];
    }

  private:
    static constexpr u32 kMost = 16;
    const Noises& noises_;
    i32 min_x_, min_z_;
    u8 slot_[kRemembered] = {};  // of each noise, one more than its place below
    u32 used_ = 0;
    u32 known_[kMost] = {};     // a bit eight columns
    float values_[kMost][256];  // by x << 4 | z
};

// ---- the rule, asked

// MaterialRuleContext: where the ground is being asked about, and what was worked out for this column or this block already.
struct Context {
    const NoiseWorld& world;
    std::span<const u16> noises;  // Rules::noises
    Sampler& sampler;
    // The chunk's, by the quick ways: its veins, if it can have any, its noises, and how far down the surface of each column is
    // built (x + z * 16)...
    ChunkVeins* veins = nullptr;
    ColumnNoises* columns = nullptr;
    const i32* lowest = nullptr;
    const Sampled* sampled = nullptr;  // ...and by the plain one
    i32 x = 0, y = 0, z = 0;
    i32 gradient_x = 0, gradient_z = 0, surface_depth = 0;
    i32 water_height = kNoWater, stone_below = 0, stone_above = 0;
    u16 biome = 0;  // the block's
    bool have_secondary = false;
    double secondary = 0.0;
    // A bit a noise: whether it has been asked for this column (at y 0), or for this block.
    static_assert(kRemembered <= 64);
    u64 have_2d = 0, have_3d = 0;
    double noise_of_column[kRemembered], noise_of_block[kRemembered];
    struct Last {  // where a noise was asked last
        i32 x = 0, y = 0, z = 0;
        bool asked = false;
        double value = 0.0;
    };
    std::vector<Last> beyond;  // of the noises behind those, each of a column and of a block

    Context(const NoiseWorld& w, const Rules& r, Sampler& s, ChunkVeins* v, ColumnNoises* n, const i32* of_columns)
        : world(w), noises(r.noises), sampler(s), veins(v), columns(n), lowest(of_columns) {}
    Context(const NoiseWorld& w, const Rules& r, Sampler& s, const Sampled& ahead)
        : world(w), noises(r.noises), sampler(s), sampled(&ahead) {}

    // MaterialRuleContext.updateXZ, updateY
    void update_xz(i32 block_x, i32 block_z, i32 gx, i32 gz, i32 depth) {
        x = block_x;
        z = block_z;
        gradient_x = gx;
        gradient_z = gz;
        surface_depth = depth;
        have_secondary = false;
        have_2d = 0;
    }
    void update_y(i32 above, i32 below, i32 water, i32 block_y, u16 of) {
        y = block_y;
        water_height = water;
        stone_below = below;
        stone_above = above;
        biome = of;
        have_3d = 0;
    }

    double surface_secondary() {
        if (!have_secondary) {
            have_secondary = true;
            secondary = of_column(Rules::kSecondary);
        }
        return secondary;
    }
    // getMinSurfaceLevel: a chunk's are found together.
    i32 min_surface_level() const {
        return lowest ? lowest[(x & 15) + (z & 15) * 16]
                      : min_surface_level_of(sampled->level(world, sampler, x, z), surface_depth);
    }
    // MaterialRuleContext.getNoiseSampler: a noise at the column, or at the block. (By its place in Rules::noises.)
    double noise_2d(u32 which) {
        if (UNLIKELY(which >= kRemembered)) return noise_beyond(which, false);
        if (!(have_2d >> which & 1)) {
            have_2d |= u64{1} << which;
            noise_of_column[which] = of_column(which);
        }
        return noise_of_column[which];
    }
    double of_column(u32 which) const {
        const u32 id = noises[which];
        return static_cast<double>(columns ? columns->at(which, id, x, z)
                                           : world.noises()[id].get(static_cast<double>(x), 0.0, static_cast<double>(z)));
    }
    double noise_3d(u32 which) {
        if (UNLIKELY(which >= kRemembered)) return noise_beyond(which, true);
        if (!(have_3d >> which & 1)) {
            have_3d |= u64{1} << which;
            noise_of_block[which] = of_block(which);
        }
        return noise_of_block[which];
    }
    double of_block(u32 which) const {
        return static_cast<double>(
            world.noises()[noises[which]].get(static_cast<double>(x), static_cast<double>(y), static_cast<double>(z)));
    }
    NOINLINE double noise_beyond(u32 which, bool of_the_block) {
        if (beyond.empty()) beyond.resize(2 * (noises.size() - kRemembered));
        Last& last = beyond[2 * (which - kRemembered) + of_the_block];
        if (!last.asked || last.x != x || last.z != z || (of_the_block && last.y != y))
            last = {x, y, z, true, of_the_block ? of_block(which) : of_column(which)};
        return last.value;
    }
    // MaterialSystem.getBand
    u16 band() {
        const i32 offset = java_round(static_cast<float>(noise_2d(Rules::kBandsOffset)) * 4.0f);
        return world.clay_bands()[floor_mod(java_add(y, offset), 192)];  // (vanilla has bands no lower than two hundred down)
    }

    bool test(const Step& c) {
        switch (c.condition) {
            case ConditionOp::kBiome: {
                for (i32 i = 0; i < c.i1; ++i)
                    if (wg::kConditionBiomes[c.i0 + i] == biome) return true;
                return false;
            }
            case ConditionOp::kNoiseThreshold: {
                const double value = c.flag ? noise_3d(static_cast<u32>(c.i2)) : noise_2d(static_cast<u32>(c.i2));
                return value >= c.d0 && value <= c.d1;
            }
            case ConditionOp::kVerticalGradient: {
                if (y <= c.i0) return true;
                if (y >= c.i1) return false;
                WorldRandom r = world.random(static_cast<u32>(c.i2)).at(x, y, z);
                return static_cast<double>(r.next_float()) < gradient_probability(c, y);
            }
            // (Ints of Java's: how deep a surface goes is a noise's to say, and an offset is any int.)
            case ConditionOp::kYAbove: return y + (c.flag ? stone_above : 0) >= java_add(c.i0, java_mul(surface_depth, c.i1));
            case ConditionOp::kWater:
                return water_height == kNoWater ||
                       y + (c.flag ? stone_above : 0) >= java_add(java_add(water_height, c.i0), java_mul(surface_depth, c.i1));
            case ConditionOp::kSteep: return gradient_x <= -4 || gradient_z >= 4;
            case ConditionOp::kHole: return surface_depth <= 0;
            case ConditionOp::kAbovePreliminarySurface: return y >= min_surface_level();
            case ConditionOp::kStoneDepth: {
                const i32 stone = (c.flag & 2) ? stone_below : stone_above;
                const i32 depth = (c.flag & 1) ? surface_depth : 0;
                const i32 secondary_depth =
                    c.i1 == 0 ? 0 : java_int(map(surface_secondary(), -1.0, 1.0, 0.0, static_cast<double>(c.i1)));
                return stone <= java_add(java_add(java_add(1, c.i0), depth), secondary_depth);
            }
            // TemperatureCondition: "biome.coldEnoughToSnow(blockPos, seaLevel)"
            case ConditionOp::kTemperature: return !warm_enough_to_rain(biome, x, y, z, world.sea_level());
            case ConditionOp::kNot: break;
        }
        return false;
    }
    // How likely a block between the two heights of a gradient is what it is below them.
    static double gradient_probability(const Step& c, i32 y) {
        return map(static_cast<double>(y), static_cast<double>(c.i0), static_cast<double>(c.i1), 1.0, 0.0);
    }

    u32 vein(u32 which) {
        if (LIKELY(veins != nullptr)) return veins->at(world, sampler, which, x, y, z);
        const wg::OreVein& v = wg::kOreVeins[which];
        const float d = sampled->at(sampler, v.density, x, y, z);
        if (!(d > 0.0f)) return kNothing;
        return ore_vein(
            world, v, x, y, z, d, [&] { return sampled->at(sampler, v.richness, x, y, z); },
            [&] { return sampled->at(sampler, v.filler_gap, x, y, z); });
    }

    // RuleEvaluator.tryApply
    u32 apply(const Rule& rule) {
        for (const Step* s = rule.steps.data();;) {
            switch (s->op) {
                case Step::Op::kIf: s += test(*s) != s->inverted ? 1 : s->otherwise; break;
                case Step::Op::kBlock: return s->what;
                case Step::Op::kBands: return band();
                case Step::Op::kOreVein: {
                    const u32 state = vein(s->what);
                    if (state != kNothing) return state;
                    ++s;
                    break;
                }
                case Step::Op::kEnd: return kNothing;
            }
        }
    }
};

// What stands in a column of the chunk, air beyond the world.
struct Column {
    Terrain& terrain;
    i32 x, z;  // within the chunk

    u16 get(i32 y) const { return terrain.block_or_air(x, y, z); }
    // What the material rule makes of a block of the ground: a fluid is to be let flow (as it is, whatever else is known of it);
    // and what is no ground any more has been some.
    void give(i32 y, u16 state) const {
        terrain.set_block(x, y, z, state);
        if (LIKELY(is_stone(state))) return;
        const i32 up = y - terrain.min_y;
        terrain.given.add(x, up, z);
        if (has_fluid(state)) terrain.marks.add(x, up, z);
    }
};

// SurfaceExtensions.extendErodedBadlands: pillars of ground on top of the eroded badlands, as far up as the noise goes. From
// where they are to go down: over the column's highest block (`height`: the first free one), and nothing (INT32_MIN) where there
// is none.
i32 badlands_pillar(const NoiseWorld& world, i32 block_x, i32 block_z, i32 height, i32 noise_top) {
    const Noises& noises = world.noises();
    const double bx = static_cast<double>(block_x), bz = static_cast<double>(block_z);
    const double buffer = java_min(std::fabs(static_cast<double>(noises[wg::noise::kBadlandsSurface].get(bx, 0.0, bz)) * 8.25),
                                   static_cast<double>(noises[wg::noise::kBadlandsPillar].get(bx * 0.2, 0.0, bz * 0.2) * 15.0f));
    constexpr i32 kNone = std::numeric_limits<i32>::min();
    if (!(buffer > 0.0)) return kNone;
    const double floor_ =
        std::fabs(static_cast<double>(noises[wg::noise::kBadlandsPillarRoof].get(bx * 0.75, 0.0, bz * 0.75)) * 1.5);
    const double top = 64.0 + java_min(buffer * buffer * 2.5, std::ceil(floor_ * 50.0) + 24.0);
    const i32 start = std::min(java_floor(top), noise_top);
    return height > start ? kNone : start;
}

// SurfaceExtensions.extendFrozenOcean: icebergs - packed ice with a cap of snow - on and in the frozen oceans. `set(y, state)`:
// ChunkTerrainBuilder.createBlockColumn's, which leaves what was carved as it is.
template <class Set>
void frozen_ocean_extension(const NoiseWorld& world, i32 min_surface_level, u16 biome, const Column& column, i32 block_x,
                            i32 block_z, i32 height, Set&& set) {
    const Noises& noises = world.noises();
    const i32 sea = world.sea_level();
    const double bx = static_cast<double>(block_x), bz = static_cast<double>(block_z);
    const double iceberg =
        java_min(std::fabs(static_cast<double>(noises[wg::noise::kIcebergSurface].get(bx, 0.0, bz)) * 8.25),
                 static_cast<double>(noises[wg::noise::kIcebergPillar].get(bx * 1.28, 0.0, bz * 1.28) * 15.0f));
    if (!(iceberg > 1.8)) return;
    const double roof =
        std::fabs(static_cast<double>(noises[wg::noise::kIcebergPillarRoof].get(bx * 1.17, 0.0, bz * 1.17)) * 1.5);
    double top = java_min(iceberg * iceberg * 1.2, std::ceil(roof * 40.0) + 14.0);
    if (melts_iceberg_slightly(biome, block_x, block_z)) top = top - 2.0;
    if (!(top > 2.0)) return;
    const double bottom = static_cast<double>(sea) - top - 7.0;
    top = top + static_cast<double>(sea);
    WorldRandom r = noises.random().at(block_x, 0, block_z);
    const i32 max_snow_depth = 2 + r.next_int(4);
    const i32 min_snow_height = java_add(java_add(sea, 18), r.next_int(10));
    i32 snow_depth = 0;
    // (From over the world it is gone down as well, for each block draws a number - but from no further than a noise of the jar's
    // comes to ten times over. Under the world nobody hears of it.)
    const i32 tip = java_int(top), deep = java_int(bottom), from = std::max(height, java_add(tip, 1));
    for (i32 y = std::min(from, column.terrain.max_y() + 4096); y >= std::max(min_surface_level, column.terrain.min_y); --y) {
        const u16 old = column.get(y);
        const bool ice = (is_air(old) && y < tip && r.next_double() > 0.01) ||
                         (is_water(old) && y > deep && y < sea && r.next_double() > 0.15);
        if (!ice) continue;
        if (snow_depth <= max_snow_depth && y > min_snow_height) {
            set(y, sf::kSnowBlock);
            ++snow_depth;
        } else {
            set(y, sf::kPackedIce);
        }
    }
}

bool frozen_ocean(u16 biome) { return biome == sf::kFrozenOcean || biome == sf::kDeepFrozenOcean; }

}  // namespace

namespace {

// What the rule makes of the depths of a chunk: of the stone under the level its surface is built down to, which is nine tenths
// of the stone there is, and of what lies over it further into the stone than any floor's conditions count. Gradients of height -
// the bedrock at the bottom, the deepslate - and ore veins are all that is asked there, and none of them cares what is above a
// block or below: they are gone through one after the other, the last that has a say first, each over what the ones behind it
// have laid. (In a biome with more to say - the sulfur caves - its blocks are asked one by one before.)
class Depths {
  public:
    // `levels`: of each column (x + z * 16) the height its surface was built down to; `left`: what was left of it over that, a
    // bit a block by row (y * 16 + z, from the lowest block up), of the rows from y = `left_from` to `left_to`; `held`: room for
    // as many rows as the chunk has.
    Depths(const NoiseWorld& world, NoiseChunk& chunk, const Rules& rules, const ZoomedBiomes& biomes, ChunkVeins& veins,
           const i32* levels, const u16* left, i32 left_from, i32 left_to, u16* held, Terrain& terrain)
        : world_(world),
          chunk_(chunk),
          rules_(rules),
          biomes_(biomes),
          veins_(veins),
          terrain_(terrain),
          left_(left),
          left_from_(left_from),
          left_to_(left_to),
          top_(left_to + 1),
          held_(held) {
        for (u32 c = 0; c < 256; ++c) {
            levels_[c] = static_cast<i16>(std::clamp(levels[c], terrain.min_y, terrain.max_y() + 1));
            top_ = std::max(top_, i32{levels_[c]});
        }
    }

    // `plain`: the rule of the biomes that have nothing but gradients and veins to say; `present`: whether another is around.
    void build(const Rule& plain, bool others, u16 plain_id) {
        if (others) ask_others(plain_id);
        for (usize i = plain.steps.size(); i-- > 0;) {
            const Step& s = plain.steps[i];
            if (s.op == Step::Op::kIf) lay(s, plain.steps[i + 1].what);
            if (s.op == Step::Op::kOreVein) dig(s.what);
        }
    }

  private:
    u16* row(i32 y, i32 z) const {
        return &terrain_.blocks[static_cast<usize>(y - terrain_.min_y) << 8 | static_cast<usize>(z) << 4];
    }
    // Which blocks of a row are stone of the depths, and nobody's yet. (What is there by now that is none is what the aquifers
    // left.)
    __m256i stone(i32 y, i32 z) const {
        const __m256i states = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(row(y, z)));
        const auto is = [&](u16 state) { return _mm256_cmpeq_epi16(states, _mm256_set1_epi16(static_cast<i16>(state))); };
        const __m256i open = _mm256_or_si256(is(world::kAir), _mm256_or_si256(is(world_.default_fluid()), is(wg::kLava)));
        // (The blocks of a row that a bit is set of.)
        const auto set = [&](const u16* rows) {
            const __m256i bit = _mm256_setr_epi16(1, 2, 4, 8, 16, 32, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, -32768);
            const __m256i bits = _mm256_set1_epi16(static_cast<i16>(rows[(y - terrain_.min_y) * 16 + z]));
            return _mm256_cmpeq_epi16(_mm256_and_si256(bits, bit), bit);
        };
        __m256i deep = _mm256_cmpgt_epi16(_mm256_load_si256(reinterpret_cast<const __m256i*>(levels_ + z * 16)),
                                          _mm256_set1_epi16(static_cast<i16>(y)));
        if (y >= left_from_ && y <= left_to_) deep = _mm256_or_si256(deep, set(left_));
        const __m256i mine = _mm256_andnot_si256(open, deep);
        return asked_ ? _mm256_andnot_si256(set(asked_), mine) : mine;
    }

    // A gradient: all of what lies as deep as its lower height, and some of what lies between the two.
    void lay(const Step& s, u16 state) {
        const __m256i fresh = _mm256_set1_epi16(static_cast<i16>(state));
        for (i32 y = terrain_.min_y; y <= std::min(s.i0, top_ - 1); ++y)
            for (i32 z = 0; z < 16; ++z) {
                __m256i* const to = reinterpret_cast<__m256i*>(row(y, z));
                _mm256_storeu_si256(to, _mm256_blendv_epi8(_mm256_loadu_si256(to), fresh, stone(y, z)));
            }
        const WorldPositional& random = world_.random(static_cast<u32>(s.i2));
        for (i32 y = std::max(terrain_.min_y, s.i0 + 1); y < std::min(s.i1, top_); ++y) {
            const double probability = Context::gradient_probability(s, y);
            for (i32 z = 0; z < 16; ++z) {
                u16* const to = row(y, z);
                // (Two bits a block.)
                for (u32 m = static_cast<u32>(_mm256_movemask_epi8(stone(y, z))) & 0x55555555u; m; m &= m - 1) {
                    const i32 x = std::countr_zero(m) / 2;
                    WorldRandom r = random.at(chunk_.volume().min_x + x, y, chunk_.volume().min_z + z);
                    if (static_cast<double>(r.next_float()) < probability) to[x] = state;
                }
            }
        }
    }

    // A vein, by the cells it can be in.
    void dig(u32 which) {
        const CellPlans& plans = world_.cells();
        const i32 xz = plans.cell_xz, across = 16 / xz;
        for (usize slab = 0; slab < veins_.slabs(); ++slab) dig(which, plans, xz, across, slab);
    }
    void dig(u32 which, const CellPlans& plans, i32 xz, i32 across, usize slab) {
        const i32 min_y = veins_.cells(slab).min_y();
        for (i32 c = 0; c < across * across; ++c)
            for (u64 left = veins_.some(which, slab, c); left; left &= left - 1) {
                const i32 cell = std::countr_zero(left), y0 = min_y + cell * plans.cell_y;
                if (y0 >= top_) break;
                const float* const density = veins_.density(which, slab, c, cell);
                for (i32 y = 0; y < plans.cell_y; ++y)
                    for (i32 z = 0; z < xz; ++z) {
                        const i32 bz = c / across * xz + z, bx = c % across * xz, at = (y * xz + z) * xz;
                        u32 some = 0;
                        for (i32 x = 0; x < xz; ++x) some |= u32{density[at + x] > 0.0f} << (bx + x);
                        if (!some) continue;
                        const u32 mine = static_cast<u32>(_mm256_movemask_epi8(stone(y0 + y, bz)));
                        for (; some; some &= some - 1) {
                            const i32 x = std::countr_zero(some);
                            if (!(mine >> (2 * x) & 1)) continue;
                            const wg::OreVein& v = wg::kOreVeins[which];
                            const i32 block_x = chunk_.volume().min_x + x, block_z = chunk_.volume().min_z + bz;
                            const u32 state = ore_vein(
                                world_, v, block_x, y0 + y, block_z, density[at + x - bx],
                                [&] { return veins_.richness(which, slab, c, cell)[at + x - bx]; },
                                [&] { return chunk_.sampler().value(v.filler_gap, block_x, y0 + y, block_z); });
                            if (state != kNothing) row(y0 + y, bz)[x] = static_cast<u16>(state);
                        }
                    }
            }
    }

    // The blocks that may be of a biome whose rule is another, each by its own - eight at a time, for the noise it asks for.
    void ask_others(u16 plain) {
        asked_ = held_;
        std::fill_n(held_, static_cast<usize>(top_ - terrain_.min_y) * 16, u16{0});
        ColumnNoises columns(world_.noises(), chunk_.volume().min_x, chunk_.volume().min_z);
        Context context(world_, rules_, chunk_.sampler(), &veins_, &columns, nullptr);
        struct {
            i32 x, y, z;
            u16 biome;
        } waiting[8];
        u32 count = 0;
        const auto ask = [&] {
            if (count == 0) return;
            // (They are of one biome, but where two of these lie side by side: then the noise of the first is found for all.)
            const u32 noise = rules_.rules[rules_.under[waiting[0].biome]].block_noise;
            alignas(32) float values[8];
            if (noise < kRemembered) {
                alignas(32) double px[8], py[8], pz[8];
                for (u32 i = 0; i < count; ++i) {
                    px[i] = static_cast<double>(waiting[i].x);
                    py[i] = static_cast<double>(waiting[i].y);
                    pz[i] = static_cast<double>(waiting[i].z);
                }
                world_.noises()[rules_.noises[noise]].get_points(values, px, py, pz, count);
            }
            for (u32 i = 0; i < count; ++i) {
                const auto& at = waiting[i];
                context.update_xz(at.x, at.z, 0, 0, 0);
                context.update_y(0, 0, kNoWater, at.y, at.biome);
                if (noise < kRemembered) {
                    context.have_3d = u64{1} << noise;
                    context.noise_of_block[noise] = static_cast<double>(values[i]);
                }
                const u32 state = context.apply(rules_.rules[rules_.under[at.biome]]);
                if (state != kNothing) row(at.y, at.z & 15)[at.x & 15] = static_cast<u16>(state);
            }
            count = 0;
        };
        for (i32 y = terrain_.min_y; y < top_; ++y)
            for (i32 z = 0; z < 16; ++z) {
                const i32 bz = chunk_.volume().min_z + z;
                const u32 mine = static_cast<u32>(_mm256_movemask_epi8(stone(y, z)));
                u32 done = 0;
                for (u32 left = mine & 0x55555555u; left; left &= left - 1) {
                    const i32 x = std::countr_zero(left) / 2, bx = chunk_.volume().min_x + x;
                    const u16 biome = biomes_.at(bx, y, bz);
                    if (rules_.under[biome] == plain) continue;
                    done |= 1u << x;
                    waiting[count++] = {bx, y, bz, biome};
                    if (count == 8) ask();
                }
                held_[(y - terrain_.min_y) * 16 + z] = static_cast<u16>(done);
            }
        ask();
    }

    const NoiseWorld& world_;
    NoiseChunk& chunk_;
    const Rules& rules_;
    const ZoomedBiomes& biomes_;
    ChunkVeins& veins_;
    Terrain& terrain_;
    const u16* left_;
    i32 left_from_, left_to_;
    alignas(32) i16 levels_[256];
    i32 top_;               // the first height over all of it
    u16* asked_ = nullptr;  // by row (y * 16 + z), once there are any: the blocks that were asked one by one
    u16* const held_;
};

}  // namespace

namespace {

// The ground of a chunk made into what it is, the quick way: the noise's columns are all there by then (fill_from_noise), and the
// chunk is gone through three times more - for the surface and the depths under it (build), for the caves (carve), and for the
// icebergs. Vanilla does all of it in one pass over each column (ChunkTerrainBuilder.fillColumn), and what a block comes to hangs
// on the column as the noise has it: how far into the ground it lies, how much of it is below, where the fluid over it begins.
// Of that the surface is told on the way down; and the caves go by it as well, so what the rule has made a fluid or air is
// remembered as ground (Terrain::given), and nothing that is carved is looked at again.
class ChunkSurface {
  public:
    ChunkSurface(const NoiseWorld& world, NoiseChunk& chunk, const BiomeGrid& grid, Terrain& terrain)
        : world_(world),
          chunk_(chunk),
          grid_(grid),
          terrain_(terrain),
          rules_(*world.generation().surface),
          biomes_(grid, world.zoom_seed()),
          columns_(world.noises(), chunk.volume().min_x, chunk.volume().min_z),
          context_(world, rules_, chunk.sampler(), nullptr, &columns_, lowest_),
          noise_from_(chunk.volume().min_y),
          noise_to_(chunk.volume().min_y + chunk.volume().size_y),
          pillars_(grid.has(sf::kErodedBadlands)),
          icebergs_(grid.has(sf::kFrozenOcean) || grid.has(sf::kDeepFrozenOcean)) {
        terrain.find_tops(noise_from_, tops_);
        // (The end is of one stone, and has it already.)
        const Rule& whole = rules_.rules[rules_.whole];
        one_stone_ = whole.steps[0].op == Step::Op::kBlock && whole.steps[0].what == world.default_block();
    }

    void build();
    void carve(const CarvingMask& mask);
    void icebergs(const CarvingMask* mask);

  private:
    // How far down the ground goes from a block: `ends` is the lowest block that is known to belong to it, `ended` that the next
    // is none. Ground that reaches the bottom of the noise goes on for ever (NoiseColumn.getCeilingBelowIndex:
    // DimensionType.WAY_BELOW_MIN_Y).
    struct Below {
        i32 ends = std::numeric_limits<i32>::max();
        bool ended = false;
    };
    // Looks on down to `to`, as long as it does not end.
    void look_down(Below& b, i32 x, i32 z, i32 to) const {
        while (!b.ended && b.ends > to) {
            if (UNLIKELY(b.ends == noise_from_))
                b.ends = noise_from_ + kWayBelowMinY, b.ended = true;
            else if (is_stone(terrain_.block(x, b.ends - 1, z)))
                --b.ends;
            else
                b.ended = true;
        }
    }
    const Rule& rule_at(i32 y, i32 column, u16 biome) const {
        return rules_.rules[rules_.levelled && y < lowest_[column] ? rules_.under[biome] : rules_.over[biome]];
    }
    // ChunkAccess.getBiome of the first free block of a column (y clamped into the world).
    u16 surface_biome(i32 x, i32 z) const {
        return biomes_.at(chunk_.volume().min_x + x, std::min(tops_[x + z * 16], terrain_.max_y()), chunk_.volume().min_z + z);
    }
    void update_xz(i32 x, i32 z) {
        const auto top = [&](i32 at_x, i32 at_z) { return tops_[at_x + at_z * 16]; };
        context_.update_xz(chunk_.volume().min_x + x, chunk_.volume().min_z + z,
                           top(std::min(x + 1, 15), z) - top(std::max(x - 1, 0), z),
                           top(x, std::min(z + 1, 15)) - top(x, std::max(z - 1, 0)), depths_[x + z * 16]);
    }

    const NoiseWorld& world_;
    NoiseChunk& chunk_;
    const BiomeGrid& grid_;
    Terrain& terrain_;
    const Rules& rules_;
    const ZoomedBiomes biomes_;
    ColumnNoises columns_;
    std::optional<ChunkVeins> veins_;
    Context context_;
    const i32 noise_from_, noise_to_;  // its lowest block, and the first over it
    const bool pillars_, icebergs_;
    bool one_stone_;
    // By column (x + z * 16): the first free block over the noise's; MaterialSystem.getSurfaceDepth, how deep the surface's
    // blocks go; and MaterialRuleContext.getMinSurfaceLevel, how far down it is built.
    i32 tops_[256], depths_[256], lowest_[256];
};

void ChunkSurface::build() {
    if (one_stone_ && !pillars_ && !icebergs_) return;
    const NoiseWorld& world = world_;
    const Rules& rules = rules_;
    Terrain& terrain = terrain_;
    Sampler& sampler = chunk_.sampler();
    const i32 min_y = terrain.min_y, min_x = chunk_.volume().min_x, min_z = chunk_.volume().min_z;
    // Of the rules of the depths - those of the biomes that are around - the one that is nothing out of the ordinary, and
    // whether there are others. (A preset has veins or a level the surface is built down to: the overworld, which has both.)
    const bool has_veins = !world.cells().veins.empty();
    i32 plain = -1;
    bool others = false, in_bulk = rules.levelled && has_veins;
    if (in_bulk) {
        grid_.present.each([&](u32 biome) {
            const u16 rule = rules.under[biome];
            if (rules.rules[rule].plain) plain = rule;
            in_bulk &= rules.rules[rule].placed;
        });
        grid_.present.each([&](u32 biome) { others |= rules.under[biome] != plain; });
        in_bulk &= plain >= 0;
    }

    // The depth is about three, by a noise and a little by chance; and the surface is built down to the terrain's level before
    // its noise (chunk_surface_level), that depth, and eight less.
    const Volume layer{16, 1, 16, min_x, 0, min_z};
    float noise[256] = {}, level[256];
    world.noises()[wg::noise::kSurface].add_to_volume(noise, layer, 1.0, 1.0, 1.0f);
    if (rules.levelled || icebergs_) sampler.volume(world.preset().chunk_surface_level, level, layer);
    for (i32 c = 0; c < 256; ++c) {
        WorldRandom r = world.noises().random().at(min_x + (c & 15), 0, min_z + (c >> 4));
        depths_[c] = static_cast<i32>(static_cast<double>(noise[c]) * 2.75 + 3.0 + r.next_double() * 0.25);
        lowest_[c] = rules.levelled || icebergs_ ? min_surface_level_of(level[c], depths_[c]) : min_y;
    }

    // What of the surface's stone lies too far in to be anything but what the depths are, left to them.
    // (A word a row, and as much again for Depths.)
    Scratch& scratch = sampler.scratch();
    const Scratch::Mark mark = scratch.mark();
    const usize rows = usize{terrain.sections} * 256;
    u16* const left = in_bulk ? reinterpret_cast<u16*>(scratch.take(static_cast<u32>(rows))) : nullptr;
    i32 left_from = std::numeric_limits<i32>::max(), left_to = std::numeric_limits<i32>::min();
    if (in_bulk) std::memset(left, 0, rows * sizeof(u16));
    const auto of_the_depths = [&](u16 biome) { return in_bulk && rules.inner[biome] == plain && rules.under[biome] == plain; };

    // Further in than any biome around counts: whether all of that is left to them whatever its biome; and of a surface that goes
    // all the way down, the heights between which it stays what it is.
    struct {
        i32 floor = 0, ceiling = 0;
        bool floor_by_depth = false, ceiling_by_depth = false, of_the_depths = true;
        i32 still_from = std::numeric_limits<i32>::min(), still_to = std::numeric_limits<i32>::max();
    } further;
    grid_.present.each([&](u32 b) {
        const Rule& rule = rules.rules[rules.over[b]];
        further.floor = std::max(further.floor, rule.floor), further.ceiling = std::max(further.ceiling, rule.ceiling);
        further.floor_by_depth |= rule.floor_by_depth, further.ceiling_by_depth |= rule.ceiling_by_depth;
        further.of_the_depths &= of_the_depths(static_cast<u16>(b));
        further.still_from = std::max(further.still_from, rules.still_from[b]);
        further.still_to = std::min(further.still_to, rules.still_to[b]);
    });

    // Vanilla samples the veins of all blocks from the bottom of the noise to the highest that has anything in it
    // (NoiseChunk.volumeWithBlocks) before it goes through them, and those of any other block by themselves - which may be
    // another number. What stands there is a pillar.
    i32 expected_to = std::numeric_limits<i32>::max();
    if (pillars_ && has_veins) expected_to = std::max(*std::max_element(std::begin(tops_), std::end(tops_)), noise_from_ + 1);
    const bool beside = has_veins && expected_to < noise_to_;
    if (has_veins) veins_.emplace(chunk_, noise_from_, expected_to, beside), context_.veins = &*veins_;
    const bool surely_of_the_depths = further.of_the_depths && !beside;
    for (i32 x = 0; x < 16; ++x) {
        for (i32 z = 0; z < 16; ++z) {
            const i32 c = x + z * 16, block_x = min_x + x, block_z = min_z + z;
            const Column column{terrain, x, z};
            i32 height = tops_[c];
            if (pillars_ && surface_biome(x, z) == sf::kErodedBadlands) {
                const i32 start = badlands_pillar(world, block_x, block_z, height, noise_to_ - 1);
                // (Down to the ground, and not into water.)
                i32 y = start;
                while (y >= noise_from_ && !is_stone(column.get(y)) && !is_water(column.get(y))) --y;
                if (start >= noise_from_ && !(y >= noise_from_ && is_water(column.get(y)))) {
                    height = start + 1;
                    terrain.top = std::max(terrain.top, height - min_y);
                    for (y = start; y >= noise_from_ && is_air(column.get(y)); --y)
                        terrain.set_block(x, y, z, world.default_block());
                }
            }
            const i32 bottom = in_bulk ? std::max(lowest_[c], noise_from_) : noise_from_;
            update_xz(x, z);
            const i32 depth = std::max(depths_[c], 0);
            const i32 floors = further.floor + (further.floor_by_depth ? depth : 0),
                      ceilings = further.ceiling + (further.ceiling_by_depth ? depth : 0);
            const auto leave = [&](i32 y) {
                left[(y - min_y) * 16 + z] |= static_cast<u16>(1u << x);
                left_from = std::min(left_from, y);
                left_to = std::max(left_to, y);
            };
            i32 stone_above = 0, water_height = kNoWater;
            Below below;
            for (i32 y = height - 1; y >= bottom; --y) {
                const u16 old = terrain.block(x, y, z);
                if (is_air(old)) {
                    stone_above = 0;
                    water_height = kNoWater;
                    continue;
                }
                if (has_fluid(old)) {
                    if (water_height == kNoWater) water_height = y + 1;
                    continue;
                }
                ++stone_above;
                if (stone_above > floors && (surely_of_the_depths || (further.of_the_depths && y < expected_to))) {
                    leave(y);
                    continue;
                }
                if (below.ends > y) below = {y, false};
                if (stone_above > floors && y <= further.still_to && y >= further.still_from) {
                    // Down to where it ends, or a ceiling's conditions begin to count.
                    look_down(below, x, z, std::numeric_limits<i32>::min());
                    if (const i32 last = std::max(further.still_from, below.ends + ceilings); y >= last) {
                        stone_above += y - last;
                        y = last;
                        continue;
                    }
                }
                const u16 biome = biomes_.at(block_x, y, block_z);
                const Rule& rule = rule_at(y, c, biome);
                if (stone_above > rule.floor + (rule.floor_by_depth ? depth : 0) && of_the_depths(biome) &&
                    (!beside || y < expected_to)) {
                    leave(y);
                    continue;
                }
                look_down(below, x, z, y - rule.ceiling - (rule.ceiling_by_depth ? depth : 0));
                context_.update_y(stone_above, y - below.ends + 1, water_height, y, biome);
                const u32 state = context_.apply(rule);
                if (state != kNothing && state != old) column.give(y, static_cast<u16>(state));
            }
        }
    }
    if (in_bulk)
        Depths(world, chunk_, rules, biomes_, *veins_, lowest_, left, left_from, left_to, left + rows, terrain)
            .build(rules.rules[static_cast<usize>(plain)], others, static_cast<u16>(plain));
    scratch.release(mark);
}

// Each run of marked blocks of a column from its top down, the highest run first: under it all still stands as the noise and the
// rule have it.
void ChunkSurface::carve(const CarvingMask& mask) {
    Aquifer& aquifer = chunk_.aquifer();
    const i32 min_x = chunk_.volume().min_x, min_z = chunk_.volume().min_z;
    const auto is_ground = [&](i32 x, i32 y, i32 z, u16 state) {
        return is_stone(state) || (UNLIKELY(terrain_.given.any()) && terrain_.given.has(x, y - terrain_.min_y, z));
    };
    for (i32 c = 0; c < 256; ++c) {
        const i32 x = c >> 4, z = c & 15, base = c * mask.column;
        const Column column{terrain_, x, z};
        // Where the column stands: whether there has been no ground since the last air (what comes next is the first of it:
        // "solidAboveDepth == 1"), and where the fluid begins that has come since. Known as far down as `seen`.
        bool open = true;
        i32 water = kNoWater, seen = std::numeric_limits<i32>::max();
        for (i32 end = base + mask.column;;) {
            const i32 first = mask.last(base, end, true);
            if (first < base) break;
            end = mask.last(base, first, false);  // (the next that is not marked, or the one before the column's lowest)
            const i32 top = std::min(first - base + mask.min_y, noise_to_ - 1), bottom = end + 1 - base + mask.min_y;
            // Up to the last air over the run, if there is nothing but fluid on the way.
            i32 fluid = kNoWater;
            for (i32 y = top + 1;; ++y) {
                if (y >= seen) {
                    if (water == kNoWater) water = fluid;
                    break;
                }
                const u16 state = y >= terrain_.min_y + terrain_.top ? u16{world::kAir} : terrain_.block(x, y, z);
                if (is_ground(x, y, z, state)) {
                    open = false;
                    break;
                }
                if (is_air(state)) {
                    open = true, water = fluid;
                    break;
                }
                fluid = y + 1;
            }
            bool laid_bare = false;  // carvedTopBlock: what comes next lies under what was the first of the ground
            i32 air_from = 0, cell_floor = std::numeric_limits<i32>::max();
            // (And the block under it: nothing is carved there.)
            for (i32 y = top; y >= std::max(bottom - 1, noise_from_); --y) {
                const u16 state = terrain_.block(x, y, z);
                const bool carved = y >= bottom;
                if (!is_ground(x, y, z, state)) {
                    if (is_air(state))
                        open = true, water = kNoWater;
                    else if (water == kNoWater)
                        water = y + 1;
                    continue;
                }
                const bool is_first = open;
                open = false;
                if (carved && !(wg::kHeightmaps[state] & wg::kUncarvable)) {
                    if (y < cell_floor) {
                        air_from = aquifer.air_from(min_x + x, y, min_z + z);
                        cell_floor = Aquifer::cell_floor(y);
                    }
                    const u32 substance =
                        y < air_from ? aquifer.compute_substance(min_x + x, y, min_z + z, 0.0) : u32{world::kAir};
                    if (substance != Aquifer::kSolid) {
                        laid_bare |= is_first;
                        const i32 up = y - terrain_.min_y;
                        if (UNLIKELY(!is_stone(state))) terrain_.marks.remove(x, up, z);  // (the rule's: it never came to be)
                        terrain_.set_block(x, y, z, static_cast<u16>(substance));
                        if (substance != world::kAir && aquifer.should_schedule_fluid_update()) terrain_.marks.add(x, up, z);
                        continue;
                    }
                }
                if (laid_bare && world::block_of(state) == world::block_of(sf::kDirt) && !one_stone_) {
                    // The dirt that was under the grass is the first of the ground now.
                    const u16 biome = biomes_.at(min_x + x, y, min_z + z);
                    const Rule& rule = rule_at(y, x + z * 16, biome);
                    const i32 depth = std::max(depths_[x + z * 16], 0);
                    Below below{y, false};
                    look_down(below, x, z, y - rule.ceiling - (rule.ceiling_by_depth ? depth : 0));
                    update_xz(x, z);
                    context_.update_y(1, y - below.ends + 1, water, y, biome);
                    if (const u32 made = context_.apply(rule); made != kNothing) column.give(y, static_cast<u16>(made));
                }
                laid_bare = false;
            }
            seen = bottom - 1;
        }
    }
}

void ChunkSurface::icebergs(const CarvingMask* mask) {
    if (!icebergs_) return;
    for (i32 x = 0; x < 16; ++x)
        for (i32 z = 0; z < 16; ++z) {
            const u16 biome = surface_biome(x, z);
            if (!frozen_ocean(biome)) continue;
            frozen_ocean_extension(world_, lowest_[x + z * 16], biome, Column{terrain_, x, z}, chunk_.volume().min_x + x,
                                   chunk_.volume().min_z + z, tops_[x + z * 16], [&](i32 y, u16 state) {
                                       if (y < terrain_.min_y || y > terrain_.max_y() || (mask && mask->has(x, y, z))) return;
                                       terrain_.set_block(x, y, z, state);
                                       terrain_.top = std::max(terrain_.top, y + 1 - terrain_.min_y);
                                   });
        }
}

// MaterialSystem.getSurfaceDepth of one column.
i32 surface_depth(const NoiseWorld& world, i32 x, i32 z) {
    const double noise =
        static_cast<double>(world.noises()[wg::noise::kSurface].get(static_cast<double>(x), 0.0, static_cast<double>(z)));
    WorldRandom r = world.noises().random().at(x, 0, z);
    return java_int(noise * 2.75 + 3.0 + r.next_double() * 0.25);
}

// Whether a vein is another over a volume of one layer (NoiseChunk.volumeWithBlocks, of a chunk that has blocks in the lowest
// layer of the noise and nowhere else) than its cells have it.
bool one_layer_is_another(const NoiseWorld& world) {
    const wg::Preset& p = world.preset();
    for (u32 i = 0; i < p.veins; ++i)
        for (const u32 node : {wg::kOreVeins[p.first_vein + i].density, wg::kOreVeins[p.first_vein + i].richness})
            if (world.noises().bounds().layered(node)) return true;
    return false;
}

}  // namespace

void build_terrain(const NoiseWorld& world, NoiseChunk& chunk, const BiomeGrid& grid, const CarvingMask* mask, Terrain& terrain) {
    if (UNLIKELY(!world.quick())) return build_terrain_by_blocks(world, chunk, grid, mask, terrain);
    fill_from_noise(chunk, terrain);
    if (UNLIKELY(terrain.top == chunk.volume().min_y - terrain.min_y + 1 && one_layer_is_another(world))) {
        terrain.begin(world, terrain.chunk_x, terrain.chunk_z);
        return build_terrain_by_blocks(world, chunk, grid, mask, terrain);
    }
    if (mask && mask->empty()) mask = nullptr;
    ChunkSurface surface(world, chunk, grid, terrain);
    surface.build();
    if (mask) surface.carve(*mask);
    surface.icebergs(mask);
    terrain.finish();
}

void build_terrain_by_blocks(const NoiseWorld& world, NoiseChunk& chunk, const BiomeGrid& grid, const CarvingMask* mask,
                             Terrain& terrain) {
    constexpr u16 kSolid = NoiseColumns::kSolid;
    const Rules& rules = *world.generation().surface;
    const Rule& rule = rules.rules[rules.whole];
    Sampler& sampler = chunk.sampler();
    Aquifer& aquifer = chunk.aquifer();
    const Volume& v = chunk.volume();
    NoiseColumns noise(world, sampler, aquifer, v);
    Volume expected = v;  // NoiseChunk.volumeWithBlocks
    expected.size_y = std::max(noise.highest() + 1, 1);
    const Sampled sampled(world, sampler, expected);
    Context context(world, rules, sampler, sampled);
    const auto biome_at = [&](i32 x, i32 y, i32 z) {
        return zoomed_biome(grid, world.zoom_seed(), x, std::min(y, terrain.max_y()), z);
    };
    for (i32 x = 0; x < 16; ++x) {
        for (i32 z = 0; z < 16; ++z) {
            const i32 block_x = v.block_x(x), block_z = v.block_z(z);
            noise.prepare(x, z);
            std::vector<u16>& column = noise.column;
            const auto at = [&](i32 y) -> u16& { return column[static_cast<usize>(y)]; };
            const i32 height = v.min_y + noise.column_top + 1;
            const u16 surface_biome = biome_at(block_x, height, block_z);
            if (surface_biome == sf::kErodedBadlands) {
                const i32 start = badlands_pillar(world, block_x, block_z, height, v.min_y + v.size_y - 1);
                if (start >= v.min_y) {
                    i32 y = start - v.min_y;
                    while (y >= 0 && at(y) != kSolid && !is_water(at(y))) --y;
                    if (y < 0 || at(y) == kSolid)
                        for (y = start - v.min_y; y >= 0 && at(y) == world::kAir; --y)
                            at(y) = kSolid, noise.column_top = std::max(noise.column_top, y);
                }
            }

            // ChunkTerrainBuilder.fillColumn
            context.update_xz(block_x, block_z, noise.top(std::min(x + 1, 15), z) - noise.top(std::max(x - 1, 0), z),
                              noise.top(x, std::min(z + 1, 15)) - noise.top(x, std::max(z - 1, 0)),
                              surface_depth(world, block_x, block_z));
            const auto set = [&](i32 y, u16 state, bool flows) {
                terrain.set_block(x, y, z, state);
                if (flows) terrain.marks.add(x, y - terrain.min_y, z);
                if (state != world::kAir) terrain.top = std::max(terrain.top, y + 1 - terrain.min_y);
            };
            i32 solid_above = 0, fluid_height = kNoWater, next_ceiling = std::numeric_limits<i32>::max();
            bool carved_top = false;
            for (i32 i = noise.column_top; i >= 0; --i) {
                const i32 y = v.block_y(i);
                const bool carved = mask && mask->has(x, y, z);
                if (at(i) == world::kAir) {
                    solid_above = 0, fluid_height = kNoWater;
                    carved_top = carved_top && carved;
                    continue;
                }
                if (at(i) != kSolid) {
                    if (fluid_height == kNoWater) fluid_height = y + 1;
                    set(y, at(i), noise.flows[static_cast<usize>(i)]);
                    carved_top = carved_top && carved;
                    continue;
                }
                if (i <= next_ceiling) {  // getCeilingBelowIndex
                    next_ceiling = i;
                    while (next_ceiling > 0 && at(next_ceiling - 1) == kSolid) --next_ceiling;
                    if (next_ceiling == 0) next_ceiling = kWayBelowMinY;
                }
                ++solid_above;
                const i32 solid_below = i - next_ceiling + 1;
                const u16 biome = biome_at(block_x, y, block_z);
                context.update_y(solid_above, solid_below, fluid_height, y, biome);
                u32 state = context.apply(rule);
                if (carved && (state == kNothing || !(wg::kHeightmaps[state] & wg::kUncarvable))) {
                    const u32 substance = aquifer.compute_substance(block_x, y, block_z, 0.0);
                    if (substance != Aquifer::kSolid) {
                        carved_top = carved_top || solid_above == 1;
                        if (substance != world::kAir) set(y, static_cast<u16>(substance), aquifer.should_schedule_fluid_update());
                        continue;
                    }
                }
                if (carved_top) {
                    if (state != kNothing && world::block_of(static_cast<u16>(state)) == world::block_of(sf::kDirt)) {
                        context.update_y(1, solid_below, fluid_height, y, biome);
                        state = context.apply(rule);
                    }
                    carved_top = false;
                }
                if (state != kNothing) set(y, static_cast<u16>(state), has_fluid(static_cast<u16>(state)));
            }
            if (frozen_ocean(surface_biome))
                frozen_ocean_extension(world, context.min_surface_level(), surface_biome, Column{terrain, x, z}, block_x, block_z,
                                       height, [&](i32 y, u16 state) {
                                           if (y >= terrain.min_y && y <= terrain.max_y() && !(mask && mask->has(x, y, z)))
                                               set(y, state, false);
                                       });
        }
    }
    terrain.finish();
}

float biome_info_noise(double x, double z) { return biome_noises().info.get(x, z); }

bool warm_enough_to_rain(u16 biome, i32 x, i32 y, i32 z, i32 sea_level) {
    // Biome.getHeightAdjustedTemperature (what getTemperature remembers of it changes nothing).
    float temperature = modified_temperature(biome, x, z);
    const i32 snow_level = java_add(sea_level, 17);
    if (y > snow_level) {
        const float v = biome_noises().temperature.get(static_cast<double>(static_cast<float>(x) / 8.0f),
                                                       static_cast<double>(static_cast<float>(z) / 8.0f)) *
                        8.0f;
        temperature = temperature - (v + static_cast<float>(y) - static_cast<float>(snow_level)) * 0.05f / 40.0f;
    }
    return temperature >= 0.15f;
}

bool has_precipitation(u16 biome) { return wg::kBiomeTemperature[biome].has_precipitation != 0; }

bool may_freeze(u16 biome, i32 max_y, i32 sea_level) {
    const wg::BiomeTemperature& b = wg::kBiomeTemperature[biome];
    const float least = b.frozen ? std::min(b.temperature, 0.2f) : b.temperature;  // (0.2: the patches of a frozen one)
    // The noise its height is moved by is within one block and minus one, eight times over: twice that is on the safe side.
    const i64 above = std::max<i64>(i64{max_y} - java_add(sea_level, 17), 0) + 16;
    return least - static_cast<float>(above) * 0.05f / 40.0f < 0.15f;
}

}  // namespace worldgen
