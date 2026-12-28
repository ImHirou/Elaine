// SPDX-License-Identifier: GPL-3.0-or-later
#include "world/poi.hpp"

#include "proto/tags.hpp"
#include "world/chunk_ways.hpp"
#include "world/older.hpp"

#include <bit>
#include <bitset>

namespace world::poi {

static_assert(kCount <= 32 && kMostSections <= 256);

std::optional<Types> types_named(std::string_view id, bool tag) {
    if (tag) {
        const proto::Tags::Tag* const its = proto::tags().find("minecraft:point_of_interest_type", id);
        if (!its) return {};
        Types types = 0;
        for (const u32 type : its->members) types |= only(type);
        return types;
    }
    for (u32 type = 0; type < kCount; ++type)
        if (id == kNames[type]) return only(type);
    return {};
}

// ---------------------------------------------------------------------------- the table

void Index::Table::put(u64 key, u32 at) {
    if ((count_ + 1) * 2 > slots_.size()) {
        std::vector<Slot> old(std::max<usize>(64, slots_.size() * 2));
        old.swap(slots_);
        for (const Slot& s : old) {
            if (s.at == kNone) continue;
            usize i = home(s.key);
            while (slots_[i].at != kNone) i = (i + 1) & (slots_.size() - 1);
            slots_[i] = s;
        }
    }
    usize i = home(key);
    while (slots_[i].at != kNone && slots_[i].key != key) i = (i + 1) & (slots_.size() - 1);
    count_ += slots_[i].at == kNone;
    slots_[i] = {key, at};
}

void Index::Table::erase(u64 key) {
    if (slots_.empty()) return;
    const usize mask = slots_.size() - 1;
    usize i = home(key);
    while (slots_[i].at != kNone && slots_[i].key != key) i = (i + 1) & mask;
    if (slots_[i].at == kNone) return;
    --count_;
    // What stands behind the hole and belongs before it moves up.
    for (usize j = (i + 1) & mask; slots_[j].at != kNone; j = (j + 1) & mask) {
        if (((j - home(slots_[j].key)) & mask) < ((j - i) & mask)) continue;
        slots_[i] = slots_[j];
        i = j;
    }
    slots_[i] = {};
}

// ---------------------------------------------------------------------------- a section's records

// Where a record stands among those of its type: PoiSection.byType keeps them in a HashSet, which is walked by the places of
// its table - Vec3i.hashCode "(y + z * 31) * 31 + x", spread, of sixteen places, twice as many whenever they are three
// quarters full. Two in one place are in the order they came. (A table that has grown does not shrink; here it is as large as
// `of_type`, those there are, ask for. The types of a section are walked as the JVM has numbered them: here by their ids.)
u32 Index::places_for(u32 of_type) {
    u32 places = 16;
    while (of_type * 4 > places * 3) places *= 2;
    return places;
}
u32 Index::order_in(const Column& c, const Cell& cell, u32 r, u32 of_type) const {
    const BlockPos p = pos_of(c, cell, r);
    u32 h = static_cast<u32>(p.y) + static_cast<u32>(p.z) * 31;
    h = h * 31 + static_cast<u32>(p.x);
    h ^= h >> 16;
    return h & (places_for(of_type) - 1);
}

// The whole of a section put in order.
void Index::sort(const Column& c, Cell& cell) const {
    u32 of_type[kCount] = {};
    cell.types = 0;
    for (const u32 r : cell.records) {
        ++of_type[type_in(r)];
        cell.types |= only(type_in(r));
    }
    std::stable_sort(cell.records.begin(), cell.records.end(), [&](u32 a, u32 b) {
        const u32 ta = type_in(a), tb = type_in(b);
        return ta != tb ? ta < tb : order_in(c, cell, a, of_type[ta]) < order_in(c, cell, b, of_type[tb]);
    });
}

Index::Place Index::place_of(BlockPos pos) const {
    const u32 at = by_chunk_.find(key_of(pos.x >> 4, pos.z >> 4));
    if (at == kNone) return {};
    const Column& c = columns_[at];
    const i32 section = (pos.y >> 4) - min_section_;
    for (u32 i = 0; i < c.cells.size(); ++i) {
        const Cell& cell = c.cells[i];
        if (cell.section != section) continue;
        const u32 local = local_of(pos);
        for (u32 k = 0; k < cell.records.size(); ++k)
            if ((cell.records[k] & 0xFFF) == local) return {at, i, k};
        return {};
    }
    return {};
}

const u32* Index::record_at(BlockPos pos) const {
    const Place at = place_of(pos);
    return at.column == kNone ? nullptr : &columns_[at.column].cells[at.cell].records[at.record];
}

u32 Index::type_at(BlockPos pos) const {
    const u32* r = record_at(pos);
    return r ? type_in(*r) : kNoType;
}

i32 Index::free_tickets(BlockPos pos) const {
    const u32* r = record_at(pos);
    return r ? static_cast<i32>(free_in(*r)) : 0;
}

// ---------------------------------------------------------------------------- what the blocks say

void Index::changed(BlockPos pos, BlockState old, BlockState now) {
    if (kOfState[old]) remove(pos);
    if (kOfState[now]) add(pos, type_of(now));
}

// PoiSection.add: a new one, held by nobody. One that is there and is of this type stays as it is.
void Index::add(BlockPos pos, u32 type) {
    const i32 section = (pos.y >> 4) - min_section_;
    if (section < 0 || section >= static_cast<i32>(sections_)) return;
    if (const u32* r = record_at(pos)) {
        if (type_in(*r) == type) return;
        remove(pos);
    }
    const u64 key = key_of(pos.x >> 4, pos.z >> 4);
    u32 at = by_chunk_.find(key);
    if (at == kNone) {
        at = static_cast<u32>(columns_.size());
        columns_.push_back({pos.x >> 4, pos.z >> 4, {}});
        by_chunk_.put(key, at);
    }
    Column& c = columns_[at];
    auto cell = std::find_if(c.cells.begin(), c.cells.end(), [&](const Cell& o) { return o.section >= section; });
    if (cell == c.cells.end() || cell->section != section) {
        cell = c.cells.insert(cell, Cell{});
        cell->section = static_cast<u8>(section);
    }
    const u32 made = local_of(pos) | type << kTypeShift | u32{kMaxTickets[type]} << kFreeShift;
    std::vector<u32>& records = cell->records;
    const auto first = std::partition_point(records.begin(), records.end(), [&](u32 r) { return type_in(r) < type; });
    const auto last = std::partition_point(first, records.end(), [&](u32 r) { return type_in(r) == type; });
    const u32 of_type = static_cast<u32>(last - first) + 1;
    const u32 order = order_in(c, *cell, made, of_type);
    // (Behind those of its place in the table; and where the table grows by this one all of them find other places.)
    const bool grows = places_for(of_type) != places_for(of_type - 1);
    records.insert(
        grows ? last : std::partition_point(first, last, [&](u32 r) { return order_in(c, *cell, r, of_type) <= order; }), made);
    if (grows) sort(c, *cell);
    cell->types |= only(type);
    unsaved_ = true;
}

void Index::put(const Record& r) {
    if (r.type >= kCount) return;
    add(r.pos, r.type);
    if (const Place at = place_of(r.pos); at.column != kNone) set_free(at, std::min<u32>(r.free, kMaxTickets[r.type]));
}

void Index::remove(BlockPos pos) {
    const Place at = place_of(pos);
    if (at.column == kNone) return;  // ("POI data mismatch: never registered at")
    Column& c = columns_[at.column];
    Cell& cell = c.cells[at.cell];
    const u32 gone = cell.records[at.record];
    cell.records.erase(cell.records.begin() + at.record);
    const u32 left = static_cast<u32>(
        std::count_if(cell.records.begin(), cell.records.end(), [&](u32 r) { return type_in(r) == type_in(gone); }));
    if (left == 0) cell.types &= ~only(type_in(gone));
    if (places_for(left) != places_for(left + 1)) sort(c, cell);
    unsaved_ = true;
    if (cell.village && occupied(gone))
        set_village(c, cell, std::any_of(cell.records.begin(), cell.records.end(), [](u32 r) {
                        return in(village_types(), type_in(r)) && occupied(r);
                    }));
    if (!cell.records.empty()) return;
    c.cells.erase(c.cells.begin() + at.cell);
    if (c.cells.empty()) drop_column(at.column);
}

void Index::drop_column(u32 at) {
    // (The last takes its place: one that the file has not got yet, in a place it is through with, goes into it now.)
    if (UNLIKELY(writing()) && at < file_at_) {
        if (const u32 last = static_cast<u32>(columns_.size()) - 1; last >= file_at_)
            write_column(columns_[last], file_), ++file_columns_;
        else
            --file_at_;
    }
    by_chunk_.erase(key_of(columns_[at].x, columns_[at].z));
    if (at + 1 != columns_.size()) {
        columns_[at] = std::move(columns_.back());
        by_chunk_.put(key_of(columns_[at].x, columns_[at].z), at);
    }
    columns_.pop_back();
}

namespace {

// How many blocks of a section are points of interest: its palette counts them.
u32 held_in(const Section& s) {
    if (s.bits == 0) return kOfState[s.single] ? Section::kVolume : 0;
    u32 n = 0;
    if (s.bits == Section::kDirectBits) {
        for (u32 i = 0; i < Section::kVolume; ++i) n += kOfState[s.get(i)] != 0;
        return n;
    }
    const u16* refs = s.refs();
    for (u32 i = 0; i < s.palette_len; ++i)
        if (refs[i] && kOfState[s.palette[i]]) n += refs[i];
    return n;
}

// f(section), of those that hold a point of interest or have held one.
template <class F>
void each_section(const Chunk& chunk, F&& f) {
    with_way(chunk.sections_count, [&]<class S>(S) { S::each(S::of(chunk).poi_sections, f); });
}

}  // namespace

void Index::adopt(const Chunk& c) {
    const u64 key = key_of(c.x, c.z);
    u32 at = by_chunk_.find(key);
    if (LIKELY(c.poi_sections == 0 && at == kNone)) return;  // (of a tall chunk it says whether there is any)
    u32 held = 0;
    each_section(c, [&](u32 si) { held += held_in(c.sections[si]); });
    // As it was when it left, which is how nearly all come back: each is looked at where it is, and no section is walked.
    if (at != kNone) {
        usize known = 0;
        bool same = true;
        for (const Cell& cell : columns_[at].cells) {
            known += cell.records.size();
            same &= cell.section < c.sections_count;
            for (usize i = 0; same && i < cell.records.size(); ++i)
                same = type_of(c.sections[cell.section].get(cell.records[i] & 0xFFF)) == type_in(cell.records[i]);
        }
        if (same && known == held) return;
    } else if (held == 0) {
        return;
    }
    // PoiSection.refresh: made anew, with the tickets of what is there still.
    Column made{c.x, c.z, {}};
    if (at != kNone)
        for (Cell& cell : columns_[at].cells) set_village(columns_[at], cell, false);
    const auto refresh = [&](u32 si) {
        const u32 count = held_in(c.sections[si]);
        if (count == 0) return;
        const Cell* had = nullptr;
        if (at != kNone)
            for (const Cell& cell : columns_[at].cells)
                if (cell.section == si) had = &cell;
        Cell cell;
        cell.section = static_cast<u8>(si);
        cell.records.reserve(count);
        for (u32 n = 0; n < Section::kVolume; ++n) {
            // SectionPos.blocksInside: x runs fastest, then y, then z (Cursor3D) - which of two in one place of the set was first
            const u32 i = (n & 15) | (n >> 8) << 4 | (n >> 4 & 15) << 8;
            const u32 type = type_of(c.sections[si].get(i));
            if (type == kNoType) continue;
            u32 record = i | type << kTypeShift | u32{kMaxTickets[type]} << kFreeShift;
            if (had && kMaxTickets[type])
                for (const u32 r : had->records)
                    if ((r & 0x1FFFF) == (record & 0x1FFFF)) record = r;
            cell.records.push_back(record);
        }
        sort(made, cell);
        made.cells.push_back(std::move(cell));
    };
    if (held) each_section(c, refresh);
    unsaved_ = true;
    if (made.cells.empty()) {
        drop_column(at);
        return;
    }
    if (at == kNone) {
        at = static_cast<u32>(columns_.size());
        columns_.emplace_back();
        by_chunk_.put(key, at);
    }
    columns_[at] = std::move(made);
    for (Cell& cell : columns_[at].cells)
        set_village(columns_[at], cell, std::any_of(cell.records.begin(), cell.records.end(), [](u32 r) {
                        return in(village_types(), type_in(r)) && occupied(r);
                    }));
}

// ---------------------------------------------------------------------------- tickets

void Index::set_free(const Place& at, u32 free) {
    Column& c = columns_[at.column];
    Cell& cell = c.cells[at.cell];
    u32& r = cell.records[at.record];
    r = (r & 0x1FFFF) | free << kFreeShift;
    unsaved_ = true;
    if (!in(village_types(), type_in(r))) return;
    set_village(c, cell, occupied(r) || std::any_of(cell.records.begin(), cell.records.end(), [](u32 o) {
                             return in(village_types(), type_in(o)) && occupied(o);
                         }));
}

bool Index::take_at(BlockPos pos, Types types) {
    const Place at = place_of(pos);
    if (at.column == kNone) return false;
    const u32 r = columns_[at.column].cells[at.cell].records[at.record];
    if (!in(types, type_in(r)) || free_in(r) == 0) return false;
    set_free(at, free_in(r) - 1);
    return true;
}

bool Index::release(BlockPos pos) {
    const Place at = place_of(pos);
    if (at.column == kNone) return false;
    const u32 r = columns_[at.column].cells[at.cell].records[at.record];
    if (!occupied(r)) return false;
    set_free(at, free_in(r) + 1);
    return true;
}

// ---------------------------------------------------------------------------- villages

void Index::set_village(const Column& c, Cell& cell, bool on) {
    if (cell.village == on) return;
    cell.village = on;
    const SectionPos s{c.x, min_section_ + cell.section, c.z};
    const u64 key = key_of(s.x >> 4, s.z >> 4);
    u32 at = by_square_.find(key);
    if (on) {
        if (at == kNone) {
            at = static_cast<u32>(squares_.size());
            squares_.push_back({key, {}, {}});
            by_square_.put(key, at);
        }
        squares_[at].at.push_back(s);
        return;
    }
    // (The square stays: it knows now that a village was here.)
    auto& [_, list, were] = squares_[at];
    *std::find(list.begin(), list.end(), s) = list.back();
    list.pop_back();
    if (std::find(were.begin(), were.end(), s) == were.end()) were.push_back(s);
}

namespace {
// SectionTracker spreads to all twenty-six about a section, a step each: the farthest of the three axes.
i32 steps_between(SectionPos a, SectionPos b) {
    return std::max({std::abs(a.x - b.x), std::abs(a.y - b.y), std::abs(a.z - b.z)});
}
}  // namespace

i32 Index::sections_to_village(SectionPos s) const {
    i32 best = kNoVillage;
    villages_near(s, kFarthestTold, &Square::at, [&](SectionPos v) { best = std::min(best, steps_between(s, v)); });
    if (best <= kFarthestTold) return best;
    best = kNoVillage;
    villages_near(s, kFarthestTold, &Square::were, [&](SectionPos v) {
        if (steps_between(s, v) <= kFarthestTold) best = kWasVillage;
    });
    return best;
}

// "SectionPos.cube(center, radius).filter(s -> sectionsToVillage(s) < distToVillage).min(comparingInt(sectionsToVillage))
// .orElse(center)". A village that is d sections from the center is d - radius from the nearest of the cube; of the
// sections that are that near one, the first in the cube's order (z, then y, then x) is the one with the least of each. Where the
// cube has none to go by, a section where one was is still nearer than one where none was: the first of those.
SectionPos Index::closest_to_village(SectionPos center, i32 radius) const {
    const i32 here = sections_to_village(center);
    i32 best = here;
    SectionPos out = center;
    // The first of the cube within `off` of `v`, told as `level`.
    const auto offer = [&](SectionPos v, i32 off, i32 level) {
        if (level >= here || level > best) return;
        const SectionPos s{std::max(center.x - radius, v.x - off), std::max(center.y - radius, v.y - off),
                           std::max(center.z - radius, v.z - off)};
        const bool before = s.z != out.z ? s.z < out.z : s.y != out.y ? s.y < out.y : s.x < out.x;
        if (level < best || before) out = s;
        best = level;
    };
    villages_near(center, kFarthestTold + radius, &Square::at, [&](SectionPos v) {
        if (const i32 off = std::max(0, steps_between(center, v) - radius); off <= kFarthestTold) offer(v, off, off);
    });
    if (best != kNoVillage) return out;
    villages_near(center, kFarthestTold + radius, &Square::were, [&](SectionPos v) {
        if (steps_between(center, v) - radius <= kFarthestTold) offer(v, kFarthestTold, kWasVillage);
    });
    return out;
}

void Index::villages_in(SectionPos center, i32 radius, std::vector<SectionPos>& out) const {
    out.clear();
    villages_near(center, radius, &Square::at, [&](SectionPos v) {
        if (steps_between(center, v) <= radius) out.push_back(v);
    });
    std::sort(out.begin(), out.end(), [](const SectionPos& a, const SectionPos& b) {
        return a.z != b.z ? a.z < b.z : a.y != b.y ? a.y < b.y : a.x < b.x;
    });
}

// ---------------------------------------------------------------------------- its file

namespace {
constexpr u8 kFileVersion = 3, kPlacedVersion = 2, kFirstVersion = 1;
constexpr u32 kFileHead = 4;
// A chunk that lies farther out than this is none (the world ends at 30 000 000 blocks).
constexpr i32 kFarthestChunk = 1 << 22;
}  // namespace

// u8 version (3), be16 the data version, i8 the section's y of the lowest section, VarInt chunks, then of each: i32 x, i32 z, u8
// sections, of each: u8 which (from the lowest), VarInt n, n times a record in three bytes, the least first (as in memory: place,
// type, free tickets). The types are those of the data version it says (world/older.hpp). Version 2 does not say it, and is of
// the last there was before; nor does version 1, nor where its lowest section is (`unsaid`).
void Index::put_file_head(base::ByteBuf& out) const {
    u8* p = proto::put_u8(out.reserve(kFileHead), kFileVersion);
    p = proto::put_be16(p, static_cast<u16>(proto::gen::kWorldVersion));
    out.commit(proto::put_u8(p, static_cast<u8>(min_section_)));
}

void Index::write(base::ByteBuf& out) const {
    put_file_head(out);
    out.commit(proto::put_varint(out.reserve(proto::kVarIntMaxBytes), static_cast<u32>(columns_.size())));
    for (const Column& c : columns_) write_column(c, out);
}

void Index::write_column(const Column& c, base::ByteBuf& out) {
    u8* p = out.reserve(9);
    p = proto::put_be32(proto::put_be32(p, static_cast<u32>(c.x)), static_cast<u32>(c.z));
    out.commit(proto::put_u8(p, static_cast<u8>(c.cells.size())));
    for (const Cell& cell : c.cells) {
        p = proto::put_varint(proto::put_u8(out.reserve(1 + proto::kVarIntMaxBytes + cell.records.size() * 3), cell.section),
                              static_cast<u32>(cell.records.size()));
        for (const u32 r : cell.records)
            p = proto::put_u8(proto::put_u8(proto::put_u8(p, static_cast<u8>(r)), static_cast<u8>(r >> 8)),
                              static_cast<u8>(r >> 16));
        out.commit(p);
    }
}

void Index::begin_file() {
    unsaved_ = false;
    file_at_ = file_columns_ = 0;
    file_.clear();
    put_file_head(file_);
    file_.commit(file_.reserve(proto::kVarIntMaxBytes) + proto::kVarIntMaxBytes);
}

bool Index::write_some(u32 chunks) {
    const u32 end = static_cast<u32>(std::min<usize>(usize{file_at_} + chunks, columns_.size()));
    for (; file_at_ < end; ++file_at_, ++file_columns_) write_column(columns_[file_at_], file_);
    if (end < columns_.size()) return false;
    // How many there are is known now: a VarInt in all of its five bytes.
    u8* const chunks_at = file_.data + kFileHead;
    for (u32 i = 0; i < proto::kVarIntMaxBytes; ++i)
        chunks_at[i] = static_cast<u8>((file_columns_ >> (7 * i) & 0x7F) | (i + 1 < proto::kVarIntMaxBytes ? 0x80 : 0));
    file_at_ = kNone;
    return true;
}

bool Index::read(std::span<const u8> bytes) {
    proto::Reader in_file(bytes.data(), bytes.size());
    const u8 version = in_file.u8v();
    if (version < kFirstVersion || version > kFileVersion) return false;
    const older::Numbers* old = nullptr;
    if (!(version == kFileVersion ? older::numbers_of(in_file.be16(), old) : older::numbers_unsaid(old))) return false;
    // How far up the file's sections are here: the dimension may begin elsewhere by now (a data pack that came, or went).
    const i32 lowest = version >= kPlacedVersion ? static_cast<i8>(in_file.u8v())
                       : unsaid_ == kAlwaysSaid  ? min_section_
                                                 : unsaid_;
    const i32 up = lowest - min_section_;
    for (u32 chunks = in_file.varint(); in_file.ok && chunks; --chunks) {
        Column c;
        c.x = static_cast<i32>(in_file.be32()), c.z = static_cast<i32>(in_file.be32());
        i32 last = -1;
        for (u32 cells = in_file.u8v(); in_file.ok && cells; --cells) {
            Cell cell;
            const i32 section = in_file.u8v() + up;
            std::bitset<Section::kVolume> seen;
            for (u32 n = in_file.varint(); in_file.ok && n; --n) {
                u32 r = in_file.u8v();
                r |= u32{in_file.u8v()} << 8;
                r |= u32{in_file.u8v()} << 16;
                if (UNLIKELY(old)) {
                    const u32 type = old->now(older::Kind::kPoi, type_in(r));
                    if (type >= kCount) continue;  // (a kind that is there no more: nobody holds it)
                    r = (r & ~(31u << kTypeShift)) | type << kTypeShift;
                }
                if (!in_file.ok || type_in(r) >= kCount || free_in(r) > kMaxTickets[type_in(r)] || seen[r & 0xFFF]) continue;
                seen[r & 0xFFF] = true;
                cell.records.push_back(r);
            }
            if (section < 0 || section >= static_cast<i32>(sections_) || section <= last || cell.records.empty()) continue;
            cell.section = static_cast<u8>(section);
            last = section;
            sort(c, cell);
            c.cells.push_back(std::move(cell));
        }
        if (!in_file.ok) return false;
        const u64 key = key_of(c.x, c.z);
        if (c.cells.empty() || c.x < -kFarthestChunk || c.x > kFarthestChunk || c.z < -kFarthestChunk || c.z > kFarthestChunk ||
            by_chunk_.find(key) != kNone)
            continue;
        by_chunk_.put(key, static_cast<u32>(columns_.size()));
        columns_.push_back(std::move(c));
        for (Cell& cell : columns_.back().cells)
            set_village(columns_.back(), cell, std::any_of(cell.records.begin(), cell.records.end(), [](u32 r) {
                            return in(village_types(), type_in(r)) && occupied(r);
                        }));
    }
    return in_file.ok;
}

}  // namespace world::poi
