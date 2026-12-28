// SPDX-License-Identifier: GPL-3.0-or-later
// The caves and canyons of the carvers: net.minecraft.world.level.levelgen.carver of the 26.3 jar
// and NoiseBasedChunkGenerator.generateCarvers, the last step of the `terrain` status.
//
// A carver begins in a chunk, by chance, and digs from there for up to seven chunks: a room, and
// tunnels that turn as they go and split once. So a chunk asks every chunk within eight of it
// what begins there and follows each tunnel, by the numbers of that chunk's own random source, to
// see where it passes through. What a carver does to the chunk
// is only to mark blocks (CarvingMask); when all have run the marked blocks are given to the
// aquifer, top down in each run of them, which makes them air, water or lava - or leaves them.
// Where grass goes, the dirt under it becomes what the material rule says the top of a column is.
//
// Which carvers begin in a chunk is said by the biome of its corner (worldgen/biomes.hpp: carvers_of). Every biome of a preset of
// the jar's has the same, and then nobody asks which one it is.
#pragma once

#include <algorithm>
#include <span>
#include <vector>

#include "world/bits.hpp"
#include "worldgen/climate.hpp"
#include "worldgen/terrain.hpp"

namespace worldgen {

// CarvingMask: a bit a block of the chunk, by column (x, then z) and up each from the bottom.
struct CarvingMask {
    // What the world generates (WorldGenerationContext.getMinGenY, getGenDepth), less the lowest
    // layer, which is never carved - nor are the seven under the top (protectedBlocksOnTop, of a
    // chunk that is not being upgraded).
    i32 min_y = 0, max_y = 0, column = 0, bits = 0;
    u64 words[(256 * (static_cast<i32>(world::kMostSections) * 16 - 8) + 63) / 64];  // (of a lower world the first `bits`)

    // Empty, for a chunk of `world`.
    void begin(const NoiseWorld& world);
    bool empty() const;
    void carve(i32 x, i32 y, i32 z) {
        const u32 i = static_cast<u32>((y - min_y) + (z + (x << 4)) * column);
        words[i >> 6] |= 1ull << (i & 63);
    }
    // ...the blocks from (x, y, z) up that `run` has a bit of, the lowest its first.
    void carve_run(i32 x, i32 y, i32 z, u64 run) {
        const u32 i = static_cast<u32>((y - min_y) + (z + (x << 4)) * column);
        words[i >> 6] |= run << (i & 63);
        if ((i & 63) && run >> (64 - (i & 63))) words[(i >> 6) + 1] |= run >> (64 - (i & 63));
    }
};

// Where the carvers dig that can come to a square of chunks. The way a tunnel goes is its own - by the numbers of the chunk it
// begins in - whichever chunk asks: followed once, for all the chunks of the square, what is left for each is to look which of
// it is in reach. (A chunk that stands alone follows those of 289 chunks; the sixteen of a square share those of 400.)
// Unless it begins with a gaussian, as some of data packs' do: the second number of a pair is left for the next that asks, and
// whether anybody has asked before is another matter for each chunk. Then it is followed once for every number that chunks of the
// square come to it with.
class CarverArea {
  public:
    static constexpr i32 kMostChunks = 4;  // a side

    // The chunks (chunk_x, chunk_z) .. `chunks` a side. `uncached`: a context of the world without caches, by which the biomes
    // are asked for where it matters.
    void begin(const NoiseWorld& world, Sampler& uncached, i32 chunk_x, i32 chunk_z, i32 chunks);
    // What is dug of one of them, added to its mask.
    void mark(i32 chunk_x, i32 chunk_z, CarvingMask& mask) const;

    // What the carvers of a biome may take of a chunk where every chunk around is of it: nanoseconds, as Budget reckons them
    // (worldgen/budget.hpp), and how many bytes of what they dig a square of sixteen has to keep. (Every cave that begins within
    // eight chunks is followed; how much of it comes upon a chunk is said by how wide it is, and a pack's may be wider than all
    // of them.)
    struct Digging {
        u64 nanoseconds, bytes;
    };
    static Digging digging(u32 biome, const proto::gen::worldgen::Preset& preset);

  private:
    static constexpr i32 kReach = 8;  // the chunks around a chunk whose carvers it asks
    static constexpr u32 kNoWidths = ~0u;

    class Recorder;
    // An ellipsoid, and at which step of its tunnel.
    struct Dig {
        double x, y, z, horizontal_radius, vertical_radius;
        i32 step;
    };
    // What an ellipsoid is cut by: a cave's floor, or how wide a canyon is at each height (widths_, from the mask's lowest up).
    struct Shape {
        double floor_level;
        u32 widths;
    };
    // The columns of blocks something goes through.
    struct Reach {
        i32 min_x, min_z, max_x, max_z;
        bool meets(i32 x0, i32 z0, i32 size) const {
            return max_x >= x0 && min_x < x0 + size && max_z >= z0 && min_z < z0 + size;
        }
        void take_in(const Reach& o) {
            min_x = std::min(min_x, o.min_x), min_z = std::min(min_z, o.min_z);
            max_x = std::max(max_x, o.max_x), max_z = std::max(max_z, o.max_z);
        }
    };
    static constexpr Reach kNowhere{INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN};
    // A tunnel: what it digs (digs_), and behind it in tunnels_ those it splits into, up to `next`.
    struct Tunnel {
        u32 first, count, next;
        i32 total;  // its steps
        float thickness;
        Shape shape;
        Reach reach;     // of all of it, and of those it splits into
        u32 chunks = 0;  // of the square, that have it: bits as of asking()
    };
    // WorldCarver.canReach, of the way to the middle of a chunk, squared: whether a tunnel with so many steps left can still
    // come there. The first step that cannot is a tunnel's last, for that chunk.
    static bool reaches(double xx, double zz, i32 step, i32 total, float thickness) {
        const double remaining = static_cast<double>(total - step);
        const double rr = static_cast<double>(thickness + 2.0f + 16.0f);
        return xx + zz - remaining * remaining <= rr * rr;
    }

    // The chunks of the square that ask one for what begins in it: a bit each, x + z * kMostChunks.
    u32 asking(i32 source_x, i32 source_z) const;

    // The carvers of the biome at a chunk's corner. (Of two that are exactly as near vanilla has the one its thread found last;
    // here it is the one that a search from nowhere finds, whoever asks.)
    std::span<const u16> carvers_at(const NoiseWorld& world, Sampler& uncached, i32 chunk_x, i32 chunk_z);

    i32 chunk_x_ = 0, chunk_z_ = 0, chunks_ = 0;
    i32 min_y_ = 0, max_y_ = 0;  // of what can be carved
    std::vector<Dig> digs_;
    std::vector<Tunnel> tunnels_;
    std::vector<double> widths_;
    // Biomes that were asked for, by where their chunk is: of the four hundred of a square its neighbour has asked for most.
    struct Source {
        i32 x = 0, z = 0;
        i32 biome = -1;
    };
    static constexpr i32 kSources = 64;  // a side
    std::vector<Source> sources_;
    u64 sources_of_ = 0;  // NoiseWorld::number
};

// What the carvers that begin in the chunks around (chunk_x, chunk_z) mark in it, by itself.
void mark_carved(const NoiseWorld& world, Sampler& uncached, i32 chunk_x, i32 chunk_z, CarvingMask& mask);

// NoiseBasedChunkGenerator.applyCarvingMask
void apply_carving_mask(const NoiseWorld& world, NoiseChunk& chunk, CarverBiomes& biomes, const CarvingMask& mask,
                        Terrain& terrain);

// generateCarvers: both. `mask` is the caller's to keep between chunks, `area` one the chunk is in.
inline void carve(const NoiseWorld& world, NoiseChunk& chunk, const CarverArea& area, CarverBiomes& biomes, CarvingMask& mask,
                  Terrain& terrain) {
    mask.begin(world);
    area.mark(terrain.chunk_x, terrain.chunk_z, mask);
    if (!mask.empty()) apply_carving_mask(world, chunk, biomes, mask, terrain);
}
// ...of a chunk by itself.
inline void carve(const NoiseWorld& world, NoiseChunk& chunk, CarverBiomes& biomes, CarvingMask& mask, Terrain& terrain) {
    mark_carved(world, biomes.climate, terrain.chunk_x, terrain.chunk_z, mask);
    if (!mask.empty()) apply_carving_mask(world, chunk, biomes, mask, terrain);
}

}  // namespace worldgen
