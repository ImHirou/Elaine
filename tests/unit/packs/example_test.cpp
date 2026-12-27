// SPDX-License-Identifier: GPL-3.0-or-later
// A reader from end to end, for whoever writes the next (docs/conventions/data-packs.md, "A kind of its own"): the songs of a
// jukebox, as rows by their number - read here and nowhere else, so that this is the example and no more. In the server the
// reader stands in server/packs/read/, and its name in the row of its kind (kinds.cpp).
#include <cmath>

#include "numbers.hpp"
#include "oracle.hpp"
#include "proto/entity_codec.hpp"
#include "server/packs/once.hpp"
#include "server/packs/record.hpp"
#include "text/component.hpp"

#include PROTO_GEN_FOOD_HPP

using namespace pack_numbers;
namespace food = proto::gen::food;

namespace {

// JukeboxSong.DIRECT_CODEC, of every entry there is. (The table, food::kJukeboxSongs, is one of tools/mcgen/gen_live.py's:
// `food::jar::kJukeboxSongs` is what the generator made of the jar.)
void read_songs(const Reading& r, Once& out) {
    constexpr std::string_view kFolder = "jukebox_song";
    if (!r.wants(kFolder)) return;  // no pack touches it: the program's rows hold
    const Numbers::Of& songs = r.numbers.of(kFolder);
    // By number: the jar's as they are, and behind them for each that packs add what a song is that nobody hears - so that one
    // whose file is wrong, which a disc may name all the same, is over as soon as it begins.
    std::vector<food::JukeboxSong> rows = r.rows<food::JukeboxSong>(kFolder, food::jar::kJukeboxSongs);
    r.each(kFolder, [&](const Element& e, std::string& why) {
        Record song(r, e, why);
        song.sound("sound_event");  // (a client plays it: that it is one is all that is asked here)
        const float seconds = song.number("length_in_seconds", kAboveNought);
        const i32 signal = song.whole("comparator_output", 0, 15);
        if (base::ByteBuf text; text::transcode(song.tag("description"), text) != text::Result::kOk)
            song.no("No key description, or it is no text");
        if (!song.good()) return false;  // left out, or the reload fails: that is not the reader's to say
        // lengthInTicks: "Mth.ceil(this.lengthInSeconds * 20.0f)" - of a float, and what no int holds is the nearest.
        const i32 ticks = proto::java_int(std::ceil(static_cast<double>(seconds * 20.0f)));
        rows[songs.find(e.id)] = {static_cast<u32>(ticks), static_cast<u8>(signal)};
        return true;
    });
    out.rows.take(food::kJukeboxSongs, std::move(rows));
}

// What a pack says of songs, read: the registries with it, and the table.
struct Songs {
    std::unique_ptr<PackNumbers::Run> registries;
    Resources files;
    Problems problems{files};
    Once made;
    base::LiveTables tables;

    explicit Songs(PackNumbers& packs, const Strings& on) : registries(packs.run(on)), files(packs.laid(on)) {
        const Numbers numbers;
        read_songs(Reading{files, numbers, problems, {}}, made);
        tables.apply(made.rows.patches());
    }
};
std::string song(const std::string& sound, const std::string& seconds, int signal = 9) {
    return "{\"sound_event\":" + sound + ",\"description\":\"Mine\",\"length_in_seconds\":" + seconds +
           ",\"comparator_output\":" + std::to_string(signal) + "}";
}

}  // namespace

// The oracle, which comes first: of the jar's files the reader makes the program's own rows, to the last bit...
TEST(PackExample, OfTheJarsFilesItMakesTheProgramsRows) {
    oracle::Jar jar;
    Once made;
    read_songs(jar.reading(), made);
    EXPECT_TRUE(oracle::same_rows(made.rows.made_for(food::kJukeboxSongs), food::jar::kJukeboxSongs, reg::jukebox_song::kNames));
}
// ...and of the same files in a pack the same rows once more, which it can have from the files alone.
TEST(PackExample, OfTheSameFilesInAPackItMakesTheSameRows) {
    oracle::Twice twice({"jukebox_song"});
    Once made;
    read_songs(twice.reading(), made);
    EXPECT_TRUE(oracle::same_rows(oracle::of_the_pack(made.rows.made_for(food::kJukeboxSongs)), food::jar::kJukeboxSongs,
                                  reg::jukebox_song::kNames));
}

// Then what a pack has: rows behind the jar's, one of the jar's that is another now, and what is wrong is named.
TEST_F(PackNumbers, AnExampleOfAPack) {
    put("a", {"x/jukebox_song/mine.json=" + song("\"music_disc.13\"", "2.01"),
              "minecraft/jukebox_song/13.json=" + song("\"music_disc.13\"", "1"),
              "x/jukebox_song/wrong.json=" + song("\"music_disc.13\"", "0")});
    const Songs of(*this, {"a"});
    namespace song = reg::jukebox_song;
    ASSERT_EQ(std::size(food::kJukeboxSongs), song::count());
    const u32 mine = reg::find(reg::registries[song::kRegistry], "x:mine");
    EXPECT_EQ(mine, song::kCount);
    EXPECT_EQ(food::kJukeboxSongs[mine].ticks, 41u);  // (2.01 s, rounded up)
    EXPECT_EQ(food::kJukeboxSongs[mine].comparator, 9);
    EXPECT_EQ(food::kJukeboxSongs[song::k13].ticks, 20u);
    EXPECT_EQ(food::kJukeboxSongs[song::k11].ticks, food::jar::kJukeboxSongs[song::k11].ticks);
    ASSERT_EQ(of.problems.all().size(), 1u);
    EXPECT_EQ(of.problems.all()[0].id, "x:wrong");
    EXPECT_EQ(of.problems.all()[0].path, "jukebox_song/wrong.json");
    EXPECT_EQ(food::kJukeboxSongs[mine + 1].ticks, 0u);  // (it has its number, and is nothing)
}

// What no file of the jar's says, and the oracle does not see: a sound that is written out, which is how a pack has its own; how
// long a song may be; and that each of its fields has to be there.
TEST_F(PackNumbers, AnExampleOfWhatTheJarNeverSays) {
    const Strings wrong = {"{\"sound_id\":\"X\"}", "{}", "\"x:none\"", "\"Not One\"", "[]", "null"};
    Strings files{"x/jukebox_song/a.json=" + song("{\"sound_id\":\"x:my_song\"}", "4000"),
                  "x/jukebox_song/b.json=" + song("{\"sound_id\":\"x:my_song\",\"range\":\"far\"}", "1e38"),
                  "x/jukebox_song/w.json={\"sound_event\":\"music_disc.13\",\"length_in_seconds\":2,\"comparator_output\":9}"};
    for (usize i = 0; i < wrong.size(); ++i)
        files.push_back("x/jukebox_song/w" + std::to_string(i) + ".json=" + song(wrong[i], "2"));
    put("a", files);
    const Songs of(*this, {"a"});
    EXPECT_EQ(food::kJukeboxSongs[reg::jukebox_song::kCount].ticks, 80'000u);
    EXPECT_EQ(food::kJukeboxSongs[reg::jukebox_song::kCount + 1].ticks, 2147483647u);
    EXPECT_EQ(of.problems.all().size(), wrong.size() + 1);
}

// One of the jar's that a filter takes away keeps its row, for the program names it by a constant.
TEST_F(PackNumbers, AnExampleOfAFilter) {
    put("a", {"x/jukebox_song/mine.json=" + song("\"music_disc.13\"", "2")}, "^jukebox_song/13");
    const Songs of(*this, {"a"});
    EXPECT_FALSE(reg::jukebox_song::has(reg::jukebox_song::k13));
    EXPECT_EQ(food::kJukeboxSongs[reg::jukebox_song::k13].ticks, food::jar::kJukeboxSongs[reg::jukebox_song::k13].ticks);
    EXPECT_TRUE(of.problems.none());
}

// ...and one that no pack touches is left alone.
TEST_F(PackNumbers, AnExampleWithoutOne) {
    put("a", {"x/enchantment/other.json"});
    const auto registries = run({"a"});
    const Resources files = laid({"a"});
    const Numbers numbers;
    Problems problems(files);
    Once made;
    read_songs(Reading{files, numbers, problems, {}}, made);
    EXPECT_TRUE(made.rows.patches().empty());
}
