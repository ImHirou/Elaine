// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/save/import.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <set>
#include <thread>
#include <tuple>

#include "base/clock.hpp"
#include "base/log.hpp"
#include "nbt/upgrade/upgrade.hpp"
#include "server/commands/storages.hpp"
#include "server/records/scoreboard.hpp"
#include "server/save/import_structures.hpp"
#include "server/save/persist.hpp"
#include "server/save/tag_values.hpp"
#include "world/biomes.hpp"
#include "world/block.hpp"
#include "world/chunk_io.hpp"
#include "world/chunk_ways.hpp"
#include "world/older.hpp"
#include "world/region.hpp"
#include "world/ticks.hpp"

#include PROTO_GEN_DIMENSION_TYPES_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

namespace {

namespace be_type = proto::gen::block_entity_type;
namespace block_kind = proto::gen::block_kind;

constexpr u32 kAnvilSector = 4096;
constexpr u8 kGzip = 1, kZlib = 2, kStored = 3, kLz4 = 4, kExternal = 0x80;

bool read_file(const std::string& path, std::vector<u8>& out) {
    const base::File fd = base::open_file(path.c_str(), base::kOpenRead);
    if (fd < 0) return false;
    const i64 size = base::file_size(fd);
    bool ok = size >= 0;
    if (ok) {
        out.resize(static_cast<usize>(size));
        ok = base::pread_all(fd, out.data(), out.size(), 0);
    }
    base::close_file(fd);
    return ok;
}

std::string_view text(nbt::Tag t) { return t.type == nbt::kString ? t.str() : std::string_view{}; }
// CompoundTag.getIntOr(name, 0): a number as an int, 0 for anything else - or for nothing.
i32 num(nbt::Tag t) { return t.numeric() ? t.int_value() : 0; }

// A world of vanilla's is of any version that a world of ours may be of (world/older.hpp): it has names, and what else is other
// in one is little - a chunk's version is its own, for vanilla writes a chunk anew when it changes and not before.
constexpr i32 kBiomesOfBlocks = 5116;
bool can_import(i32 version, std::string_view what, std::string& err) {
    const world::older::Numbers* old = nullptr;
    if (world::older::numbers_of(version, old)) return true;
    err = std::string(what) + " was saved by data version " + std::to_string(version) + ", this server reads those of 26.3 (" +
          std::to_string(world::older::kUnsaid) + ") to " + std::string(proto::gen::kVersionName) + " (" +
          std::to_string(proto::gen::kWorldVersion) + "): " +
          (version > proto::gen::kWorldVersion
               ? "it is of a newer version of the game"
               : "open the world in that version of vanilla first, and let it save every chunk (forceUpgrade)");
    return false;
}

// The tag in network form: its type, then the bytes nbt::Doc::write gives it.
void append_tag(nbt::Doc& doc, nbt::Tag t, base::ByteBuf& out) {
    const u8 type = t.type;
    out.append(&type, 1);
    doc.write(t, out);
}

// ---------------------------------------------------------------------------- a region file

// The bytes of chunk `index` of an Anvil region, inflated. 1: there they are; 0: no such chunk;
// -1: the file is not what it says (RegionFile.getChunkDataInputStream).
int anvil_chunk(const std::vector<u8>& file, const std::string& mca, i32 cx, i32 cz, u32 index, std::vector<u8>& out,
                std::string& err) {
    if (file.size() < 2 * kAnvilSector) return 0;
    const u32 location = load_be32(file.data() + 4 * index);
    if (location == 0) return 0;
    const u64 at = static_cast<u64>(location >> 8) * kAnvilSector;
    if (at + 5 > file.size()) {
        err = "its header points past the end of the file";
        return -1;
    }
    const u32 length = load_be32(file.data() + at);
    const u8 version = file[at + 4];
    if (length == 0) return 0;  // "allocated, but stream is missing"
    std::span<const u8> stored{file.data() + at + 5, length - 1};
    std::vector<u8> external;
    if (version & kExternal) {
        // A chunk too large for 255 sectors: c.<x>.<z>.mcc beside the region file.
        const std::string path =
            std::filesystem::path(mca).parent_path().string() + "/c." + std::to_string(cx) + "." + std::to_string(cz) + ".mcc";
        if (!read_file(path, external)) {
            err = path + " is missing";
            return -1;
        }
        stored = external;
    } else if (at + 4 + length > file.size()) {
        err = "it ends past the end of the file";
        return -1;
    }
    switch (version & ~kExternal) {
        case kGzip:
            if (world::inflate_gzip(stored, out)) return 1;
            break;
        case kZlib:
            if (world::inflate_zlib(stored, out)) return 1;
            break;
        case kStored: out.assign(stored.begin(), stored.end()); return 1;
        case kLz4:
            err =
                "it is compressed with lz4, which this server does not read: set region-file-compression=deflate "
                "and let vanilla save the world again (its forceUpgrade rewrites every chunk)";
            return -1;
        default: break;
    }
    if (err.empty()) err = "it does not decompress";
    return -1;
}

// ---------------------------------------------------------------------------- a chunk

// BlockState.CODEC: a block's name for its default state, or {id, properties}. A property that is
// missing, or names no value, has the default state's (StateDefinition.appendPropertyCodec).
bool state_of(nbt::Tag t, world::BlockState& out, std::string& err) {
    nbt::Tag props{};
    std::string_view name = text(t);
    if (t.type == nbt::kCompound) {
        name = text(t.get("id"));
        props = t.get("properties");
    }
    const u32 block = world::find_block(name);
    if (block == world::kNoId) {
        err = "a block that does not exist: '" + std::string(name) + "'";
        return false;
    }
    const world::BlockInfo& info = world::block_info(block);
    out = info.default_state;
    if (props.type != nbt::kCompound) return true;
    const u32 offset = static_cast<u32>(info.default_state - info.first_state);
    u32 state = info.first_state;
    for (u32 i = 0; i < world::block_property_count(block); ++i) {
        const world::BlockProperty p = world::block_property(block, i);
        u32 index = offset / p.stride % static_cast<u32>(p.values.size());
        const std::string_view value = text(props.get(p.name));
        for (u32 k = 0; k < p.values.size(); ++k)
            if (p.values[k] == value) index = k;
        state += index * p.stride;
    }
    out = static_cast<world::BlockState>(state);
    return true;
}

// One PalettedContainer as SimpleBitStorage packs it: `bits` wide entries, 64 / bits to a long.
// Calls put(i, palette index) for each of `count` entries; false for an index past the palette.
template <class Put>
bool unpack_longs(nbt::Tag data, u32 bits, u32 count, u32 palette, Put&& put) {
    if (data.type != nbt::kLongArray || data.size() != world::words_for(count, bits)) return false;
    const u8* longs = data.payload() + 4;
    const u32 per = 64 / bits;
    const u64 mask = (1ull << bits) - 1;
    for (u32 i = 0, w = 0; i < count; ++w) {
        const u64 v = load_be64(longs + 8ull * w);
        for (u32 k = 0; k < per && i < count; ++k, ++i) {
            const u32 index = static_cast<u32>((v >> (k * bits)) & mask);
            if (index >= palette) return false;
            put(i, index);
        }
    }
    return true;
}

// block_states: a palette of states and, for more than one, indices of max(4, ceillog2(n)) bits
// (Strategy.createForBlockStates).
bool read_blocks(nbt::Tag container, world::Section& section, world::SectionAllocator& alloc, std::string& err) {
    const nbt::Tag palette = container.get("palette");
    if (palette.type != nbt::kList || palette.size() == 0) {
        err = "block states without a palette";
        return false;
    }
    std::vector<world::BlockState> states(palette.size());
    u32 n = 0;
    for (const nbt::Tag entry : palette.elements())
        if (!state_of(entry, states[n++], err)) return false;
    if (n == 1) {
        section.fill(alloc, states[0]);
        return true;
    }
    world::BlockState all[world::Section::kVolume];
    const u32 bits = std::max<u32>(4, static_cast<u32>(std::bit_width(n - 1)));
    if (!unpack_longs(container.get("data"), bits, world::Section::kVolume, n,
                      [&](u32 i, u32 index) { all[i] = states[index]; })) {
        err = "block states whose data does not fit their palette";
        return false;
    }
    section.assign(alloc, all);
    return true;
}

// The biomes of a section: the same, of ceillog2(n) bits (Strategy.createForBiomes, createForNoiseBiomes). `all`: of its 4096
// blocks, or of its 64 cells of four (y << 4 | z << 2 | x), which was all a chunk had up to 26.3.
bool read_biomes(nbt::Tag container, std::span<u16> all, bool& one, std::string& err) {
    const nbt::Tag palette = container.get("palette");
    if (palette.type != nbt::kList || palette.size() == 0 || palette.size() > all.size()) {
        err = "biomes without a palette, or with more of it than there can be";
        return false;
    }
    std::vector<u16> ids(palette.size());
    u32 n = 0;
    for (const nbt::Tag entry : palette.elements()) {
        const u32 id = world::find_biome(text(entry));
        if (id == world::kNoId) {
            err = "a biome that does not exist: '" + std::string(text(entry)) + "'";
            return false;
        }
        ids[n++] = static_cast<u16>(id);
    }
    one = n == 1;
    if (one) {
        std::fill(all.begin(), all.end(), ids[0]);
        return true;
    }
    if (!unpack_longs(container.get("data"), static_cast<u32>(std::bit_width(n - 1)), static_cast<u32>(all.size()), n,
                      [&](u32 i, u32 index) { all[i] = ids[index]; })) {
        err = "biomes whose data does not fit their palette";
        return false;
    }
    return true;
}
bool read_block_biomes(nbt::Tag container, world::Chunk& c, u32 si, world::ChunkArena& arena, std::string& err) {
    u16 all[world::kSectionVolume];
    bool one = false;
    if (!read_biomes(container, all, one, err)) return false;
    c.biome_of(si) = all[0];
    if (one) return true;
    const world::BiomeSection made = world::pack_biomes(all, c.biome_of(si), [&](usize bytes) { return arena.alloc(bytes); });
    if (made.bits == 0) return true;
    if (!c.biomes) c.biomes = world::biome_row_in(arena, c.sections_count);
    c.biomes[si] = made;
    return true;
}

// SkyLight / BlockLight: 2048 bytes, a DataLayer's own layout.
bool read_light(nbt::Tag bytes, world::LightLayer& layer, world::ChunkArena& arena, std::string& err) {
    if (!bytes) return true;
    if (bytes.type != nbt::kByteArray || bytes.size() != world::LightLayer::kBytes) {
        err = "a light layer that is not 2048 bytes";
        return false;
    }
    u8* a = static_cast<u8*>(arena.alloc(world::LightLayer::kBytes));
    std::memcpy(a, bytes.payload() + 4, world::LightLayer::kBytes);
    layer.v = reinterpret_cast<uintptr_t>(a);
    return true;
}

// ---------------------------------------------------------------------------- block entities

struct PlainStack {
    u32 item = 0, count = 0;
};

bool is_number(nbt::Tag t) { return t.numeric(); }
bool empty_compound(nbt::Tag t) { return t.type == nbt::kCompound && t.size() == 0; }

// "Items" as ContainerHelper.loadAllItems reads it, if every stack is one this server holds as
// vanilla does: an item by its name, a count, no components.
bool plain_items(nbt::Tag items, PlainStack* stacks, u32 slots) {
    if (!items) return true;
    if (items.type != nbt::kList) return false;
    for (const nbt::Tag stack : items.elements()) {
        if (stack.type != nbt::kCompound) return false;
        i64 slot = -1, count = 1;
        u32 item = world::kNoId;
        for (const nbt::Tag e : stack.entries()) {
            const std::string_view key = e.name();
            if (key == "Slot" && is_number(e)) {
                slot = e.as_long();
            } else if (key == "id" && e.type == nbt::kString) {
                item = world::find_item(e.str());
            } else if (key == "count" && is_number(e)) {
                count = e.as_long();
            } else if (!(key == "components" && empty_compound(e))) {
                return false;
            }
        }
        if (slot < 0 || slot >= slots || item == world::kNoId || item == 0 || count < 1 || count > 99) return false;
        if (stacks[slot].count) return false;  // a slot named twice: the first would be lost
        stacks[slot] = {item, static_cast<u32>(count)};
    }
    return true;
}

// A block entity or an entity of a chunk that an older version wrote, as this one writes it (nbt/upgrade): `now` holds it where
// it is another than it was.
nbt::Tag brought_up(nbt::upgrade::What what, nbt::Doc& doc, nbt::Tag tag, i32 version, nbt::Doc& now, base::ByteBuf& held) {
    if (LIKELY(version >= proto::gen::kWorldVersion) || tag.type != nbt::kCompound) return tag;
    base::ByteBuf was;
    append_tag(doc, tag, was);
    held.clear();
    if (!nbt::upgrade::in_bytes(what, {}, {was.data, was.len}, version, held)) return tag;
    return now.parse({held.data, held.len}, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone ? now.root() : tag;
}

struct Converted {
    base::ByteBuf records;
    u32 count = 0;
};

// One entry of block_entities. Where the block has no block entity, or the tag names no type,
// vanilla drops it when it loads the chunk (LevelChunk.setBlockEntity, BlockEntity.loadStatic):
// so does this.
void convert_block_entity(nbt::Doc& doc, nbt::Tag tag, const world::Chunk& c, const world::Layout& l, Converted& out,
                          ImportStats& stats) {
    if (tag.type != nbt::kCompound) return;
    const u32 type = world::find_block_entity_type(text(tag.get("id")));
    // BlockEntity.getPosFromTag: one found in the wrong chunk is taken to be in this one.
    const u32 lx = static_cast<u32>(num(tag.get("x"))) & 15, lz = static_cast<u32>(num(tag.get("z"))) & 15;
    const i32 y = num(tag.get("y"));
    const u32 si = static_cast<u32>(java_sub(y, l.min_y) >> 4);  // (any int)
    if (type == world::kNoId || si >= l.sections) return;
    const world::BlockState state = c.sections[si].get(lx, static_cast<u32>(y & 15), lz);
    if (!(world::flags_of(state) & world::state::kBlockEntity)) return;
    const u32 kind = world::block_info_of(state).kind;
    const u8 xz = static_cast<u8>(lx << 4 | lz);

    // A block entity of the type its block has: a chest of any kind, a barrel, a shulker box; a furnace, a smoker, a blast
    // furnace.
    const bool own_type = type == world::block_info_of(state).block_entity;
    const bool chest = (kind == block_kind::kChest || kind == block_kind::kBarrel || kind == block_kind::kShulkerBox) && own_type;
    const bool furnace = kind == block_kind::kFurnace && own_type;
    PlainStack stacks[27];
    i32 timers[4] = {0, 0, 0, 0};  // lit remaining, lit total, cooking, cooking total: AbstractFurnaceBlockEntity.dataAccess
    float speed = 1.0f;            // speedMultiplier: of the fuel that burns
    nbt::Tag recipes{};
    bool plain = chest || furnace;
    if (plain) {
        // Every entry is one that is read here, or the block entity is kept as it is: a name, a
        // lock, a loot table, components change what vanilla does with it.
        for (const nbt::Tag e : tag.entries()) {
            const std::string_view key = e.name();
            if (key == "id" || key == "x" || key == "y" || key == "z") continue;
            if (key == "keepPacked" && is_number(e) && e.as_int() == 0) continue;
            if (key == "components" && empty_compound(e)) continue;
            if (key == "Items" && plain_items(e, stacks, chest ? 27 : 3)) continue;
            if (furnace && is_number(e)) {
                if (key == "lit_time_remaining") {
                    timers[0] = e.int_value();
                    continue;
                }
                if (key == "lit_total_time") {
                    timers[1] = e.int_value();
                    continue;
                }
                if (key == "cooking_time_spent") {
                    timers[2] = e.int_value();
                    continue;
                }
                if (key == "cooking_total_time") {
                    timers[3] = e.int_value();
                    continue;
                }
                if (key == "speed_multiplier") {  // ValueInput.getFloatOr: any number, as a float
                    speed = e.as_float();
                    continue;
                }
            }
            // What a furnace has cooked - the experience it owes - changes nothing it does here: kept beside it.
            if (furnace && key == "RecipesUsed" && e.type == nbt::kCompound) {
                recipes = e;
                continue;
            }
            plain = false;
            break;
        }
    }
    ++out.count;
    if (!plain) {
        record::put_block_entity(out.records, xz, y, type, record::kKept);
        base::ByteBuf kept;
        append_tag(doc, tag, kept);
        record::put_counted(out.records, {kept.data, kept.len});
        ++stats.kept_block_entities;
        return;
    }
    ++stats.block_entities;
    record::put_block_entity(out.records, xz, y, type, chest ? record::kChest : record::kFurnace);
    for (u32 i = 0; i < (chest ? 27u : 3u); ++i) record::put_plain_stack(out.records, stacks[i].item, stacks[i].count);
    if (chest) {
        record::put_counted(out.records, {});
        return;
    }
    u8* p = out.records.reserve(20);
    for (const i32 t : timers) p = proto::put_be32(p, static_cast<u32>(t));
    out.records.commit(proto::put_f32(p, speed));
    base::ByteBuf kept;
    if (recipes && recipes.size()) {
        base::ByteBuf payload;
        doc.write(recipes, payload);
        nbt::Writer w(kept);
        w.root(nbt::kCompound);
        w.put_raw("RecipesUsed", nbt::kCompound, {payload.data, payload.len});
        w.end_compound();
    }
    record::put_counted(out.records, {kept.data, kept.len});
}

void put_u32(base::ByteBuf& out, u32 v) {
    u8* p = out.reserve(4);
    store_le<u32>(p, v);
    out.commit(p + 4);
}

}  // namespace

// A fluid's id by its name; kNoId: none is called so. (Not the empty one: nothing ticks it.) What flowed was a fluid of its own
// until 26.4 (FluidRenameFix).
static u32 find_fluid(std::string_view name) {
    if (name == "minecraft:flowing_water") name = "minecraft:water";
    if (name == "minecraft:flowing_lava") name = "minecraft:lava";
    for (u32 f = 1; f < world::fluid::kCount; ++f)
        if (name == world::fluid::kNames[f]) return f;
    return world::kNoId;
}

// A vanilla chunk's `block_ticks` or `fluid_ticks` as ours (SavedTick.codec: `i` the block or the fluid by name, `x` `y` `z`,
// `t` the game ticks until it is due, `p` its priority), in the order they are there (LevelChunkTicks.unpack): what vanilla saved
// in the middle of something goes on with it - a clock of repeaters runs, a button comes up again, water flows. A tick that lies
// in another chunk is passed over, as vanilla passes it over (SavedTick.filterTickListForChunk). False - and nothing
// taken - if the list holds anything this server cannot make its own: then it is kept as it is.
static bool convert_ticks(nbt::Tag list, u32 (*type_of)(std::string_view), i32 cx, i32 cz, const world::Layout& l,
                          base::ByteBuf& out) {
    if (list.type != nbt::kList) return false;
    std::vector<world::SavedTick> ticks;
    for (const nbt::Tag e : list.elements()) {
        if (e.type != nbt::kCompound) return false;
        const u32 type = type_of(text(e.get("i")));
        const nbt::Tag x = e.get("x"), y = e.get("y"), z = e.get("z"), delay = e.get("t"), priority = e.get("p");
        if (type == world::kNoId || !x.numeric() || !y.numeric() || !z.numeric() || !delay.numeric() || !priority.numeric())
            return false;
        if (priority.as_int() < world::kTickPriorityMin || priority.as_int() > world::kTickPriorityMax) return false;
        if (x.as_int() >> 4 != cx || z.as_int() >> 4 != cz) continue;
        const i32 up = java_sub(y.as_int(), l.min_y);
        if (up < 0 || up >= static_cast<i32>(l.sections * 16)) return false;
        ticks.push_back({type, static_cast<u8>(x.as_int() & 15), static_cast<u8>(z.as_int() & 15), static_cast<u32>(up),
                         delay.as_int(), static_cast<i8>(priority.as_int())});
    }
    world::write_saved_ticks(ticks, out, world::ticks_need_height(l.sections));
    return true;
}

// `PostProcessing`, of a chunk that vanilla finished and that never ticked - there is a ring of them about all that was explored
// -: a list a section, from the lowest, of the blocks that are to be let flow when it first does
// (ProtoChunk.packOffsetCoordinates: x | y << 4 | z << 8), as our own generator leaves them (Chunk::post_process). Of a section
// no more than it has blocks.
static bool convert_marks(nbt::Tag list, const world::Layout& l, base::ByteBuf& out) {
    if (list.type != nbt::kList) return false;
    u32 si = 0;
    for (const nbt::Tag marks : list.elements()) {
        u32 left = world::Section::kVolume;
        if (si < l.sections && marks.type == nbt::kList)
            for (const nbt::Tag mark : marks.elements())
                if (mark.numeric() && left != 0) put_u32(out, si << 12 | (static_cast<u32>(mark.as_int()) & 0xFFF)), --left;
        ++si;
    }
    return true;
}

// Whether vanilla had finished it: "Status" of 26.3 is "status" since (MoveNoiseBiomesFix). One that had been finished and was
// being upgraded when it was saved - its cells to be made blocks - says so in "retrogen": all it had is in it (RetroGen:
// target_status), but where the world below nought was still to be made.
//
// That one is of a world of 1.17 or before (ChunkHeightAndBiomeFix): "empty" by its status, whatever is built in it, and to
// become what it was - "heightmaps" was the last before "full" then, and is "spawn" since (RemapChunkStatusFix). One that is to
// become less was never finished, and nobody was ever in it.
enum class Finished : u8 { kNot, kWhole, kFromNoughtUp };
static Finished finished(nbt::Tag terrain) {
    constexpr std::string_view kFull = "minecraft:full";
    const nbt::Tag now = terrain.get("status");
    if (text(now ? now : terrain.get("Status")) == kFull) return Finished::kWhole;
    if (const nbt::Tag old = terrain.get("below_zero_retrogen"); old.type == nbt::kCompound) {
        const std::string_view target = text(old.get("target_status"));
        return target == kFull || target == "minecraft:spawn" ? Finished::kFromNoughtUp : Finished::kNot;
    }
    const nbt::Tag again = terrain.get("retrogen");
    if (again.type != nbt::kCompound) return Finished::kNot;
    const std::string_view target = text(again.get("target_status"));
    if (bool_or(again, "has_below_zero_retrogen", false))
        return target == kFull || target == "minecraft:spawn" ? Finished::kFromNoughtUp : Finished::kNot;
    return target == kFull ? Finished::kWhole : Finished::kNot;
}

bool import_chunk(nbt::Doc& terrain_doc, nbt::Doc& entities_doc, i32 cx, i32 cz, const world::Layout& l, base::ByteBuf& out,
                  ImportStats& stats, std::string& err, const std::vector<world::StructureBox>* boxes) {
    const nbt::Tag terrain = terrain_doc.root(), entity_root = entities_doc.root();
    const i32 version = terrain.type == nbt::kCompound ? num(terrain.get("DataVersion")) : proto::gen::kWorldVersion,
              entities_version =
                  entity_root.type == nbt::kCompound ? num(entity_root.get("DataVersion")) : proto::gen::kWorldVersion;
    if (!can_import(version, "it", err) || !can_import(entities_version, "it", err)) return false;

    // What is kept unread: the chunk's other entries, and its entities.
    static constexpr std::string_view kRead[] = {
        "DataVersion", "Status",   "status",   "retrogen",   "below_zero_retrogen", "xPos",          "yPos",
        "zPos",        "sections", "entities", "Heightmaps", "isLightOn",           "InhabitedTime", "block_entities"};
    const Finished is = terrain.type == nbt::kCompound ? finished(terrain) : Finished::kNot;
    const bool full = is != Finished::kNot;
    base::ByteBuf kept, other, tags, block_ticks, fluid_ticks, marks;
    u32 entities = 0;
    if (full) {
        const bool block_ticks_read = convert_ticks(terrain.get("block_ticks"), &world::find_block, cx, cz, l, block_ticks),
                   fluid_ticks_read = convert_ticks(terrain.get("fluid_ticks"), &find_fluid, cx, cz, l, fluid_ticks),
                   marks_read = convert_marks(terrain.get("PostProcessing"), l, marks);
        nbt::Writer w(other);
        w.root(nbt::kCompound);
        base::ByteBuf payload;
        u32 n = 0;
        for (const nbt::Tag e : terrain.entries()) {
            if (std::find(std::begin(kRead), std::end(kRead), e.name()) != std::end(kRead)) continue;
            if ((block_ticks_read && e.name() == "block_ticks") || (fluid_ticks_read && e.name() == "fluid_ticks") ||
                (marks_read && e.name() == "PostProcessing"))
                continue;
            payload.clear();
            terrain_doc.write(e, payload);
            w.put_raw(e.name(), e.type, {payload.data, payload.len});
            ++n;
        }
        w.end_compound();
        if (n == 0) other.clear();
    }
    const auto keep_entities = [&](nbt::Doc& doc, nbt::Tag list, i32 of) {
        if (list.type != nbt::kList) return;
        base::ByteBuf one, held;
        nbt::Doc now;
        for (const nbt::Tag e : list.elements()) {
            if (e.type != nbt::kCompound) continue;
            one.clear();
            const nbt::Tag it = brought_up(nbt::upgrade::What::kEntity, doc, e, of, now, held);
            append_tag(it.type == nbt::kCompound && it.doc == &now ? now : doc, it, one);
            put_u32(tags, one.len);
            tags.append(one.data, one.len);
            ++entities;
        }
    };
    if (entity_root.type == nbt::kCompound) keep_entities(entities_doc, entity_root.get("Entities"), entities_version);
    // (Until 1.17 they were the chunk's own, and where nobody has been since they are: SerializableChunkData.postLoadChunk.)
    if (full) keep_entities(terrain_doc, terrain.get("entities"), version);
    // What is to be put beneath it has places in it where nothing is to be: `missing_bedrock`, a BitSet's words.
    u8 beneath[1 + 32] = {is == Finished::kFromNoughtUp ? static_cast<u8>(world::kKeptAsImported | world::kNothingBeneath)
                                                        : world::kKeptAsImported};
    if (is == Finished::kFromNoughtUp) {
        const nbt::Tag now = terrain.get("retrogen");
        const nbt::Tag holes = (now ? now : terrain.get("below_zero_retrogen")).get("missing_bedrock");
        u32 word = 0;
        if (holes.type == nbt::kLongArray)
            for (const nbt::Tag w : holes.elements())
                if (word < 4) store_le<u64>(beneath + 1 + 8 * word++, static_cast<u64>(w.as_long()));
        ++stats.of_1_17;
    }
    if (other.len || entities || is == Finished::kFromNoughtUp) {
        kept.append(beneath, is == Finished::kFromNoughtUp ? sizeof beneath : 1);
        put_u32(kept, other.len);
        if (other.len) kept.append(other.data, other.len);
        put_u32(kept, entities);
        if (tags.len) kept.append(tags.data, tags.len);
    }
    stats.entities += entities;

    const std::unique_ptr<world::LoadedChunk> made(world::LoadedChunk::make(l.sections));
    world::LoadedChunk& lc = *made;
    world::Chunk& c = lc.chunk;
    c.x = cx, c.z = cz;
    c.sections_count = static_cast<u8>(l.sections);
    c.light_count = static_cast<u16>(l.sections + 2);
    c.keep = {kept.len, kept.data};
    if (!full) {
        // Nothing of its blocks: only what is kept, if anything is.
        if (terrain.type == nbt::kCompound) ++stats.unfinished;
        if (kept.len) world::encode_kept(c, out);
        return true;
    }
    constexpr u16 kPlains = proto::reg::worldgen_biome::kPlains;  // createForBiomes' default
    world::fill_biome(c, kPlains);
    // (Where they are what 26.3 had, "biomes", or what of that 26.4 has not made blocks of yet, "noise_biomes":
    // MoveNoiseBiomesFix, of data version 5116. What the blocks have is found when the chunk is read, as in a chunk of ours of
    // then: world/store.hpp.)
    const bool of_blocks = version >= kBiomesOfBlocks;
    std::vector<u16> cells;
    if (!of_blocks || text(terrain.get("status")) != "minecraft:full") cells.assign(usize{l.sections} * 64, kPlains);
    world::LightLayer *sky = nullptr, *block = nullptr;
    world::with_way(l.sections, [&]<class S>(S) { sky = S::of(c).sky, block = S::of(c).block; });
    const nbt::Tag sections = terrain.get("sections");
    if (sections.type == nbt::kList) {
        for (const nbt::Tag s : sections.elements()) {
            if (s.type != nbt::kCompound) continue;
            const i32 y = static_cast<i8>(num(s.get("Y")));
            const u32 si = static_cast<u32>(y - l.min_section), li = si + 1;
            if (si < l.sections) {
                if (const nbt::Tag blocks = s.get("block_states"); blocks.type == nbt::kCompound) {
                    if (!read_blocks(blocks, c.sections[si], lc.alloc, err)) return false;
                }
                if (const nbt::Tag biomes = s.get(cells.empty() || !of_blocks ? "biomes" : "noise_biomes");
                    biomes.type == nbt::kCompound) {
                    bool one = false;
                    if (cells.empty() ? !read_block_biomes(biomes, c, si, lc.arena, err)
                                      : !read_biomes(biomes, std::span(cells).subspan(usize{si} * 64, 64), one, err))
                        return false;
                }
            }
            if (li < l.sections + 2) {
                if (!read_light(s.get("BlockLight"), block[li], lc.arena, err)) return false;
                if (l.has_skylight && !read_light(s.get("SkyLight"), sky[li], lc.arena, err)) return false;
            }
        }
    }
    // (One that vanilla was already putting something beneath has that, as far as it came, and is left with it.)
    if (is == Finished::kFromNoughtUp) {
        bool any = l.min_section >= 0;
        for (i32 y = l.min_section; y < 0 && !any; ++y) {
            const world::Section& s = c.sections[static_cast<u32>(y - l.min_section)];
            any = !s.uniform() || s.get(0) != world::kAir;
        }
        if (any) kept.data[32] = world::kKeptAsImported, c.keep = {kept.len - 32, kept.data + 32};
    }
    // ChunkStatusTasks.isLighted: a full chunk whose light is on is not lit again. ("getBooleanOr("isLightOn", false)")
    c.status =
        is == Finished::kWhole && bool_or(terrain, "isLightOn", false) ? world::ChunkStatus::Lit : world::ChunkStatus::LightReady;
    c.modified = true;  // not what any generator here would make
    c.post_process = {marks.len, marks.data};
    // "getLongOr("InhabitedTime", 0)"
    if (const nbt::Tag ticks = terrain.get("InhabitedTime"); ticks.numeric()) c.inhabited = std::max<i64>(0, ticks.as_long());
    std::vector<world::StructureBox> held;
    if (boxes) {
        held = *boxes;  // (the chunk is handed bytes it could change)
        c.structure_boxes = {static_cast<u32>(held.size() * sizeof(world::StructureBox)), reinterpret_cast<u8*>(held.data())};
        c.boxes_known = true;
    }

    Converted converted;
    if (const nbt::Tag list = terrain.get("block_entities"); list.type == nbt::kList) {
        base::ByteBuf bytes;
        nbt::Doc now;
        for (const nbt::Tag be : list.elements()) {
            const nbt::Tag it = brought_up(nbt::upgrade::What::kBlockEntity, terrain_doc, be, version, now, bytes);
            convert_block_entity(it.doc == &now ? now : terrain_doc, it, c, l, converted, stats);
        }
    }
    base::ByteBuf block_entities;
    if (converted.count) {
        record::put_block_entities_head(block_entities, converted.count);
        block_entities.append(converted.records.data, converted.records.len);
    }
    world::encode_chunk(c,
                        {.block_entities = {block_entities.data, block_entities.len},
                         .ticks = {block_ticks.data, block_ticks.len},
                         .fluid_ticks = {fluid_ticks.data, fluid_ticks.len}},
                        out, l.min_section, cells.empty() ? nullptr : cells.data());
    ++stats.chunks;
    return true;
}

bool import_region(const std::string& mca, const std::string& entities_mca, i32 rx, i32 rz, const std::string& out_path,
                   const world::Layout& layout, ImportStats& stats, std::string& err) {
    std::vector<u8> terrain_file, entity_file;
    const bool has_terrain = read_file(mca, terrain_file), has_entities = read_file(entities_mca, entity_file);
    if (!has_terrain && !has_entities) return true;

    world::RegionFile region;
    std::vector<std::vector<u8>> blobs;
    std::vector<world::RegionFile::Put> batch;
    usize batched = 0;
    const auto flush = [&]() {
        if (batch.empty()) return true;
        if (region.fd < 0 && !region.open(out_path, true, err)) return false;
        if (!region.write(batch, false, err)) return false;
        batch.clear();
        blobs.clear();
        batched = 0;
        return true;
    };
    // The chunk a structure starts in, for one that it reaches into: of this region, or of the one beside it. (What cannot be
    // read is an error in its own turn.)
    ImportedStarts starts;
    std::vector<world::StructureBox> boxes;
    std::vector<u8> beside_file, start_bytes;
    std::string beside;
    nbt::Doc start;
    const auto start_chunk = [&](i32 cx, i32 cz) {
        const u32 index = static_cast<u32>(cx & 31) + static_cast<u32>(cz & 31) * 32;
        const std::vector<u8>* file = &terrain_file;
        std::string of = mca, ignored;
        if (cx >> 5 != rx || cz >> 5 != rz) {
            of = std::filesystem::path(mca).parent_path().string() + "/r." + std::to_string(cx >> 5) + "." +
                 std::to_string(cz >> 5) + ".mca";
            if (beside != of && !read_file(of, beside_file)) beside_file.clear();
            beside = of;
            file = &beside_file;
        }
        if (anvil_chunk(*file, of, cx, cz, index, start_bytes, ignored) <= 0) return nbt::Tag{};
        return start.parse(start_bytes, nbt::Form::kNamed, nbt::kTrusted) == nbt::Error::kNone ? start.root() : nbt::Tag{};
    };
    std::vector<u8> terrain_bytes, entity_bytes;
    base::ByteBuf chunk;
    for (u32 index = 0; index < world::kRegionChunks; ++index) {
        const i32 cx = rx * 32 + static_cast<i32>(index & 31), cz = rz * 32 + static_cast<i32>(index >> 5);
        const auto fail = [&](const std::string& file) {
            err = file + ", chunk " + std::to_string(cx) + ", " + std::to_string(cz) + ": " + err;
            return false;
        };
        nbt::Doc terrain, entities;
        if (has_terrain) {
            const int got = anvil_chunk(terrain_file, mca, cx, cz, index, terrain_bytes, err);
            if (got < 0) return fail(mca);
            if (got > 0 && terrain.parse(terrain_bytes, nbt::Form::kNamed, nbt::kTrusted) != nbt::Error::kNone) {
                err = "it is not NBT";
                return fail(mca);
            }
        }
        if (has_entities) {
            const int got = anvil_chunk(entity_file, entities_mca, cx, cz, index, entity_bytes, err);
            if (got < 0) return fail(entities_mca);
            if (got > 0 && entities.parse(entity_bytes, nbt::Form::kNamed, nbt::kTrusted) != nbt::Error::kNone) {
                err = "it is not NBT";
                return fail(entities_mca);
            }
        }
        if (!terrain.root() && !entities.root()) continue;
        chunk.clear();
        if (terrain.root()) starts.boxes(terrain.root().get("structures"), cx, cz, start_chunk, boxes);
        if (!import_chunk(terrain, entities, cx, cz, layout, chunk, stats, err, terrain.root() ? &boxes : nullptr))
            return fail(terrain.root() ? mca : entities_mca);
        if (chunk.len == 0) continue;
        blobs.emplace_back(chunk.data, chunk.data + chunk.len);
        batch.push_back({index, {}});
        batched += chunk.len;
        // (The spans are set when the batch goes out: `blobs` may still move its vectors.)
        if (batched >= (32u << 20)) {
            for (usize i = 0; i < batch.size(); ++i) batch[i].raw = blobs[i];
            if (!flush()) return false;
        }
    }
    for (usize i = 0; i < batch.size(); ++i) batch[i].raw = blobs[i];
    if (!flush()) return false;
    if (region.fd >= 0 && !base::sync_file(region.fd)) {
        err = out_path + ": cannot be synced";
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------- points of interest

void import_poi_chunk(nbt::Tag root, i32 cx, i32 cz, std::vector<world::poi::Record>& out) {
    namespace poi = world::poi;
    const nbt::Tag sections = root.type == nbt::kCompound ? root.get("Sections") : nbt::Tag{};
    if (sections.type != nbt::kCompound) return;
    for (const nbt::Tag section : sections.entries()) {
        const nbt::Tag records = section.type == nbt::kCompound ? section.get("Records") : nbt::Tag{};
        if (records.type != nbt::kList) continue;
        for (const nbt::Tag r : records.elements()) {
            if (r.type != nbt::kCompound) continue;
            i32 at[3];
            const nbt::Tag pos = r.get("pos");
            const poi::Types type = poi::types_named(text(r.get("type")), false).value_or(0);
            if (!type || !pos.collection() || pos.size() != 3 || !three_ints(pos, at)) continue;
            if (at[0] >> 4 != cx || at[2] >> 4 != cz) continue;
            // ("free_tickets" is not read: whoever holds the others is not in this world - import.hpp.)
            const u32 id = static_cast<u32>(std::countr_zero(type));
            out.push_back({{at[0], at[1], at[2]}, static_cast<u8>(id), poi::kMaxTickets[id]});
        }
    }
}

// ---------------------------------------------------------------------------- a world

namespace {

// A region file of poi/, on a worker, and the dimension's index it goes into, on the owner's thread.
struct PoiJob {
    std::string mca;
    i32 rx, rz;
    world::poi::Index* index;
    std::vector<world::poi::Record> found;
    u32 unread = 0;
};

void poi_work(base::Task& t) {
    auto* job = static_cast<PoiJob*>(t.data);
    std::vector<u8> file, bytes;
    if (!read_file(job->mca, file)) return;
    std::string err;
    for (u32 i = 0; i < world::kRegionChunks; ++i) {
        const i32 cx = job->rx * 32 + static_cast<i32>(i & 31), cz = job->rz * 32 + static_cast<i32>(i >> 5);
        err.clear();
        const int got = anvil_chunk(file, job->mca, cx, cz, i, bytes, err);
        if (got == 0) continue;
        nbt::Doc doc;
        if (got < 0 || doc.parse(bytes, nbt::Form::kNamed, nbt::kTrusted) != nbt::Error::kNone ||
            !can_import(num(doc.root().get("DataVersion")), "it", err)) {
            ++job->unread;
            continue;
        }
        import_poi_chunk(doc.root(), cx, cz, job->found);
    }
}
void poi_done(base::Task& t) {
    auto* job = static_cast<PoiJob*>(t.data);
    for (const world::poi::Record& r : job->found) job->index->put(r);
    if (job->unread)
        LOG_WARN("%s: the points of interest of %u chunk(s) cannot be read: they are known when the chunks come",
                 job->mca.c_str(), job->unread);
    delete job;
}

struct RegionJob {
    std::string mca, entities_mca, out;
    i32 rx, rz;
    world::Layout layout;
    ImportStats stats;
    std::string err;
    bool ok = false;
    // the owner's
    struct Progress* progress;
};
struct Progress {
    ImportStats stats;
    std::string err;
    u32 done = 0;
};

void region_work(base::Task& t) {
    auto* job = static_cast<RegionJob*>(t.data);
    job->ok = import_region(job->mca, job->entities_mca, job->rx, job->rz, job->out, job->layout, job->stats, job->err);
}
void region_done(base::Task& t) {
    auto* job = static_cast<RegionJob*>(t.data);
    job->progress->stats.add(job->stats);
    ++job->progress->done;
    if (!job->ok && job->progress->err.empty()) job->progress->err = job->err;
    delete job;
}

// The game rules of vanilla that are none here (GameRules.<clinit>: what each is made as; those there are: game_rules.hpp): the
// one of the experiment minecart_improvements, whose carts are not here either. One that the world has set to something else is
// lost with the import, which is done once: said in one line.
constexpr struct {
    std::string_view name;
    i32 standard;
} kRulesNotHere[] = {{"max_minecart_speed", 8}};
void warn_of_rules(nbt::Tag rules) {
    std::string lost;
    for (const auto& rule : kRulesNotHere) {
        if (game_rule_named(rule.name) != kGameRuleCount) continue;  // (it is here by now)
        const nbt::Tag v = rules.get("minecraft:" + std::string(rule.name));
        if (!v.numeric() || v.as_int() == rule.standard) continue;
        if (!lost.empty()) lost += ", ";
        lost += rule.name;
        lost += " = " + std::to_string(v.as_int());
    }
    if (!lost.empty())
        LOG_WARN("game rules of the world that this server does not have, and that hold no more: %s", lost.c_str());
}

bool read_nbt_gz(const std::string& path, std::vector<u8>& bytes, nbt::Doc& doc) {
    std::vector<u8> file;
    return read_file(path, file) && world::inflate_gzip(file, bytes) &&
           doc.parse(bytes, nbt::Form::kNamed, nbt::kTrusted) == nbt::Error::kNone;
}

// A dimension's folder in a world of vanilla's: x/a/b of x:a/b.
std::string folder_in(const std::string& dir, u32 dimension) {
    std::string name(kDimensions[dimension].name);
    std::ranges::replace(name, ':', '/');
    return dir + "/dimensions/" + name;
}

}  // namespace

bool import_world(const std::string& dir, base::Workers& workers, WorldInfo& info, std::string& err) {
    const u64 t0 = base::now_ns();
    std::vector<u8> bytes;
    nbt::Doc level;
    if (!read_nbt_gz(dir + "/level.dat", bytes, level)) {
        err = dir + "/level.dat cannot be read";
        return false;
    }
    const nbt::Tag data = level.root().get("Data");
    if (!can_import(num(data.get("DataVersion")), dir, err)) return false;
    // LevelData.RespawnData: where the world's spawn is, and how one faces there. "input.get("spawn").read(RespawnData.CODEC)
    // .result()": all four of its fields, each as its codec has it, or none of it - what a codec got of a value that it complains
    // of is not taken here, as it is of an entity's tag (save/tag_values.hpp). So three ints and no more, and two angles that
    // are ones (Codec.floatRange(-180, 180) and (-90, 90)).
    if (const nbt::Tag spawn = data.get("spawn"); spawn.type == nbt::kCompound) {
        const nbt::Tag pos = spawn.get("pos"), yaw = spawn.get("yaw"), pitch = spawn.get("pitch");
        const auto within = [](nbt::Tag angle, float most) { return angle.numeric() && std::fabs(angle.as_float()) <= most; };
        // (A dimension nobody has - of a data pack that is not there - leaves the world to find its spawn anew, and so does a
        // place outside the world: BlockPos.CODEC reads any three ints.)
        const u32 in = dimension_named(text(spawn.get("dimension")));
        if (i32 at[3]; pos.collection() && pos.size() == 3 && three_ints(pos, at) && in_spawnable_bounds(at[0], at[1], at[2]) &&
                       in != kNoDimension && within(yaw, 180.0f) && within(pitch, 90.0f)) {
            std::copy_n(at, 3, info.spawn.pos);
            info.spawn.has = true;
            info.spawn.dimension = static_cast<u8>(in);
            info.spawn.yaw = yaw.as_float(), info.spawn.pitch = pitch.as_float();
        }
    }
    // What time it is: the level's count of ticks (LevelData "Time"), and its clocks
    // (data/minecraft/world_clocks.dat: ServerClockManager's saved data - PackedClockStates, a
    // ClockState by clock; what a state leaves out is its default).
    if (const nbt::Tag time = data.get("Time"); time.numeric()) info.kept.time.game_time = std::max<i64>(0, time.as_long());
    std::vector<u8> clock_bytes;
    nbt::Doc clock_doc;
    if (read_nbt_gz(dir + "/data/minecraft/world_clocks.dat", clock_bytes, clock_doc)) {
        const nbt::Tag clocks = clock_doc.root().get("data");
        for (u32 i = 0; i < clock_count(); ++i) {
            const nbt::Tag state = clocks.get(clock_name(i));
            if (state.type != nbt::kCompound) continue;
            Clock c;
            if (const nbt::Tag v = state.get("total_ticks"); v.numeric()) c.total_ticks = v.as_long();
            if (const nbt::Tag v = state.get("partial_tick"); v.numeric()) c.partial_tick = static_cast<float>(v.as_double());
            if (const nbt::Tag v = state.get("rate"); v.numeric()) c.rate = static_cast<float>(v.as_double());
            if (const nbt::Tag v = state.get("paused"); v.numeric()) c.paused = v.as_double() != 0;
            if (c.total_ticks >= 0 && c.partial_tick >= 0.0f && c.partial_tick < 1.0f && c.rate > 0.0f && std::isfinite(c.rate))
                info.kept.time.clocks[i] = c;
        }
    }
    // The weather (data/minecraft/weather.dat: WeatherData.CODEC, whose five have to be there), how far the random sequences have
    // been drawn (random_sequences.dat: RandomSequences.CODEC), and for how long each stopwatch has run (stopwatches.dat).
    std::vector<u8> weather_bytes, sequence_bytes, stopwatch_bytes;
    nbt::Doc weather_doc, sequence_doc, stopwatch_doc;
    const auto entry = [](nbt::Tag tag, const char* name) { return tag.type == nbt::kCompound ? tag.get(name) : nbt::Tag{}; };
    if (read_nbt_gz(dir + "/data/minecraft/weather.dat", weather_bytes, weather_doc)) {
        const nbt::Tag said = entry(weather_doc.root(), "data");
        const nbt::Tag clear = entry(said, "clear_weather_time"), rain = entry(said, "rain_time"),
                       thunder = entry(said, "thunder_time"), raining = entry(said, "raining"),
                       thundering = entry(said, "thundering");
        const auto time = [](nbt::Tag v) { return std::max(0, v.as_int()); };  // (one below nought is over, as nought is)
        if (clear.numeric() && rain.numeric() && thunder.numeric() && raining.numeric() && thundering.numeric())
            info.kept.time.weather = {time(clear), time(rain), time(thunder), raining.as_bool(), thundering.as_bool()};
    }
    if (read_nbt_gz(dir + "/data/minecraft/random_sequences.dat", sequence_bytes, sequence_doc)) {
        const nbt::Tag said = entry(sequence_doc.root(), "data"), all = entry(said, "sequences");
        const auto flag = [&](const char* name) {
            const nbt::Tag v = entry(said, name);
            return !v.numeric() || v.as_bool();
        };
        if (const nbt::Tag salt = entry(said, "salt"); salt.numeric())
            info.kept.sequence_seeds = {salt.as_int(), flag("include_world_seed"), flag("include_sequence_id")};
        if (all.type == nbt::kCompound)
            for (const nbt::Tag sequence : all.entries()) {
                proto::Identifier id;
                const std::string name = nbt::to_utf8(sequence.name());
                const nbt::Tag source = entry(sequence, "source");  // (Xoroshiro128PlusPlus.CODEC: its two halves)
                if (!source.collection() || source.size() != 2 || !proto::parse_identifier(name, id)) continue;
                std::vector<u64> halves;
                for (const nbt::Tag half : source.elements())
                    if (half.numeric()) halves.push_back(static_cast<u64>(half.as_long()));
                if (halves.size() == 2)
                    info.kept.sequences.push_back({std::string(id.ns) + ":" + std::string(id.path), halves[0], halves[1]});
            }
    }
    if (read_nbt_gz(dir + "/data/minecraft/stopwatches.dat", stopwatch_bytes, stopwatch_doc))
        if (const nbt::Tag all = entry(entry(stopwatch_doc.root(), "data"), "stopwatches"); all.type == nbt::kCompound)
            for (const nbt::Tag ran : all.entries()) {
                proto::Identifier id;
                const std::string name = nbt::to_utf8(ran.name());
                if (ran.numeric() && proto::parse_identifier(name, id))
                    info.kept.stopwatches.push_back({std::string(id.ns) + ":" + std::string(id.path), ran.as_long()});
            }
    // The bars of /bossbar (data/minecraft/custom_boss_events.dat: CustomBossEvents' saved data, a CustomBossEvent.Packed by id).
    std::vector<u8> bar_bytes;
    nbt::Doc bar_doc;
    if (read_nbt_gz(dir + "/data/minecraft/custom_boss_events.dat", bar_bytes, bar_doc))
        if (const nbt::Tag bars = bar_doc.root().get("data"); bars.type == nbt::kCompound)
            for (const nbt::Tag bar : bars.entries())
                if (!info.kept.bars.put_kept(nbt::to_utf8(bar.name()), bar))
                    LOG_WARN("the boss bar %s of the world cannot be read: it is left out", nbt::to_utf8(bar.name()).c_str());
    // What `/schedule` has put off (data/minecraft/scheduled_events.dat: TimerQueue's saved data). Which data packs are on was
    // read before all this (server/packs/start.cpp), and the packs lie where they always did.
    std::vector<u8> event_bytes;
    nbt::Doc event_doc;
    if (read_nbt_gz(dir + "/data/minecraft/scheduled_events.dat", event_bytes, event_doc)) {
        const nbt::Tag root = event_doc.root().get("data");
        const nbt::Tag events = root.type == nbt::kCompound ? root.get("events") : nbt::Tag{};
        if (events.type == nbt::kList) {
            for (const nbt::Tag event : events.elements()) {
                if (event.type != nbt::kCompound) continue;
                const nbt::Tag due = event.get("trigger_time"), id = event.get("id"), callback = event.get("callback");
                if (!due.numeric() || id.type != nbt::kString || callback.type != nbt::kCompound) continue;
                // TimerCallbacks.SERVER_CALLBACKS: `minecraft:function` and `minecraft:function_tag`, each {id: ...}
                const std::string type(text(callback.get("type"))), function(text(callback.get("id"))),
                    name = nbt::to_utf8(id.str());
                const bool tag = type == "minecraft:function_tag" || type == "function_tag";
                proto::Identifier of;
                if ((!tag && type != "minecraft:function" && type != "function") || function.empty() ||
                    !proto::parse_identifier(function, of) || proto::utf16_units(name) < 0)
                    continue;
                info.kept.scheduled.push_back({due.as_long(), name, std::string(of.ns) + ":" + std::string(of.path), tag});
            }
        }
    }
    // When a trader comes (data/minecraft/wandering_trader.dat: WanderingTraderData's saved data).
    std::vector<u8> trader_bytes;
    nbt::Doc trader_doc;
    if (read_nbt_gz(dir + "/data/minecraft/wandering_trader.dat", trader_bytes, trader_doc)) {
        const nbt::Tag said = trader_doc.root().get("data");
        if (const nbt::Tag v = said.get("spawn_delay"); v.numeric()) info.kept.trader.spawn_delay = v.as_int();
        if (const nbt::Tag v = said.get("spawn_chance"); v.numeric()) info.kept.trader.spawn_chance = v.as_int();
    }
    // The world borders (WorldBorder's saved data, a dimension's own: WorldBorder.Settings' codec, whose fields have to be there,
    // all of them - of a file that is not so vanilla makes a new border).
    for (u32 d = 0; d < dimension_count(); ++d) {
        std::vector<u8> border_bytes;
        nbt::Doc border_doc;
        if (!read_nbt_gz(folder_in(dir, d) + "/data/minecraft/world_border.dat", border_bytes, border_doc)) continue;
        const nbt::Tag said = border_doc.root().get("data");
        world::BorderSettings border;
        bool whole = true;
        // (A tag that is not there has no payload to be read.)
        const auto real = [&](const char* name, double& to) {
            const nbt::Tag v = said.get(name);
            if (v.numeric())
                to = v.as_double();
            else
                whole = false;
        };
        const auto number = [&](const char* name, auto& to) {
            const nbt::Tag v = said.get(name);
            if (v.numeric())
                to = static_cast<std::remove_reference_t<decltype(to)>>(sizeof to == 8 ? v.as_long() : v.as_int());
            else
                whole = false;
        };
        real("center_x", border.center_x), real("center_z", border.center_z);
        real("damage_per_block", border.damage_per_block), real("safe_zone", border.safe_zone);
        number("warning_blocks", border.warning_blocks), number("warning_time", border.warning_time);
        real("size", border.size), number("lerp_time", border.lerp_time), real("lerp_target", border.lerp_target);
        whole = whole && std::fabs(border.center_x) <= world::Border::kMaxCenter &&
                std::fabs(border.center_z) <= world::Border::kMaxCenter;
        if (whole) info.kept.of(d).border = border;
    }
    // The chunks that are forced (TicketStorage's saved data, a dimension's own: "tickets", each a "chunk_pos" beside Ticket's
    // fields). A portal's, which would be there for some seconds more, is not taken.
    for (u32 d = 0; d < dimension_count(); ++d) {
        std::vector<u8> ticket_bytes;
        nbt::Doc ticket_doc;
        if (!read_nbt_gz(folder_in(dir, d) + "/data/minecraft/chunk_tickets.dat", ticket_bytes, ticket_doc)) continue;
        const nbt::Tag tickets = ticket_doc.root().get("data").get("tickets");
        if (tickets.type != nbt::kList) continue;
        for (const nbt::Tag ticket : tickets.elements()) {
            if (ticket.type != nbt::kCompound) continue;
            const nbt::Tag type = ticket.get("type");
            i32 at[2];
            if (type.type == nbt::kString && type.str() == "minecraft:forced" && ints_of(ticket.get("chunk_pos"), at))
                keep_forced(info.kept.of(d).forced, at[0], at[1]);
        }
    }
    // The game rules (data/minecraft/game_rules.dat: GameRuleMap's saved data, a value by rule - vanilla writes them all). One
    // that is as it is made was set by nobody: server.properties may say another. (A data version's own names: none has changed
    // since 26.3.)
    std::vector<u8> rule_bytes;
    nbt::Doc rule_doc;
    if (read_nbt_gz(dir + "/data/minecraft/game_rules.dat", rule_bytes, rule_doc))
        if (const nbt::Tag rules = rule_doc.root().get("data"); rules.type == nbt::kCompound) {
            for (u32 rule = 0; rule < kGameRuleCount; ++rule) {
                const nbt::Tag v = rules.get("minecraft:" + std::string(kGameRules[rule].name));
                if (!v.numeric()) continue;
                // (Codec.BOOL of a tag, NbtOps.getBooleanValue: "value.doubleValue() != 0")
                const i32 value = kGameRules[rule].flag ? v.as_double() != 0 : v.as_int();
                if (value != kGameRules[rule].standard && game_rule_takes(rule, value)) info.kept.rules.set(rule, value);
            }
            warn_of_rules(rules);
        }
    // What makes the world's dimensions is known by now (packs/made_with.hpp: take_over). Of an overworld that noise made nothing
    // is made here beyond what was explored, and so WorldInfo says it of any: the void. The seed is in the same file
    // (WorldGenSettings.CODEC: the fields of WorldOptions beside the dimensions).
    info.flat = false;
    info.sea_level = 63;  // data/minecraft/worldgen/noise_settings/overworld.json
    info.biome = static_cast<u16>(proto::reg::worldgen_biome::kTheVoid);
    std::vector<u8> gen_bytes;
    nbt::Doc gen_doc;
    if (read_nbt_gz(dir + "/data/minecraft/world_gen_settings.dat", gen_bytes, gen_doc)) {
        if (const nbt::Tag seed = gen_doc.root().get("data").get("seed"); seed.numeric()) info.seed = seed.as_long();
        if (const nbt::Tag any = gen_doc.root().get("data").get("generate_structures"); any.numeric())
            info.generate_structures = any.as_double() != 0;
    }

    // The regions: every r.X.Z.mca of a dimension's blocks or of its entities, of every dimension
    // there is (server/dimensions.hpp) - each into that dimension's own directory, in its own layout.
    struct Region {
        u32 dimension;
        i32 rx, rz;
        bool operator<(const Region& o) const { return std::tie(dimension, rx, rz) < std::tie(o.dimension, o.rx, o.rz); }
    };
    std::set<Region> regions;
    std::error_code ec;
    for (u32 d = 0; d < dimension_count(); ++d) {
        const std::string from = folder_in(dir, d);
        for (const char* sub : {"/region", "/entities"}) {
            for (std::filesystem::directory_iterator it(from + sub, ec), end; !ec && it != end; it.increment(ec)) {
                const std::string name = it->path().filename().string();
                int rx = 0, rz = 0, used = 0;
                if (std::sscanf(name.c_str(), "r.%d.%d.mca%n", &rx, &rz, &used) == 2 && static_cast<usize>(used) == name.size())
                    regions.insert({d, rx, rz});
            }
        }
    }
    if (regions.empty() && std::filesystem::exists(dir + "/region", ec)) {
        err = dir + " has the layout of a world from before 26.1 (region/ at the top): open it in vanilla " +
              std::string(proto::gen::kVersionName) + " first";
        return false;
    }
    LOG_INFO("importing the vanilla world in %s: %zu region(s)", dir.c_str(), regions.size());
    Progress shared;
    for (const Region& region : regions) {
        const DimensionRow& dimension = kDimensions[region.dimension];
        const proto::gen::dimension::Type& type = type_of(dimension);
        const world::Layout layout{type.min_y, type.min_y >> 4, static_cast<u32>(type.height) / 16, type.has_skylight};
        const std::string from = folder_in(dir, region.dimension);
        const std::string to = info.chunk_dir(region.dimension);
        std::filesystem::create_directories(to, ec);
        const std::string name = "/r." + std::to_string(region.rx) + "." + std::to_string(region.rz);
        auto* job = new RegionJob{from + "/region" + name + ".mca",
                                  from + "/entities" + name + ".mca",
                                  to + name + ".rgn",
                                  region.rx,
                                  region.rz,
                                  layout,
                                  {},
                                  {},
                                  false,
                                  &shared};
        workers.submit({&region_work, &region_done, nullptr, job, 0, 0, 0, 0}, 1);
    }
    workers.kick();
    u64 said = base::now_ns();
    while (workers.in_flight()) {
        if (workers.poll() == 0) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        if (base::now_ns() - said > 5 * base::kNsPerSec) {
            said = base::now_ns();
            LOG_INFO("  ...%u of %zu regions, %llu chunks", shared.done, regions.size(),
                     static_cast<unsigned long long>(shared.stats.chunks));
        }
    }
    if (!shared.err.empty()) {
        err = "import failed: " + shared.err;
        return false;
    }
    // The points of interest: a file a dimension, of those that have any.
    for (u32 d = 0; d < dimension_count(); ++d) {
        const proto::gen::dimension::Type& type = type_of(kDimensions[d]);
        world::poi::Index index(type.min_y / 16, static_cast<u32>(type.height) / 16, lowest_section_unsaid(d));
        const std::string from = folder_in(dir, d) + "/poi";
        for (std::filesystem::directory_iterator it(from, ec), end; !ec && it != end; it.increment(ec)) {
            const std::string name = it->path().filename().string();
            int rx = 0, rz = 0, used = 0;
            if (std::sscanf(name.c_str(), "r.%d.%d.mca%n", &rx, &rz, &used) != 2 || static_cast<usize>(used) != name.size())
                continue;
            if (std::abs(static_cast<i64>(rx)) > 100'000 || std::abs(static_cast<i64>(rz)) > 100'000)
                continue;  // (outside the world)
            workers.submit({&poi_work, &poi_done, nullptr, new PoiJob{from + "/" + name, rx, rz, &index, {}, 0}, 0, 0, 0, 0}, 1);
        }
        workers.kick();
        while (workers.in_flight())
            if (workers.poll() == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (index.columns() == 0) continue;
        base::ByteBuf out;
        index.write(out);
        const std::string path = info.chunk_dir(d) + "/poi.bin";
        std::filesystem::create_directories(info.chunk_dir(d), ec);
        std::FILE* f = std::fopen(path.c_str(), "wb");
        const bool ok = f && std::fwrite(out.data, 1, out.len, f) == out.len;
        if (f && std::fclose(f) == 0 && ok) continue;
        err = "cannot write " + path;
        return false;
    }
    // The scoreboard (data/minecraft/scoreboard.dat: ScoreboardSaveData), written as this server keeps it
    // (server/records/scoreboard_file.cpp).
    std::vector<u8> board_bytes;
    nbt::Doc board_doc;
    if (read_nbt_gz(dir + "/data/minecraft/scoreboard.dat", board_bytes, board_doc)) {
        Scoreboard board;
        base::ByteBuf out;
        {
            Scoreboard::Held held(board);
            if (const u32 left = held.import(board_doc.root().get("data")); left != 0)
                LOG_WARN("%u entries of the world's scoreboard cannot be read: they are left out", left);
            held.write(out);
        }
        std::FILE* f = std::fopen(scoreboard_file(info.dir).c_str(), "wb");
        const bool ok = f && std::fwrite(out.data, 1, out.len, f) == out.len;
        if (!f || std::fclose(f) != 0 || !ok) {
            err = "cannot write " + scoreboard_file(info.dir);
            return false;
        }
    } else if (std::filesystem::exists(dir + "/data/minecraft/scoreboard.dat", ec)) {
        LOG_WARN("%s/data/minecraft/scoreboard.dat cannot be read: the world begins with an empty scoreboard", dir.c_str());
    }
    // The command storages (data/<namespace>/command_storage.dat: CommandStorage's saved data, one a namespace), written as this
    // server keeps them (server/commands/storages.cpp).
    Storages storages;
    for (std::filesystem::directory_iterator it(dir + "/data", ec), end; !ec && it != end; it.increment(ec)) {
        const std::string file = it->path().string() + "/command_storage.dat", space = it->path().filename().string();
        std::vector<u8> storage_bytes;
        nbt::Doc storage_doc;
        if (std::error_code none; !std::filesystem::exists(file, none)) continue;
        if (!read_nbt_gz(file, storage_bytes, storage_doc)) {
            LOG_WARN("%s cannot be read: the storages of %s are not brought", file.c_str(), space.c_str());
        } else if (const u32 left = storages.import(space, storage_doc.root().get("data")); left != 0) {
            LOG_WARN("%u storages of %s cannot be read, or are too large: they are left out", left, space.c_str());
        }
    }
    if (base::ByteBuf out; storages.save(out)) {
        std::FILE* f = std::fopen(storages_file(info.dir).c_str(), "wb");
        const bool ok = f && std::fwrite(out.data, 1, out.len, f) == out.len;
        if (!f || std::fclose(f) != 0 || !ok) {
            err = "cannot write " + storages_file(info.dir);
            return false;
        }
    }
    const ImportStats& st = shared.stats;
    LOG_INFO(
        "imported %llu chunks in %.1f s (%llu more were not finished by vanilla and are left to the generator); "
        "%llu chests and furnaces, %llu other block entities and %llu entities kept as they are",
        static_cast<unsigned long long>(st.chunks), static_cast<double>(base::now_ns() - t0) / 1e9,
        static_cast<unsigned long long>(st.unfinished), static_cast<unsigned long long>(st.block_entities),
        static_cast<unsigned long long>(st.kept_block_entities), static_cast<unsigned long long>(st.entities));
    if (st.of_1_17)
        LOG_INFO(
            "%llu of the chunks were finished before the world went below y 0, and nobody has been in them since: they are as "
            "they "
            "were left, and what lies beneath is made as each is first read",
            static_cast<unsigned long long>(st.of_1_17));
    info.imported = true;
    return true;
}

}  // namespace server
