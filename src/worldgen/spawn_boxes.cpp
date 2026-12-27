// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/spawn_boxes.hpp"

#include "base/live.hpp"

#include <algorithm>

#include PROTO_GEN_WORLDGEN_STRUCTURES_HPP

namespace worldgen {

namespace st = proto::gen::worldgen::structure;

namespace {

// Whether everything in `b` is in `a`, a box of the same kind.
bool holds(const world::StructureBox& a, const world::StructureBox& b) {
    return a.whole == b.whole && (a.x & 15) <= (b.x & 15) && a.x >> 4 >= b.x >> 4 && (a.z & 15) <= (b.z & 15) &&
           a.z >> 4 >= b.z >> 4 && a.y0 <= b.y0 && a.y1 >= b.y1;
}

void keep(u32 structure, bool whole, const Box& box, i32 cx, i32 cz, std::vector<world::StructureBox>& out) {
    const i32 x = cx * 16, z = cz * 16;
    if (!box.intersects(x, z, x + 15, z + 15)) return;
    const auto within = [](i32 first, i32 last, i32 from) {
        return static_cast<u8>((std::max(first, from) - from) | (std::min(last, from + 15) - from) << 4);
    };
    const auto height = [](i32 y) { return static_cast<i16>(std::clamp<i32>(y, INT16_MIN, INT16_MAX)); };
    const world::StructureBox made{static_cast<u8>(structure), static_cast<u8>(whole), within(box.x0, box.x1, x),
                                   within(box.z0, box.z1, z),  height(box.y0),         height(box.y1)};
    // (The rooms of a trial chamber stand in one another: of a dozen boxes in a chunk half say nothing new.)
    auto first = out.end();
    while (first != out.begin() && (first - 1)->structure == made.structure) --first;
    if (std::any_of(first, out.end(), [&](const world::StructureBox& b) { return holds(b, made); })) return;
    out.erase(std::remove_if(first, out.end(), [&](const world::StructureBox& b) { return holds(made, b); }), out.end());
    out.push_back(made);
}

}  // namespace

LIVE_TABLE constinit const std::vector<u64>* structures_asked = nullptr;

namespace {
u8 boxes_wanted(u32 structure) {
    const bool asked = UNLIKELY(structures_asked != nullptr) && structure < structures_asked->size() * 64 &&
                       ((*structures_asked)[structure >> 6] >> (structure & 63) & 1) != 0;
    return static_cast<u8>(st::kSpawnBoxes[structure] | (asked ? st::kAskedPieces : 0));
}
}  // namespace

bool keeps_spawn_boxes(u32 structure) { return structure < st::kStructureCount && boxes_wanted(structure) != 0; }
bool says_what_spawns(u32 structure) {
    return structure < st::kStructureCount && (st::kSpawnBoxes[structure] & (st::kSpawnPieces | st::kSpawnWhole)) != 0;
}

Box box_around(u32 structure, std::span<const Box> pieces) {
    // PiecesContainer.calculateBoundingBox, Structure.adjustBoundingBox
    Box around = pieces[0];
    for (const Box& piece : pieces) around.take_in(piece);
    return st::kStructures[structure].adaptation == st::Adaptation::kNone ? around : around.inflated(12);
}

void add_spawn_boxes(u32 structure, std::span<const Box> pieces, const Box& whole, i32 cx, i32 cz,
                     std::vector<world::StructureBox>& out) {
    const u8 kinds = boxes_wanted(structure);
    if (kinds & (st::kSpawnPieces | st::kAskedPieces))
        for (const Box& piece : pieces) keep(structure, false, piece, cx, cz, out);
    if (kinds & st::kSpawnWhole) keep(structure, true, whole, cx, cz, out);
}

void spawn_boxes(const References& starts, std::span<const world::GenNote> notes, i32 cx, i32 cz,
                 std::vector<world::StructureBox>& out, bool made) {
    out.clear();
    std::vector<Box> boxes;
    for (const References::Of& of : starts.list) {
        const Start& start = *of.start;
        if (!keeps_spawn_boxes(start.structure)) continue;
        boxes.clear();
        const Piece* const pieces = pieces_of(start, of.base);
        for (u32 i = 0; i < start.pieces; ++i) {
            bool there = false;
            const Box box = standing(start, pieces[i], i, notes, there);
            // (One that found no ground stands where it was planned. But of a chunk that is there already nobody knows where such
            // a piece has come to: it has none rather than a wrong one.)
            if (there || made) boxes.push_back(box);
        }
        if (boxes.empty()) continue;
        add_spawn_boxes(start.structure, boxes, start.box, cx, cz, out);
    }
}

// (SwampHutPiece.postProcess: "generateBox(level, chunkBB, 1, 1, 1, 5, 1, 7, SPRUCE_PLANKS, ...)" - of its box a block less on
// every side, and a layer over its bottom. The roof is of planks as well, and further up.)
i32 hut_height(const world::Chunk& c, i32 min_y, const Box& box) {
    if (box.x0 >> 4 != c.x || box.x1 >> 4 != c.x || box.z0 >> 4 != c.z || box.z1 >> 4 != c.z) return kNoFloor;
    const i32 floor = (box.x1 - box.x0 - 1) * (box.z1 - box.z0 - 1);
    for (u32 y = 0; y < c.sections_count * 16u; ++y) {
        i32 planks = 0;
        for (i32 z = box.z0 + 1; z < box.z1; ++z)
            for (i32 x = box.x0 + 1; x < box.x1; ++x)
                planks += c.sections[y >> 4].get((y & 15) << 8 | static_cast<u32>(z & 15) << 4 | static_cast<u32>(x & 15)) ==
                          st::ps::kSprucePlanks;
        if (planks * 2 > floor) return min_y + static_cast<i32>(y) - 1;
    }
    return kNoFloor;
}

}  // namespace worldgen
