// SPDX-License-Identifier: GPL-3.0-or-later
// A reader from end to end, for whoever writes the next (docs/conventions/data-packs.md, "A kind of its own"): the songs of a
// jukebox, as rows by their number - read here and nowhere else, so that this is the example and no more. In the server the
// reader stands in server/packs/read/, its name in the row of its kind, and the table is one of tools/mcgen/gen_live.py's.
#include "numbers.hpp"
#include "oracle.hpp"
#include "server/packs/once.hpp"
#include "server/packs/record.hpp"

#include PROTO_GEN_FOOD_HPP

using namespace pack_numbers;
namespace food = proto::gen::food;

namespace {

// ---- the table: the generated rows, and the base that says where they are
LIVE_TABLE constinit base::Rows<food::JukeboxSong> g_songs{food::kJukeboxSongs};

// ---- the reader: JukeboxSong.DIRECT_CODEC, of every entry there is
void read_songs(const Reading& r, Once& out) {
    constexpr std::string_view kFolder = "jukebox_song";
    if (!r.wants(kFolder)) return;  // no pack touches it: the program's rows hold
    const Numbers::Of& songs = r.numbers.of(kFolder);
    std::vector<food::JukeboxSong> rows(songs.count());  // by number: the jar's first, then what packs add
    r.each(kFolder, [&](const Element& e, std::string& why) {
        Record song(r, e, why);
        song.entry("sound_event", "sound_event");  // (a client plays it: that there is one is all that is asked here)
        const float seconds = song.number("length_in_seconds", kAboveNought);
        const i32 signal = song.whole("comparator_output", 0, 15);
        if (!song.has("description")) song.no("No key description");
        if (!song.good()) return false;  // left out, or the reload fails: that is not the reader's to say
        rows[songs.find(e.id)] = {static_cast<u16>(std::ceil(seconds * 20.0f)), static_cast<u8>(signal)};  // lengthInTicks
        return true;
    });
    out.rows.take(g_songs, std::move(rows));
}

}  // namespace

// The oracle, which comes first: of the jar's files the reader makes the program's own rows, to the last bit.
TEST(PackExample, OfTheJarsFilesItMakesTheProgramsRows) {
    oracle::Jar jar;
    Once made;
    read_songs(jar.reading(), made);
    EXPECT_TRUE(oracle::same_rows(made.rows.made_for(g_songs), food::kJukeboxSongs, reg::jukebox_song::kNames));
}

// Then what a pack has: rows behind the jar's, one of the jar's that is another now, and what is wrong is named.
TEST_F(PackNumbers, AnExampleOfAPack) {
    put("a", {"x/jukebox_song/mine.json={\"sound_event\":\"music_disc.13\",\"description\":\"Mine\",\"length_in_seconds\":2.01,"
              "\"comparator_output\":9}",
              "minecraft/jukebox_song/13.json={\"sound_event\":\"music_disc.13\",\"description\":\"13\",\"length_in_seconds\":1,"
              "\"comparator_output\":2}",
              "x/jukebox_song/wrong.json={\"sound_event\":\"music_disc.13\",\"description\":\"\",\"length_in_seconds\":0,"
              "\"comparator_output\":9}"});
    const auto registries = run({"a"});  // (in the server: read_packs, for the kinds that have a reader)
    const Resources files = laid({"a"});
    const Numbers numbers;
    Problems problems(files);
    Once made;
    read_songs(Reading{files, numbers, problems, {}}, made);
    base::LiveTables tables;
    tables.apply(made.rows.patches());

    namespace song = reg::jukebox_song;
    ASSERT_EQ(std::size(g_songs), song::count());
    const u32 mine = reg::find(reg::registries[song::kRegistry], "x:mine");
    EXPECT_EQ(mine, song::kCount);
    EXPECT_EQ(g_songs[mine].ticks, 41);  // (2.01 s, rounded up)
    EXPECT_EQ(g_songs[mine].comparator, 9);
    EXPECT_EQ(g_songs[song::k13].ticks, 20);
    EXPECT_EQ(g_songs[song::k11].ticks, food::kJukeboxSongs[song::k11].ticks);
    ASSERT_EQ(problems.all().size(), 1u);
    EXPECT_EQ(problems.all()[0].id, "x:wrong");
    EXPECT_EQ(problems.all()[0].path, "jukebox_song/wrong.json");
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
