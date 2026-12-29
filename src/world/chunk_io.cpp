// SPDX-License-Identifier: GPL-3.0-or-later
#include "world/chunk_io.hpp"

#include <algorithm>
#include <array>
#include <bitset>
#include <utility>
#include <vector>

#include "nbt/nbt.hpp"
#include "nbt/upgrade/upgrade.hpp"
#include "proto/registries.hpp"
#include "world/biomes.hpp"
#include "world/chunk_ways.hpp"
#include "world/gen_chunk.hpp"
#include "world/light_alone.hpp"
#include "world/older.hpp"
#include "world/ticks.hpp"

#include PROTO_GEN_ENTITIES_HPP

namespace world {

namespace {

namespace reg = proto::reg;

// (6 is 5 with the data version of its numbers, 7 has the biomes of blocks and no longer of cells.)
constexpr u8 kVersion = 7, kVersionOfCells = 6, kVersionWithoutDataVersion = 5, kVersionWithoutMadeEntities = 4,
             kVersionWithoutPostProcess = 3, kVersionWithoutFluidTicks = 2, kVersionWithoutTicks = 1;
constexpr u8 kLit = 1, kModified = 2, kTerrain = 4, kSpawn = 8, kBoxes = 16, kInhabited = 32, kPieces = 64, kPlaced = 128;
constexpr u16 kDataVersion = proto::gen::kWorldVersion;
constexpr i64 kMostInhabited = i64{1} << 60;  // (a file may say any number, and it is counted on from there)
enum : u8 { kAbsent = 0, kUniform = 1, kFolded = 2, kArray = 3 };
// The first byte of Chunk::keep: as an import wrote it, and as part_kept_entities left it.

void put_layer(base::ByteBuf& out, const LightLayer& l) {
    u8* p = out.reserve(2 + LightLayer::kBytes);
    if (!l.present()) {
        *p++ = kAbsent;
    } else if (l.has_array()) {
        *p++ = kArray;
        std::memcpy(p, l.array(), LightLayer::kBytes);
        p += LightLayer::kBytes;
    } else {
        *p++ = l.v <= 16 ? kUniform : kFolded;
        *p++ = static_cast<u8>(l.uniform_value());
    }
    out.commit(p);
}

// A reader that never runs past its end: a short blob makes every later read fail.
struct In {
    const u8* p;
    const u8* end;
    bool ok = true;
    const u8* take(usize n) {
        if (UNLIKELY(static_cast<usize>(end - p) < n)) {
            ok = false;
            p = end;
            return nullptr;
        }
        const u8* at = p;
        p += n;
        return at;
    }
    template <class T>
    T num() {
        const u8* at = take(sizeof(T));
        return at ? load_le<T>(at) : T{};
    }
    std::span<const u8> bytes() {
        const u32 n = num<u32>();
        const u8* at = take(n);
        return at ? std::span<const u8>{at, n} : std::span<const u8>{};
    }
};

bool get_layer(In& in, ChunkArena& arena, LightLayer& l) {
    const u8 kind = in.num<u8>();
    if (kind == kAbsent) return in.ok;
    if (kind == kArray) {
        const u8* src = in.take(LightLayer::kBytes);
        if (!src) return false;
        u8* a = static_cast<u8*>(arena.alloc(LightLayer::kBytes));
        std::memcpy(a, src, LightLayer::kBytes);
        l.v = reinterpret_cast<uintptr_t>(a);
        return true;
    }
    const u8 value = in.num<u8>();
    if (!in.ok || value > 15 || (kind != kUniform && kind != kFolded)) return false;
    l.v = (kind == kUniform ? 1u : 17u) + value;
    return true;
}

std::span<const u8> copy_into(ChunkArena& arena, std::span<const u8> bytes) {
    if (bytes.empty()) return {};
    u8* to = static_cast<u8*>(arena.alloc(bytes.size()));
    std::memcpy(to, bytes.data(), bytes.size());
    return {to, bytes.size()};
}

// Chunk::post_process: whole marks, each in a section the chunk has.
bool post_process_valid(std::span<const u8> marks, u32 sections) {
    if (marks.size() % 4) return false;
    for (usize i = 0; i < marks.size(); i += 4)
        if (load_le<u32>(marks.data() + i) >> 12 >= sections) return false;
    return true;
}

// Chunk::made_entities: whole records, a length and so many bytes.
bool made_entities_valid(std::span<const u8> records) {
    In in{records.data(), records.data() + records.size()};
    while (in.ok && in.p != in.end) in.bytes();
    return in.ok;
}

// ---- what a file has by numbers that are the world's (proto/registries.hpp, "In a file of ours")

const reg::Registry& biomes() { return reg::registries[reg::worldgen_biome::kRegistry]; }
const reg::Registry& structures() { return reg::registries[reg::worldgen_structure::kRegistry]; }

// The number here of what a file calls `number`. One that is gone is plains, each of a palette by itself
// (PalettedContainerFactory.defaultBiome, ExtraCodecs.orElsePartial), and `gone` says so: the chunk is to be written. (So is one
// that nothing here ever had: a biome is worth less than the chunk.)
void biome_here(u16& number, const older::Numbers* old, bool& gone) {
    const u32 here = older::now(old, biomes(), number);
    gone |= here == reg::kGone;
    number = static_cast<u16>(here == reg::kGone ? u32{reg::worldgen_biome::kPlains} : here);
}
// ...and the number that a file is to have for one.
u16 biome_to_file(u16 id) { return UNLIKELY(reg::apart) ? static_cast<u16>(reg::to_file(biomes(), id)) : id; }

// The biomes of a section: u16, that of all its blocks, or of the first; u8 the bits of an entry (BiomeSection::bits), and where
// that is not nought u16 so many in the palette, the palette (none of kDirectBits), and the entries as they lie in memory.
constexpr usize kMostBiomes = 5 + 2 * usize{kSectionVolume};
static_assert(kMostBiomes >= 5 + packed_bytes(8) + 2 * BiomeSection::kMostPalette);
u8* put_biomes(u8* p, u16 one, const BiomeSection* b) {
    store_le<u16>(p, biome_to_file(b && b->bits ? b->at(0) : one));
    p[2] = b ? b->bits : 0;
    p += 3;
    if (LIKELY(p[-1] == 0)) return p;
    store_le<u16>(p, b->count);
    p += 2;
    if (UNLIKELY(b->bits == BiomeSection::kDirectBits)) {
        for (u32 i = 0; i < kSectionVolume; ++i, p += 2) store_le<u16>(p, biome_to_file(b->at(i)));
        return p;
    }
    for (u32 i = 0; i < b->count; ++i, p += 2) store_le<u16>(p, biome_to_file(b->palette()[i]));
    std::memcpy(p, b->data, packed_bytes(b->bits));
    return p + packed_bytes(b->bits);
}

// ...and of its cells, as 26.3 wrote them (read_cells): what an import has of a chunk of then.
u8* put_cells(u8* p, const u16* cells) {
    u16 palette[64];
    u8 index[64];
    u32 count = 0;
    for (u32 k = 0; k < 64; ++k) {
        u32 at = 0;
        while (at < count && palette[at] != cells[k]) ++at;
        if (at == count) palette[count++] = cells[k];
        index[k] = static_cast<u8>(at);
    }
    store_le<u16>(p, biome_to_file(palette[0]));
    p[2] = static_cast<u8>(count == 1 ? 0 : count);
    p += 3;
    if (count == 1) return p;
    for (u32 k = 0; k < count; ++k, p += 2) store_le<u16>(p, biome_to_file(palette[k]));
    std::memcpy(p, index, 64);
    return p + 64;
}

// Chunk::structure_boxes: whole boxes, each with its first block before its last. Those of a structure that is gone are left out,
// and `gone` says so (SerializableChunkData.unpackStructureStart: "Unknown structure start: {}", and the chunk is there without
// it).
bool structure_boxes_here(std::span<u8>& bytes, const older::Numbers* old, bool& gone) {
    if (bytes.size() % sizeof(StructureBox)) return false;
    usize kept = 0;
    for (usize i = 0; i < bytes.size(); i += sizeof(StructureBox)) {
        StructureBox b;
        std::memcpy(&b, bytes.data() + i, sizeof b);
        if ((b.x & 15) > b.x >> 4 || (b.z & 15) > b.z >> 4 || b.y0 > b.y1) return false;
        const u32 here = older::now(old, structures(), b.structure());
        if (UNLIKELY(here == reg::kGone)) continue;
        b.set_structure(here);
        std::memcpy(bytes.data() + kept, &b, sizeof b);
        kept += sizeof b;
    }
    gone |= kept != bytes.size();
    bytes = bytes.first(kept);
    return true;
}

// The states of a section of an older version: what the program has of them now. False: one of them never was any. (A block that
// a later version has no more is something else there, or air - whoever takes one out says so, older::undo -, and no reason to
// lose the chunk.)
bool states_here(std::span<u16> states, const older::Numbers& old) {
    for (u16& s : states) {
        const u32 here = old.state(s);
        if (UNLIKELY(here == older::kGone)) return false;
        s = static_cast<u16>(here);
    }
    return true;
}

void put_record(base::ByteBuf& out, std::span<const u8> bytes) {
    u8* p = out.reserve(4 + bytes.size());
    store_le<u32>(p, static_cast<u32>(bytes.size()));
    copy_bytes(p + 4, bytes.data(), bytes.size());
    out.commit(p + 4 + bytes.size());
}

// The entities that a chunk of an older version keeps as tags - those that are still to be made, those that an import brought -
// as this version writes them (nbt/upgrade): what makes them, now or in a year, takes them for its own.
bool entities_now(std::span<const u8> records, i32 from, base::ByteBuf& out) {
    In in{records.data(), records.data() + records.size()};
    bool other = false;
    base::ByteBuf now;
    while (in.ok && in.p != in.end) {
        const std::span<const u8> tag = in.bytes();
        now.clear();
        const bool changed = nbt::upgrade::in_bytes(nbt::upgrade::What::kEntity, {}, tag, from, now);
        put_record(out, changed ? std::span<const u8>{now.data, now.len} : tag);
        other |= changed;
    }
    return other && in.ok;
}
constexpr u32 kHoleBytes = 32;  // behind the first byte of Chunk::keep, where that is kNothingBeneath as well
bool nothing_beneath(const Chunk& c) { return c.keep.len > kHoleBytes && (c.keep.bytes[0] & kNothingBeneath) != 0; }

void bring_up_entities(Chunk& c, ChunkArena& arena, i32 from) {
    const auto held = [&](KeptData& to, const base::ByteBuf& bytes) {
        const std::span<const u8> copied = copy_into(arena, {bytes.data, bytes.len});
        to = {static_cast<u32>(copied.size()), const_cast<u8*>(copied.data())};
    };
    if (base::ByteBuf now; entities_now({c.made_entities.bytes, c.made_entities.len}, from, now)) held(c.made_entities, now);
    // (Chunk::keep: a byte, the import's other entries, how many entities there are, and they.)
    In in{c.keep.bytes, c.keep.bytes + c.keep.len};
    if (in.num<u8>() & kNothingBeneath) in.take(kHoleBytes);
    in.bytes(), in.num<u32>();
    if (!in.ok) return;
    base::ByteBuf now;
    now.append(c.keep.bytes, static_cast<usize>(in.p - c.keep.bytes));
    if (entities_now({in.p, in.end}, from, now)) held(c.keep, now);
}

// The entities an import brought that are made here - but these, which stay kept as they are, with all they say:
//  * one that somebody rides. The rider is in its tag, and moves, or has no class here: the stand would be made without it, and
//    the tag with both of them would be gone.
//  * a frame that holds a map. An import brings no maps, and the number of this one means nothing here: it is, or will be, that
//    of a map somebody made in this world, which the frame would show, and leave its mark on.
bool made_of_import(nbt::Tag entity) {
    namespace t = proto::gen::entity_type;
    const nbt::Tag id = entity.get("id");
    if (id.type != nbt::kString || entity.get("Passengers")) return false;
    const u32 type = find_entity_type(id.str());
    if (type == t::kItemFrame || type == t::kGlowItemFrame) {
        const nbt::Tag components = entity.get("Item").get("components");
        return !components.get("minecraft:map_id") && !components.get("map_id");  // (an Identifier: either is the same)
    }
    return type == t::kPainting || type == t::kArmorStand || type == t::kCushion;
}

// A chunk of a version before 5 kept the entities its structures came with among an import's, in Chunk::keep (u8 1,
// u32 n + the import's other entries, u32 count, count x (u32 n + tag)), and nobody made them. They are told apart by
// their UUID: an entity that was ever saved has one (Entity.saveWithoutId), and the tag of one that is still to be made
// never did. These go to where they are made from, once; the import's stay. What does not read as that is left alone. And
// their tags said nothing yet of what vanilla makes of a mob as it spawns - a brute's axe, a cat's coat -: the generator does.
void part_made_entities(Chunk& c, ChunkArena& arena, ChunkGenerator& gen) {
    In in{c.keep.bytes, c.keep.bytes + c.keep.len};
    if (in.num<u8>() != 1) return;
    const std::span<const u8> other = in.bytes();
    const u32 count = in.num<u32>();
    base::ByteBuf made, imported;
    u32 stay = 0;
    nbt::Doc doc;
    for (u32 i = 0; i < count && in.ok; ++i) {
        const std::span<const u8> tag = in.bytes();
        if (!in.ok) return;
        const bool saved = doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone || doc.root().get("UUID");
        put_record(saved ? imported : made, tag);
        stay += saved;
    }
    if (!in.ok || in.p != in.end || made.len == 0) return;
    base::ByteBuf finalized;
    gen.finalize_entities(c, {made.data, made.len}, finalized);
    const std::span<const u8> records = copy_into(arena, {finalized.data, finalized.len});
    c.made_entities = {static_cast<u32>(records.size()), const_cast<u8*>(records.data())};
    c.keep = {};
    if (other.empty() && stay == 0) return;
    base::ByteBuf kept;
    const u8 version = 1;
    kept.append(&version, 1);
    put_record(kept, other);
    u8* p = kept.reserve(4);
    store_le<u32>(p, stay);
    kept.commit(p + 4);
    if (imported.len) kept.append(imported.data, imported.len);
    const std::span<const u8> left = copy_into(arena, {kept.data, kept.len});
    c.keep = {static_cast<u32>(left.size()), const_cast<u8*>(left.data())};
}

// What an import kept of a chunk's entities was kept as tags, and nobody made them. Those that are made here by now and go
// nowhere - what hangs on a wall, an armor stand - go to where they are made from (Chunk::made_entities), once: what is kept is
// then of version 2, and is not looked through again. (A build that makes more of them - who is ridden, the maps - looks through
// those of version 2 once more, and leaves a 3.) Whoever moves, or has a mind, stays kept: a world that comes here is not to fill
// with animals that its owner has not seen for years. (Its file is not written for this: it is once somebody is made. And a chunk
// whose blocks are still to be made keeps all it has until it is read with them.)
void part_kept_entities(Chunk& c, ChunkArena& arena) {
    In in{c.keep.bytes, c.keep.bytes + c.keep.len};
    if (in.num<u8>() != kKeptAsImported) return;
    const std::span<const u8> other = in.bytes();
    const u32 count = in.num<u32>();
    base::ByteBuf made, kept;
    u32 stay = 0;
    nbt::Doc doc;
    for (u32 i = 0; i < count && in.ok; ++i) {
        const std::span<const u8> tag = in.bytes();
        if (!in.ok) return;
        const bool makes = doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone && made_of_import(doc.root());
        put_record(makes ? made : kept, tag);
        stay += !makes;
    }
    if (!in.ok || in.p != in.end) return;
    c.keep.bytes[0] = kKeptAndParted;
    if (made.len == 0) return;
    base::ByteBuf all;
    if (c.made_entities.len) all.append(c.made_entities.bytes, c.made_entities.len);
    all.append(made.data, made.len);
    const std::span<const u8> records = copy_into(arena, {all.data, all.len});
    c.made_entities = {static_cast<u32>(records.size()), const_cast<u8*>(records.data())};
    c.keep = {};
    if (other.empty() && stay == 0) return;
    base::ByteBuf left;
    left.append(&kKeptAndParted, 1);
    put_record(left, other);
    u8* p = left.reserve(4);
    store_le<u32>(p, stay);
    left.commit(p + 4);
    if (kept.len) left.append(kept.data, kept.len);
    const std::span<const u8> bytes = copy_into(arena, {left.data, left.len});
    c.keep = {static_cast<u32>(bytes.size()), const_cast<u8*>(bytes.data())};
}

void forget_light(Chunk& c, const Layout& l) {
    with_way(l.sections, [&]<class S>(S) {
        typename S::Chunk& its = S::of(c);
        for (u32 li = 0; li < S::light_sections(l.sections); ++li) its.sky[li] = its.block[li] = {};
    });
}

// ---- a chunk with nothing beneath (server/save/import.cpp, Finished::kFromNoughtUp)

// Two chunks' worth of scheduled ticks, of one form (write_saved_ticks), as one's.
std::span<const u8> ticks_of_both(std::span<const u8> a, std::span<const u8> b, ChunkArena& arena) {
    constexpr usize kHead = 5;
    if (a.size() <= kHead || b.size() <= kHead || a[0] != b[0]) return a.size() > kHead ? a : b;
    base::ByteBuf all;
    all.append(a.data(), a.size());
    all.append(b.data() + kHead, b.size() - kHead);
    store_le<u32>(all.data + 1, load_le<u32>(a.data() + 1) + load_le<u32>(b.data() + 1));
    return copy_into(arena, {all.data, all.len});
}

// What lies below y 0 of the chunk the generator made here goes beneath one that has nothing there: blocks and biomes, and what
// is in them - block entities, who is to be made, what is to flow. None made (`made` null): it stays as it is. (RetroGen: vanilla
// goes through the statuses again, with a chunk that is only as high as that. What is beneath is by our generator what is beneath
// the chunks around it, whether they are new or not: a chunk is a function of the seed and its place.)
void put_beneath(GenChunk* made, const Layout& l, LoadedChunk& out) {
    Chunk& c = out.chunk;
    std::bitset<256> holes;
    for (u32 i = 0; i < 256; ++i) holes[i] = c.keep.bytes[1 + i / 8] >> (i % 8) & 1;
    c.keep.bytes[kHoleBytes] = c.keep.bytes[0] & static_cast<u8>(~kNothingBeneath);
    c.keep.bytes += kHoleBytes, c.keep.len -= kHoleBytes;
    c.dirty = true;
    if (!made) return part_kept_entities(c, out.arena);
    GenChunk& g = *made;
    const u32 sections = static_cast<u32>(-l.min_section), nought = sections * 16;  // of them, and of blocks: below y 0
    out.arena.absorb(g.arena);
    for (u32 si = 0; si < sections; ++si) {
        c.sections[si] = std::exchange(g.sections[si], Section{});
        c.biome_of(si) = g.biome[si];
        const BiomeSection several = g.several ? g.several[si] : BiomeSection{};
        if (several.bits && !c.biomes) c.biomes = biome_row_in(out.arena, l.sections);
        if (c.biomes) c.biomes[si] = several;
    }
    // RetroGen.replaceOldBedrock: what was the bottom of the world is stone of the deep; applyBedrockMask: what had none has
    // none.
    namespace blk = proto::gen::block;
    for (u32 i = 0; i < 5 * 256; ++i)
        if (c.sections[sections].get(i) == blk::kBedrock)
            c.sections[sections].set(out.alloc, i, static_cast<BlockState>(blk::kDeepslate));
    if (holes.any())
        for (u32 si = 0; si < sections; ++si)
            for (u32 i = 0; i < Section::kVolume; ++i)
                if (holes[i & 255] && c.sections[si].get(i) != kAir) c.sections[si].set(out.alloc, i, kAir);

    // (Chunk::post_process: by section, the lowest first.)
    base::ByteBuf marks;
    std::stable_sort(g.marks.begin(), g.marks.end(), [](u32 a, u32 b) { return a >> 12 < b >> 12; });
    for (const u32 mark : g.marks)
        if (mark >> 12 < sections) {
            u8* const p = marks.reserve(4);
            store_le<u32>(p, mark);
            marks.commit(p + 4);
        }
    if (marks.len) {
        if (c.post_process.len) marks.append(c.post_process.bytes, c.post_process.len);
        const std::span<const u8> all = copy_into(out.arena, {marks.data, marks.len});
        c.post_process = {static_cast<u32>(all.size()), const_cast<u8*>(all.data())};
    }
    const auto ticks = [&](std::vector<SavedTick>& of, std::span<const u8>& to) {
        std::erase_if(of, [&](const SavedTick& t) { return t.y >= nought || holes[t.z * 16u + t.x]; });
        if (of.empty()) return;
        base::ByteBuf bytes;
        write_saved_ticks(of, bytes, ticks_need_height(l.sections));
        to = ticks_of_both(to, copy_into(out.arena, {bytes.data, bytes.len}), out.arena);
    };
    ticks(g.block_ticks, out.parts.ticks);
    ticks(g.fluid_ticks, out.parts.fluid_ticks);
    std::erase_if(g.block_entities, [&](const GenBlockEntity& e) { return e.at >> 8 >= nought || holes[e.at & 255]; });
    if (!g.block_entities.empty()) out.parts.made_block_entities = made_block_entities(g, out.arena);

    base::ByteBuf who;
    if (c.made_entities.len) who.append(c.made_entities.bytes, c.made_entities.len);
    const u32 had = who.len;
    In in{g.entities.data(), g.entities.data() + g.entities.size()};
    nbt::Doc doc;
    while (in.ok && in.p != in.end) {
        const std::span<const u8> tag = in.bytes();
        if (!in.ok || doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) continue;
        const nbt::Tag at = doc.root().get("Pos");
        if (at.type != nbt::kList) continue;
        u32 axis = 0;
        for (const nbt::Tag v : at.elements())
            if (axis++ == 1 && v.numeric() && v.as_double() < 0.0) put_record(who, tag);
    }
    if (who.len != had) {
        const std::span<const u8> all = copy_into(out.arena, {who.data, who.len});
        c.made_entities = {static_cast<u32>(all.size()), const_cast<u8*>(all.data())};
    }
    std::erase_if(g.structure_boxes, [](const StructureBox& b) { return b.y1 >= 0; });
    if (!g.structure_boxes.empty()) {
        const usize had_boxes = c.structure_boxes.len, more = g.structure_boxes.size() * sizeof(StructureBox);
        u8* const all = static_cast<u8*>(out.arena.alloc(had_boxes + more));
        if (had_boxes) std::memcpy(all, c.structure_boxes.bytes, had_boxes);
        std::memcpy(all + had_boxes, g.structure_boxes.data(), more);
        c.structure_boxes = {static_cast<u32>(had_boxes + more), all};
    }
    forget_light(c, l);
    part_kept_entities(c, out.arena);
}

template <class S>
void encode_chunk_of(const typename S::Chunk& c, const ChunkParts& parts, base::ByteBuf& out, i32 lowest, const u16* cells) {
    const bool placed =
        lowest != lowest_unsaid(c.sections_count, lowest + 1);  // (of another count than the game's: said, always)
    u8* p = out.reserve(18);
    *p++ = cells ? kVersionOfCells : kVersion;
    *p++ = static_cast<u8>((c.status == ChunkStatus::Lit ? kLit : 0) | (c.modified ? kModified : 0) | kTerrain |
                           (c.spawn_pending ? kSpawn : 0) | (c.boxes_known ? kBoxes | kPieces : 0) |
                           (c.inhabited > 0 ? kInhabited : 0) | (placed ? kPlaced : 0));
    store_le<u16>(p, kDataVersion);
    p += 2;
    store_le<i32>(p, c.x);
    store_le<i32>(p + 4, c.z);
    p[8] = c.sections_count;
    p[9] = static_cast<u8>(placed ? lowest : static_cast<i32>(c.light_count));
    out.commit(p + 10);
    for (u32 si = 0; si < c.sections_count; ++si) {
        const Section& s = c.sections[si];
        const usize body = s.bits == 0                      ? 2
                           : s.bits == Section::kDirectBits ? Section::kVolume * 2
                                                            : 2 + 2u * s.palette_len + packed_bytes(s.bits);
        p = out.reserve(1 + body + kMostBiomes);
        *p++ = s.bits;
        if (s.bits == 0) {
            store_le<u16>(p, s.single);
            p += 2;
        } else if (s.bits == Section::kDirectBits) {
            std::memcpy(p, s.data, Section::kVolume * 2);
            p += Section::kVolume * 2;
        } else {
            store_le<u16>(p, s.palette_len);
            std::memcpy(p + 2, s.palette, 2u * s.palette_len);
            p += 2 + 2u * s.palette_len;
            std::memcpy(p, s.data, packed_bytes(s.bits));
            p += packed_bytes(s.bits);
        }
        out.commit(UNLIKELY(cells != nullptr) ? put_cells(p, cells + usize{si} * 64)
                                              : put_biomes(p, c.biome[si], c.biomes ? &c.biomes[si] : nullptr));
    }
    for (u32 li = 0; li < c.light_count; ++li) {
        // (Light that was made for a chunk by itself and has not met the light around it yet is no light to keep: it is made
        // again with the chunk.)
        const bool alone = S::any(c.lit_alone) && c.status != ChunkStatus::Lit;
        put_layer(out, alone ? LightLayer{} : c.sky_layer(li));
        put_layer(out, alone ? LightLayer{} : c.block_layer(li));
    }
    std::span<const u8> boxes{c.structure_boxes.bytes, c.structure_boxes.len};
    std::vector<u8> numbered;  // ...as the file numbers them
    if (UNLIKELY(reg::apart) && !boxes.empty()) {
        numbered.assign(boxes.begin(), boxes.end());
        for (usize i = 0; i < numbered.size(); i += sizeof(StructureBox)) {
            StructureBox b;
            std::memcpy(&b, numbered.data() + i, sizeof b);
            b.set_structure(reg::to_file(structures(), b.structure()));
            std::memcpy(numbered.data() + i, &b, sizeof b);
        }
        boxes = numbered;
    }
    const std::span<const u8> tail[8] = {parts.block_entities,
                                         parts.entities,
                                         {c.keep.bytes, c.keep.len},
                                         parts.ticks,
                                         parts.fluid_ticks,
                                         {c.post_process.bytes, c.post_process.len},
                                         {c.made_entities.bytes, c.made_entities.len},
                                         boxes};
    for (const std::span<const u8> part : std::span(tail).first(c.boxes_known ? 8 : 7)) {
        p = out.reserve(4 + part.size());
        store_le<u32>(p, static_cast<u32>(part.size()));
        if (!part.empty()) std::memcpy(p + 4, part.data(), part.size());
        out.commit(p + 4 + part.size());
    }
    if (c.inhabited > 0) {
        p = out.reserve(8);
        store_le<i64>(p, c.inhabited);
        out.commit(p + 8);
    }
}

}  // namespace

void encode_chunk(const Chunk& c, const ChunkParts& parts, base::ByteBuf& out, i32 lowest, const u16* cells) {
    with_way(c.sections_count, [&]<class S>(S) { encode_chunk_of<S>(S::of(c), parts, out, lowest, cells); });
}

void encode_kept(const Chunk& c, base::ByteBuf& out) {
    u8* p = out.reserve(14 + 28 + c.keep.len);  // the header, seven lengths, what is kept
    *p++ = kVersion;
    *p++ = 0;
    store_le<u16>(p, kDataVersion);
    p += 2;
    store_le<i32>(p, c.x);
    store_le<i32>(p + 4, c.z);
    p[8] = c.sections_count;
    p[9] = static_cast<u8>(c.light_count);
    store_le<u32>(p + 10, 0);  // block entities
    store_le<u32>(p + 14, 0);  // entities
    store_le<u32>(p + 18, c.keep.len);
    if (c.keep.len) std::memcpy(p + 22, c.keep.bytes, c.keep.len);
    store_le<u32>(p + 22 + c.keep.len, 0);  // scheduled ticks
    store_le<u32>(p + 26 + c.keep.len, 0);  // ...of its fluids
    store_le<u32>(p + 30 + c.keep.len, 0);  // what is left to do when it first ticks
    store_le<u32>(p + 34 + c.keep.len, 0);  // ...and the entities that are to be made then
    out.commit(p + 38 + c.keep.len);
}

void encode_other_height(const OtherHeight& was, std::span<const u8> entities, base::ByteBuf& out) {
    const u8* const from = was.bytes.data();
    const usize behind = was.entities_at + 4 + load_le<u32>(from + was.entities_at);
    u8* p = out.reserve(was.bytes.size() + entities.size());
    std::memcpy(p, from, was.entities_at);
    p += was.entities_at;
    store_le<u32>(p, static_cast<u32>(entities.size()));
    p += 4;
    if (!entities.empty()) std::memcpy(p, entities.data(), entities.size());
    p += entities.size();
    std::memcpy(p, from + behind, was.bytes.size() - behind);
    out.commit(p + (was.bytes.size() - behind));
}

void* LoadedChunk::room(usize bytes) {
    void* p = std::malloc(bytes);
    if (UNLIKELY(!p)) std::abort();
    return p;
}

LoadedChunk* LoadedChunk::make(u32 sections) {
    static_assert(offsetof(LoadedChunk, chunk) + sizeof(Chunk) == sizeof(LoadedChunk));
    const usize more = chunk_bytes(sections) - sizeof(Chunk);
    u8* const p = static_cast<u8*>(room(sizeof(LoadedChunk) + more));
    if (more) std::memset(p + sizeof(LoadedChunk), 0, more);  // (what a TallChunk is made as: nothing in it is anything else)
    return ::new (p) LoadedChunk();
}

namespace {

// A chunk's file, where its dimension lies otherwise than it did (`Its`: the file's own sections and where the lowest is): what
// is counted from the lowest section is moved, or left out.
struct Its {
    u32 sections;
    i32 up;  // its section 0 is the dimension's section `up`
};
void move_marks(KeptData& marks, const Its& its, const Layout& l) {
    u32 kept = 0;
    for (u32 i = 0; i < marks.len; i += 4) {
        const u32 mark = load_le<u32>(marks.bytes + i);
        const i32 si = static_cast<i32>(mark >> 12) + its.up;
        if (si < 0 || si >= static_cast<i32>(l.sections)) continue;
        store_le<u32>(marks.bytes + kept, static_cast<u32>(si) << 12 | (mark & 0xFFF));
        kept += 4;
    }
    marks.len = kept;
}
void move_ticks(std::span<const u8>& ticks, const Its& its, const Layout& l, ChunkArena& arena) {
    base::ByteBuf moved;
    move_saved_ticks(ticks, its.up * 16, l.sections * 16, moved);
    ticks = copy_into(arena, {moved.data, moved.len});
}

// The biomes of a section's blocks (put_biomes). False: they are none.
bool read_biomes(In& in, const older::Numbers* old, ChunkArena& arena, u16& one, BiomeSection& b, bool& gone) {
    one = in.num<u16>();
    b.bits = in.num<u8>();
    if (LIKELY(b.bits == 0)) {
        biome_here(one, old, gone);
        return in.ok;
    }
    const bool direct = b.bits == BiomeSection::kDirectBits;
    b.count = in.num<u16>();
    if (direct ? b.count != 0 : b.bits > 8 || b.count < 2 || b.count > 1u << b.bits) return false;
    const u8* const palette = direct ? nullptr : in.take(2 * usize{b.count});
    const u8* const entries = in.take(direct ? 2 * usize{kSectionVolume} : packed_bytes(b.bits));
    if (!in.ok) return false;
    b.data = static_cast<u8*>(arena.alloc(b.bytes()));
    std::memcpy(b.data, entries, direct ? 2 * usize{kSectionVolume} : packed_bytes(b.bits));
    bool lost = false;
    const auto here = [&](u8* at, const u8* from) {
        u16 id = load_le<u16>(from);
        biome_here(id, old, lost);
        store_le<u16>(at, id);
    };
    if (UNLIKELY(direct)) {
        for (u32 i = 0; i < kSectionVolume; ++i) here(b.data + 2 * i, b.data + 2 * i);
    } else {
        std::memset(b.data + packed_bytes(b.bits), 0, kPackedSlack);
        u8* const own = b.data + BiomeSection::palette_at(b.bits);
        for (u32 i = 0; i < b.count; ++i) here(own + 2 * i, palette + 2 * i);
        if (b.count != 1u << b.bits)
            for (u32 i = 0; i < kSectionVolume; ++i)
                if (packed_get(b.data, b.bits, i) >= b.count) return false;
    }
    if (UNLIKELY(lost)) {  // (what is gone is plains, and there may have been plains: each is in a palette once)
        gone = true;
        u16 ids[kSectionVolume];
        unpack_biomes(b, 0, ids);
        b = pack_biomes(ids, one, [&](usize n) { return arena.alloc(n); });
    } else {
        one = b.at(0);  // (by the numbers of here: what the file said first is by its own)
    }
    return true;
}

// ...and those of a chunk of a version before 7: of its cells of four blocks, by y << 4 | z << 2 | x. u16 the one, u8 so many
// more (none, or 2 .. 64), and of those the palette and a byte a cell.
bool read_cells(In& in, const older::Numbers* old, u16* cells, bool& gone) {
    u16 palette[64] = {in.num<u16>()};
    const u8 count = in.num<u8>();
    const u8* const its = count >= 2 && count <= 64 ? in.take(2u * count) : nullptr;
    const u8* const index = its ? in.take(64) : nullptr;
    if (!in.ok || (count && !index)) return false;
    if (count) std::memcpy(palette, its, 2u * count);
    for (u32 k = 0; k < std::max<u32>(count, 1); ++k) biome_here(palette[k], old, gone);
    for (u32 k = 0; k < 64; ++k) {
        if (count && index[k] >= count) return false;
        cells[k] = palette[count ? index[k] : 0];
    }
    return true;
}

// `kMoved`: the file's sections are not the dimension's. `cells`: where the biomes of the cells go, of a file that has those.
template <class S, bool kMoved>
bool read_terrain(In& in, const Its& its, const older::Numbers* old, const Layout& l, LoadedChunk& out, u16* cells,
                  const char*& what) {
    typename S::Chunk& c = S::of(out.chunk);
    const auto fail = [&](const char* why) {
        what = why;
        return false;
    };
    const u32 sections = kMoved ? its.sections : l.sections;
    if constexpr (kMoved) std::fill_n(c.biome, l.sections, static_cast<u16>(reg::worldgen_biome::kPlains));
    for (u32 i = 0; i < sections; ++i) {
        // Where it goes: nowhere, if it is above the world or below it. Then it is read into the void.
        Section none;
        u16 no_biome = 0;
        const u32 si = kMoved ? i + static_cast<u32>(its.up) : i;
        const bool goes = !kMoved || si < l.sections;
        Section& s = goes ? c.sections[si] : none;
        u16& biome = goes ? c.biome[si] : no_biome;
        const u8 bits = in.num<u8>();
        if (bits == 0) {
            const u32 state = older::state(old, in.num<u16>());
            if (!in.ok || state >= state::kCount) return fail("a block state that does not exist");
            s.fill(out.alloc, static_cast<BlockState>(state));
        } else if (bits == Section::kDirectBits) {
            const u8* data = in.take(Section::kVolume * 2);
            std::array<u16, Section::kVolume> here;
            if (UNLIKELY(data && old)) {
                std::memcpy(here.data(), data, sizeof here);
                if (!states_here(here, *old)) return fail("a block state that does not exist");
                data = reinterpret_cast<const u8*>(here.data());
            }
            if (!data || !s.load(out.alloc, bits, nullptr, 0, data)) return fail("a section that is not one");
        } else {
            const u16 n = in.num<u16>();
            u16 pal[256];
            const u8* pal_bytes = bits <= Section::kMaxPaletteBits && n <= 256 ? in.take(2u * n) : nullptr;
            const u8* data = pal_bytes ? in.take(packed_bytes(bits)) : nullptr;
            if (!data) return fail("a section that is not one");
            std::memcpy(pal, pal_bytes, 2u * n);
            if (UNLIKELY(old) && !states_here({pal, n}, *old)) return fail("a block state that does not exist");
            if (!s.load(out.alloc, bits, pal, n, data)) return fail("a section that is not one");
        }
        bool gone = false;
        if (UNLIKELY(cells != nullptr)) {
            u16 nowhere[64];
            if (!read_cells(in, old, goes ? cells + si * 64 : nowhere, gone)) return fail("biomes that are not biomes");
        } else {
            BiomeSection b;
            if (!read_biomes(in, old, out.arena, biome, b, gone)) return fail("biomes that are not biomes");
            if (b.bits && goes) {
                if (!c.biomes) c.biomes = biome_row_in(out.arena, l.sections);
                c.biomes[si] = b;
            }
        }
        c.dirty |= gone;  // (it is forgotten in the file as well: the pack's return brings nothing back)
    }
    for (u32 i = 0; i < sections + 2; ++i) {
        LightLayer no_sky, no_block;
        const u32 li = kMoved ? i + static_cast<u32>(its.up) : i;
        const bool goes = !kMoved || li < l.sections + 2;
        if (!get_layer(in, out.arena, goes ? c.sky[li] : no_sky) || !get_layer(in, out.arena, goes ? c.block[li] : no_block))
            return fail("light that is not light");
    }
    return true;
}

// What a chunk begins with.
struct Head {
    u8 version = kVersion, flags = 0;
    const older::Numbers* old = nullptr;  // whose numbers it has, where they are not this version's
    Its its;
    bool terrain() const { return (flags & kTerrain) != 0; }
    bool cells() const { return terrain() && version <= kVersionOfCells; }
};
// False, with what is wrong: it is not the chunk at (cx, cz) of a version this server reads.
bool read_head(In& in, i32 cx, i32 cz, const Layout& l, Head& h, const char*& what) {
    const auto fail = [&](const char* why) {
        what = why;
        return false;
    };
    h.version = in.num<u8>();
    h.flags = in.num<u8>();
    const bool known =
        h.version > kVersionWithoutDataVersion ? older::numbers_of(in.num<u16>(), h.old) : older::numbers_unsaid(h.old);
    const i32 x = in.num<i32>(), z = in.num<i32>();
    const u8 sections = in.num<u8>(), light = in.num<u8>();
    if (!in.ok || h.version < kVersionWithoutTicks || h.version > kVersion)
        return fail("not a chunk of a version this server reads");
    if (!known) return fail("a chunk that a version of the game wrote which this server knows nothing of");
    if (x != cx || z != cz) return fail("the chunk of another place");
    const bool placed = h.version > kVersionWithoutMadeEntities && (h.flags & kPlaced) != 0;
    if (sections == 0 || sections > kMostSections || (!placed && light != static_cast<u8>(sections + 2)))
        return fail("a chunk of a height that there is not");
    h.its = {sections, (placed ? static_cast<i8>(light) : lowest_unsaid(sections, l.min_section)) - l.min_section};
    return true;
}

// The blocks of a section, that nobody asks for.
void skip_section(In& in) {
    const u8 bits = in.num<u8>();
    if (bits == 0)
        in.take(2);
    else if (bits == Section::kDirectBits)
        in.take(Section::kVolume * 2);
    else if (bits <= Section::kMaxPaletteBits)
        in.take(2 * usize{in.num<u16>()} + packed_bytes(bits));
    else
        in.ok = false;
}

}  // namespace

bool has_cells(std::span<const u8> blob) {
    return blob.size() > 1 && blob[0] >= kVersionWithoutTicks && blob[0] <= kVersionOfCells && (blob[1] & kTerrain) != 0;
}

bool of_unknown_version(std::span<const u8> blob) {
    if (blob.size() < 4 || blob[0] <= kVersionWithoutDataVersion) return false;
    const older::Numbers* old = nullptr;
    return blob[0] > kVersion || !older::numbers_of(load_le<u16>(blob.data() + 2), old);
}

void cells_from(std::span<const u8> blob, i32 dx, i32 dz, i32 cx, i32 cz, const Layout& l, i64 zoom_seed, CellsAround& out) {
    constexpr i32 kW = CellsAround::kWidth;
    In in{blob.data(), blob.data() + blob.size()};
    Head h;
    const char* what = nullptr;
    if (!read_head(in, cx + dx, cz + dz, l, h, what) || !h.terrain()) return;
    const u32 height = l.sections * 4;
    if (!out.cells) out.cells = std::make_unique_for_overwrite<u16[]>(usize{kW * kW} * height);
    const i32 x0 = dx < 0 ? 0 : dx > 0 ? kW - 1 : 1, x1 = dx == 0 ? kW - 1 : x0 + 1;
    const i32 z0 = dz < 0 ? 0 : dz > 0 ? kW - 1 : 1, z1 = dz == 0 ? kW - 1 : z0 + 1;
    u64 mine = 0;
    // (What a taller world has beyond the file's sections is plains: load_chunk.)
    for (i32 x = x0; x < x1; ++x)
        for (i32 z = z0; z < z1; ++z) {
            mine |= u64{1} << (x * kW + z);
            std::fill_n(&out.cells[usize(x * kW + z) * height], height, static_cast<u16>(reg::worldgen_biome::kPlains));
        }
    ChunkArena arena;
    for (u32 i = 0; i < h.its.sections; ++i) {
        skip_section(in);
        u16 cells[64], one = 0;
        BiomeSection b;
        bool gone = false;
        if (!(h.cells() ? read_cells(in, h.old, cells, gone) : read_biomes(in, h.old, arena, one, b, gone))) return;
        const u32 si = i + static_cast<u32>(h.its.up);
        if (si >= l.sections) continue;
        for (i32 x = x0; x < x1; ++x)
            for (i32 z = z0; z < z1; ++z)
                for (i32 y = 0; y < 4; ++y) {
                    const i32 qx = (x - 1) & 3, qz = (z - 1) & 3;
                    u16& cell = out.cells[usize(x * kW + z) * height + si * 4 + static_cast<u32>(y)];
                    if (h.cells()) {
                        cell = cells[y << 4 | qz << 2 | qx];
                    } else if (b.bits == 0) {
                        cell = one;
                    } else {
                        const u32 at = block_of_cell(zoom_seed, cx * 4 + x - 1, (l.min_section + static_cast<i32>(si)) * 4 + y,
                                                     cz * 4 + z - 1);
                        cell = b.at(static_cast<u32>(y * 4 + static_cast<i32>(at >> 4)) << 8 |
                                    static_cast<u32>(qz * 4 + static_cast<i32>(at >> 2 & 3)) << 4 |
                                    static_cast<u32>(qx * 4 + static_cast<i32>(at & 3)));
                    }
                }
    }
    out.known |= mine;
}

bool load_chunk(std::span<const u8> blob, i32 cx, i32 cz, const Layout& l, ChunkGenerator& gen, LoadedChunk& out,
                std::string& err, const CellsAround* around) {
    Chunk& c = out.chunk;
    c.x = cx;
    c.z = cz;
    c.sections_count = static_cast<u8>(l.sections);
    c.light_count = static_cast<u16>(l.sections + 2);
    const auto fail = [&](const char* what) {
        err = what;
        return false;
    };
    bool boxes = false, pieces = false, inhabited = false;
    Head head{.its = {l.sections, 0}};
    In in{blob.data(), blob.data() + blob.size()};
    if (!blob.empty()) {
        const char* what = nullptr;
        if (!read_head(in, cx, cz, l, head, what)) return fail(what);
        const u8 version = head.version, flags = head.flags;
        const bool terrain = head.terrain();
        c.modified = (flags & kModified) != 0;
        c.loaded_lit = terrain && (flags & kLit) != 0;
        c.spawn_pending = terrain && (flags & kSpawn) != 0;
        boxes = version > kVersionWithoutMadeEntities && (flags & kBoxes) != 0;
        pieces = boxes && (flags & kPieces) != 0;
        inhabited = version > kVersionWithoutMadeEntities && (flags & kInhabited) != 0;
    }
    const u8 version = head.version;
    const older::Numbers* const old = head.old;
    const Its its = head.its;
    const bool terrain = head.terrain();
    const bool moved = its.up != 0 || its.sections != l.sections;
    if (!terrain) {
        if (gen.staged())
            out.unmade = true;
        else if (!gen.generate_whole(out))
            gen.generate(c, out.alloc);
        out.fresh = blob.empty();
        c.dirty = true;  // nothing on disk holds these blocks
    } else {
        const char* what = nullptr;
        // (What a taller world has beyond the file's sections is plains, as the row of a chunk's is that is `moved`.)
        std::unique_ptr<u16[]> cells;
        if (UNLIKELY(head.cells())) {
            cells = std::make_unique_for_overwrite<u16[]>(usize{l.sections} * 64);
            std::fill_n(cells.get(), usize{l.sections} * 64, static_cast<u16>(reg::worldgen_biome::kPlains));
        }
        const bool read = with_way(l.sections, [&]<class S>(S) {
            return UNLIKELY(moved) ? read_terrain<S, true>(in, its, old, l, out, cells.get(), what)
                                   : read_terrain<S, false>(in, its, old, l, out, cells.get(), what);
        });
        if (!read) return fail(what);
        if (UNLIKELY(cells != nullptr)) gen.upscale_cells(cells.get(), l.min_y, around, c, out.arena);
    }
    if (!blob.empty()) {
        out.parts.block_entities = copy_into(out.arena, in.bytes());
        const usize entities_at = static_cast<usize>(in.p - blob.data());
        out.parts.entities = copy_into(out.arena, in.bytes());
        const std::span<const u8> keep = copy_into(out.arena, in.bytes());
        c.keep = {static_cast<u32>(keep.size()), const_cast<u8*>(keep.data())};
        if (version > kVersionWithoutTicks) out.parts.ticks = copy_into(out.arena, in.bytes());
        if (version > kVersionWithoutFluidTicks) out.parts.fluid_ticks = copy_into(out.arena, in.bytes());
        if (version > kVersionWithoutPostProcess) {
            // (Of a chunk whose blocks the generator has just made, the marks are the generator's.)
            const std::span<const u8> marks = copy_into(out.arena, in.bytes());
            if (terrain) c.post_process = {static_cast<u32>(marks.size()), const_cast<u8*>(marks.data())};
        }
        if (version > kVersionWithoutMadeEntities) {  // (...and so are the entities)
            const std::span<const u8> made = copy_into(out.arena, in.bytes());
            if (!made_entities_valid(made)) return fail("entities to be made that are none");
            if (terrain) c.made_entities = {static_cast<u32>(made.size()), const_cast<u8*>(made.data())};
        }
        if (boxes) {  // (...and the boxes)
            const std::span<const u8> copied = copy_into(out.arena, in.bytes());
            std::span<u8> held{const_cast<u8*>(copied.data()), copied.size()};
            bool gone = false;
            if (!structure_boxes_here(held, old, gone)) return fail("boxes of structures that are none");
            if (terrain) c.structure_boxes = {static_cast<u32>(held.size()), held.data()}, c.boxes_known = true, c.dirty |= gone;
        }
        if (inhabited) {
            const i64 ticks = in.num<i64>();
            if (terrain) c.inhabited = std::clamp<i64>(ticks, 0, kMostInhabited);
        }
        if (!in.ok) return fail("a chunk that ends too early");
        if (terrain && !post_process_valid({c.post_process.bytes, c.post_process.len}, its.sections))
            return fail("marks of blocks that are none");
        if (UNLIKELY(old)) {
            // (Copies of this chunk's own. What is no number of then is none afterwards, and is refused below.)
            const auto mine = [](std::span<const u8> part) { return std::span<u8>{const_cast<u8*>(part.data()), part.size()}; };
            retype_saved_ticks(mine(out.parts.ticks), *old, older::Kind::kBlock);
            retype_saved_ticks(mine(out.parts.fluid_ticks), *old, older::Kind::kFluid);
        }
        if (!ticks_valid(out.parts.ticks, state::kBlockCount, its.sections * 16) ||
            !ticks_valid(out.parts.fluid_ticks, kFluidTickTypes, its.sections * 16))
            return fail("scheduled ticks that are none");
        if (UNLIKELY(moved)) {
            if (terrain && (its.up < 0 || its.up + static_cast<i32>(its.sections) > static_cast<i32>(l.sections)))
                out.other_height = std::make_unique<OtherHeight>(std::vector<u8>(blob.begin(), blob.end()), entities_at);
            if (terrain) move_marks(c.post_process, its, l);
            move_ticks(out.parts.ticks, its, l, out.arena);
            move_ticks(out.parts.fluid_ticks, its, l, out.arena);
        }
        // A chunk made before there were boxes, or before there were as many: its generator works out what it lacks. (One whose
        // generator does not know keeps what it has.) What it finds goes into the chunk's file. Where it finds no more than the
        // chunk had - nearly everywhere - the chunk is not written for having been asked, and is asked again when it is read
        // again: that takes this worker 6 to 19 us a chunk on average (a median of 0.15; the first chunk of a square of 256 works
        // out what starts in it, up to 19 ms), a tenth of what reading it takes, and to write it would take 120 and the disk.
        if (std::vector<StructureBox> found; terrain && !pieces && gen.find_structure_boxes(c, found)) {
            const std::span<const StructureBox> had = boxes_of(c);
            if (!std::equal(found.begin(), found.end(), had.begin(), had.end())) {
                const std::span<const u8> held =
                    copy_into(out.arena, {reinterpret_cast<const u8*>(found.data()), found.size() * sizeof(StructureBox)});
                c.structure_boxes = {static_cast<u32>(held.size()), const_cast<u8*>(held.data())};
                c.dirty = true;
            }
            c.boxes_known = true;
        }
        if (UNLIKELY(old)) bring_up_entities(c, out.arena, old->version());
        // (Behind that: what a cat is that lives in a hut goes by where the hut is.)
        if (version <= kVersionWithoutMadeEntities && terrain && c.keep.len) part_made_entities(c, out.arena, gen);
        if (terrain && c.keep.len) part_kept_entities(c, out.arena);
        if (UNLIKELY(terrain && nothing_beneath(c))) {
            if (gen.staged() && l.min_section < 0)
                out.unmade = true;
            else
                put_beneath(nullptr, l, out);  // (it stays as it is)
        }
    }
    if (!out.unmade) {
        out.traits = derive(c, l);
        if (!c.loaded_lit) {
            // (What an unlit chunk was saved with had come to it from the chunks around, and comes again.)
            forget_light(c, l);
            light_alone(c, l, out.arena);
        }
    }
    return true;
}

void made_chunk(GenChunk& made, const Layout& l, LoadedChunk& out) {
    DCHECK(out.unmade && made.x == out.chunk.x && made.z == out.chunk.z);
    if (UNLIKELY(nothing_beneath(out.chunk)))
        put_beneath(&made, l, out);
    else
        finish_chunk(made, out);
    out.unmade = false;
    out.traits = derive(out.chunk, l);
    light_alone(out.chunk, l, out.arena);
}

}  // namespace world
