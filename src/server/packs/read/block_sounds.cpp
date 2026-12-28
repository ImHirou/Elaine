// SPDX-License-Identifier: GPL-3.0-or-later
// What blocks sound like: `block_sound_set/*.json` (BlockSoundSet.DIRECT_CODEC). A client is told of all of them, and plays what
// breaks and what is hit by itself; of the rest the server says when.
#include <vector>

#include "proto/gen/current.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/read/sounds.hpp"
#include "server/packs/record.hpp"

#include PROTO_GEN_BLOCK_SOUNDS_HPP

namespace server::packs {

namespace bs = proto::gen::block_sound;

void read_block_sounds(const Reading& r, Once& out) {
    constexpr std::string_view kFolder = "block_sound_set";
    if (!r.wants(kFolder)) return;
    const Numbers::Of& sets = r.numbers.of(kFolder);
    WrittenSounds& sounds = sounds_of(out);
    // (Of one whose file is wrong nothing is heard: BlockSoundSet.EMPTY.)
    std::vector<bs::Set> rows = r.rows<bs::Set>(
        kFolder, bs::jar::kSets, {bs::kNoSound, bs::kNoSound, bs::kNoSound, bs::kNoSound, bs::kNoSound, 1.0f, 1.0f});
    r.each(kFolder, [&](const Element& e, std::string& why) {
        Record its(r, e, why);
        const auto sound = [&](std::string_view key) { return its.has(key) ? sounds.of(its, key) : bs::kNoSound; };
        bs::Set set;
        set.volume = its.number_or("volume", 1.0f, 1.0e-5f, 10.0f), set.pitch = its.number_or("pitch", 1.0f, 1.0e-5f, 2.0f);
        set.broken = sound("break_sound"), set.step = sound("step_sound"), set.place = sound("place_sound");
        set.hit = sound("hit_sound"), set.fall = sound("fall_sound");
        if (!its.good()) return false;
        rows[sets.find(e.id)] = set;
        return true;
    });
    out.rows.take(bs::kSets, std::move(rows));
}

}  // namespace server::packs
