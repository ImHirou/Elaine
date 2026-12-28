// SPDX-License-Identifier: GPL-3.0-or-later
#include "world/chunk_codec.hpp"

#include <algorithm>
#include <vector>

#include "proto/frame.hpp"
#include "proto/wire.hpp"

namespace world {

using namespace proto;

namespace {

// Strategy.globalPaletteBitsInMemory = Mth.ceillog2(number of block states).
constexpr u32 kDirectWireBits = static_cast<u32>(std::bit_width(state::kCount - 1));
// Direct sections are u16 arrays and go out as a byte-swapping copy. A registry that fits 15 bits
// (or needs 17) changes the wire width: write the repack then.
static_assert(kDirectWireBits == Section::kDirectBits);

// Blocks: a palette of up to 16 states is always 4 bits wide on the wire.
ALWAYS_INLINE u32 wire_bits(const Section& s) { return std::max<u32>(4, s.bits); }

// 4096 dense entries (world/bits.hpp) as vanilla's words.
u8* put_words(u8* p, const u8* data, u32 bits) {
    if (std::has_single_bit(bits)) {
        // 64 / bits entries per long with no padding: the dense layout IS the wire layout.
        for (u32 j = 0; j < packed_bytes(bits) / 8; ++j) p = put_be64(p, load_le<u64>(data + 8 * j));
        return p;
    }
    // 3, 5, 6, 7 bits: 21, 12, 10, 9 entries per long, the rest of the long is padding.
    alignas(64) u8 idx[kSectionVolume + 24];
    unpack_indices(data, bits, idx);
    std::memset(idx + kSectionVolume, 0, 24);
    const u32 per = 64 / bits;
    const u64 keep = 0x0101010101010101ull * ((1u << bits) - 1);
    if (bits == 3) {
        constexpr u64 kFive = (1ull << 40) - 1;
        for (u32 j = 0; j < words_for(kSectionVolume, 3); ++j) {
            const u8* e = idx + j * 21;
            p = put_be64(p, _pext_u64(load_le<u64>(e), keep) | _pext_u64(load_le<u64>(e + 8), keep) << 24 |
                                _pext_u64(load_le<u64>(e + 16) & kFive, keep) << 48);
        }
        return p;
    }
    const u64 tail = (1ull << (8 * (per - 8))) - 1;  // the entries past the first eight
    for (u32 j = 0; j < words_for(kSectionVolume, bits); ++j) {
        const u8* e = idx + j * per;
        const u64 lo = _pext_u64(load_le<u64>(e), keep);
        const u64 hi = _pext_u64(load_le<u64>(e + 8) & tail, keep);
        p = put_be64(p, lo | (hi << (8 * bits)));
    }
    return p;
}

u8* put_block_states(u8* p, const Section& s) {
    if (s.bits == 0) {
        p = put_u8(p, 0);
        return put_varint(p, s.single);
    }
    if (s.bits == Section::kDirectBits) {
        p = put_u8(p, kDirectWireBits);
        for (u32 j = 0; j < kSectionVolume / 4; ++j) p = put_be64(p, load_le<u64>(s.data + 8 * j));
        return p;
    }
    const u32 bits = s.bits;
    p = put_u8(p, static_cast<u8>(wire_bits(s)));
    p = put_varint(p, s.palette_len);
    for (u32 i = 0; i < s.palette_len; ++i) p = put_varint(p, s.palette[i]);

    if (bits < 4) {
        // 16 entries are 2*bits bytes in memory and one nibble-per-entry long on the wire.
        const u64 spread = 0x1111111111111111ull * ((1u << bits) - 1);
        for (u32 j = 0; j < kSectionVolume / 16; ++j) p = put_be64(p, _pdep_u64(load_le<u64>(s.data + 2 * bits * j), spread));
    } else {
        p = put_words(p, s.data, bits);
    }
    return p;
}

usize block_states_size(const Section& s) {
    if (s.bits == 0) return 1 + varint_size(s.single);
    if (s.bits == Section::kDirectBits) return 1 + kSectionVolume * 2;
    usize n = 1 + varint_size(s.palette_len) + 8 * words_for(kSectionVolume, wire_bits(s));
    for (u32 i = 0; i < s.palette_len; ++i) n += varint_size(s.palette[i]);
    return n;
}

u8* put_bit_set(u8* p, u32 bits) { return proto::put_bit_set(p, u64{bits}); }
template <u32 W>
u8* put_bit_set(u8* p, const SectionMask<W>& bits) {
    u8 bytes[W * 8];
    for (u32 i = 0; i < W; ++i) store_le<u64>(bytes + 8 * i, bits.w[i]);
    u32 n = W * 8;
    while (n && bytes[n - 1] == 0) --n;
    p = put_varint(p, n);
    std::memcpy(p, bytes, n);
    return p + n;
}
template <class S>
constexpr usize kMostBits = 1 + (S::kTall ? S::kLight / 8 : kBitSetMaxBytes - 1);

template <class S>
u8* put_layers(u8* p, const typename S::Chunk& c, bool sky, const typename S::Mask& mask) {
    p = put_varint(p, S::count(mask));
    S::each(mask, [&](u32 li) {
        const LightLayer& l = sky ? c.sky_layer(li) : c.block_layer(li);
        p = put_varint(p, LightLayer::kBytes);
        if (l.has_array()) {
            std::memcpy(p, l.array(), LightLayer::kBytes);
        } else {
            const u32 v = l.uniform_value();
            std::memset(p, static_cast<int>(v | v << 4), LightLayer::kBytes);
        }
        p += LightLayer::kBytes;
    });
    return p;
}

u8* put_column_map(u8* p, u32 type, const ColumnMap& map) {
    p = put_varint(p, type);
    p = put_varint(p, kHeightmapWords);
    for (u64 w : map.w) p = put_be64(p, w);
    return p;
}
// Heightmap: "Mth.ceillog2(chunk.getHeight() + 1)" bits a column: what a dimension has whose height is not of nine bits.
template <class Columns>
NOINLINE u8* pack_column_map(u8* p, u32 type, const Columns& map, u32 sections) {
    const u32 bits = static_cast<u32>(std::bit_width(sections * 16)), words = words_for(256, bits);
    u64 packed[words_for(256, 12)] = {};
    static_assert(std::bit_width(kMostSections * 16) == 12);
    for (u32 i = 0; i < 256; ++i) words_set(packed, bits, i, map.get(i));
    p = put_varint(p, type);
    p = put_varint(p, words);
    for (u32 i = 0; i < words; ++i) p = put_be64(p, packed[i]);
    return p;
}
constexpr usize kColumnMapMost = 2 + 8 * words_for(256, 12);

// ClientboundLightUpdatePacketData.prepareSectionData for every requested section of one layer.
template <class S>
void classify(const typename S::Chunk& c, bool sky, const typename S::Mask& filter, typename S::Mask& data,
              typename S::Mask& empty) {
    typename S::Mask written = {}, nought = {};  // (of its own: what is written through a reference is written each time)
    for (u32 li = 0; li < c.light_count; ++li) {
        const LightLayer& l = sky ? c.sky_layer(li) : c.block_layer(li);
        if (!S::has(filter, li) || !l.present()) continue;
        S::add(l.vanilla_empty() ? nought : written, li);
    }
    data = written, empty = nought;
}

// Strategy.createForBiomes: one biome is no bits; up to 256 are a palette of 1 to 8 bits an entry; more are the registry's ids at
// their full width. 4096 blocks in vanilla's word layout.
u32 biome_wire_bits(const BiomeSection& b) {
    return b.bits != BiomeSection::kDirectBits ? b.bits
                                               : static_cast<u32>(std::bit_width(proto::reg::worldgen_biome::count() - 1));
}

u8* put_biomes(u8* p, u32 biome, const BiomeSection* b) {
    if (LIKELY(!b || b->bits == 0)) {
        p = put_u8(p, 0);
        return put_varint(p, biome);
    }
    const u32 bits = biome_wire_bits(*b);
    p = put_u8(p, static_cast<u8>(bits));
    if (UNLIKELY(b->bits == BiomeSection::kDirectBits)) {
        const u32 per = 64 / bits;
        for (u32 i = 0; i < kSectionVolume;) {
            u64 word = 0;
            for (u32 k = 0; k < per && i < kSectionVolume; ++k, ++i) word |= u64{b->at(i)} << (k * bits);
            p = put_be64(p, word);
        }
        return p;
    }
    p = put_varint(p, b->count);
    for (u32 i = 0; i < b->count; ++i) p = put_varint(p, b->palette()[i]);
    return put_words(p, b->data, bits);
}

usize biomes_size(u32 biome, const BiomeSection* b) {
    if (LIKELY(!b || b->bits == 0)) return 1 + varint_size(biome);
    usize n = 1 + 8 * words_for(kSectionVolume, biome_wire_bits(*b));
    if (UNLIKELY(b->bits == BiomeSection::kDirectBits)) return n;
    n += varint_size(b->count);
    for (u32 i = 0; i < b->count; ++i) n += varint_size(b->palette()[i]);
    return n;
}

}  // namespace

usize biomes_wire_size(const Chunk& c) {
    usize n = 0;
    for (u32 si = 0; si < c.sections_count; ++si) n += biomes_size(c.biome_of(si), c.biomes ? &c.biomes[si] : nullptr);
    return n;
}
u8* put_chunk_biomes(u8* p, const Chunk& c) {
    for (u32 si = 0; si < c.sections_count; ++si) p = put_biomes(p, c.biome_of(si), c.biomes ? &c.biomes[si] : nullptr);
    return p;
}

usize section_wire_size(const Section& s, u32 biome, const BiomeSection* biomes) {
    return 4 + block_states_size(s) + biomes_size(biome, biomes);
}

u8* put_section(u8* p, const Section& s, u32 biome, const BiomeSection* biomes) {
    p = put_be16(p, s.non_air);
    p = put_be16(p, s.fluids);
    p = put_block_states(p, s);
    return put_biomes(p, biome, biomes);
}

namespace {

template <class S>
usize light_bound_of(const typename S::Chunk& c, const typename S::Mask& sky_mask, const typename S::Mask& block_mask) {
    typename S::Mask sky = {}, block = {}, es = {}, eb = {};
    classify<S>(c, true, sky_mask, sky, es);
    classify<S>(c, false, block_mask, block, eb);
    return 4 * kMostBits<S> + 2 * kVarIntMaxBytes +
           static_cast<usize>(S::count(sky) + S::count(block)) * (2 + LightLayer::kBytes);
}

template <class S>
u8* put_light_of(u8* p, const typename S::Chunk& c, const typename S::Mask& sky_mask, const typename S::Mask& block_mask) {
    typename S::Mask sky = {}, block = {}, empty_sky = {}, empty_block = {};
    classify<S>(c, true, sky_mask, sky, empty_sky);
    classify<S>(c, false, block_mask, block, empty_block);
    p = put_bit_set(p, sky);
    p = put_bit_set(p, block);
    p = put_bit_set(p, empty_sky);
    p = put_bit_set(p, empty_block);
    p = put_layers<S>(p, c, true, sky);
    return put_layers<S>(p, c, false, block);
}

}  // namespace

usize light_wire_bound(const Chunk& c, u32 sky_mask, u32 block_mask) {
    DCHECK(!c.tall());
    return light_bound_of<Ordinary>(c, sky_mask, block_mask);
}
u8* put_light(u8* p, const Chunk& c, u32 sky_mask, u32 block_mask) {
    DCHECK(!c.tall());
    return put_light_of<Ordinary>(p, c, sky_mask, block_mask);
}

namespace {

// A block entity without its tag.
constexpr usize kBareBlockEntity = 1 + 2 + kVarIntMaxBytes + 1;
// What there is but the sections, their light and the block entities.
template <class S>
constexpr usize kBareHead =
    kVarIntMaxBytes + 8 + 1 + 3 * (S::kTall ? kColumnMapMost + 1 : 2 + 2 + 8 * kHeightmapWords) + 5 + kVarIntMaxBytes;

// The body of a chunk's packet without its block entities' tags - a byte for each says that there is none.
template <class S>
usize bare_body_bound(const typename S::Chunk& c) {
    usize n = kBareHead<S> + static_cast<usize>(c.block_entity_count) * kBareBlockEntity;
    for (u32 si = 0; si < c.sections_count; ++si)
        n += section_wire_size(c.sections[si], c.biome[si], c.biomes ? &c.biomes[si] : nullptr);
    return n + light_bound_of<S>(c, S::all(), S::all());
}
// ...is no more than this, whatever the chunk is - an ordinary one -: a block entity in every block, every section written out,
// every light layer there.
constexpr usize kMostSection = 4 + 1 + 2 * kSectionVolume + 1 + 2 * kSectionVolume;
constexpr usize kBareBodyMost = 1024 + 5 + 3 * 8 * kHeightmapWords + kMaxSections * kSectionVolume * kBareBlockEntity +
                                kMaxSections * kMostSection + 2 * kMaxLightSections * (2 + LightLayer::kBytes);
static_assert(kBareBodyMost < kMaxFrame, "a chunk without its block entities' tags always fits a frame");

// Which of a chunk's sections are told, and how many of its block entities: all, of any ordinary chunk.
struct Told {
    u32 from = 0;              // the sections from here up are what they are; those under it are air
    u32 block_entities = ~0u;  // the first so many of its list
    usize bound = 0;           // bare_body_bound, of this
};
template <class S>
Told told_of(const typename S::Chunk& c, usize most) {
    Told out{0, c.block_entity_count, bare_body_bound<S>(c)};
    if constexpr (S::kTall) {
        // ClientboundLevelChunkPacketData.TWO_MEGABYTES: the most a client takes of sections.
        constexpr usize kMostSections = usize{2} << 20, kAirSection = 4 + 2 + 1 + kVarIntMaxBytes;
        usize sections = 0;
        for (u32 si = 0; si < c.sections_count; ++si)
            sections += section_wire_size(c.sections[si], c.biome[si], c.biomes ? &c.biomes[si] : nullptr);
        if (LIKELY(out.bound <= most && sections <= kMostSections)) return out;
        out.block_entities = std::min(c.block_entity_count, 32768u);
        usize left = most - kBareHead<S> - out.block_entities * kBareBlockEntity - 4 * kMostBits<S> - 2 * kVarIntMaxBytes -
                     c.sections_count * kAirSection;
        usize room = kMostSections - c.sections_count * kAirSection;
        const auto light_of = [&](u32 li) {
            usize n = 0;
            for (const LightLayer* const l : {&c.sky_layer(li), &c.block_layer(li)})
                n += l->present() && !l->vanilla_empty() ? 2 + LightLayer::kBytes : 0;
            return n;
        };
        out.from = c.sections_count;
        left -= light_of(c.sections_count + 1u);  // (what is over the world)
        while (out.from != 0) {
            const u32 si = out.from - 1;
            const usize its = section_wire_size(c.sections[si], c.biome[si], c.biomes ? &c.biomes[si] : nullptr);
            const usize with_light = its + light_of(si + 1);
            if (its > room || with_light > left) break;
            room -= its, left -= with_light, --out.from;
        }
        out.bound = most;
    }
    return out;
}

template <class S>
usize tags_len(const typename S::Chunk& c) {
    usize n = 0;
    if (c.block_entity_tags)
        for (u32 i = 0; i < c.block_entity_count; ++i) n += c.block_entity_tags[i].len;
    return n;
}

}  // namespace

usize chunk_body_bound(const Chunk& c) {
    return with_way(c.sections_count, [&]<class S>(S) { return bare_body_bound<S>(S::of(c)) + tags_len<S>(S::of(c)); });
}

namespace {

template <class S>
TagCut cut_tags(const typename S::Chunk& c, usize most, const Told& told) {
    if (LIKELY(!c.block_entity_tags || told.bound + tags_len<S>(c) <= most)) return {};
    // (Where not even all of its block entities are told, no tag is: whoever sends the rest behind it goes by TagCut::takes,
    // which knows a tag by its length and not whose it is.)
    if constexpr (S::kTall)
        if (UNLIKELY(told.block_entities < c.block_entity_count)) return {3, 0};
    std::vector<u32> lens;
    for (u32 i = 0; i < told.block_entities; ++i)
        if (c.block_entity_tags[i].len > 2) lens.push_back(c.block_entity_tags[i].len);
    std::sort(lens.begin(), lens.end());
    usize n = told.bound, kept = 0;
    while (kept < lens.size() && n + lens[kept] <= most) n += lens[kept++];
    if (kept == lens.size()) return {};
    const auto first = std::lower_bound(lens.begin(), lens.end(), lens[kept]);
    return {lens[kept], static_cast<u32>(kept) - static_cast<u32>(first - lens.begin())};
}

template <class S>
u8* put_chunk(u8* p, const typename S::Chunk& c, TagCut cut, const Told& told) {
    p = put_be32(p, static_cast<u32>(c.x));
    p = put_be32(p, static_cast<u32>(c.z));
    // The three Heightmap.Types with Usage.CLIENT. It is a map on the wire: the order is free.
    p = put_varint(p, 3);
    if (!S::kTall && LIKELY(c.sections_count >= 16)) {
        if constexpr (!S::kTall) {
            p = put_column_map(p, kWorldSurface, c.world_surface);
            p = put_column_map(p, kMotionBlocking, c.motion_blocking);
            p = put_column_map(p, kMotionBlockingNoLeaves, c.motion_blocking_no_leaves);
        }
    } else {
        p = pack_column_map(p, kWorldSurface, c.world_surface, c.sections_count);
        p = pack_column_map(p, kMotionBlocking, c.motion_blocking, c.sections_count);
        p = pack_column_map(p, kMotionBlockingNoLeaves, c.motion_blocking_no_leaves, c.sections_count);
    }

    // (Of an ordinary chunk `from` is nought and known to be: nothing is asked for it.)
    const u32 from = S::kTall ? told.from : 0;
    const Section air;
    usize size = 0;
    const auto biomes_of = [&](u32 si) { return c.biomes ? &c.biomes[si] : nullptr; };
    for (u32 si = 0; si < from; ++si) size += section_wire_size(air, c.biome[si], nullptr);
    for (u32 si = from; si < c.sections_count; ++si) size += section_wire_size(c.sections[si], c.biome[si], biomes_of(si));
    p = put_varint(p, static_cast<u32>(size));
    [[maybe_unused]] const u8* start = p;
    for (u32 si = 0; si < from; ++si) p = put_section(p, air, c.biome[si], nullptr);
    for (u32 si = from; si < c.sections_count; ++si) p = put_section(p, c.sections[si], c.biome[si], biomes_of(si));
    DCHECK(static_cast<usize>(p - start) == size);

    // ClientboundLevelChunkPacketData.BlockEntityInfo: packed x/z, y, type, and the block entity's
    // update tag - BlockEntity.getUpdateTag(), which is empty for most types (a chest and a
    // furnace keep their contents to themselves), and an empty tag travels as "no tag": one
    // TAG_End (FriendlyByteBuf.writeNbt(null)). A sign's is its text.
    const u32 block_entities = S::kTall ? told.block_entities : c.block_entity_count;
    p = put_varint(p, block_entities);
    for (u32 i = 0; i < block_entities; ++i) {
        const BlockEntityRef& be = c.block_entities[i];
        p = put_u8(p, be.xz);
        p = put_be16(p, static_cast<u16>(be.y));
        p = put_varint(p, be.type);
        // ("tag.isEmpty() ? null : tag": a compound of nothing - a head nobody named - is no tag either.)
        const u32 len = c.block_entity_tags ? c.block_entity_tags[i].len : 0;
        if (len > 2 && LIKELY(cut.takes(len)))
            p = put_bytes(p, c.block_entity_tags[i].bytes, len);
        else
            p = put_u8(p, 0);
    }
    typename S::Mask light = S::all();
    if constexpr (S::kTall)
        if (UNLIKELY(from != 0)) light = from < c.sections_count ? S::run(from + 1, S::kLight - 1) : typename S::Mask{};
    return put_light_of<S>(p, c, light, light);
}

template <class S>
TagCut write_body_of(base::ByteBuf& out, const typename S::Chunk& c, usize most) {
    const Told told = told_of<S>(c, most);
    const TagCut cut = cut_tags<S>(c, most, told);
    u8* p = out.reserve(std::min(told.bound + tags_len<S>(c), most));
    out.commit(put_chunk<S>(put_varint(p, ids::play::cb::kLevelChunkWithLight), c, cut, told));
    return cut;
}

template <class S>
TagCut write_packet_of(base::ByteBuf& out, i32 threshold, const typename S::Chunk& c, bool sure) {
    TagCut cut;
    const auto framed = [&](usize most) {
        const Told told = told_of<S>(c, most);
        cut = cut_tags<S>(c, most, told);
        FrameMark m;
        u8* p = frame_begin(out, threshold, std::min(told.bound + tags_len<S>(c), most), m);
        return frame_end(out, threshold, m, put_chunk<S>(put_varint(p, ids::play::cb::kLevelChunkWithLight), c, cut, told));
    };
    // What is more than a frame holds as it is may deflate to one.
    if (threshold >= 0 && !sure && framed(kMaxBody)) return cut;
    [[maybe_unused]] const bool fits = framed(kMaxFrame - 1);
    DCHECK(fits);
    return cut;
}

template <class S>
void write_light_of(base::ByteBuf& out, i32 threshold, const typename S::Chunk& c, const typename S::Mask& sky_mask,
                    const typename S::Mask& block_mask) {
    FrameMark m;
    u8* p = frame_begin(out, threshold, light_bound_of<S>(c, sky_mask, block_mask) + 3 * kVarIntMaxBytes, m);
    p = put_varint(p, ids::play::cb::kLightUpdate);
    p = put_varint(p, static_cast<u32>(c.x));
    p = put_varint(p, static_cast<u32>(c.z));
    p = put_light_of<S>(p, c, sky_mask, block_mask);
    frame_end(out, threshold, m, p);
}

}  // namespace

TagCut write_chunk_body(base::ByteBuf& out, const Chunk& c, usize most) {
    return with_way(c.sections_count, [&]<class S>(S) { return write_body_of<S>(out, S::of(c), most); });
}

TagCut write_chunk_packet(base::ByteBuf& out, i32 threshold, const Chunk& c, bool sure) {
    return with_way(c.sections_count, [&]<class S>(S) { return write_packet_of<S>(out, threshold, S::of(c), sure); });
}

void write_light_update(base::ByteBuf& out, i32 threshold, const Chunk& c, u32 sky_mask, u32 block_mask) {
    DCHECK(!c.tall());
    write_light_of<Ordinary>(out, threshold, c, sky_mask, block_mask);
}
void write_light_update_tall(base::ByteBuf& out, i32 threshold, const Chunk& c) {
    with_way(c.sections_count, [&]<class S>(S) {
        const typename S::Chunk& its = S::of(c);
        if (S::any(its.sky_changed | its.block_changed))
            write_light_of<S>(out, threshold, its, its.sky_changed, its.block_changed);
    });
}

}  // namespace world
