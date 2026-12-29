// SPDX-License-Identifier: GPL-3.0-or-later
// What is heard and said of what packs bring: the voices of animals (server/packs/read/voices.cpp), songs and instruments
// (songs.cpp), chat types and dialogs (words.cpp), what is only drawn (looks.cpp) - and sounds that a pack has written out
// (server/packs/read/sounds.hpp, proto/sounds.hpp), as a client is sent them.
//
// What no file of the jar's says: a sound that is written out, with and without a range of its own; an instrument that wears what
// it is played on, or is over at once; a chat type with one parameter, or more than three, or a style of more than two fields; a
// dialog written out within one; a trim's `decal` left out.
#include <array>
#include <map>

#include "nbt/snbt.hpp"
#include "numbers.hpp"
#include "oracle.hpp"
#include "proto/packets.hpp"
#include "proto/sounds.hpp"
#include "server/packs/kinds.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/read/sounds.hpp"
#include "server/packs/told.hpp"

#include PROTO_GEN_BLOCK_INFO_HPP
#include PROTO_GEN_CHAT_TYPES_HPP
#include PROTO_GEN_FOOD_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

using namespace pack_numbers;
namespace chat = proto::gen::chat_type;
namespace food = proto::gen::food;
namespace mobs = proto::gen::mobs;
namespace snd = proto::gen::sound;

namespace {

struct PackVoices : PackNumbers {
    std::unique_ptr<Run> registries;
    Once made;
    base::LiveTables tables;
    std::map<std::string, std::string> wrong;  // by what is wrong, why

    // As read_once has it: every kind there is.
    void read(const Strings& on) {
        tables.undo(), registries.reset(), made.rows = {}, made.sounds.reset(), made.told = {}, wrong.clear();
        registries.reset(), registries = run(on);  // (the last are taken back first, or they stay for the next test)
        const Resources files = laid(on);
        const Numbers numbers;
        const Compilation lines;
        Problems problems(files);
        Told hears;
        read_kinds(Reading{files, numbers, problems, lines, nullptr, nullptr, false, &hears}, made);
        for (const Problems::Wrong& w : problems.all()) wrong[w.folder + "/" + w.id] = w.what;
        tables.apply(made.rows.patches());
        if (wrong.empty()) {
            EXPECT_TRUE(hears.all(made.told, err)) << err;
        }
    }
    // What a client is told of an entry.
    std::string told(u32 registry, u32 number) const {
        std::string out;
        if (made.told.size() <= registry) return out;
        for (const proto::ToldEntry& e : made.told[registry]) {
            if (e.number != number) continue;
            nbt::Doc doc;
            EXPECT_EQ(doc.parse(e.what, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
            nbt::print_snbt(doc.root(), out);
        }
        return out;
    }
};

const std::string kGrowl = "{\"sound_id\":\"x:growl\"}", kFar = "{\"sound_id\":\"x:far\",\"range\":100.5}";
std::string wolf_set(const std::string& ambient, const std::string& step = "\"entity.wolf.step\"") {
    std::string out = "{\"ambient_sound\":" + ambient + ",\"step_sound\":" + step;
    for (const char* key : {"hurt", "death", "growl", "pant", "whine"})
        out += ",\"" + std::string(key) + "_sound\":\"entity.cow." + (std::string(key) == "hurt" ? "hurt" : "death") + "\"";
    return out + "}";
}
std::vector<u8> bytes(const auto& packet) {
    std::vector<u8> out(packet.bound());
    out.resize(static_cast<usize>(packet.encode(out.data()) - out.data()));
    return out;
}

}  // namespace

// ---------------------------------------------------------------------------- the oracles

TEST(PackVoicesOracle, OfTheJarsFilesAreTheProgramsRows) {
    oracle::Jar jar;
    Once made;
    read_voices(jar.reading(), made);
    namespace r = proto::reg;
    EXPECT_TRUE(oracle::same_rows(made.rows.made_for(mobs::kCowSounds), mobs::jar::kCowSounds, r::cow_sound_variant::kNames));
    EXPECT_TRUE(oracle::same_rows(made.rows.made_for(mobs::kPigSounds), mobs::jar::kPigSounds));
    EXPECT_TRUE(oracle::same_rows(made.rows.made_for(mobs::kChickenSounds), mobs::jar::kChickenSounds));
    EXPECT_TRUE(oracle::same_rows(made.rows.made_for(mobs::kWolfSounds), mobs::jar::kWolfSounds));
    EXPECT_TRUE(oracle::same_rows(made.rows.made_for(mobs::wolf::kVoices), mobs::wolf::jar::kVoices));
    EXPECT_TRUE(
        oracle::same_rows(made.rows.made_for(mobs::cats::kSounds), mobs::cats::jar::kSounds, r::cat_sound_variant::kNames));
}
TEST(PackVoicesOracle, OfTheSameFilesInAPackAreTheSameRows) {
    oracle::Twice twice(
        {"cow_sound_variant", "pig_sound_variant", "chicken_sound_variant", "wolf_sound_variant", "cat_sound_variant"});
    Once made;
    read_voices(twice.reading(), made);
    EXPECT_TRUE(oracle::same_rows(oracle::of_the_pack(made.rows.made_for(mobs::kCowSounds)), mobs::jar::kCowSounds));
    EXPECT_TRUE(oracle::same_rows(oracle::of_the_pack(made.rows.made_for(mobs::kPigSounds)), mobs::jar::kPigSounds));
    EXPECT_TRUE(oracle::same_rows(oracle::of_the_pack(made.rows.made_for(mobs::kChickenSounds)), mobs::jar::kChickenSounds));
    EXPECT_TRUE(oracle::same_rows(oracle::of_the_pack(made.rows.made_for(mobs::kWolfSounds)), mobs::jar::kWolfSounds));
    EXPECT_TRUE(oracle::same_rows(oracle::of_the_pack(made.rows.made_for(mobs::wolf::kVoices)), mobs::wolf::jar::kVoices));
    EXPECT_TRUE(oracle::same_rows(oracle::of_the_pack(made.rows.made_for(mobs::cats::kSounds)), mobs::cats::jar::kSounds));
}

TEST(PackSongsOracle, OfTheJarsFilesAreTheProgramsRows) {
    oracle::Jar jar;
    Once made;
    read_songs(jar.reading(), made);
    read_instruments(jar.reading(), made);
    EXPECT_TRUE(oracle::same_rows(made.rows.made_for(food::kJukeboxSongs), food::jar::kJukeboxSongs, reg::jukebox_song::kNames));
    EXPECT_TRUE(oracle::same_rows(made.rows.made_for(food::kInstruments), food::jar::kInstruments, reg::instrument::kNames));
}
TEST(PackSongsOracle, OfTheSameFilesInAPackAreTheSameRows) {
    oracle::Twice twice({"jukebox_song", "instrument"});
    Once made;
    read_songs(twice.reading(), made);
    read_instruments(twice.reading(), made);
    EXPECT_TRUE(oracle::same_rows(oracle::of_the_pack(made.rows.made_for(food::kJukeboxSongs)), food::jar::kJukeboxSongs));
    EXPECT_TRUE(oracle::same_rows(oracle::of_the_pack(made.rows.made_for(food::kInstruments)), food::jar::kInstruments));
}

TEST(PackWordsOracle, OfTheJarsFilesAreTheProgramsRows) {
    oracle::Jar jar;
    Once made;
    read_chat_types(jar.reading(), made);
    EXPECT_TRUE(oracle::same_rows(made.rows.made_for(chat::kChat), chat::jar::kChat, reg::chat_type::kNames));
    read_dialogs(jar.reading(), made);  // (it fails where one of them is wrong)
}
TEST(PackWordsOracle, OfTheSameFilesInAPackAreTheSameRows) {
    oracle::Twice twice({"chat_type", "dialog"});
    Once made;
    read_chat_types(twice.reading(), made);
    EXPECT_TRUE(oracle::same_rows(oracle::of_the_pack(made.rows.made_for(chat::kChat)), chat::jar::kChat));
    read_dialogs(twice.reading(), made);
}

TEST(PackLooksOracle, TheJarsAreRead) {
    oracle::Twice twice({"trim_pattern", "trim_material", "banner_pattern", "decorated_pot_pattern"});
    Once made;
    read_looks(twice.reading(), made);  // (as above: nothing has a row of them)
}

// ---------------------------------------------------------------------------- packs

// A sound of a pack's own: it has a number behind the registry's, one for each that is another, and is sent as it was written.
TEST_F(PackVoices, ASoundThatIsWrittenOutHasANumber) {
    put("a",
        {"x/wolf_sound_variant/mine.json={\"adult_sounds\":" + wolf_set(kGrowl, kFar) +
             ",\"baby_sounds\":" + wolf_set("\"entity.pig.ambient\"", kFar) + "}",
         "x/cow_sound_variant/mine.json={\"ambient_sound\":" + kGrowl +
             ",\"hurt_sound\":\"entity.cow.hurt\",\"death_sound\":\"entity.cow.death\",\"step_sound\":\"entity.cow.step\"}"});
    read({"a"});
    EXPECT_TRUE(wrong.empty()) << testing::PrintToString(wrong);
    constexpr u32 kWolf = reg::wolf_sound_variant::kCount;
    const mobs::SoundSet &grown = mobs::kWolfSounds[kWolf * 2], &young = mobs::kWolfSounds[kWolf * 2 + 1];
    ASSERT_EQ(proto::written_sounds.size(), 2u);
    ASSERT_GE(grown.ambient, proto::kFirstWrittenSound);
    EXPECT_NE(grown.ambient, grown.step);
    EXPECT_EQ(grown.step, young.step);
    EXPECT_EQ(young.ambient, snd::kEntityPigAmbient);
    EXPECT_EQ(mobs::kCowSounds[reg::cow_sound_variant::kCount].ambient, grown.ambient);
    EXPECT_EQ(mobs::wolf::kVoices[kWolf * 2].pant, snd::kEntityCowDeath);
    EXPECT_EQ(proto::written_sound(grown.ambient)->name, "x:growl");
    // How far: as loud as it is, or as far as it says itself.
    EXPECT_EQ(proto::sound_range(grown.ambient, 0.4f), 16.0);
    EXPECT_EQ(proto::sound_range(grown.ambient, 3.0f), 48.0);
    EXPECT_EQ(proto::sound_range(grown.step, 3.0f), 100.5);
    EXPECT_EQ(proto::sound_range(snd::kEntityPigAmbient, 0.4f), 16.0);
    // (Only one that says it may reach further than how loud it is.)
    EXPECT_TRUE(proto::sound_reaches_as_it_says(grown.step));
    EXPECT_FALSE(proto::sound_reaches_as_it_says(grown.ambient));
    EXPECT_FALSE(proto::sound_reaches_as_it_says(snd::kEntityPigAmbient));
    // ClientboundSoundPacket, ClientboundSoundEntityPacket: a holder of 0, the name, whether there is a range, the range.
    const std::vector<u8> at = bytes(proto::cb::Sound{grown.ambient, 6, 1.0, 2.0, 3.0, 1.0f, 1.0f, 7});
    std::vector<u8> want{0, 7, 'x', ':', 'g', 'r', 'o', 'w', 'l', 0, 6};
    ASSERT_EQ(at.size(), want.size() + 12 + 8 + 8);
    EXPECT_TRUE(std::equal(want.begin(), want.end(), at.begin()));
    const std::vector<u8> with = bytes(proto::cb::SoundEntity{grown.step, 6, 300, 1.0f, 1.0f, 7});
    want = {0, 5, 'x', ':', 'f', 'a', 'r', 1, 0x42, 0xC9, 0, 0, 6, 0xAC, 2};
    ASSERT_EQ(with.size(), want.size() + 8 + 8);
    EXPECT_TRUE(std::equal(want.begin(), want.end(), with.begin()));
    EXPECT_EQ(bytes(proto::cb::Sound{68, 7, 0, 0, 0, 1.0f, 1.0f, 0})[0], 69);
    // ClientboundExplodePacket: behind the place, the radius and the count the particle and the sound, each behind a boolean.
    proto::cb::Explode blast{};
    blast.particle = 5, blast.sound = grown.step;
    const std::vector<u8> loud = bytes(blast);
    want = {1, 5, 1, 0, 5, 'x', ':', 'f', 'a', 'r', 1, 0x42, 0xC9, 0, 0, 0};
    ASSERT_EQ(loud.size(), 24 + 4 + 4 + want.size());
    EXPECT_TRUE(std::equal(want.begin(), want.end(), loud.begin() + 32));
    // A client is told of what stands in the file.
    EXPECT_NE(
        told(reg::cow_sound_variant::kRegistry, reg::cow_sound_variant::kCount).find("ambient_sound:{sound_id:\"x:growl\"}"),
        std::string::npos);
}

// A written sound's name goes to all who hear it, each time: it has an end.
TEST_F(PackVoices, ANameHasAnEnd) {
    const auto cow = [](usize length) {
        return "{\"ambient_sound\":{\"sound_id\":\"x:" + std::string(length - 2, 'a') +
               "\"},\"hurt_sound\":\"entity.cow.hurt\",\"death_sound\":\"entity.cow.death\",\"step_sound\":\"entity.cow.step\"}";
    };
    put("a", {"x/cow_sound_variant/a.json=" + cow(256), "x/cow_sound_variant/b.json=" + cow(257)});
    read({"a"});
    ASSERT_EQ(wrong.size(), 1u) << testing::PrintToString(wrong);
    EXPECT_TRUE(wrong.begin()->first.ends_with("x:b")) << wrong.begin()->first;
    ASSERT_EQ(proto::written_sounds.size(), 1u);
    EXPECT_EQ(proto::written_sounds[0].name.size(), 256u);
}

// What has a voice whose file is wrong sounds like any other of its kind.
TEST_F(PackVoices, OneThatIsWrongSoundsLikeTheClassicOne) {
    put("a", {"x/wolf_sound_variant/none.json={\"adult_sounds\":" + wolf_set("\"x:none\"") + "}",
              "x/pig_sound_variant/none.json={}", "x/cat_sound_variant/none.json={}", "x/chicken_sound_variant/none.json={}",
              "x/cow_sound_variant/none.json={\"ambient_sound\":\"x:none\"}"});
    read({"a"});
    EXPECT_EQ(wrong.size(), 5u) << testing::PrintToString(wrong);
    EXPECT_EQ(mobs::kPigSounds[reg::pig_sound_variant::kCount * 2 + 1].eat,
              mobs::jar::kPigSounds[reg::pig_sound_variant::kClassic * 2 + 1].eat);
    EXPECT_EQ(mobs::cats::kSounds[reg::cat_sound_variant::kCount][0].purreow,
              mobs::cats::jar::kSounds[reg::cat_sound_variant::kClassic][0].purreow);
    EXPECT_EQ(mobs::kCowSounds[reg::cow_sound_variant::kCount].step,
              mobs::jar::kCowSounds[reg::cow_sound_variant::kClassic].step);
}

// CowSoundVariant.DIRECT_CODEC: "SoundEvent.CODEC.optionalFieldOf(..)", of all four - and so of a set of the others -: what a
// file does not name is not heard, and a client is told no more than stands there.
TEST_F(PackVoices, OneThatSaysNothingIsSilent) {
    put("a", {"x/cow_sound_variant/mute.json={\"hurt_sound\":\"entity.cow.hurt\"}",
              "x/wolf_sound_variant/mute.json={\"adult_sounds\":{\"growl_sound\":\"entity.wolf.growl\"},\"baby_sounds\":{}}"});
    read({"a"});
    EXPECT_TRUE(wrong.empty()) << testing::PrintToString(wrong);
    const mobs::SoundSet& cow = mobs::kCowSounds[reg::cow_sound_variant::kCount];
    EXPECT_EQ(cow.hurt, snd::kEntityCowHurt);
    EXPECT_TRUE(cow.ambient == mobs::kNoSound && cow.death == mobs::kNoSound && cow.step == mobs::kNoSound);
    constexpr u32 kWolf = reg::wolf_sound_variant::kCount;
    EXPECT_EQ(mobs::wolf::kVoices[kWolf * 2].growl, snd::kEntityWolfGrowl);
    EXPECT_TRUE(mobs::wolf::kVoices[kWolf * 2].pant == mobs::kNoSound && mobs::kWolfSounds[kWolf * 2 + 1].step == mobs::kNoSound);
    EXPECT_EQ(told(reg::cow_sound_variant::kRegistry, reg::cow_sound_variant::kCount),
              "{hurt_sound:\"minecraft:entity.cow.hurt\"}");
}

TEST_F(PackVoices, WhatIsPlayed) {
    const auto horn = [](const std::string& sound, const std::string& use, const std::string& range,
                         const std::string& more = {}) {
        return "{\"sound_event\":" + sound + ",\"use_duration\":" + use + ",\"range\":" + range + ",\"description\":\"Mine\"" +
               more + "}";
    };
    put("a", {"x/instrument/a.json=" + horn(kFar, "2.99", "512", ",\"durability_damage\":3"),
              "x/instrument/b.json=" + horn("\"item.goat_horn.sound.0\"", "0", "0.5"),
              "x/instrument/c.json=" + horn("\"item.goat_horn.sound.0\"", "1e30", "1"),
              "x/jukebox_song/"
              "a.json={\"sound_event\":{\"sound_id\":\"x:song\"},\"description\":{\"text\":\"Mine\"},\"length_in_seconds\":2.01,"
              "\"comparator_output\":15}",
              "x/instrument/w0.json=" + horn(kFar, "-1", "1"), "x/instrument/w1.json=" + horn(kFar, "1", "0"),
              "x/instrument/w2.json=" + horn(kFar, "1", "1", ",\"durability_damage\":-1"),
              "x/instrument/w3.json=" + horn("\"x:none\"", "1", "1"), "x/jukebox_song/w.json={}"});
    read({"a"});
    EXPECT_EQ(wrong.size(), 5u) << testing::PrintToString(wrong);
    constexpr u32 kFirst = reg::instrument::kCount;
    const food::Instrument &a = food::kInstruments[kFirst], &b = food::kInstruments[kFirst + 1],
                           &wrong_one = food::kInstruments[kFirst + 3];
    EXPECT_TRUE(a.ticks == 59 && a.range == 512.0f && a.wear == 3 && a.sound >= proto::kFirstWrittenSound);
    EXPECT_TRUE(b.ticks == 0 && b.range == 0.5f && b.wear == 0 && b.sound == snd::kItemGoatHornSound0);
    EXPECT_EQ(food::kInstruments[kFirst + 2].ticks, INT32_MAX);
    EXPECT_TRUE(wrong_one.ticks == 0 && wrong_one.sound == proto::gen::kNoSound);
    EXPECT_EQ(food::kJukeboxSongs[reg::jukebox_song::kCount].ticks, 41u);
    EXPECT_EQ(food::kJukeboxSongs[reg::jukebox_song::kCount].comparator, 15);
}

TEST_F(PackVoices, WhatIsSaid) {
    const std::string narration = ",\"narration\":{\"translation_key\":\"a\",\"parameters\":[]}}";
    const auto type = [&](const std::string& parameters, const std::string& style = {}) {
        return "{\"chat\":{\"translation_key\":\"%s says %s\",\"parameters\":" + parameters +
               (style.empty() ? "" : ",\"style\":" + style) + "}" + narration;
    };
    put("a", {"minecraft/chat_type/say_command.json=" +
                  type("[\"content\",\"sender\"]", "{\"color\":\"red\",\"bold\":true,\"insertion\":\"x\"}"),
              "x/chat_type/none.json=" + type("[]", "{}"),
              "x/chat_type/many.json=" +
                  type("[\"target\",\"target\",\"target\",\"target\",\"target\",\"target\",\"target\",\"target\",\"target\","
                       "\"target\",\"target\",\"target\",\"target\",\"target\",\"target\",\"target\",\"sender\"]"),
              "x/chat_type/w0.json=" + type("[\"nobody\"]"), "x/chat_type/w1.json=" + type("[]", "{\"color\":\"nothing\"}"),
              "x/chat_type/w2.json={\"chat\":{\"translation_key\":\"a\",\"parameters\":[]}}",
              "x/dialog/"
              "mine.json={\"type\":\"notice\",\"title\":\"Mine\",\"body\":{\"type\":\"plain_message\",\"contents\":\"Hello\"}}",
              "x/dialog/"
              "list.json={\"type\":\"dialog_list\",\"title\":\"All\",\"dialogs\":[\"x:mine\",{\"type\":\"notice\",\"title\":"
              "\"Within\"}]}",
              "x/dialog/w0.json={\"type\":\"notice\"}",
              "x/dialog/w1.json={\"type\":\"dialog_list\",\"title\":\"All\",\"dialogs\":[\"x:nowhere\"]}"});
    read({"a"});
    EXPECT_EQ(wrong.size(), 5u) << testing::PrintToString(wrong);
    const chat::Decoration& say = chat::kChat[reg::chat_type::kSayCommand];
    EXPECT_EQ(say.translation_key, "%s says %s");
    ASSERT_EQ(say.count, 2);
    EXPECT_TRUE(say.params[0] == chat::kContent && say.params[1] == chat::kSender);
    nbt::Doc doc;
    ASSERT_EQ(doc.parse({reinterpret_cast<const u8*>(say.style.data()), say.style.size()}, nbt::Form::kNameless, nbt::kTrusted),
              nbt::Error::kNone);
    EXPECT_EQ(doc.root().get("color").str(), "red");
    EXPECT_EQ(doc.root().get("insertion").str(), "x");
    // (x:many, x:none, and then those that are wrong, which say what a player's word does.)
    constexpr u32 kFirst = reg::chat_type::kCount;
    EXPECT_EQ(chat::kChat[kFirst].count, chat::kMostParams);
    EXPECT_EQ(chat::kChat[kFirst + 1].count, 0);
    EXPECT_TRUE(chat::kChat[kFirst + 1].style.empty());
    EXPECT_EQ(chat::kChat[kFirst + 2].translation_key, "chat.type.text");
    EXPECT_EQ(chat::kChat[reg::chat_type::kEmoteCommand].translation_key, "chat.type.emote");
}

TEST_F(PackVoices, WhatIsOnlyDrawnIsReadWhole) {
    put("a", {"x/trim_pattern/a.json={\"asset_id\":\"x:a\",\"description\":\"A\"}",
              "x/trim_material/a.json={\"palette_id\":\"x:a\",\"description\":\"A\"}",
              "x/banner_pattern/a.json={\"asset_id\":\"x:a\",\"translation_key\":\"a\"}",
              "x/decorated_pot_pattern/a.json={\"asset_id\":\"x:a\"}"});
    read({"a"});
    EXPECT_TRUE(wrong.empty()) << testing::PrintToString(wrong);
    EXPECT_EQ(told(reg::trim_pattern::kRegistry, reg::trim_pattern::kCount), "{asset_id:\"x:a\",decal:0b,description:\"A\"}");
    EXPECT_EQ(told(reg::banner_pattern::kRegistry, reg::banner_pattern::kCount), "{asset_id:\"x:a\",translation_key:\"a\"}");
    put("a",
        {"x/trim_pattern/a.json={\"asset_id\":\"x:a\",\"description\":\"A\",\"decal\":1}",
         "x/trim_pattern/b.json={\"asset_id\":\"x:a\"}", "x/trim_material/a.json={\"asset_name\":\"a\",\"description\":\"A\"}",
         "x/trim_material/b.json={\"palette_id\":\"x:a\"}", "x/banner_pattern/a.json={\"asset_id\":\"x:a\"}",
         "x/banner_pattern/b.json={\"asset_id\":\"X\",\"translation_key\":\"a\"}", "x/decorated_pot_pattern/a.json=[]"});
    read({"a"});
    EXPECT_EQ(wrong.size(), 7u) << testing::PrintToString(wrong);
}
