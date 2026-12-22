// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/save/import_structures.hpp"

#include <algorithm>
#include <cstdlib>

#include "worldgen/spawn_boxes.hpp"
#include "worldgen/structure.hpp"

namespace server {

namespace {

// The structure a key of `References` or `starts` names, if chunks keep boxes of it; else ~0u.
u32 kept_structure(std::string_view key) {
    static constexpr std::string_view kSpace = "minecraft:";
    if (!key.starts_with(kSpace)) return ~0u;
    const u32 structure = worldgen::find_structure(key.substr(kSpace.size()));
    return structure != ~0u && worldgen::keeps_spawn_boxes(structure) ? structure : ~0u;
}

// BoundingBox.CODEC: six ints, the lower corner first (its constructor turns one round that is not). What a tag says may be
// any number: no box reaches further than a world does.
bool box_of(nbt::Tag bb, worldgen::Box& out) {
    if (bb.type != nbt::kIntArray || bb.size() != 6) return false;
    i32 v[6];
    u32 n = 0;
    for (const nbt::Tag e : bb.elements()) v[n++] = std::clamp(e.as_int(), -40'000'000, 40'000'000);
    out = {std::min(v[0], v[3]), std::min(v[1], v[4]), std::min(v[2], v[5]),
           std::max(v[0], v[3]), std::max(v[1], v[4]), std::max(v[2], v[5])};
    return true;
}

}  // namespace

const std::vector<worldgen::Box>& ImportedStarts::pieces(u32 structure, i32 cx, i32 cz, const ReadChunk& read) {
    const auto [chunk, first] = chunks_.try_emplace({cx, cz});
    if (first) {
        if (const nbt::Tag starts = read(cx, cz).get("structures").get("starts"); starts.type == nbt::kCompound)
            for (const nbt::Tag start : starts.entries()) {
                const u32 of = kept_structure(start.name());
                const nbt::Tag children = start.get("Children");
                if (of == ~0u || children.type != nbt::kList) continue;
                std::vector<worldgen::Box>& boxes = chunk->second[of];
                for (const nbt::Tag piece : children.elements())
                    if (worldgen::Box box; box_of(piece.get("BB"), box)) boxes.push_back(box);
            }
    }
    return chunk->second[structure];  // (of a structure that does not start there: nothing)
}

void ImportedStarts::boxes(nbt::Tag structures, i32 cx, i32 cz, const ReadChunk& read, std::vector<world::StructureBox>& out) {
    out.clear();
    const nbt::Tag references = structures.get("References");
    if (references.type != nbt::kCompound) return;
    std::vector<std::tuple<u32, i32, i32>> starts;
    for (const nbt::Tag of : references.entries()) {
        const u32 structure = kept_structure(of.name());
        if (structure == ~0u || of.type != nbt::kLongArray) continue;
        for (const nbt::Tag at : of.elements()) {  // ChunkPos.unpack
            const u64 packed = static_cast<u64>(at.as_long());
            const i32 x = static_cast<i32>(static_cast<u32>(packed)), z = static_cast<i32>(static_cast<u32>(packed >> 32));
            // (unpackStructureReferences: "refPos.getChessboardDistance(pos) <= 8" - of numbers a tag may say.)
            if (std::abs(i64{x} - cx) <= 8 && std::abs(i64{z} - cz) <= 8) starts.emplace_back(structure, x, z);
        }
    }
    std::sort(starts.begin(), starts.end());  // (a chunk has its boxes in the order of their structures)
    for (const auto& [structure, x, z] : starts) {
        const std::vector<worldgen::Box>& boxes = pieces(structure, x, z, read);
        if (!boxes.empty())  // ("start.isValid()")
            worldgen::add_spawn_boxes(structure, boxes, worldgen::box_around(structure, boxes), cx, cz, out);
    }
}

}  // namespace server
