// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/terrain.hpp"

#include <immintrin.h>

#include <atomic>
#include <bit>
#include <memory>

#include "world/bits.hpp"
#include "world/block.hpp"
#include "worldgen/beard.hpp"
#include "worldgen/bounds.hpp"
#include "worldgen/climate.hpp"

namespace worldgen {

namespace wg = proto::gen::worldgen;

namespace {

// A chunk's context: which has the structures around bound from its first question on.
Sampler& begun(Sampler& s, const Beard* beard) {
    s.reset();
    if (beard) s.bind_beard(beard);
    return s;
}

// Whether vanilla's answer to who asks for an ore vein's density or richness at a block by itself - of a pillar over the highest
// section of a chunk, which none of the volumes that the veins were asked for goes up to (build_surface) - is anybody's: so it
// is where the caches it goes through hold no other volumes, either way of making the chunk. They are the veins' own then, and
// nothing with one of them in it is sampled.
bool veins_alone(const wg::Preset& p, const Bounds& bounds, const CellPlans& cells) {
    const Program program = Program::in_place();
    std::vector<bool> theirs(program.nodes.size()), others(program.nodes.size());
    const auto walk = [&](std::vector<bool>& seen, std::vector<u32> open) {
        while (!open.empty()) {
            const u32 node = open.back();
            open.pop_back();
            if (seen[node]) continue;
            seen[node] = true;
            each_part(program, node, [&](u32 part) { open.push_back(part); });
        }
    };
    std::vector<u32> of_veins,
        of_others{p.final_density, p.chunk_surface_level, p.temperature, p.vegetation, p.continents, p.erosion, p.depth,
                  p.ridges};
    for (u32 i = 0; i < p.veins; ++i) {
        const wg::OreVein& v = wg::kOreVeins[p.first_vein + i];
        for (const u32 node : {v.density, v.richness}) {
            if (!bounds.steady_alone(node)) return false;
            if (!bounds.steady_by_value(node)) of_veins.push_back(node);
        }
        of_others.push_back(v.filler_gap);
    }
    if (of_veins.empty()) return true;
    if (p.aquifers)
        for (const u32 node : {p.aquifer.barrier, p.aquifer.floodedness, p.aquifer.spread, p.aquifer.lava, p.aquifer.exclusion,
                               p.aquifer.surface_level})
            of_others.push_back(node);
    for (const CellPlans::Sampled& its : cells.sampled) of_others.push_back(its.node);
    walk(theirs, of_veins), walk(others, of_others);
    for (u32 node = 0; node < program.nodes.size(); ++node)
        if (theirs[node] && others[node] && program.nodes[node].op == wg::Op::kCache && !bounds.steady_by_value(node))
            return false;
    return true;
}

// Whether a world's chunks may be made the quick ways (NoiseWorld::quick): "", or what stands against it.
std::string_view why_not_quick(const wg::Preset& p, const Noises& noises, const CellPlans& cells, const Generation& of) {
    // What doFill leaves in a chunk is the settings' block, their sea, lava and air, and the quick ways tell them apart by what
    // the first two are: stone for both of the heightmaps, and a fluid - or nothing - that counts for the surface alone.
    constexpr u8 kBoth = wg::kWorldSurfaceWg | wg::kOceanFloorWg;
    const auto fluid = [](u16 state) { return (world::flags_of(state) & world::state::kHasFluid) != 0; };
    const u16 block = p.default_block, sea = p.default_fluid;
    if (world::is_air(block) || fluid(block) || (wg::kHeightmaps[block] & kBoth) != kBoth) return "its block is no stone";
    if (sea != world::kAir && (!fluid(sea) || (wg::kHeightmaps[sea] & kBoth) != wg::kWorldSurfaceWg))
        return "its sea is no fluid";
    if (!cells.whole) return cells.why;
    if (!lists_by_biome(*of.surface)) return "its surface has too many rules";
    // What is asked in another order than vanilla's has to say the same in any.
    const Bounds& bounds = noises.bounds();
    const auto over = [&](u32 node) { return bounds.steady(node); };
    const auto at = [&](u32 node) { return bounds.steady_by_value(node); };
    // Heights that are worked with as whole numbers of 32 bits, with room to spare.
    constexpr float kHigh = 1 << 20;
    const auto low = [&](u32 node, float by) { return bounds[node].least * by >= -kHigh && bounds[node].most * by <= kHigh; };
    if (!over(p.final_density) || !over(p.chunk_surface_level)) return "its density hangs on what was asked before";
    if (!low(p.chunk_surface_level, 1.0f) || std::abs(i64{p.sea_level}) > i64{1} << 20) return "its surface has no end";
    if (p.aquifers) {
        const wg::Aquifers& a = p.aquifer;
        if (!bounds.same_either_way(a.surface_level) || !at(a.barrier) || !at(a.floodedness) || !at(a.spread) || !at(a.lava) ||
            !at(a.exclusion))
            return "its aquifers hang on what was asked before";
        if (!low(a.surface_level, 1.0f) || !low(a.spread, 10.0f)) return "its aquifers have no end";
        // (Which the chunks of a square share, and each has other structures about it.)
        for (const u32 node : {a.barrier, a.floodedness, a.spread, a.lava, a.exclusion, a.surface_level})
            if (cells.bent(node)) return "a structure has a say in its aquifers";
    }
    for (u32 i = 0; i < p.veins; ++i) {
        const wg::OreVein& v = wg::kOreVeins[p.first_vein + i];
        if (!over(v.density) || !over(v.richness) || !at(v.filler_gap)) return "its veins hang on what was asked before";
    }
    if (!veins_alone(p, bounds, cells)) return "its veins hang on what was asked before";
    // (MaterialSystem.getSurfaceDepth; and StoneDepthCondition's secondary depth, for which Rules has room as long as the noise
    // is within three.)
    if (!(bounds.noise_most(wg::noise::kSurface) <= 1e5f) || !(bounds.noise_most(wg::noise::kSurfaceSecondary) <= 3.0f))
        return "its surface is too deep";
    return {};
}

u64 next_number() {
    static constinit std::atomic<u64> made{0};  // (whichever thread makes a world)
    return made.fetch_add(1, std::memory_order_relaxed) + 1;
}

}  // namespace

NoiseWorld::NoiseWorld(i64 seed, u32 preset, bool plain, std::shared_ptr<const FeatureOrder> features)
    : seed_(seed),
      zoom_seed_(obfuscate_seed(seed)),
      number_(next_number()),
      generation_(std::make_shared<const Generation>(preset, std::move(features))),
      preset_(&generation_->preset),
      noises_(seed, preset),
      cells_(*preset_, noises_) {
    one_climate_ = worldgen::one_climate(noises_, *preset_);
    not_quick_ = plain ? "it is not to be" : why_not_quick(*preset_, noises_, cells_, *generation_);
    quick_ = not_quick_.empty();
    for (u32 i = 0; i < std::size(wg::kRandomNames); ++i)
        randoms_.push_back(noises_.random_factory(wg::kRandomNameText[i], {wg::kRandomNames[i].lo, wg::kRandomNames[i].hi}));
    // MaterialSystem.generateBands, drawn from the source of "minecraft:clay_bands" itself.
    namespace sf = wg::surface;
    const wg::Hash& name = wg::kRandomNames[wg::random_name::kClayBands];
    WorldRandom r = noises_.random().from_hash_of(wg::kRandomNameText[wg::random_name::kClayBands], {name.lo, name.hi});
    constexpr i32 kBands = 192;
    std::fill(std::begin(clay_bands_), std::end(clay_bands_), sf::kTerracotta);
    for (i32 i = 0; i < kBands; ++i) {
        i += r.next_int(5) + 1;
        if (i < kBands) clay_bands_[i] = sf::kOrangeTerracotta;
    }
    const auto make_bands = [&](i32 base_width, u16 state) {
        const i32 count = r.next_int_between_inclusive(6, 15);
        for (i32 i = 0; i < count; ++i) {
            const i32 width = base_width + r.next_int(3), start = r.next_int(kBands);
            for (i32 p = 0; start + p < kBands && p < width; ++p) clay_bands_[start + p] = state;
        }
    };
    make_bands(1, sf::kYellowTerracotta);
    make_bands(2, sf::kBrownTerracotta);
    make_bands(1, sf::kRedTerracotta);
    const i32 white = r.next_int_between_inclusive(9, 15);
    for (i32 i = 0, start = 0; i < white && start < kBands; ++i, start += r.next_int(16) + 4) {
        clay_bands_[start] = sf::kWhiteTerracotta;
        if (start - 1 > 0 && r.next_boolean()) clay_bands_[start - 1] = sf::kLightGrayTerracotta;
        if (start + 1 < kBands && r.next_boolean()) clay_bands_[start + 1] = sf::kLightGrayTerracotta;
    }
}

i32 Terrain::highest_filled_section() const {
    for (i32 s = static_cast<i32>(sections) - 1; s >= 0; --s) {
        // (A section over the ground is air from end to end: seen by its bits, sixteen blocks at a time.)
        const u16* const states = &blocks[static_cast<u32>(s) * 4096];
        static_assert(world::kAir == 0);
        __m256i any = _mm256_setzero_si256();
        for (u32 i = 0; i < 4096; i += 16)
            any = _mm256_or_si256(any, _mm256_loadu_si256(reinterpret_cast<const __m256i*>(states + i)));
        if (_mm256_testz_si256(any, any)) continue;
        for (u32 i = 0; i < 4096; ++i)
            if (!world::is_air(states[i])) return s;
    }
    return -1;
}

void Terrain::have_room() {
    if (UNLIKELY(room_ < sections)) {
        own_ = std::make_unique_for_overwrite<u16[]>(usize{sections} * 4096);
        room_ = sections, blocks = own_.get();
    }
    if (post_process.size() < sections) post_process.resize(sections);
}

Terrain& Terrain::operator=(const Terrain& o) {
    if (this == &o) return *this;
    chunk_x = o.chunk_x, chunk_z = o.chunk_z, min_y = o.min_y, sections = o.sections;
    have_room();
    std::copy_n(o.blocks, usize{sections} * 4096, blocks);
    std::copy_n(o.world_surface_wg, 256, world_surface_wg);
    std::copy_n(o.ocean_floor_wg, 256, ocean_floor_wg);
    post_process = o.post_process;
    return *this;
}

void Terrain::begin(const NoiseWorld& world, i32 cx, i32 cz) {
    chunk_x = cx;
    chunk_z = cz;
    min_y = world.level_min_y();
    sections = world.level_sections();
    have_room();
    std::fill_n(blocks, usize{sections} * 4096, world::kAir);
    std::fill(std::begin(world_surface_wg), std::end(world_surface_wg), min_y);
    std::fill(std::begin(ocean_floor_wg), std::end(ocean_floor_wg), min_y);
    for (std::vector<u16>& marks : post_process) marks.clear();
}

// Heightmap.update: a block that counts raises the column to above itself; one that does not,
// set where the column's top was, lets the column fall to the next that does.
void Terrain::update_heightmap(i32* map, u8 bit, i32 x, i32 y, i32 z, u16 state) {
    i32& first = map[x + z * 16];
    if (y <= first - 2) return;
    if (wg::kHeightmaps[state] & bit) {
        if (y >= first) first = y + 1;
    } else if (first - 1 == y) {
        for (i32 below = y - 1; below >= min_y; --below) {
            if (wg::kHeightmaps[block(x, below, z)] & bit) {
                first = below + 1;
                return;
            }
        }
        first = min_y;
    }
}

void Terrain::set_block(i32 x, i32 y, i32 z, u16 state) {
    blocks[index(x, y, z)] = state;
    update_heightmap(ocean_floor_wg, wg::kOceanFloorWg, x, y, z, state);
    update_heightmap(world_surface_wg, wg::kWorldSurfaceWg, x, y, z, state);
}

void Terrain::mark_post_process(i32 x, i32 y, i32 z) {
    post_process[static_cast<u32>(y - min_y) >> 4].push_back(static_cast<u16>(x | (y & 15) << 4 | z << 8));
}

void TerrainArea::begin(const NoiseWorld& world, Sampler& sampler, i32 x, i32 z, i32 side) {
    DCHECK(side >= 1 && side <= kMostChunks);
    chunk_x = x;
    chunk_z = z;
    chunks = side;
    sampler.reset();
    if (!world.quick()) return;  // (a chunk has an aquifer of its own, and samples every block)
    const CellPlans& plans = world.cells();
    slabs.resize(static_cast<usize>(plans.slabs()));
    for (i32 i = 0, left = plans.cells; left > 0; ++i, left -= CellPlans::kSlab)
        slabs[static_cast<usize>(i)].corners.begin(plans, sampler, world.min_y(),
                                                   world.min_y() + i * CellPlans::kSlab * plans.cell_y,
                                                   std::min(left, CellPlans::kSlab), x, z, side);
    aquifers.begin(world, Volume{side * 16, world.height(), side * 16, x * 16, world.min_y(), z * 16});
}

namespace {

// The cells an aquifer goes by: the square's, or its own.
AquiferCells& cells_for(const NoiseWorld& world, const Volume& volume, AquiferCells& cells) {
    if (UNLIKELY(!world.quick())) cells.begin(world, volume);
    return cells;
}

// The square of one chunk, for a chunk that is made by itself.
TerrainArea& area_of_one(const NoiseWorld& world, Sampler& sampler, i32 chunk_x, i32 chunk_z) {
    thread_local std::unique_ptr<TerrainArea> area;
    if (!area) area = std::make_unique<TerrainArea>();
    area->begin(world, sampler, chunk_x, chunk_z, 1);
    return *area;
}

}  // namespace

NoiseChunk::NoiseChunk(const NoiseWorld& world, Sampler& sampler, i32 chunk_x, i32 chunk_z, const Beard* beard, TerrainArea* area)
    : world_(world),
      sampler_(sampler),
      volume_{16, world.height(), 16, chunk_x * 16, world.min_y(), chunk_z * 16},
      beard_(beard && !beard->empty() ? beard : nullptr),
      area_(area ? *area : area_of_one(world, sampler, chunk_x, chunk_z)),
      aquifer_(begun(sampler, beard_), world, volume_, cells_for(world, volume_, area_.aquifers)) {
    DCHECK(chunk_x >= area_.chunk_x && chunk_x < area_.chunk_x + area_.chunks && chunk_z >= area_.chunk_z &&
           chunk_z < area_.chunk_z + area_.chunks);
    if (world.quick()) area_.begin_chunk(world, sampler_, chunk_x, chunk_z, beard_);
}

namespace {

// The marks of a chunk (ProtoChunk.markPosForPostProcessing) while its blocks are gone through by cells: vanilla goes through
// them column by column - along x, then z -, each from the top down, and that is the order a section's marks are in.
class Marks {
  public:
    explicit Marks(u32 sections) : sections_(sections) { std::fill_n(any_, sections, false); }
    void add(i32 x, i32 up, i32 z) {
        const u32 section = static_cast<u32>(up) >> 4;
        if (!any_[section]) {
            any_[section] = true;
            std::fill_n(bits_[section], 64, u64{0});
        }
        const u32 at = static_cast<u32>(z << 8 | x << 4 | (15 - (up & 15)));
        bits_[section][at >> 6] |= u64{1} << (at & 63);
    }
    void write(Terrain& terrain) const {
        for (u32 section = 0; section < sections_; ++section) {
            if (!any_[section]) continue;
            for (u32 w = 0; w < 64; ++w)
                for (u64 m = bits_[section][w]; m; m &= m - 1) {
                    const u32 at = w * 64 + static_cast<u32>(std::countr_zero(m));
                    terrain.post_process[section].push_back(
                        static_cast<u16>((at >> 4 & 15) | (15 - (at & 15)) << 4 | (at >> 8) << 8));
                }
        }
    }

  private:
    const u32 sections_;
    bool any_[world::kMostSections];
    u64 bits_[world::kMostSections][64];  // (of those that have any: the others are not touched)
};

// Heightmap's WORLD_SURFACE_WG and OCEAN_FLOOR_WG of a chunk that doFill has filled: the first free block over whatever
// is no air, and over the terrain's own. (Of what there is by then - that block, the sea, lava, air - these are the ones that
// count.)
void find_surfaces(Terrain& t, u16 stone, i32 top) {
    u16 open[16], floorless[16];  // the columns still looked for, by row
    std::fill_n(open, 16, u16{0xFFFF});
    std::fill_n(floorless, 16, u16{0xFFFF});
    const __m256i air = _mm256_setzero_si256(), ground = _mm256_set1_epi16(static_cast<i16>(stone));
    const auto columns = [](__m256i same) {
        return static_cast<u32>(
            _mm_movemask_epi8(_mm_packs_epi16(_mm256_castsi256_si128(same), _mm256_extracti128_si256(same, 1))));
    };
    u32 rows = 0xFFFF;
    for (i32 up = top - 1; up >= 0 && rows; --up)
        for (u32 left = rows; left; left &= left - 1) {
            const u32 z = static_cast<u32>(std::countr_zero(left));
            const __m256i row =
                _mm256_loadu_si256(reinterpret_cast<const __m256i*>(&t.blocks[static_cast<usize>(up) << 8 | z << 4]));
            for (u32 m = ~columns(_mm256_cmpeq_epi16(row, air)) & open[z]; m; m &= m - 1)
                t.world_surface_wg[static_cast<u32>(std::countr_zero(m)) + z * 16] = t.min_y + up + 1;
            const u32 found = columns(_mm256_cmpeq_epi16(row, ground)) & floorless[z];
            for (u32 m = found; m; m &= m - 1)
                t.ocean_floor_wg[static_cast<u32>(std::countr_zero(m)) + z * 16] = t.min_y + up + 1;
            open[z] = static_cast<u16>(open[z] & columns(_mm256_cmpeq_epi16(row, air)));
            floorless[z] = static_cast<u16>(floorless[z] & ~found);
            if (!(open[z] | floorless[z])) rows &= ~(1u << z);
        }
}

}  // namespace

void TerrainArea::begin_chunk(const NoiseWorld& world, Sampler& sampler, i32 x, i32 z, const Beard* beard) {
    const CellPlans& plans = world.cells();
    const i32 xz = plans.cell_xz, ys = plans.cell_y, across = 16 / xz, min_x = x * 16, min_z = z * 16;
    // Where a structure bends the ground, the density is more than its cells' corners say: what is added there, of the layers
    // of cells it is added in, and in which cells that can be anything.
    thread_local std::vector<Beard::Part> parts;
    if (beard) beard->parts({min_x, world.min_y(), min_z, min_x + 15, world.min_y() + world.height() - 1, min_z + 15}, parts);
    for (Slab& s : slabs) {
        const i32 min_y = s.corners.min_y(), count = s.corners.corners() - 1;
        i32 lowest = count, highest = -1;
        std::fill(std::begin(s.beard.reached), std::end(s.beard.reached), u64{0});
        for (usize i = 0; beard && i < parts.size(); ++i) {
            const Box& reach = parts[i].reach;
            const i32 from = std::max(floor_div(reach.y0 - min_y, ys), 0);
            const i32 to = std::min(floor_div(reach.y1 - min_y, ys), count - 1);
            if (from > to) continue;
            lowest = std::min(lowest, from);
            highest = std::max(highest, to);
            const u64 reached = ((u64{2} << to) - 1) & ~((u64{1} << from) - 1);
            for (i32 c = 0; c < across * across; ++c) {
                const i32 x0 = min_x + c % across * xz, z0 = min_z + c / across * xz;
                if (reach.intersects(x0, z0, x0 + xz - 1, z0 + xz - 1)) s.beard.reached[c] |= reached;
            }
        }
        if (highest >= lowest) {
            const i32 high = (highest - lowest + 1) * ys;
            s.added.assign(static_cast<usize>(high) * 256 + 8, 0.0f);
            float* bend = s.added.data();
            while (reinterpret_cast<uintptr_t>(bend) % 32 != 0) ++bend;
            beard->add_parts(parts, min_x, min_y + lowest * ys, min_z, high, bend);
            s.beard.first = lowest, s.beard.added = bend;
        }
        s.corners.begin_chunk(sampler, x, z, beard != nullptr);
        s.cells.begin(plans, s.corners, sampler, world.min_y(), x, z, highest >= lowest ? &s.beard : nullptr);
    }
}

namespace {

// fill_from_noise, of one piece of the chunk's columns. `top`: the first layer over everything that is no air.
void fill_slab(NoiseChunk& chunk, ChunkCells& cells, Terrain& terrain, Marks& marks, i32& top) {
    const NoiseWorld& world = chunk.world();
    const CellPlans& plans = world.cells();
    const Volume& v = chunk.volume();
    Aquifer& aquifer = chunk.aquifer();
    const i32 xz = plans.cell_xz, ys = plans.cell_y, layer = xz * xz, skips_above = aquifer.skips_above();
    const u16 stone = world.default_block();
    const i32 count = cells.cells(), across = cells.across(), shift_xz = std::countr_zero(static_cast<u32>(xz));
    const i32 min_y = cells.min_y();

    // Which side of nothing each cell lies on - an open one has to be known for what it is only where aquifers ask.
    u64 every[ChunkCells::kMostColumns];
    std::fill_n(every, cells.columns(), (u64{1} << count) - 1);
    ChunkCells::Bounds bounds[ChunkCells::kMostColumns];
    const i32 open_from = skips_above < min_y ? 0 : std::min((skips_above - min_y) / ys + 1, count);
    cells.sides(plans.density, every, open_from, bounds);

    for (i32 c = 0; c < cells.columns(); ++c) {
        const i32 x0 = c % across * xz, z0 = c / across * xz;
        for (i32 cell = count - 1; cell >= 0; --cell) {
            const i32 y0 = min_y + cell * ys;
            u16* const blocks = &terrain.blocks[static_cast<usize>(y0 - terrain.min_y) << 8 | static_cast<usize>(z0 << 4 | x0)];
            const auto fill_layer = [&](i32 y, u16 state) {
                for (i32 z = 0; z < xz; ++z) std::fill_n(blocks + (y << 8 | z << 4), xz, state);
                top = std::max(top, y0 + y + 1 - terrain.min_y);
            };
            const float least = bounds[c].least[cell], most = bounds[c].most[cell];
            if (least > ChunkCells::kPlain) {
                for (i32 y = 0; y < ys; ++y) fill_layer(y, stone);
                continue;
            }
            if (cell >= open_from && most < -ChunkCells::kPlain) {
                for (i32 y = 0; y < ys; ++y)
                    if (const u16 state = aquifer.open_above(y0 + y); state != world::kAir) fill_layer(y, state);
                continue;
            }
            // How dense each block is - which of a cell that is open throughout only a wall between two waters asks for.
            const bool all_open = most < -ChunkCells::kPlain;
            const float* density = all_open ? nullptr : cells.values(plans.density, c, cell);
            for (i32 y = ys - 1; y >= 0; --y) {
                for (i32 at = 0; at < layer; at += 4) {  // four blocks of a row
                    const i32 x = x0 + (at & (xz - 1)), z = at >> shift_xz;
                    u16* const row =
                        &terrain.blocks[static_cast<usize>(y0 + y - terrain.min_y) << 8 | static_cast<usize>((z0 + z) << 4 | x)];
                    __m128 places = _mm_castsi128_ps(_mm_set1_epi32(-1));
                    if (!all_open) places = _mm_cmpngt_ps(_mm_load_ps(density + y * layer + at), _mm_setzero_ps());
                    u32 open = static_cast<u32>(_mm_movemask_ps(places));
                    if (open != 15) top = std::max(top, y0 + y + 1 - terrain.min_y);
                    const u32 fluid = open == 0 ? stone : aquifer.open_row(v.min_x + x, y0 + y, v.min_z + z0 + z, 4);
                    if (LIKELY(fluid != Aquifer::kMixed)) {
                        const __m128i holds = _mm_castps_si128(places);
                        const __m128i states =
                            _mm_blendv_epi8(_mm_set1_epi16(static_cast<i16>(stone)), _mm_set1_epi16(static_cast<i16>(fluid)),
                                            _mm_packs_epi32(holds, holds));
                        _mm_storel_epi64(reinterpret_cast<__m128i*>(row), states);
                        if (fluid != world::kAir) top = std::max(top, y0 + y + 1 - terrain.min_y);
                        continue;
                    }
                    if (!density) density = cells.values(plans.density, c, cell);
                    for (u32 i = 0; i < 4; ++i) {
                        u16 state = stone;
                        if (open >> i & 1) {
                            const i32 bx = x + static_cast<i32>(i);
                            const u32 substance =
                                aquifer.compute_substance(v.min_x + bx, y0 + y, v.min_z + z0 + z,
                                                          static_cast<double>(density[y * layer + at + static_cast<i32>(i)]));
                            if (substance != Aquifer::kSolid) state = static_cast<u16>(substance);
                            if (aquifer.should_schedule_fluid_update() && (world::flags_of(state) & world::state::kHasFluid))
                                marks.add(bx, y0 + y - terrain.min_y, z0 + z);
                        }
                        row[i] = state;
                        if (state != world::kAir) top = std::max(top, y0 + y + 1 - terrain.min_y);
                    }
                }
            }
        }
    }
}

}  // namespace

void fill_from_noise(NoiseChunk& chunk, Terrain& terrain) {
    const NoiseWorld& world = chunk.world();
    if (UNLIKELY(!world.quick())) return fill_from_every_density(chunk, terrain);
    Marks marks(terrain.sections);
    i32 top = 0;
    std::vector<TerrainArea::Slab>& slabs = chunk.area().slabs;
    for (usize i = slabs.size(); i-- > 0;) fill_slab(chunk, slabs[i].cells, terrain, marks, top);
    marks.write(terrain);
    find_surfaces(terrain, world.default_block(), top);
}

void fill_from_every_density(NoiseChunk& chunk, Terrain& terrain) {
    const Volume& v = chunk.volume();
    Sampler& sampler = chunk.sampler();
    Aquifer& aquifer = chunk.aquifer();
    Scratch& scratch = sampler.scratch();
    const Scratch::Mark mark = scratch.mark();
    float* density = scratch.take(v.size());
    sampler.volume(chunk.world().preset().final_density, density, v);
    const u16 default_block = chunk.world().default_block();
    // Column by column, from the top down - the order the aquifer is asked in, which is the
    // order its cells and the context's caches come to hold what they hold.
    for (i32 z = 0; z < v.size_z; ++z) {
        const i32 block_z = v.block_z(z);
        for (i32 x = 0; x < v.size_x; ++x) {
            const i32 block_x = v.block_x(x);
            for (i32 y = v.size_y - 1; y >= 0; --y) {
                const i32 block_y = v.block_y(y);
                const u32 substance =
                    aquifer.compute_substance(block_x, block_y, block_z, static_cast<double>(density[v.index(x, y, z)]));
                const u16 state = substance == Aquifer::kSolid ? default_block : static_cast<u16>(substance);
                if (state == world::kAir) continue;
                terrain.set_block(x, block_y, z, state);
                if (aquifer.should_schedule_fluid_update() && (world::flags_of(state) & world::state::kHasFluid))
                    terrain.mark_post_process(x, block_y, z);
            }
        }
    }
    scratch.release(mark);
}

namespace {

// iterateNoiseColumn: `block(y, state)` for every block from the top down, until it says to stop.
template <class F>
void iterate_every_density(const NoiseWorld& world, Sampler& sampler, i32 x, i32 z, F&& block) {
    if (world.height() <= 0) return;
    sampler.reset();
    const Volume v{1, world.height(), 1, x, world.min_y(), z};
    thread_local AquiferCells cells;
    cells.begin(world, v);
    Aquifer aquifer(sampler, world, v, cells);
    Scratch& scratch = sampler.scratch();
    const Scratch::Mark mark = scratch.mark();
    float* density = scratch.take(v.size());
    sampler.volume(world.preset().final_density, density, v);
    for (i32 y = v.size_y - 1; y >= 0; --y) {
        const i32 block_y = v.block_y(y);
        const u32 substance = aquifer.compute_substance(x, block_y, z, static_cast<double>(density[y]));
        if (block(block_y, substance == Aquifer::kSolid ? world.default_block() : static_cast<u16>(substance))) break;
    }
    scratch.release(mark);
}

// ...by the cells of the chunk the column stands in (fill_from_noise), from the top as far down as it is asked for: whoever wants
// to know how high the ground is hears of it before anything under the ground has been worked out. The chunk asked about last is
// kept - a village asks for a column under each of its houses.
template <class F>
void iterate_column(const NoiseWorld& world, Sampler& sampler, i32 x, i32 z, F&& block) {
    if (UNLIKELY(!world.quick())) return iterate_every_density(world, sampler, x, z, block);
    const CellPlans& plans = world.cells();
    struct Standing {
        u64 world = 0;  // NoiseWorld::number
        TerrainArea area;
    };
    thread_local std::unique_ptr<Standing> standing;
    if (!standing) standing = std::make_unique<Standing>();
    Standing& s = *standing;
    const i32 cx = x >> 4, cz = z >> 4;
    if (s.world != world.number() || s.area.chunk_x != cx || s.area.chunk_z != cz) {
        s.world = world.number();
        s.area.begin(world, sampler, cx, cz, 1);
    }
    for (TerrainArea::Slab& slab : s.area.slabs) slab.corners.use(sampler);
    s.area.begin_chunk(world, sampler, cx, cz, nullptr);
    Aquifer aquifer(sampler, world, Volume{1, world.height(), 1, x, world.min_y(), z}, s.area.aquifers);
    const i32 xz = plans.cell_xz, ys = plans.cell_y, column = (x & 15) / xz + (z & 15) / xz * (16 / xz);
    const i32 in_layer = (z & (xz - 1)) * xz + (x & (xz - 1));
    ChunkCells::Bounds bounds[ChunkCells::kMostColumns];
    for (usize i = s.area.slabs.size(); i-- > 0;) {
        ChunkCells& cells = s.area.slabs[i].cells;
        const i32 min_y = cells.min_y(), open_from = aquifer.skips_above() < min_y ? 0 : (aquifer.skips_above() - min_y) / ys + 1;
        // (As many as are worked out at once.)
        for (i32 end = cells.cells(), first; end > 0; end = first) {
            first = (end - 1) & ~7;
            u64 need[ChunkCells::kMostColumns] = {};
            need[column] = ((u64{1} << (end - first)) - 1) << first;
            cells.sides(plans.density, need, open_from, bounds);
            for (i32 cell = end - 1; cell >= first; --cell) {
                const i32 y0 = min_y + cell * ys;
                const bool solid = bounds[column].least[cell] > ChunkCells::kPlain;
                const bool open = cell >= open_from && bounds[column].most[cell] < -ChunkCells::kPlain;
                const float* const density = solid || open ? nullptr : cells.values(plans.density, column, cell);
                for (i32 y = ys - 1; y >= 0; --y) {
                    u16 state = world.default_block();
                    if (open) {
                        state = aquifer.open_above(y0 + y);
                    } else if (!solid) {
                        const u32 substance =
                            aquifer.compute_substance(x, y0 + y, z, static_cast<double>(density[y * xz * xz + in_layer]));
                        if (substance != Aquifer::kSolid) state = static_cast<u16>(substance);
                    }
                    if (block(y0 + y, state)) return;
                }
            }
        }
    }
}

}  // namespace

i32 base_height(const NoiseWorld& world, Sampler& sampler, i32 x, i32 z, u8 heightmap) {
    // (ChunkGenerator.getBaseHeight: "orElse(heightAccessor.getMinY())" - the dimension's.)
    i32 height = world.level_min_y();
    iterate_column(world, sampler, x, z, [&](i32 y, u16 state) {
        if (!(wg::kHeightmaps[state] & heightmap)) return false;
        height = y + 1;
        return true;
    });
    return height;
}

void base_column(const NoiseWorld& world, Sampler& sampler, i32 x, i32 z, u16* out) {
    iterate_column(world, sampler, x, z, [&](i32 y, u16 state) {
        out[y - world.min_y()] = state;
        return false;
    });
}

}  // namespace worldgen
