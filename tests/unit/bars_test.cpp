// SPDX-License-Identifier: GPL-3.0-or-later
// The bars of /bossbar as data (server/custom_bars.hpp): the order a HashMap hands them out in, how full one is, the tag one is
// kept as, and that copies which hear the same words end the same.
#include <gtest/gtest.h>

#include <cmath>
#include <cstring>
#include <deque>
#include <random>
#include <string>
#include <vector>

#include "nbt/nbt.hpp"
#include "nbt/snbt.hpp"
#include "nbt_bytes.hpp"
#include "server/custom_bars.hpp"
#include "server/setting.hpp"

using namespace server;

namespace {

// A string tag without a name: a component that is plain text.
std::vector<u8> text(std::string_view s) { return nbt_bytes::root(8, nbt_bytes::str(s)); }

CustomBar made(std::string id, u64 uuid, std::string_view name) {
    CustomBar bar;
    bar.id = std::move(id);
    bar.uuid = {uuid, 7};
    bar.name = text(name);
    return bar;
}

std::vector<std::string> ids(const CustomBars& bars) {
    std::vector<std::string> out;
    for (const CustomBar* bar : bars.in_order()) out.push_back(bar->id);
    return out;
}

bool same(const CustomBar& a, const CustomBar& b) {
    return a.id == b.id && a.uuid == b.uuid && a.name == b.name && a.visible == b.visible && a.value == b.value &&
           a.max == b.max && a.color == b.color && a.overlay == b.overlay && a.darkens_screen == b.darkens_screen &&
           a.plays_music == b.plays_music && a.makes_fog == b.makes_fog && a.players == b.players;
}

}  // namespace

// The order a java.util.HashMap keyed by these identifiers has ("31 * namespace.hashCode() + path.hashCode()", the upper half
// folded into the lower): a vanilla server listed these six in it (command_probe.py, section bossbar).
TEST(CustomBars, ComeInTheOrderOfAHashMap) {
    CustomBars bars;
    u64 n = 0;
    for (const char* id : {"minecraft:first", "minecraft:second", "probe:bars/third", "probe:fourth", "a:b", "minecraft:sixth"})
        bars.put(made(id, ++n, id));
    EXPECT_EQ(ids(bars), (std::vector<std::string>{"probe:fourth", "a:b", "minecraft:first", "probe:bars/third",
                                                   "minecraft:second", "minecraft:sixth"}));
    EXPECT_TRUE(bars.take("a:b"));
    EXPECT_FALSE(bars.take("a:b"));
    EXPECT_EQ(bars.find(Uuid{5, 7}), nullptr);
    EXPECT_EQ(ids(bars), (std::vector<std::string>{"probe:fourth", "minecraft:first", "probe:bars/third", "minecraft:second",
                                                   "minecraft:sixth"}));
}

// Twelve keys fit sixteen buckets, the thirteenth makes them thirty-two - and they stay so when it is taken out again.
TEST(CustomBars, AMapThatGrewStaysGrown) {
    const std::vector<u32> hashes = {17, 1, 16, 0x00010000};  // 0x10000 ^ (0x10000 >> 16): bucket 1
    EXPECT_EQ(hash_map_order(hashes, 4), (std::vector<u32>{2, 0, 1, 3}));
    EXPECT_EQ(hash_map_order(hashes, 12), (std::vector<u32>{2, 0, 1, 3}));
    EXPECT_EQ(hash_map_order(hashes, 13), (std::vector<u32>{1, 3, 2, 0}));
}

TEST(CustomBars, HowFullOneIs) {
    CustomBar bar;
    const auto full = [&](i32 value, i32 max) {
        bar.value = value, bar.max = max;
        return bar.progress();
    };
    EXPECT_EQ(full(0, 100), 0.0f);
    EXPECT_EQ(full(33, 100), 33.0f / 100.0f);
    EXPECT_EQ(full(INT32_MAX, 100), 1.0f);
    EXPECT_EQ(full(INT32_MAX, INT32_MAX), 1.0f);
    // What no command writes and a file may say: Java's floats divide by nought, and Math.clamp hands a NaN back.
    EXPECT_EQ(full(-5, 100), 0.0f);
    EXPECT_EQ(full(INT32_MIN, INT32_MIN), 1.0f);
    EXPECT_EQ(full(1, 0), 1.0f);
    EXPECT_EQ(full(-1, 0), 0.0f);
    EXPECT_TRUE(std::isnan(full(0, 0)));
    EXPECT_FALSE(std::signbit(full(0, -5)));  // (a -0.0 divided, and a nought held)
}

// CustomBossEvent.Packed.CODEC, written out by hand.
TEST(CustomBars, AreKeptAsVanillaKeepsThem) {
    using namespace nbt_bytes;
    const Bytes uuid = be32(4) + be64(0x0102030405060708ull) + be64(0x090A0B0C0D0E0F10ull);  // an int array
    const Bytes in = root(10, compound({s("Name", "hi"), b("Visible", 1), i("Value", 256), i("Max", 512), s("Color", "purple"),
                                        s("Overlay", "notched_6"), b("DarkenScreen", 1), b("PlayBossMusic", 0),
                                        b("CreateWorldFog", 1), l("Players", 11, {uuid})}));
    nbt::Doc doc;
    ASSERT_EQ(doc.parse(in), nbt::Error::kNone);
    CustomBar bar;
    ASSERT_TRUE(CustomBars::read(doc.root(), bar));
    EXPECT_EQ(bar.name, text("hi"));
    EXPECT_TRUE(bar.visible && bar.darkens_screen && !bar.plays_music && bar.makes_fog);
    EXPECT_EQ(bar.value, 256);
    EXPECT_EQ(bar.max, 512);
    EXPECT_EQ(bar.color, bar_color::kPurple);
    EXPECT_EQ(bar.overlay, bar_overlay::kNotched6);
    ASSERT_EQ(bar.players.size(), 1u);
    EXPECT_TRUE(bar.has({0x0102030405060708ull, 0x090A0B0C0D0E0F10ull}));
    // ...and written, it is these bytes again.
    base::ByteBuf out;
    CustomBars::write(bar, out);
    EXPECT_EQ(Bytes(out.data, out.data + out.len), in);

    const auto read = [](std::string_view snbt, CustomBar& into) {
        base::ByteBuf bytes;
        nbt::SnbtError err;
        nbt::Doc d;
        return nbt::read_snbt_fully(snbt, bytes, err) && d.parse({bytes.data, bytes.len}) == nbt::Error::kNone &&
               CustomBars::read(d.root(), into);
    };
    // What is left out is as the codec has it - and such a bar is not visible.
    CustomBar least;
    ASSERT_TRUE(read(R"({Name:"x"})", least));
    EXPECT_TRUE(!least.visible && least.value == 0 && least.max == 100 && least.color == bar_color::kWhite &&
                least.overlay == bar_overlay::kProgress && least.players.empty());
    for (const char* bad : {"{}", R"({Name:"x",Color:"black"})", R"({Name:"x",Overlay:1})", R"({Name:"x",Value:"7"})",
                            R"({Name:"x",Players:[[I;1,2,3]]})", R"({Name:"x",Players:3})", "\"x\""})
        EXPECT_FALSE(read(bad, least)) << bad;
}

// What world.json holds is UTF-8 whatever a name holds: a letter of two halves is one, half of one by itself stays what it was.
TEST(CustomBars, AreTextInTheWorldsFile) {
    CustomBar bar = made("a:a", 1, "");
    bar.name = text("\xED\xA0\xBD\xED\xB8\x80 \xED\xA0\x80 \xC3\xA9 \"'\n");  // (modified UTF-8: U+1F600, a lone U+D800)
    bar.players = {{3, 4}};
    const std::string kept = CustomBars::to_text(bar);
    EXPECT_NE(kept.find("\xF0\x9F\x98\x80 \\uD800 \xC3\xA9"), std::string::npos) << kept;
    CustomBars bars;
    ASSERT_TRUE(bars.put_kept("a", kept));  // (an id without a namespace)
    const CustomBar& back = *bars.find("minecraft:a");
    EXPECT_EQ(back.name, bar.name);
    EXPECT_EQ(back.players, bar.players);
    EXPECT_FALSE(bars.put_kept("Not an id", kept));
    EXPECT_FALSE(bars.put_kept("a:b", "{Name:"));
}

TEST(CustomBars, AWordThatIsNoneDoesNothing) {
    CustomBars bars;
    bars.put(made("a:a", 1, "A"));
    const u8 few[4] = {1, 0, 0, 0};
    EXPECT_EQ(bars.apply(Setting::kBossBar, {}, few), nullptr);
    std::vector<u8> long_id = CustomBars::made(made("a:b", 2, "B"));
    long_id[4] = 200;  // (an id longer than what is there)
    EXPECT_EQ(bars.apply(Setting::kBossBar, {}, long_id), nullptr);
    EXPECT_EQ(bars.apply(Setting::kBossBarValue, {9, 9}, few), nullptr);  // of a bar that is not there
    EXPECT_EQ(bars.size(), 1u);
    // ...and one that is a word: another bar of that id, and which one that had it is gone.
    Uuid gone{};
    CustomBar* anew = bars.apply(Setting::kBossBar, {}, CustomBars::made(made("a:a", 3, "C")), &gone);
    ASSERT_NE(anew, nullptr);
    EXPECT_TRUE(gone == (Uuid{1, 7}) && bars.find(gone) == nullptr && bars.find(Uuid{3, 7}) == anew && bars.size() == 1);
    EXPECT_EQ(bars.apply(Setting::kBossBar, {}, CustomBars::gone("a:a"), &gone), nullptr);
    EXPECT_TRUE(gone == (Uuid{3, 7}) && bars.size() == 0 && bars.find(gone) == nullptr);
}

// ServerBossEvent.setProgress, setColor, setOverlay, setDarkenScreen, setPlayBossMusic, setCreateWorldFog: one packet for each
// that changes something, saying the bar as it is by then.
TEST(BossBar, ASetterTellsWhatIsAnotherThanItWas) {
    using proto::cb::BossEvent;
    BossBar bar;
    std::vector<std::vector<float>> told;  // {operation, what it says}
    const auto tell = [&](u8 what) {
        std::vector<float> said = {static_cast<float>(what)};
        if (what == BossEvent::kProgress) said.push_back(bar.progress);
        if (what == BossEvent::kStyle) said.insert(said.end(), {static_cast<float>(bar.color), static_cast<float>(bar.overlay)});
        if (what == BossEvent::kProperties)
            said.push_back(static_cast<float>(bar.darkens_screen + 2 * bar.plays_music + 4 * bar.makes_fog));
        told.push_back(std::move(said));
    };
    const auto expect = [&](std::vector<std::vector<float>> what) {
        EXPECT_EQ(told, what);
        told.clear();
    };
    set_properties(bar, false, false, false, tell);
    set_style(bar, bar_color::kPink, bar_overlay::kProgress, tell);
    set_progress(bar, 1.0f, tell);
    expect({});
    set_properties(bar, true, true, true, tell);  // (the dragon's bar: EnderDragonFight's three setters)
    expect({{BossEvent::kProperties, 1}, {BossEvent::kProperties, 3}, {BossEvent::kProperties, 7}});
    set_properties(bar, true, false, true, tell);
    expect({{BossEvent::kProperties, 5}});
    set_style(bar, bar_color::kRed, bar_overlay::kNotched12, tell);
    expect({{BossEvent::kStyle, 2, 0}, {BossEvent::kStyle, 2, 3}});
    set_style(bar, bar_color::kRed, bar_overlay::kNotched6, tell);
    expect({{BossEvent::kStyle, 2, 1}});
    set_progress(bar, 0.0f, tell);
    set_progress(bar, -0.0f, tell);
    expect({{BossEvent::kProgress, 0.0f}});
    set_progress(bar, std::nanf(""), tell);
    set_progress(bar, std::nanf(""), tell);
    EXPECT_EQ(told.size(), 2u);
}

// Three dimensions write what they like of a few bars, each into its own copy, and hear the others' words a while later in the
// one order the hub had them in - but for those that a word of their own, still on its way, will overwrite (Unheard). When all
// is heard, the four copies are one.
TEST(CustomBars, CopiesThatHearTheSameWordsEndTheSame) {
    struct Word {
        Setting setting;
        Uuid key;
        std::vector<u8> value;
        u32 from;
    };
    struct Copy {
        CustomBars bars;
        Unheard unheard;
        std::deque<Word> to_hub, from_hub;
    };
    std::mt19937 rng(20261222);
    const auto draw = [&](u32 n) { return static_cast<u32>(rng() % n); };
    u64 uuids = 0;
    for (u32 round = 0; round < 200; ++round) {
        Copy copies[3];
        CustomBars hub;
        const auto write = [&](u32 who) {
            Copy& c = copies[who];
            const std::string id = "a:" + std::string(1, static_cast<char>('a' + draw(3)));
            const auto say = [&](Setting setting, Uuid key, std::vector<u8> value) {
                c.unheard.changed(setting, key.hi, key.lo);
                c.to_hub.push_back({setting, key, std::move(value), who});
            };
            CustomBar* bar = c.bars.find(id);
            if (!bar) {
                ++uuids;
                const CustomBar& now = c.bars.put(made(id, uuids, "n" + std::to_string(uuids)));
                return say(Setting::kBossBar, CustomBars::key_of(id), CustomBars::made(now));
            }
            if (draw(4) == 0) {
                c.bars.take(id);
                return say(Setting::kBossBar, CustomBars::key_of(id), CustomBars::gone(id));
            }
            const Setting what = static_cast<Setting>(static_cast<u32>(Setting::kBossBarName) + draw(7));
            std::vector<u8> value;
            if (what == Setting::kBossBarName) {
                value = text("m" + std::to_string(draw(100)));
            } else if (what == Setting::kBossBarPlayers) {
                std::vector<Uuid> players;
                for (u32 i = draw(4); i-- > 0;) players.push_back({draw(5), 1});
                sort_players(players);
                value.resize(players.size() * sizeof(Uuid));
                copy_bytes(value.data(), players.data(), value.size());
            } else {
                const i64 number = draw(what == Setting::kBossBarVisible ? 2 : 5);
                value.resize(sizeof number);
                std::memcpy(value.data(), &number, sizeof number);
            }
            const Uuid key = bar->uuid;
            c.bars.apply(what, key, value);
            say(what, key, value);
        };
        const auto hub_reads = [&](Copy& c) {
            if (c.to_hub.empty()) return;
            const Word w = c.to_hub.front();
            c.to_hub.pop_front();
            hub.apply(w.setting, w.key, w.value);
            for (Copy& to : copies) to.from_hub.push_back(w);
        };
        const auto hears = [&](u32 who) {
            Copy& c = copies[who];
            if (c.from_hub.empty()) return;
            const Word w = c.from_hub.front();
            c.from_hub.pop_front();
            if (c.unheard.heard(w.setting, w.key.hi, w.key.lo, w.from == who)) c.bars.apply(w.setting, w.key, w.value);
        };
        for (u32 i = 0; i < 120; ++i) {
            const u32 who = draw(3);
            switch (draw(3)) {
                case 0: write(who); break;
                case 1: hub_reads(copies[who]); break;
                default: hears(who); break;
            }
        }
        for (Copy& c : copies)
            while (!c.to_hub.empty()) hub_reads(c);
        for (u32 who = 0; who < 3; ++who)
            while (!copies[who].from_hub.empty()) hears(who);
        for (const Copy& c : copies) {
            EXPECT_TRUE(c.unheard.settled());
            ASSERT_EQ(c.bars.size(), hub.size()) << round;
            hub.each([&](const CustomBar& bar) {
                const CustomBar* other = c.bars.find(bar.id);
                EXPECT_TRUE(other && same(*other, bar) && other == c.bars.find(bar.uuid)) << round << " " << bar.id;
            });
        }
    }
}
