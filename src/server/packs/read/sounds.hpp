// SPDX-License-Identifier: GPL-3.0-or-later
// The sounds that data packs have written out where a sound is asked for (Record::sound), as numbers behind those of the registry
// (proto/sounds.hpp). One list for all kinds that are read once: Once has it.
#pragma once

#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "base/live.hpp"
#include "base/types.hpp"
#include "proto/sounds.hpp"
#include "server/packs/once.hpp"
#include "server/packs/record.hpp"

namespace server::packs {

class WrittenSounds {
  public:
    // The number a table has of the sound that stands in `key`. False is what the record is then where there is none, or where
    // there are more of them than have a number.
    u16 of(Record& record, std::string_view key) { return of(record, record.sound(key)); }
    // "SoundEvent.CODEC.optionalFieldOf(key)": kSilent where it does not stand there.
    u16 if_there(Record& record, std::string_view key) { return record.has(key) ? of(record, key) : kSilent; }
    static constexpr u16 kSilent = 0xFFFF;  // (what the tables have for no sound: gen::mobs::kNoSound)
    u16 of(Record& record, const Record::Both& at) { return of(record, record.sound_of(at)); }  // ...of an element of a list
    u16 of(Record& record, const Record::Sound& its) {
        if (!record.good()) return 0;
        if (its.number != Numbers::kNone) return static_cast<u16>(its.number);
        // (It goes to everybody who hears it, each time: a step's with every step. No resource pack has a file so deep down.
        // Vanilla takes one as long as a string may be.)
        if (its.name.size() > kMostName) return record.no("The name of a sound is too long: " + its.name.substr(0, 64)), u16{0};
        const auto [at, is_new] = known_.try_emplace({its.name, its.range.has_value(), its.range.value_or(0.0f)},
                                                     proto::kFirstWrittenSound + static_cast<u32>(known_.size()));
        if (is_new && at->second >= proto::kMostSounds) {
            known_.erase(at);
            return record.no("There are more sounds than there is room for"), u16{0};
        }
        return static_cast<u16>(at->second);
    }
    // The table of them, once every reader is through. (Without one there is nothing to put.)
    void put(base::LiveRows& rows) const {
        if (known_.empty()) return;
        std::vector<std::string> names(known_.size());
        for (const auto& [sound, number] : known_) names[number - proto::kFirstWrittenSound] = std::get<0>(sound);
        const std::span<const std::string> kept = rows.hold(std::move(names));
        std::vector<proto::WrittenSound> made(known_.size());
        for (const auto& [sound, number] : known_) {
            const u32 at = number - proto::kFirstWrittenSound;
            made[at] = {kept[at], std::get<1>(sound), std::get<2>(sound)};
        }
        rows.take(proto::written_sounds, std::move(made));
    }

  private:
    static constexpr usize kMostName = 256;
    std::map<std::tuple<std::string, bool, float>, u32> known_;  // (a range is no NaN: JSON has none)
};

inline WrittenSounds& sounds_of(Once& out) {
    if (!out.sounds) out.sounds = std::make_shared<WrittenSounds>();
    return *out.sounds;
}

}  // namespace server::packs
