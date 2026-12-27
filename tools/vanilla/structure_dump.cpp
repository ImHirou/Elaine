// SPDX-License-Identifier: GPL-3.0-or-later
// structure_dump: what src/worldgen says of a world's structures, asked without a server - for
// tools/vanilla/structure_probe.py, which holds it against what a vanilla server's flight
// recording and its saved chunks say.
//
//   structure_dump ported               the structures src/worldgen makes, a name a line
//   structure_dump attempts <seed> [ported]
//                                       chunks on stdin, a line each: "x z flags" - the chunk, and
//                                       how each attempt at a structure ended there on the server,
//                                       in its order ("1" a start, "0" none; "-": none was tried).
//                                       Prints "x z name name ...": what src/worldgen tries in
//                                       that chunk, told the same of each attempt
//                                       (ChunkGenerator.createStructures). An attempt the server
//                                       did not make is printed with a "?" and taken for one that failed.
//   structure_dump locate <seed> <x> <y> <z> <name|#tag>...
//                                       the nearest of each from that block, a line each: "name x y z
//                                       structure", or "name -" (ChunkGenerator.findNearestMapStructure;
//                                       the world has the ported structures)
//
//   structure_dump sites <seed> <n> [name]...
//                                       where each of those structures (none named: all that packs have) starts, the n nearest to
//                                       the origin: "name x z", chunks
//   ... --pack <folder or archive>      with that data pack on (any number of them, anywhere): what follows is asked of the world
//                                       that a server with it makes, and `ported` names what the packs have as well
//
// Every structure counts as one the world has - the server's world is one without a data pack -
// or, with `ported`, the ones src/worldgen makes: a world whose data pack gave the others no biome.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>

#include "item/components.hpp"
#include "packs_of.hpp"
#include "world/gen_chunk.hpp"
#include "worldgen/density.hpp"
#include "worldgen/generator.hpp"
#include "worldgen/starts.hpp"
#include "worldgen/structure.hpp"

#include PROTO_GEN_WORLDGEN_STRUCTURES_HPP

using namespace worldgen;
namespace st = proto::gen::worldgen::structure;

namespace {

// The probes know what is vanilla's by its path alone.
std::string_view path_of(std::string_view id) { return id.starts_with("minecraft:") ? id.substr(10) : id; }

int attempts(i64 seed, bool ported) {
    const NoiseWorld world(seed);
    const StructurePlacements placements(world, ported ? with_those_of_packs(ported_structures()) : base::Bits(~u64{0}),
                                         server::kDimensions[server::kOverworldDimension].flat);
    RingSearch search(world.noises());
    struct Told {
        const char* next;
        std::string tried;
    };
    char flags[256];
    for (int x, z; std::scanf("%d %d %255s", &x, &z, flags) == 3;) {
        Told told{flags[0] == '-' ? "" : flags, {}};
        create_structures(
            placements, seed, x, z, search,
            [](void* ctx, u32 structure) {
                Told& t = *static_cast<Told*>(ctx);
                t.tried += ' ';
                t.tried += path_of(st::kStructures[structure].name);
                if (*t.next == 0) {
                    t.tried += '?';
                    return false;
                }
                return *t.next++ == '1';
            },
            [](void*, u32) { return false; }, &told);
        std::printf("%d %d%s\n", x, z, told.tried.c_str());
    }
    return 0;
}

// The squares of chunks around the origin, ring by ring, until each has its n.
int sites(i64 seed, const base::Bits& ours, int argc, char** argv) {
    const int want = std::atoi(argv[0]);
    std::map<u32, int> left;
    for (int i = 1; i < argc; ++i) {
        const u32 structure = find_structure(argv[i]);
        if (structure == ~0u) return 2;
        left[structure] = want;
    }
    if (left.empty())
        for (u32 i = std::size(st::jar::kStructures); i < structure_count(); ++i)
            if (st::kStructures[i].ported) left[i] = want;
    const auto made_by = server::generator_of(server::kDimensions[server::kOverworldDimension], seed, ours);
    NoiseGenerator& generator = *made_by;
    constexpr i32 kFarthest = 24;  // squares of sixteen chunks: six thousand blocks
    for (i32 ring = 0; ring <= kFarthest && !left.empty(); ++ring)
        for (i32 z = -ring; z <= ring; ++z)
            for (i32 x = -ring; x <= ring; ++x) {
                if (std::max(std::abs(x), std::abs(z)) != ring) continue;
                const std::unique_ptr<world::GenStarts> square(generator.make_starts(x, z));
                for (const Start& s : Starts(*square)) {
                    const auto it = left.find(s.structure);
                    if (it == left.end()) continue;
                    const std::string_view name = path_of(structure_name(s.structure));
                    std::printf("%.*s %d %d\n", static_cast<int>(name.size()), name.data(), s.cx, s.cz);
                    if (--it->second == 0) left.erase(it);
                }
            }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    item::Patches stacks;  // (a pack's loot tables make stacks as they are read)
    const item::ThreadPatches this_threads(stacks);
    const PacksOf packs(argc, argv);
    const base::Bits ours = worldgen::with_those_of_packs(ported_structures());
    if (argc == 2 && std::strcmp(argv[1], "ported") == 0) {
        for (u32 i = 0; i < structure_count(); ++i)
            if (const std::string_view name = path_of(structure_name(i)); ours.has(i) && st::kStructures[i].ported)
                std::printf("%.*s\n", static_cast<int>(name.size()), name.data());
        return 0;
    }
    if (argc >= 3 && std::strcmp(argv[1], "attempts") == 0)
        return attempts(std::strtoll(argv[2], nullptr, 10), argc > 3 && std::strcmp(argv[3], "ported") == 0);
    if (argc >= 7 && std::strcmp(argv[1], "locate") == 0) {
        const auto made_by =
            server::generator_of(server::kDimensions[server::kOverworldDimension], std::strtoll(argv[2], nullptr, 10), ours);
        NoiseGenerator& generator = *made_by;
        for (int i = 6; i < argc; ++i) {
            Search search;
            search.x = std::atoi(argv[3]), search.y = std::atoi(argv[4]), search.z = std::atoi(argv[5]);
            const std::string_view name = argv[i];
            if (name.starts_with('#')) {
                if (!structure_tag(name.substr(1), search.wanted)) return 2;
            } else if (const u32 structure = find_structure(name); structure != ~0u) {
                search.wanted.push_back(static_cast<u16>(structure));
            } else {
                return 2;
            }
            u32 steps = 0;
            for (; !search.done; ++steps) generator.locate(search);
            const std::string_view found = path_of(structure_name(search.structure));
            if (search.found)
                std::printf("%s %d %d %d %.*s (%u steps)\n", argv[i], search.at[0], search.at[1], search.at[2],
                            static_cast<int>(found.size()), found.data(), steps);
            else
                std::printf("%s - (%u steps)\n", argv[i], steps);
        }
        return 0;
    }
    if (argc >= 4 && std::strcmp(argv[1], "sites") == 0)
        return sites(std::strtoll(argv[2], nullptr, 10), ours, argc - 3, argv + 3);
    std::fprintf(stderr, "usage: %s attempts <seed> [ported]   (chunks on stdin: \"x z flags\")\n       %s ported\n", argv[0],
                 argv[0]);
    return 2;
}
