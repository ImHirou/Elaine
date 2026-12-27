// SPDX-License-Identifier: GPL-3.0-or-later
// What `/place` and a jigsaw block ask of world generation (server/commands/place.cpp, server/structures.cpp): a structure that
// starts where somebody wants it, a jigsaw's pieces from a place of one's own choosing. (The names of what may be placed:
// worldgen/names.hpp.)
//
// None of it places anything by itself: a start is placed chunk by chunk by place_start (worldgen/pieces.hpp), a jigsaw's part by
// place_jigsaw_part, a feature by Decorator::place_feature - each in a Region that is lent the live world's chunks
// (server/blocks/trees.cpp).
#pragma once

#include <string_view>
#include <vector>

#include "worldgen/names.hpp"
#include "worldgen/pieces.hpp"

namespace worldgen {

// The world a structure is asked to stand in: whose seed, whose heights - and, where no noise made it, what it stands on and its
// one biome.
struct PlaceWorld {
    const NoiseWorld& world;
    const Ground* ground = nullptr;
    u16 biome = 0;
};

// Structure.generate, where any biome will do: the start the structure has in that chunk.
struct OwnStart {
    std::vector<u8> bytes;  // a square of starts that holds the one
    References::Of start{};
    Box box{};  // StructureStart.getBoundingBox
};
bool start_anywhere(const PlaceWorld& in, u32 structure, i32 cx, i32 cz, OwnStart& out);
// Whether that may read templates of data packs, which are unpacked when they are first needed: up to a second of them. (Who
// stands in a tick has a worker make a start first, any will do: it comes to most of what another comes to.)
bool starts_of_templates(u32 structure);

// JigsawPlacement.generateJigsaw: the pieces it comes to from the pool, set so that the jigsaw named `target` of the first lies
// at `at`. False: it has none of that name, or the pool gives nothing.
struct JigsawPart {
    u32 element;
    Pos at;
    u32 rotation;
    Box box;
};
bool jigsaw_parts(const PlaceWorld& in, u32 pool, std::string_view target, i32 max_depth, Pos at, std::vector<JigsawPart>& out);
// PoolElementStructurePiece.place, of the part that lies in the chunk the region has begun. (Vanilla places it in one go,
// wherever it reaches: "BoundingBox.infinite()". Here a chunk after the other, as it is placed where a structure generates - what
// differs is whether water runs into a block over the border of two of its chunks.) `keep_jigsaws`: what the button of a jigsaw
// block's screen asks for - its jigsaws stay, and have not become what they name.
void place_jigsaw_part(Region& region, FeatureWork& work, FeatureRandom& random, const JigsawPart& part, Pos reference,
                       bool keep_jigsaws = false);

}  // namespace worldgen
