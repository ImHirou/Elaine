// SPDX-License-Identifier: GPL-3.0-or-later
// What an animal sounds like: `{cow,pig,chicken,cat,wolf}_sound_variant/*.json` (CowSoundVariant.DIRECT_CODEC, and its like), as
// rows by their number: of a cow one set of sounds a variant, of the others one for the grown and one for the young. It is the
// server that says which of them a client hears, so they are used here; a sound that a pack has written out has a number of its
// own (proto/sounds.hpp).
#include <array>
#include <tuple>
#include <vector>

#include "proto/gen/current.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/read/sounds.hpp"
#include "server/packs/record.hpp"

#include PROTO_GEN_MOBS_HPP

namespace server::packs {

namespace {

namespace mobs = proto::gen::mobs;

// The rows of a table with `each` rows an entry: the jar's own, and for each entry that packs add those of the jar's classic one:
// what has a voice whose file is wrong sounds like any other.
template <class T, usize N>
std::vector<T> begin_with(const Reading& r, std::string_view folder, const T (&of_the_jar)[N], u32 each, u32 classic) {
    std::vector<T> out(std::begin(of_the_jar), std::end(of_the_jar));
    for (usize n = out.size() / each; n < r.numbers.of(folder).count(); ++n)
        for (u32 i = 0; i < each; ++i) out.push_back(of_the_jar[classic * each + i]);
    return out;
}

// fn(record, row) for the sets of each: the one there is, or of the grown and of the young. What a file that is wrong has left in
// its rows is taken out of them again: `rows`, each a table of this registry's.
template <class F, class... T>
void sets(const Reading& r, std::string_view folder, bool young, F&& fn, std::vector<T>&... rows) {
    const Numbers::Of& all = r.numbers.of(folder);
    r.each(folder, [&](const Element& e, std::string& why) {
        Record variant(r, e, why);
        const u32 number = all.find(e.id);
        const std::tuple was(rows...);  // (there are 254 of a kind at the most)
        if (young) {
            variant.within("adult_sounds", [&](Record& its) { fn(its, number * 2); });
            variant.within("baby_sounds", [&](Record& its) { fn(its, number * 2 + 1); });
        } else {
            fn(variant, number);
        }
        if (!variant.good()) std::tie(rows...) = was;
        return variant.good();
    });
    r.not_empty(folder);
}

}  // namespace

void read_voices(const Reading& r, Once& out) {
    namespace reg = proto::reg;
    static_assert(WrittenSounds::kSilent == mobs::kNoSound);
    WrittenSounds& sounds = sounds_of(out);  // (each of them may be missing: a cow of that kind says nothing there)
    const auto common = [&](Record& its, mobs::SoundSet& row, bool eats) {
        row.ambient = sounds.if_there(its, "ambient_sound"), row.hurt = sounds.if_there(its, "hurt_sound");
        row.death = sounds.if_there(its, "death_sound"), row.step = sounds.if_there(its, "step_sound");
        row.eat = eats ? sounds.if_there(its, "eat_sound") : mobs::kNoSound;
    };
    if (constexpr std::string_view kCow = "cow_sound_variant"; r.wants(kCow)) {
        std::vector<mobs::SoundSet> rows = begin_with(r, kCow, mobs::jar::kCowSounds, 1, reg::cow_sound_variant::kClassic);
        sets(r, kCow, false, [&](Record& its, u32 row) { common(its, rows[row], false); }, rows);
        out.rows.take(mobs::kCowSounds, std::move(rows));
    }
    if (constexpr std::string_view kPig = "pig_sound_variant"; r.wants(kPig)) {
        std::vector<mobs::SoundSet> rows = begin_with(r, kPig, mobs::jar::kPigSounds, 2, reg::pig_sound_variant::kClassic);
        sets(r, kPig, true, [&](Record& its, u32 row) { common(its, rows[row], true); }, rows);
        out.rows.take(mobs::kPigSounds, std::move(rows));
    }
    if (constexpr std::string_view kChicken = "chicken_sound_variant"; r.wants(kChicken)) {
        std::vector<mobs::SoundSet> rows =
            begin_with(r, kChicken, mobs::jar::kChickenSounds, 2, reg::chicken_sound_variant::kClassic);
        sets(r, kChicken, true, [&](Record& its, u32 row) { common(its, rows[row], false); }, rows);
        out.rows.take(mobs::kChickenSounds, std::move(rows));
    }
    if (constexpr std::string_view kWolf = "wolf_sound_variant"; r.wants(kWolf)) {
        std::vector<mobs::SoundSet> rows = begin_with(r, kWolf, mobs::jar::kWolfSounds, 2, reg::wolf_sound_variant::kClassic);
        std::vector<mobs::wolf::Voice> voices =
            begin_with(r, kWolf, mobs::wolf::jar::kVoices, 2, reg::wolf_sound_variant::kClassic);
        const auto wolf = [&](Record& its, u32 row) {
            common(its, rows[row], false);
            voices[row] = {sounds.if_there(its, "growl_sound"), sounds.if_there(its, "pant_sound"),
                           sounds.if_there(its, "whine_sound")};
        };
        sets(r, kWolf, true, wolf, rows, voices);
        out.rows.take(mobs::kWolfSounds, std::move(rows));
        out.rows.take(mobs::wolf::kVoices, std::move(voices));
    }
    if (constexpr std::string_view kCat = "cat_sound_variant"; r.wants(kCat)) {
        std::vector<std::array<mobs::cats::SoundSet, 2>> rows;
        for (const auto& of : mobs::cats::jar::kSounds) rows.push_back(std::to_array(of));
        rows.resize(r.numbers.of(kCat).count(), rows[reg::cat_sound_variant::kClassic]);
        const auto cat = [&](Record& its, u32 row) {
            mobs::cats::SoundSet& set = rows[row / 2][row % 2];
            set.ambient = sounds.if_there(its, "ambient_sound"), set.stray_ambient = sounds.if_there(its, "stray_ambient_sound");
            set.hiss = sounds.if_there(its, "hiss_sound"), set.hurt = sounds.if_there(its, "hurt_sound");
            set.death = sounds.if_there(its, "death_sound"), set.eat = sounds.if_there(its, "eat_sound");
            set.beg_for_food = sounds.if_there(its, "beg_for_food_sound"), set.purr = sounds.if_there(its, "purr_sound");
            set.purreow = sounds.if_there(its, "purreow_sound");
        };
        sets(r, kCat, true, cat, rows);
        out.rows.take(mobs::cats::kSounds, std::move(rows));
    }
}

}  // namespace server::packs
