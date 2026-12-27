// SPDX-License-Identifier: GPL-3.0-or-later
// What is played: a jukebox's songs, `jukebox_song/*.json` (JukeboxSong.DIRECT_CODEC), of which a client makes the sound and the
// server knows how long it lasts and what a comparator reads of it; and what a goat's horn sounds like, `instrument/*.json`
// (Instrument.DIRECT_CODEC).
#include <cmath>
#include <vector>

#include "proto/entity_codec.hpp"
#include "proto/gen/current.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/read/sounds.hpp"
#include "server/packs/record.hpp"

#include PROTO_GEN_FOOD_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server::packs {

namespace food = proto::gen::food;

void read_songs(const Reading& r, Once& out) {
    constexpr std::string_view kFolder = "jukebox_song";
    if (!r.wants(kFolder)) return;
    const Numbers::Of& songs = r.numbers.of(kFolder);
    // (A song whose file is wrong is over as soon as it begins.)
    std::vector<food::JukeboxSong> rows = r.rows<food::JukeboxSong>(kFolder, food::jar::kJukeboxSongs);
    r.each(kFolder, [&](const Element& e, std::string& why) {
        Record song(r, e, why);
        song.sound("sound_event");
        const float seconds = song.number("length_in_seconds", kAboveNought);
        const i32 signal = song.whole("comparator_output", 0, 15);
        song.shown_text("description");
        if (!song.good()) return false;
        // lengthInTicks: "Mth.ceil(lengthInSeconds * 20.0f)"
        const i32 ticks = proto::java_int(std::ceil(static_cast<double>(seconds * 20.0f)));
        rows[songs.find(e.id)] = {static_cast<u32>(ticks), static_cast<u8>(signal)};
        return true;
    });
    out.rows.take(food::kJukeboxSongs, std::move(rows));
}

void read_instruments(const Reading& r, Once& out) {
    constexpr std::string_view kFolder = "instrument";
    if (!r.wants(kFolder)) return;
    const Numbers::Of& instruments = r.numbers.of(kFolder);
    WrittenSounds& sounds = sounds_of(out);
    // (One whose file is wrong is heard by nobody, and is not to be waited for.)
    std::vector<food::Instrument> rows = r.rows<food::Instrument>(
        kFolder, food::jar::kInstruments, {static_cast<u16>(proto::gen::sound::kIntentionallyEmpty), 0, 0.0f, 0});
    r.each(kFolder, [&](const Element& e, std::string& why) {
        Record its(r, e, why);
        const u16 sound = sounds.of(its, "sound_event");
        const float seconds = its.number("use_duration", 0.0f), range = its.number("range", kAboveNought);
        const i32 wear = its.whole_or("durability_damage", 0, 0);
        its.shown_text("description");
        if (!its.good()) return false;
        // InstrumentItem.getUseDuration: "Mth.floor(useDuration * 20.0f)"
        rows[instruments.find(e.id)] = {sound, proto::floor_int(static_cast<double>(seconds * 20.0f)), range, wear};
        return true;
    });
    out.rows.take(food::kInstruments, std::move(rows));
}

}  // namespace server::packs
