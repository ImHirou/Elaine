// SPDX-License-Identifier: GPL-3.0-or-later
// What a block entity's loadAdditional and an entity's readAdditionalSaveData read of a tag, as TagValueInput's getters
// take it: a number of any kind where a number is asked for, the fallback where there is none - and BlockPos.CODEC, and
// where a position may be. The getters are for what vanilla reads with getIntOr and its like: of a fraction, and of a
// number too large for what is asked, a codec ("input.read(name, SOME_CODEC)") makes another one (nbt::Tag).
#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "base/types.hpp"
#include "nbt/nbt.hpp"
#include "nbt/snbt.hpp"
#include "world/block.hpp"

namespace server {

// getIntOr: NumericTag.intValue.
inline i32 int_or(nbt::Tag in, std::string_view key, i32 fallback) {
    const nbt::Tag t = in.get(key);
    return t.numeric() ? t.int_value() : fallback;
}
// getShortOr: NumericTag.shortValue - of 40000, -25536.
inline i32 short_or(nbt::Tag in, std::string_view key, i32 fallback) {
    const nbt::Tag t = in.get(key);
    return t.numeric() ? t.short_value() : fallback;
}
// getByteOr: NumericTag.byteValue - of 200, -56.
inline i32 byte_or(nbt::Tag in, std::string_view key, i32 fallback) {
    const nbt::Tag t = in.get(key);
    return t.numeric() ? t.byte_value() : fallback;
}
// getLongOr: NumericTag.longValue.
inline i64 long_or(nbt::Tag in, std::string_view key, i64 fallback) {
    const nbt::Tag t = in.get(key);
    return t.numeric() ? t.long_value() : fallback;
}
// getFloatOr: NumericTag.floatValue.
inline float float_or(nbt::Tag in, std::string_view key, float fallback) {
    const nbt::Tag t = in.get(key);
    return t.numeric() ? t.as_float() : fallback;
}
// getDoubleOr: NumericTag.doubleValue.
inline double double_or(nbt::Tag in, std::string_view key, double fallback) {
    const nbt::Tag t = in.get(key);
    return t.numeric() ? t.as_double() : fallback;
}
// getBooleanOr: "NumericTag.byteValue() != 0" - of 256 false, and of a half; of -0.5 true.
inline bool bool_or(nbt::Tag in, std::string_view key, bool fallback) {
    const nbt::Tag t = in.get(key);
    return t.numeric() ? t.byte_value() != 0 : fallback;
}
// DyeColor.LEGACY_ID_CODEC: "Codec.BYTE.xmap(DyeColor::byId, ...)" - the byte of a number of any kind
// (Number.byteValue: the low bits, of a fraction those of the int it is cut to), and byId is
// "ByIdMap.continuous(..., ZERO)": one that is none of the sixteen is white. `fallback` where there is no number (the
// reader's orElse).
inline i32 dye_or(nbt::Tag in, std::string_view key, i32 fallback) {
    const nbt::Tag t = in.get(key);
    if (!t.numeric()) return fallback;
    const i32 id = static_cast<i8>(t.as_int());
    return id >= 0 && id < 16 ? id : 0;
}
// An entry of a registry by its name (Identifier.CODEC, ResourceKey.codec: `ids` - "minecraft:" where no
// namespace is said) or a constant of an enum by its (StringRepresentable): 1 + its index, 0 where the tag has none
// that is one - a reader's empty Optional.
inline u16 named_entry(nbt::Tag in, std::string_view key, std::span<const std::string_view> names, bool ids) {
    const nbt::Tag t = in.get(key);
    if (t.type != nbt::kString) return 0;
    std::string id = nbt::to_utf8(t.str());
    if (ids && id.find(':') == std::string::npos) id.insert(0, "minecraft:");
    for (u32 i = 0; i < names.size(); ++i)
        if (names[i] == id) return static_cast<u16>(i + 1);
    return 0;
}
inline std::string_view str_or(nbt::Tag in, std::string_view key, std::string_view fallback) {
    const nbt::Tag t = in.get(key);
    return t.type == nbt::kString ? t.str() : fallback;
}

// Codec.INT_STREAM behind Util.fixedSize: so many ints - an array of them, or a list all of which are numbers. Of more the
// first: the codec complains, and TagValueInput.read takes what it got of them ("error.partialValue()"). False: fewer.
inline bool ints_of(nbt::Tag t, std::span<i32> out) {
    if (!t.collection() || t.size() < out.size()) return false;
    u32 i = 0;
    for (const nbt::Tag e : t.elements()) {
        if (!e.numeric()) return false;
        if (i < out.size()) out[i++] = e.as_int();
    }
    return true;
}
// Vec3i.CODEC / BlockPos.CODEC: three of them.
inline bool three_ints(nbt::Tag t, i32 out[3]) { return ints_of(t, {out, 3}); }
// Codec.DOUBLE.listOf() behind Util.fixedSize - Vec3.CODEC, and of floats Vec2.CODEC and Rotations.CODEC: of more than so many
// the first here too, but a list goes on without what of it is no number (ListCodec). False: fewer.
inline bool doubles_of(nbt::Tag t, std::span<double> out) {
    if (!t.collection()) return false;
    usize i = 0;
    for (const nbt::Tag e : t.elements()) {
        if (!e.numeric()) continue;
        out[i] = e.as_double();
        if (++i == out.size()) return true;
    }
    return false;
}

// Level.isInSpawnableBounds(BlockPos): "isOutsideSpawnableHeight" - y under -20000000 or from 20000000 up - is not,
// nor what isInWorldBoundsHorizontal is not: x or z under -30000000, or from 30000000 up.
inline bool in_spawnable_bounds(i32 x, i32 y, i32 z) {
    return y >= -20000000 && y < 20000000 && x >= -30000000 && z >= -30000000 && x < 30000000 && z < 30000000;
}

// BlockState.CODEC - a block's default state is its name, any other the block by name and its properties by theirs -
// and UUIDUtil.CODEC, four ints as ints_of reads them: as a tag has them (server/save/saved_tags.cpp writes,
// server/save/entity_tags.cpp reads).
void put_block_state(nbt::Writer& w, std::string_view name, world::BlockState state);
void put_uuid(nbt::Writer& w, std::string_view name, Uuid id);
// False: no block of that name. (Where a file is older than 26.x the two are its "Name" and its "Properties".)
bool block_state_of(nbt::Tag state, world::BlockState& out, std::string_view id_key = "id",
                    std::string_view properties_key = "properties");
// EntityType.CODEC, of an `id`: an identifier, minecraft's own where it names no namespace. world::kNoId: none is called that.
u32 entity_type_of(nbt::Tag id);
bool uuid_of(nbt::Tag tag, Uuid& out);  // false: no four ints
// UUIDUtil.CODEC_SET and CODEC_LINKED_SET where a field is lenientOptionalFieldOf: a list of UUIDs, each kept once. False - and
// none - as soon as the codec complains: of one that is not four ints exactly, of what is no list.
bool read_uuids(nbt::Tag t, std::vector<Uuid>& out);
void put_uuids(nbt::Writer& w, std::string_view name, const std::vector<Uuid>& uuids);

}  // namespace server
