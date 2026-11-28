// SPDX-License-Identifier: GPL-3.0-or-later
// structure_dump: what src/worldgen says of a world's structures, asked without a server - for
// tools/vanilla/structure_probe.py, which holds it against what a vanilla server's flight
// recording and its saved chunks say.
//
//   structure_dump attempts <seed>      chunks on stdin, a line each: "x z flags" - the chunk, and
//                                       how each attempt at a structure ended there on the server,
//                                       in its order ("1" a start, "0" none; "-": none was tried).
//                                       Prints "x z name name ...": what src/worldgen tries in
//                                       that chunk, told the same of each attempt
//                                       (ChunkGenerator.createStructures). An attempt the server
//                                       did not make is printed with a "?" and taken for one that failed.
//
// Every structure counts as one the world has: the server's world is one without a data pack.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "worldgen/density.hpp"
#include "worldgen/structure.hpp"

#include PROTO_GEN_WORLDGEN_STRUCTURES_HPP

using namespace worldgen;
namespace st = proto::gen::worldgen::structure;

namespace {

int attempts(i64 seed) {
    const Overworld world(seed);
    const StructurePlacements placements(world, (u64{1} << st::kStructureCount) - 1);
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
                t.tried += st::kStructures[structure].name;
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
    if (argc == 3 && std::strcmp(argv[1], "attempts") == 0) return attempts(std::strtoll(argv[2], nullptr, 10));
    std::fprintf(stderr, "usage: %s attempts <seed>   (chunks on stdin: \"x z flags\")\n", argv[0]);
    return 2;
}
