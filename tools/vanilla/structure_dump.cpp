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
// Every structure counts as one the world has - the server's world is one without a data pack -
// or, with `ported`, the ones src/worldgen makes: a world whose data pack gave the others no biome.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "worldgen/density.hpp"
#include "worldgen/generator.hpp"
#include "worldgen/structure.hpp"

#include PROTO_GEN_WORLDGEN_STRUCTURES_HPP

using namespace worldgen;
namespace st = proto::gen::worldgen::structure;

namespace {

// The probes know what is vanilla's by its path alone.
std::string_view path_of(std::string_view id) { return id.starts_with("minecraft:") ? id.substr(10) : id; }

int attempts(i64 seed, bool ported) {
    const NoiseWorld world(seed);
    const StructurePlacements placements(world, ported ? ported_structures() : (u64{1} << structure_count()) - 1);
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
            &told);
        std::printf("%d %d%s\n", x, z, told.tried.c_str());
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::strcmp(argv[1], "ported") == 0) {
        for (u32 i = 0; i < structure_count(); ++i)
            if (const std::string_view name = path_of(structure_name(i)); ported_structures() >> i & 1)
                std::printf("%.*s\n", static_cast<int>(name.size()), name.data());
        return 0;
    }
    if (argc >= 3 && std::strcmp(argv[1], "attempts") == 0)
        return attempts(std::strtoll(argv[2], nullptr, 10), argc > 3 && std::strcmp(argv[3], "ported") == 0);
    if (argc >= 7 && std::strcmp(argv[1], "locate") == 0) {
        NoiseGenerator generator(std::strtoll(argv[2], nullptr, 10), ported_structures());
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
    std::fprintf(stderr, "usage: %s attempts <seed> [ported]   (chunks on stdin: \"x z flags\")\n       %s ported\n", argv[0],
                 argv[0]);
    return 2;
}
