// SPDX-License-Identifier: GPL-3.0-or-later
// BlockState.getSounds(level): what a block sounds like as it is broken, walked on, placed, hit and landed on, how loud and how
// high (BlockSoundSet). A set is an entry of minecraft:block_sound_set, which a data pack may say otherwise - and which a client
// has been told: what breaks and what is hit it plays by itself. Any of the sounds may be none (gen::kNoSound), which
// Game::play_sound passes over.
#pragma once

#include "base/types.hpp"
#include "proto/gen/current.hpp"
#include "world/block.hpp"

#include PROTO_GEN_BLOCK_SOUNDS_HPP

namespace world {

using BlockSounds = proto::gen::block_sound::Set;

// Its set's number in minecraft:block_sound_set (getSoundsAsHolder); block_sound::kNone: it has none (BlockSoundSet.EMPTY).
inline u32 sound_set_of(BlockState state) {
    namespace bs = proto::gen::block_sound;
    const u32 block = block_of(state);
    // DecoratedPotBlock.getSounds: the one block that asks its state (gen_sounds.py looks) - `cracked` is true, false.
    if (UNLIKELY(block == block_of(static_cast<BlockState>(proto::gen::block::kDecoratedPot))) &&
        (state - block_info(block).first_state) / proto::gen::props::decorated_pot::kCrackedStride == 0)
        return bs::kPotCracked;
    return bs::kOf[block];
}

inline const BlockSounds& sounds_of(BlockState state) {
    namespace bs = proto::gen::block_sound;
    static constexpr BlockSounds kEmpty{bs::kNoSound, bs::kNoSound, bs::kNoSound, bs::kNoSound, bs::kNoSound, 1.0f, 1.0f};
    const u32 set = sound_set_of(state);
    return UNLIKELY(set == bs::kNone) ? kEmpty : bs::kSets[set];
}

}  // namespace world
