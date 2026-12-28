// SPDX-License-Identifier: GPL-3.0-or-later
// Sounds by a number: an entry of minecraft:sound_event, which no data pack adds to - and behind the last of them those that a
// data pack has written out where a sound is asked for (SoundEvent.CODEC: "a name, or the event itself"). That is how a pack has
// a sound of its own: by the name that a client's resource pack knows it under, and how far it is heard if it says that. So a row
// of a table has a sound as a number, whichever of the two it is.
//
// Whoever sends a sound writes it by put_sound, and asks sound_range how far it is heard.
#pragma once

#include <algorithm>
#include <string_view>

#include "base/rows.hpp"
#include "base/types.hpp"
#include "proto/gen/current.hpp"
#include "proto/wire.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace proto {

struct WrittenSound {
    std::string_view name;  // "x:my_song"
    bool fixed = false;     // SoundEvent.fixedRange: `range`
    float range = 0.0f;
};
// The first of them has the number behind the registry's last. Read once, before the world is opened
// (server/packs/read/sounds.hpp); none without a pack.
extern constinit base::Rows<WrittenSound> written_sounds;
inline constexpr u32 kFirstWrittenSound = gen::sound::kCount;
inline constexpr u32 kMostSounds = 0xFFFE;  // numbers of either kind: a table has them in two bytes, and 65535 is none

// Null: one of the registry's. (A number that is neither's is no sound that a table can have.)
inline const WrittenSound* written_sound(u32 sound) {
    return LIKELY(sound < kFirstWrittenSound) ? nullptr : &written_sounds[sound - kFirstWrittenSound];
}

// Holder<SoundEvent> (SoundEvent.STREAM_CODEC): the id and one; or 0, and the event: its identifier, Optional<Float> of its
// range.
inline usize sound_bound(u32 sound) {
    const WrittenSound* const its = written_sound(sound);
    return UNLIKELY(its != nullptr) ? 1 + str_bound(its->name) + 5 : kVarIntMaxBytes;
}
inline u8* put_sound(u8* p, u32 sound) {
    const WrittenSound* const its = written_sound(sound);
    if (LIKELY(!its)) return put_varint(p, sound + 1);
    p = put_bool(put_str(put_varint(p, 0), its->name), its->fixed);
    return its->fixed ? put_f32(p, its->range) : p;
}

// Whether it says itself how far it is heard, however loud it is (SoundEvent.fixedRange). (A sound that is none, 0xFFFF, does
// not.)
inline bool sound_reaches_as_it_says(u32 sound) {
    if (UNLIKELY(sound > kMostSounds)) return false;
    const WrittenSound* const its = written_sound(sound);
    return UNLIKELY(its != nullptr) && its->fixed;
}

// SoundEvent.getRange(volume): "fixedRange.orElse(volume > 1.0f ? 16.0f * volume : 16.0f)"
inline double sound_range(u32 sound, float volume) {
    const WrittenSound* const its = written_sound(sound);
    if (UNLIKELY(its != nullptr) && its->fixed) return static_cast<double>(its->range);
    return volume > 1.0f ? 16.0 * static_cast<double>(volume) : 16.0;
}

}  // namespace proto
