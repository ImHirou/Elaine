// SPDX-License-Identifier: GPL-3.0-or-later
// What a block entity's loadAdditional reads of a tag, as TagValueInput's getters take it: a number of any kind
// where a number is asked for, the fallback where there is none - and BlockPos.CODEC, and where a position may be.
#pragma once

#include <string_view>

#include "base/types.hpp"
#include "nbt/nbt.hpp"
#include "world/block.hpp"

namespace server {

// getIntOr: NumericTag.intValue.
inline i32 int_or(nbt::Tag in, std::string_view key, i32 fallback) {
    const nbt::Tag t = in.get(key);
    return t.numeric() ? t.as_int() : fallback;
}
// getLongOr: NumericTag.longValue.
inline i64 long_or(nbt::Tag in, std::string_view key, i64 fallback) {
    const nbt::Tag t = in.get(key);
    return t.numeric() ? t.as_long() : fallback;
}
// getBooleanOr: "NumericTag.byteValue() != 0" - of 256, false.
inline bool bool_or(nbt::Tag in, std::string_view key, bool fallback) {
    const nbt::Tag t = in.get(key);
    return t.numeric() ? static_cast<u8>(t.as_long()) != 0 : fallback;
}
inline std::string_view str_or(nbt::Tag in, std::string_view key, std::string_view fallback) {
    const nbt::Tag t = in.get(key);
    return t.type == nbt::kString ? t.str() : fallback;
}

// Vec3i.CODEC / BlockPos.CODEC: three ints - an array of them, or a list.
inline bool three_ints(nbt::Tag t, i32 out[3]) {
    if (!t.collection() || t.size() != 3) return false;
    u32 i = 0;
    for (const nbt::Tag e : t.elements()) {
        if (!e.numeric()) return false;
        out[i++] = e.as_int();
    }
    return true;
}

// Level.isInSpawnableBounds(BlockPos): "isOutsideSpawnableHeight" - y under -20000000 or from 20000000 up - is not,
// nor what isInWorldBoundsHorizontal is not: x or z under -30000000, or from 30000000 up.
inline bool in_spawnable_bounds(i32 x, i32 y, i32 z) {
    return y >= -20000000 && y < 20000000 && x >= -30000000 && z >= -30000000 && x < 30000000 && z < 30000000;
}

// BlockState.CODEC - a block's default state is its name, any other the block by name and its properties by theirs -
// and UUIDUtil.CODEC, four ints: as a tag has them (server/save/saved_tags.cpp writes, server/save/entity_tags.cpp reads).
void put_block_state(nbt::Writer& w, std::string_view name, world::BlockState state);
void put_uuid(nbt::Writer& w, std::string_view name, Uuid id);
bool block_state_of(nbt::Tag state, world::BlockState& out);  // false: no block of that name
bool uuid_of(nbt::Tag tag, Uuid& out);                        // false: not four ints

}  // namespace server
