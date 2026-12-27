// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/starts.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "proto/gen/current.hpp"

#include PROTO_GEN_WORLDGEN_STRUCTURES_HPP

namespace worldgen {

// ScatteredFeaturePiece.updateHeightPositionToLowestGroundHeight, updateAverageGroundHeight ("boundingBox.move(0, heightPosition
// - boundingBox.minY() + offset, 0)": a pyramid, a temple, a hut); TemplateStructurePiece.postProcess ("boundingBox =
// template.getBoundingBox(placeSettings, templatePosition)") of those that have put their templatePosition elsewhere just
// before: an igloo, a wreck, a ruin; BuriedTreasurePiece.postProcess ("boundingBox = new BoundingBox(pos)"). No other piece's box
// is another once it has started: these are all the places of the jar's that write it.
bool finds_ground(const Piece& piece) {
    using enum proto::gen::worldgen::structure::PieceType;
    switch (static_cast<proto::gen::worldgen::structure::PieceType>(piece.type)) {
        case kSwamplandHut:
        case kJunglePyramidPiece:
        case kDesertPyramidPiece:
        case kIgloo:
        case kShipwreckPiece:
        case kOceanRuin:
        case kBuriedTreasurePiece: return true;
        default: return false;
    }
}

Box standing(const Start& start, const Piece& piece, u32 index, std::span<const world::GenNote> notes, bool& there) {
    Box box = piece.box;
    there = !finds_ground(piece);
    if (there) return box;
    const world::GenNote key = note_key(start, index);
    for (const world::GenNote& note : notes)
        if (note.of(key)) box.y1 += note.words[kNoteFloor] - box.y0, box.y0 = note.words[kNoteFloor], there = true;
    return box;
}

namespace {

struct Header {
    u32 starts;
    u32 bytes;  // of the whole square
};
static_assert(sizeof(Start) == 40 && alignof(Start) == 4 && sizeof(Header) == 8);

}  // namespace

Starts::Starts(const world::GenStarts& square) {
    if (square.bytes.size() < sizeof(Header)) return;
    base = square.bytes.data();
    Header h;
    std::memcpy(&h, base, sizeof h);
    DCHECK(h.bytes == square.bytes.size() && sizeof(Header) + usize{h.starts} * sizeof(Start) <= h.bytes);
    // (A vector's bytes begin where anything may: the records are read in place.)
    first = reinterpret_cast<const Start*>(base + sizeof(Header));
    count = h.starts;
}

void StartsBuilder::add(i32 cx, i32 cz, u32 structure, u32 pieces, const Box& box, const void* held, usize bytes) {
    // (Where what it holds will be is known when the square is whole: until then, where it is among what is held.)
    starts_.push_back({cx, cz, static_cast<u16>(structure), static_cast<u16>(pieces), static_cast<u32>(held_.size()), box});
    const u8* from = static_cast<const u8*>(held);
    held_.insert(held_.end(), from, from + bytes);
    held_.resize((held_.size() + 7) & ~usize{7});  // (so that whatever is held may be read in place too)
}

std::vector<u8> StartsBuilder::finish() {
    const usize records = sizeof(Header) + starts_.size() * sizeof(Start);
    const usize held_at = (records + 7) & ~usize{7};
    std::vector<u8> out(held_at + held_.size());
    const Header h{static_cast<u32>(starts_.size()), static_cast<u32>(out.size())};
    std::memcpy(out.data(), &h, sizeof h);
    for (Start& s : starts_) s.data += static_cast<u32>(held_at);
    if (!starts_.empty()) std::memcpy(out.data() + sizeof h, starts_.data(), starts_.size() * sizeof(Start));
    if (!held_.empty()) std::memcpy(out.data() + held_at, held_.data(), held_.size());
    starts_.clear();
    held_.clear();
    return out;
}

void References::collect(const world::GenAround& around, i32 cx, i32 cz, bool read_back) {
    list.clear();
    const i32 min_x = cx * 16, min_z = cz * 16;
    for (const world::GenStarts* square : around.squares) {
        if (!square) continue;
        const Starts starts(*square);
        for (const Start& s : starts) {
            if (std::abs(s.cx - cx) > world::kStartsReach || std::abs(s.cz - cz) > world::kStartsReach) continue;
            if (s.box.intersects(min_x, min_z, min_x + 15, min_z + 15)) list.push_back({&s, starts.base});
        }
    }
    if (list.size() < 2) return;
    // By structure, and of one structure as createReferences comes to the chunks: x by x, z by z.
    std::sort(list.begin(), list.end(), [](const Of& a, const Of& b) {
        if (a.start->structure != b.start->structure) return a.start->structure < b.start->structure;
        if (a.start->cx != b.start->cx) return a.start->cx < b.start->cx;
        return a.start->cz < b.start->cz;
    });
    for (usize from = 0; from < list.size();) {
        usize to = from + 1;
        while (to < list.size() && list[to].start->structure == list[from].start->structure) ++to;
        if (to - from > 1) {
            // ...which is the order they are added to the set in; the set's own is the one they come out in.
            set_.clear();
            group_.assign(list.begin() + static_cast<std::ptrdiff_t>(from), list.begin() + static_cast<std::ptrdiff_t>(to));
            for (const Of& of : group_) set_.add(pack_chunk(of.start->cx, of.start->cz));
            usize at = from;
            set_.each([&](i64 key) {
                for (const Of& of : group_)
                    if (pack_chunk(of.start->cx, of.start->cz) == key) list[at++] = of;
            });
            DCHECK(at == to);
            if (read_back) {
                group_.assign(list.begin() + static_cast<std::ptrdiff_t>(from), list.begin() + static_cast<std::ptrdiff_t>(to));
                set_.clear(static_cast<u32>(to - from));
                for (const Of& of : group_) set_.add(pack_chunk(of.start->cx, of.start->cz));
                at = from;
                set_.each([&](i64 key) {
                    for (const Of& of : group_)
                        if (pack_chunk(of.start->cx, of.start->cz) == key) list[at++] = of;
                });
            }
        }
        from = to;
    }
}

}  // namespace worldgen
