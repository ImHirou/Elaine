// SPDX-License-Identifier: GPL-3.0-or-later
// What stands behind `/random`, `/spreadplayers`, `/stopwatch`, `/fetchprofile` and `/enchant` without a server: their arguments,
// a node that asks for a permission of its own, the spread and the ground it looks for, the sequences and the stopwatches as the
// world keeps them, a head in a text. (server/commands/assorted.hpp)
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "../nbt_bytes.hpp"
#include "../temp_dir.hpp"
#include "base/clock.hpp"
#include "proto/gen/current.hpp"
#include "proto/packets.hpp"
#include "proto/wire.hpp"
#include "server/commands/command.hpp"
#include "server/commands/spread.hpp"
#include "server/commands/stopwatches.hpp"
#include "server/shared.hpp"
#include "text/component.hpp"
#include "text/text.hpp"

#include PROTO_GEN_COMMAND_DATA_HPP
#include PROTO_GEN_STATIC_IDS_HPP

using namespace server;
using namespace nbt_bytes;

namespace {

i32 nothing(cmd::Invocation&) { return 1; }

cmd::Registry commands() {
    cmd::Registry r;
    r.add("random value <range:int_range> [@2<sequence:identifier=@random_sequences>]", cmd::kAll, &nothing);
    r.add("random @2reset * [<seed:int>]", cmd::kAll, &nothing);
    r.add("fetch <id:uuid>", cmd::kAll, &nothing);
    r.add("enchant <enchantment:enchantment> [<level:int(0)>]", cmd::kAll, &nothing);
    r.add("stopwatch <id:stopwatch>", cmd::kAll, &nothing);
    return r;
}

// "ok", or what is said and where.
std::string read(std::string_view line, cmd::Value* out = nullptr, u8 level = cmd::kGamemasters) {
    static const cmd::Registry r = commands();
    cmd::Parsed p;
    r.parse(line, level, p);
    if (!p.run) return p.error.message.plain() + " @" + std::to_string(p.error.cursor);
    if (out)
        for (const cmd::Parsed::Step& s : p.steps)
            if (s.has_value) {
                *out = s.value;
                break;
            }
    return "ok";
}

}  // namespace

// MinMaxBounds.Ints.fromReader: each of the ways to write a range, and what is said of one that is none - at its beginning,
// whichever of its two numbers it was.
TEST(SmallArguments, ARangeOfWholeNumbers) {
    cmd::Value v;
    ASSERT_EQ(read("random value 1..6", &v), "ok");
    EXPECT_TRUE(v.range.has_min && v.range.has_max && v.range.min == 1 && v.range.max == 6);
    ASSERT_EQ(read("random value -5", &v), "ok");
    EXPECT_TRUE(v.range.has_min && v.range.has_max && v.range.min == -5 && v.range.max == -5);
    ASSERT_EQ(read("random value ..100", &v), "ok");
    EXPECT_TRUE(!v.range.has_min && v.range.has_max && v.range.max == 100);
    ASSERT_EQ(read("random value -2147483648..", &v), "ok");
    EXPECT_TRUE(v.range.has_min && !v.range.has_max && v.range.min == -2147483648.0);
    EXPECT_EQ(read("random value 6..1"), "Min cannot be bigger than max @13");
    EXPECT_EQ(read("random value .."), "Expected value or range of values @13");
    EXPECT_EQ(read("random value x"), "Expected value or range of values @13");
    EXPECT_EQ(read("random value 1.5..2"), "Invalid integer '1.5' @13");
    EXPECT_EQ(read("random value 1..2147483648"), "Invalid integer '2147483648' @13");
}

// ArgumentBuilder.requires, further along a line: whoever has less has no such node - not to run, not in the tree that is sent.
TEST(SmallArguments, ANodeMayAskForMoreThanItsCommand) {
    EXPECT_EQ(read("random value 1..6", nullptr, cmd::kAll), "ok");
    EXPECT_EQ(read("random value 1..6 a:b", nullptr, cmd::kAll), "Incorrect argument for command @18");
    EXPECT_EQ(read("random value 1..6 a:b", nullptr, cmd::kGamemasters), "ok");
    EXPECT_EQ(read("random reset *", nullptr, cmd::kModerators), "Incorrect argument for command @7");
    EXPECT_EQ(read("random reset * 5"), "ok");
    cmd::Registry r;
    r.add("random value <range:int_range> [@2<sequence:identifier=@random_sequences>]", cmd::kAll, &nothing);
    r.add("random @2reset", cmd::kAll, &nothing);
    const auto nodes = [&](u8 level) {
        base::ByteBuf out;
        r.encode_tree(level, out);
        proto::Reader rd(out.data, out.len);
        rd.varint();
        return rd.varint();
    };
    EXPECT_EQ(nodes(cmd::kAll), 4u);  // the root, random, value, range
    EXPECT_EQ(nodes(cmd::kGamemasters), 6u);
}

// A node that is there with another level is an error, whichever of the two lines comes first: it would stay anybody's.
TEST(SmallArguments, ANodeHasOneLevel) {
    cmd::Registry r;
    std::string err;
    EXPECT_TRUE(r.add("a reset <name:word>", cmd::kAll, &nothing, nullptr, err));
    EXPECT_FALSE(r.add("a @2reset *", cmd::kAll, &nothing, nullptr, err));
    EXPECT_EQ(err, "'reset' is already there with another permission level");
    EXPECT_TRUE(r.add("b @2reset *", cmd::kAll, &nothing, nullptr, err));
    EXPECT_TRUE(r.add("b @2reset again", cmd::kAll, &nothing, nullptr, err));
    EXPECT_TRUE(r.add("b reset <name:word>", cmd::kAll, &nothing, nullptr, err)) << "(it goes on from what is there)";
}

// FloatArgumentType, DoubleArgumentType: where no end is named it is the type's own, and what is infinite is past it.
TEST(SmallArguments, ANumberOfTooManyDigits) {
    cmd::Registry r;
    r.add("f <v:float(1)>", cmd::kAll, &nothing);
    r.add("d <v:double>", cmd::kAll, &nothing);
    const auto said = [&](const std::string& line) {
        cmd::Parsed p;
        r.parse(line, cmd::kAll, p);
        return p.run ? "ok" : p.error.message.plain() + " @" + std::to_string(p.error.cursor);
    };
    EXPECT_EQ(said("f 1" + std::string(40, '0')), "Float must not be more than 3.4028235E38: found Infinity @2");
    EXPECT_EQ(said("f 1" + std::string(38, '0')), "ok");
    EXPECT_EQ(said("f -1" + std::string(40, '0')), "Float must not be less than 1.0: found -Infinity @2");
    EXPECT_EQ(said("d 1" + std::string(400, '0')), "Double must not be more than 1.7976931348623157E308: found Infinity @2");
    EXPECT_EQ(said("d -1" + std::string(400, '0')), "Double must not be less than -1.7976931348623157E308: found -Infinity @2");
    EXPECT_EQ(said("d 1" + std::string(300, '0')), "ok");
}

// The bytes a client is sent of them: the root, "random", its two, the range (its type has no properties) and - with
// FLAG_RESTRICTED, 32 - the sequence, which the server suggests.
TEST(SmallArguments, WhatAClientIsSentOfARange) {
    namespace argument = proto::gen::command::argument;
    cmd::Registry r;
    r.add("a <range:int_range> [@2<sequence:identifier=@random_sequences>]", cmd::kAll, &nothing);
    base::ByteBuf out;
    r.encode_tree(cmd::kOwners, out);
    proto::Reader rd(out.data, out.len);
    rd.varint();
    ASSERT_EQ(rd.varint(), 4u);
    EXPECT_EQ(rd.u8v(), 0);  // the root and its one child
    EXPECT_EQ(rd.varint(), 1u);
    EXPECT_EQ(rd.varint(), 1u);
    EXPECT_EQ(rd.u8v(), 1);  // a literal that runs nothing
    EXPECT_EQ(rd.varint(), 1u);
    EXPECT_EQ(rd.varint(), 2u);
    EXPECT_EQ(rd.str(9), "a");
    EXPECT_EQ(rd.u8v(), 2 | 4);  // an argument that runs
    EXPECT_EQ(rd.varint(), 1u);
    EXPECT_EQ(rd.varint(), 3u);
    EXPECT_EQ(rd.str(9), "range");
    EXPECT_EQ(rd.varint(), argument::kIntRange);
    EXPECT_EQ(rd.u8v(), 2 | 4 | 16 | 32);
    EXPECT_EQ(rd.varint(), 0u);
    EXPECT_EQ(rd.str(9), "sequence");
    EXPECT_EQ(rd.varint(), argument::kResourceLocation);
    EXPECT_EQ(rd.varint(), proto::gen::command::suggestion::kAskServer);
    EXPECT_EQ(rd.varint(), 0u);
    EXPECT_TRUE(rd.done());
}

TEST(SmallArguments, AUuidAndAnEnchantment) {
    cmd::Value v;
    ASSERT_EQ(read("fetch 069a79f4-44e9-4726-A5BE-fca90e38aaf5", &v), "ok");
    EXPECT_TRUE(v.uuid.hi == 0x069a79f444e94726ull && v.uuid.lo == 0xa5befca90e38aaf5ull);
    ASSERT_EQ(read("fetch 1-2-3-4-5", &v), "ok");  // (UUID.fromString takes groups of any length)
    EXPECT_TRUE(v.uuid.hi == 0x0000000100020003ull && v.uuid.lo == 0x0004000000000005ull);
    for (const char* wrong :
         {"fetch 069a79f444e94726a5befca90e38aaf5", "fetch 1-2-3-4", "fetch 1-2-3-4-5-6", "fetch Notch", "fetch 1--3-4-5"})
        EXPECT_EQ(read(wrong), "Invalid UUID @6") << wrong;
    ASSERT_EQ(read("enchant sharpness 0", &v), "ok");
    EXPECT_EQ(static_cast<u32>(v.integer), proto::reg::enchantment::kSharpness);
    EXPECT_EQ(read("enchant sharp"), "Can't find element 'minecraft:sharp' of type 'minecraft:enchantment' @13");
    EXPECT_EQ(read("enchant sharpness -1"), "Integer must not be less than 0: found -1 @18");
}

// A list of sequences is offered as words are (SharedSuggestionProvider.suggest), one of stopwatches as identifiers
// (suggestResource): the first is only found by what it begins with, or a part of it behind '.', '_' or '/'.
TEST(SmallArguments, WhatIsSuggested) {
    const cmd::Registry r = commands();
    const auto ask = [](void*, const cmd::Registry::Asked& a, std::vector<std::string>& out) {
        if (a.list == "random_sequences") out = {"minecraft:blocks/stone", "a:b"};
        if (a.type == cmd::Type::kStopwatch) out = {"minecraft:race"};
    };
    cmd::Registry::Suggestions s;
    r.suggest("random value 1 st", cmd::kGamemasters, ask, nullptr, s);
    EXPECT_EQ(s.texts, std::vector<std::string>{"minecraft:blocks/stone"});
    r.suggest("random value 1 bl", cmd::kGamemasters, ask, nullptr, s);
    EXPECT_TRUE(s.texts.empty());
    r.suggest("random value 1 ", cmd::kAll, ask, nullptr, s);
    EXPECT_TRUE(s.texts.empty()) << "who may not name one is offered none";
    r.suggest("stopwatch ra", cmd::kGamemasters, ask, nullptr, s);
    EXPECT_EQ(s.texts, std::vector<std::string>{"minecraft:race"});
    r.suggest("enchant sharp", cmd::kGamemasters, ask, nullptr, s);
    EXPECT_EQ(s.texts, std::vector<std::string>{"minecraft:sharpness"});
}

// ---------------------------------------------------------------------------- the spread

namespace {

// A column of a world from -64 to 319, by the blocks in it that are no air; `soft`: those that nobody can stand on.
struct Column {
    std::vector<i32> blocks, soft;
    Landing under(i32 max_height, i32 top = 319) const {
        const auto has = [](const std::vector<i32>& in, i32 y) { return std::find(in.begin(), in.end(), y) != in.end(); };
        return landing(
            max_height, -64, top, [&](i32 y) { return !has(blocks, y) && !has(soft, y); }, [&](i32 y) { return has(blocks, y); });
    }
};

}  // namespace

// Position.getSpawnY, isSafe: on the first block from above with two of air over it, which is below the height that is given.
TEST(SmallSpread, TheGroundUnderAPosition) {
    const Column ground{{-64, -63, -62, -61}, {}};
    EXPECT_EQ(ground.under(320).y, -60);
    EXPECT_TRUE(ground.under(320).safe);
    // A roof: over it, and under it once the height is below - where two blocks of air are what counts, not three.
    const Column roof{{-61, 10}, {}};
    EXPECT_EQ(roof.under(320).y, 11);
    EXPECT_EQ(roof.under(10).y, -60);
    EXPECT_TRUE(roof.under(10).safe);
    // It looks from one above the height that is given, and what it finds there is not safe: "pos.getY() < maxHeight".
    const Column at_ten{{10}, {}};
    EXPECT_EQ(at_ten.under(11).y, 11);
    EXPECT_TRUE(at_ten.under(11).safe);
    EXPECT_EQ(at_ten.under(9).y, 10) << "under that there is nothing: one above the height, as if it were ground";
    EXPECT_FALSE(at_ten.under(9).safe);
    // One block of air between two is no room.
    const Column low{{0, 2}, {}};
    EXPECT_EQ(low.under(3).y, 3);
    EXPECT_TRUE(low.under(3).safe);
    EXPECT_EQ(low.under(1).y, 2) << "the one at 0 is no ground";
    EXPECT_FALSE(low.under(1).safe);
    // What cannot be stood on is ground that is not safe.
    const Column pond{{-61}, {-60}};
    EXPECT_EQ(pond.under(320).y, -59);
    EXPECT_FALSE(pond.under(320).safe);
    // Nothing at all; the lowest layer is the last that is looked at.
    EXPECT_EQ(Column{}.under(320).y, 321);
    EXPECT_FALSE(Column{}.under(320).safe);
    EXPECT_EQ((Column{{-64}, {}}).under(320).y, -63);
}

// "maxHeight + 1" of the highest int is the lowest: vanilla counts down from the other end. What is above the world is air, and
// is passed over - or this test takes minutes.
TEST(SmallSpread, AHeightMayBeAnyNumber) {
    const Column ground{{-61}, {}};
    for (const i32 height : {INT32_MAX, INT32_MAX - 1, 100000}) {
        EXPECT_EQ(ground.under(height).y, -60) << height;
        EXPECT_TRUE(ground.under(height).safe) << height;
        EXPECT_EQ(ground.under(height, -61).y, -60) << height;  // (`top`: nothing but air above the ground)
    }
    EXPECT_EQ(Column{}.under(INT32_MAX).y, INT32_MIN);
    EXPECT_FALSE(Column{}.under(INT32_MAX).safe);
}

namespace {

// A source of numbers that is known: each a little further round.
struct Known {
    double at = 0.5;
    u32 drawn = 0;
    double operator()() {
        ++drawn;
        at += 0.381966;
        return at -= std::floor(at);
    }
};
const auto kFlat = [](const Spread::Position&, Landing& out) {
    out = {64, true};
    return true;
};

}  // namespace

TEST(SmallSpread, NoTwoAreNearerThanTheyMayBe) {
    Known next;
    Spread s(20, 100.5f, -200.5f, 10.0f, 50.0f, next);
    EXPECT_EQ(next.drawn, 40u) << "createInitialPositions: x and z of each";
    ASSERT_EQ(s.run(1'000'000'000, next, kFlat), Spread::kDone);
    const std::vector<Spread::Position>& at = s.positions();
    ASSERT_EQ(at.size(), 20u);
    for (u32 i = 0; i < 20; ++i) {
        EXPECT_TRUE(at[i].x >= 50.5 && at[i].x <= 150.5 && at[i].z >= -250.5 && at[i].z <= -150.5);
        double nearest = 1e300;
        for (u32 j = 0; j < 20; ++j)
            if (j != i) nearest = std::min(nearest, std::hypot(at[i].x - at[j].x, at[i].z - at[j].z));
        EXPECT_GE(nearest, 10.0);
        EXPECT_NEAR(s.nearest(i), nearest, 1e-9);
        EXPECT_EQ(s.y(i), 64);
    }
}

// Two that lie three apart and are to be five: each round each of them goes one block straight away from the other - the second
// from where the first is by then -, until they are.
TEST(SmallSpread, WhoIsTooNearGoesABlockAway) {
    // The two draws of each: x, z within -10 .. 10.
    std::vector<double> draws{0.5, 0.5, 0.65, 0.5};
    u32 at = 0;
    const auto next = [&] { return at < draws.size() ? draws[at++] : (ADD_FAILURE() << "nobody is placed anew", 0.5); };
    Spread s(2, 0.0f, 0.0f, 5.0f, 10.0f, next);
    ASSERT_EQ(s.run(1'000'000, next, kFlat), Spread::kDone);
    // 0 and 3: -1, 4 - and there they are five apart.
    EXPECT_DOUBLE_EQ(s.positions()[0].x, -1.0);
    EXPECT_DOUBLE_EQ(s.positions()[1].x, 4.0);
    EXPECT_DOUBLE_EQ(s.nearest(0), 5.0);
    EXPECT_EQ(s.positions()[0].z, 0.0);
}

// Whose ground is not safe is put somewhere else, and the round is not over.
TEST(SmallSpread, OnlySafeGroundIsTaken) {
    Known next;
    Spread s(8, 0.0f, 0.0f, 2.0f, 30.0f, next);
    const auto half = [](const Spread::Position& p, Landing& out) {
        out = {70, p.x >= 0};
        return true;
    };
    ASSERT_EQ(s.run(1'000'000'000, next, half), Spread::kDone);
    for (const Spread::Position& p : s.positions()) EXPECT_GE(p.x, 0.0);
}

// It is given up after ten thousand rounds: with how far apart the nearest two were at the last, or nought where there is one
// alone.
TEST(SmallSpread, TooManyForTheSpace) {
    Known next;
    Spread crowd(5, 0.0f, 0.0f, 100.0f, 1.0f, next);
    ASSERT_EQ(crowd.run(1'000'000'000, next, kFlat), Spread::kFailed);
    EXPECT_GE(crowd.min_distance(), 0.0);
    EXPECT_LE(crowd.min_distance(), 2.9);
    u32 asked = 0;
    Spread alone(1, 0.0f, 0.0f, 0.0f, 1.0f, next);
    ASSERT_EQ(alone.run(1'000'000'000, next,
                        [&](const Spread::Position&, Landing& out) {
                            ++asked;
                            out = {0, false};
                            return true;
                        }),
              Spread::kFailed);
    EXPECT_EQ(asked, 10000u);
    EXPECT_EQ(alone.min_distance(), 0.0);
}

// In parts - by a budget, and waiting for ground that is not there yet - it comes to the very same.
TEST(SmallSpread, InPartsItIsTheSame) {
    Known one, two;
    Spread whole(30, 5.0f, 5.0f, 12.0f, 60.0f, one), parts(30, 5.0f, 5.0f, 12.0f, 60.0f, two);
    const auto rough = [](const Spread::Position& p, Landing& out) {
        const i32 cell = static_cast<i32>(std::floor(p.x)) * 31 + static_cast<i32>(std::floor(p.z));
        out = {cell, (cell & 3) != 0};
        return true;
    };
    ASSERT_EQ(whole.run(1'000'000'000, one, rough), Spread::kDone);
    u32 calls = 0, waited = 0;
    bool there = false;
    for (;;) {
        ++calls;
        ASSERT_LT(calls, 1'000'000u);
        const Spread::Step step = parts.run(parts.every(), two, [&](const Spread::Position& p, Landing& out) {
            there = !there;  // (every other question is answered)
            return !there && rough(p, out);
        });
        if (step == Spread::kDone) break;
        if (step == Spread::kWaits) {
            ++waited;
            ASSERT_LT(parts.waits_for(), 30u);
            ASSERT_FALSE(parts.known(parts.waits_for()));
        } else {
            ASSERT_EQ(step, Spread::kMore);
        }
    }
    EXPECT_GT(waited, 29u);
    EXPECT_EQ(one.drawn, two.drawn);
    for (u32 i = 0; i < 30; ++i) {
        EXPECT_EQ(whole.positions()[i].x, parts.positions()[i].x);
        EXPECT_EQ(whole.positions()[i].z, parts.positions()[i].z);
        EXPECT_EQ(whole.y(i), parts.y(i));
        EXPECT_EQ(whole.nearest(i), parts.nearest(i));
    }
}

// Where some time has gone by, the ground is looked at once more: what was built on meanwhile is another height, and who stood
// where nothing is safe any more finds another place.
TEST(SmallSpread, TheGroundIsLookedAtOnceMore) {
    Known next;
    Spread s(4, 0.0f, 0.0f, 3.0f, 20.0f, next);
    ASSERT_EQ(s.run(1'000'000, next, kFlat), Spread::kDone);
    EXPECT_TRUE(s.look_again(kFlat));
    EXPECT_EQ(s.run(1'000'000, next, kFlat), Spread::kDone);
    const std::vector<Spread::Position> was = s.positions();
    const auto higher = [](const Spread::Position&, Landing& out) {
        out = {70, true};
        return true;
    };
    EXPECT_TRUE(s.look_again(higher));
    EXPECT_EQ(s.y(2), 70);
    const auto flooded = [&](const Spread::Position& p, Landing& out) {
        out = {71, !(p.x == was[1].x && p.z == was[1].z)};
        return true;
    };
    EXPECT_FALSE(s.look_again(flooded));
    ASSERT_EQ(s.run(1'000'000, next, flooded), Spread::kDone);
    EXPECT_NE(s.positions()[1].x, was[1].x);
    EXPECT_GE(s.nearest(1), 3.0);
    // ...and where its chunk has gone it is waited for.
    const auto gone = [](const Spread::Position&, Landing&) { return false; };
    EXPECT_FALSE(s.look_again(gone));
    EXPECT_EQ(s.run(1'000'000, next, gone), Spread::kWaits);
    EXPECT_EQ(s.run(1'000'000, next, kFlat), Spread::kDone);
}

// A centre is a float of any size: one that is no number of blocks makes places that are none, and ends all the same.
TEST(SmallSpread, ACentreMayBeAnyNumber) {
    Known next;
    Spread s(3, std::numeric_limits<float>::quiet_NaN(), 0.0f, 5.0f, 10.0f, next);
    EXPECT_EQ(s.run(1'000'000'000, next, kFlat), Spread::kDone);
    EXPECT_TRUE(std::isnan(s.positions()[0].x));
}

// ---------------------------------------------------------------------------- what the world keeps

TEST(SmallStopwatches, RunByTheClockAndAreKept) {
    Stopwatches all({{"a:old", 90'000}, {"a:odd", INT64_MAX}});
    ASSERT_TRUE(all.elapsed("a:old"));
    EXPECT_GE(*all.elapsed("a:old"), 90.0);
    EXPECT_LT(*all.elapsed("a:old"), 150.0);
    EXPECT_FALSE(all.elapsed("a:new"));
    EXPECT_TRUE(all.add("a:new"));
    EXPECT_FALSE(all.add("a:new")) << "putIfAbsent";
    EXPECT_FALSE(all.add("a:old"));
    EXPECT_GE(*all.elapsed("a:old"), 90.0) << "...and it runs on";
    EXPECT_LT(*all.elapsed("a:new"), 60.0);
    EXPECT_TRUE(all.restart("a:old"));
    EXPECT_LT(*all.elapsed("a:old"), 60.0);
    EXPECT_FALSE(all.restart("a:none"));
    EXPECT_TRUE(all.remove("a:new"));
    EXPECT_FALSE(all.remove("a:new"));
    EXPECT_EQ(all.ids(), (std::vector<std::string>{"a:odd", "a:old"}));
    (void)all.elapsed("a:odd");  // (Java's sum wraps: any number is one)

    WorldKept kept;
    kept.stopwatches = {{"a:b", 1500}};
    Shared shared(1, kept);
    WorldKept out;
    shared.copy_to(out);
    ASSERT_EQ(out.stopwatches.size(), 1u);
    EXPECT_EQ(out.stopwatches[0].id, "a:b");
    EXPECT_GE(out.stopwatches[0].elapsed_ms, 1500);
}

// Nobody can be asked: everybody who wants to know is told so, once each; a name that is nobody's is answered at once.
TEST(SmallProfiles, AreAskedForOnceAndAnsweredToEach) {
    Names names;
    Profiles profiles(names);
    profiles.open("http://127.0.0.1:9", "http://127.0.0.1:9");
    std::shared_ptr<const FullProfile> found = std::make_shared<FullProfile>();
    const u64 none = profiles.ask("a name of many words");
    ASSERT_TRUE(profiles.take(none, found));
    EXPECT_EQ(found, nullptr);
    EXPECT_FALSE(profiles.take(none, found)) << "an answer is given once";
    std::vector<u64> asked{profiles.ask(Uuid{1, 2}), profiles.ask(Uuid{1, 2}), profiles.ask("Carol"), profiles.ask("Carol")};
    const u64 until = base::now_ns() + 30'000'000'000ull;
    while (!asked.empty()) {
        ASSERT_LT(base::now_ns(), until);
        std::erase_if(asked, [&](u64 q) {
            found = std::make_shared<FullProfile>();
            if (!profiles.take(q, found)) return false;
            EXPECT_EQ(found, nullptr);
            return true;
        });
        std::this_thread::yield();
    }
    EXPECT_TRUE(profiles.take(profiles.ask(Uuid{1, 2}), found)) << "for some seconds nobody is asked again";
}

// RandomSequences.reset, setSeedDefaults, clear, createSequence.
TEST(SmallSequences, BeginAnewFromWhatTheyAreTold) {
    WorldKept kept;
    kept.sequences.push_back({"a:b", 11, 22});
    Shared shared(1234, kept);
    Shared::Held held(shared);
    const auto is = [&](std::string_view name, const worldgen::Seed128& s) {
        const RandomSequence& its = held.sequence(name);
        return its.lo == s.lo && its.hi == s.hi;
    };
    held.reset_sequence("a:b");
    EXPECT_TRUE(is("a:b", worldgen::sequence_seed(1234, "a:b")));
    const SequenceSeeds salted{-5, true, true}, own{7, false, true}, bare{7, false, false};
    held.reset_sequence("a:b", &salted);
    EXPECT_TRUE(is("a:b", worldgen::sequence_seed(1234 ^ i64{-5}, "a:b"))) << "a salt below nought is a long's";
    held.reset_sequence("a:b", &own);
    EXPECT_TRUE(is("a:b", worldgen::sequence_seed(7, "a:b")));
    held.reset_sequence("a:b", &bare);
    EXPECT_TRUE(is("a:b", worldgen::upgrade_seed(7))) << "the same for every name";
    EXPECT_TRUE(is("a:c", worldgen::sequence_seed(1234, "a:c"))) << "the defaults are what they were";
    held.set_sequence_seeds(bare);
    EXPECT_EQ(held.clear_sequences(), 2u);
    EXPECT_EQ(held.clear_sequences(), 0u);
    EXPECT_TRUE(is("a:c", worldgen::upgrade_seed(7)));
    WorldKept out;
    shared.copy_to(out);
    EXPECT_EQ(out.sequence_seeds, bare);
}

// world.json has both, and is read back.
TEST(SmallSequences, AreInTheWorldsFile) {
    WorldInfo info;
    WorldKept kept;
    std::string json = world_json(info, {}, kept);
    EXPECT_EQ(json.find("stopwatches"), std::string::npos);
    EXPECT_EQ(json.find("random_sequence_seeds"), std::string::npos) << "vanilla's defaults are not said";
    kept.sequence_seeds = {-3, false, true};
    kept.stopwatches = {{"a:b", 1500}};
    json = world_json(info, {}, kept);
    std::erase_if(json, [](char c) { return c == ' ' || c == '\n'; });
    EXPECT_NE(json.find("\"random_sequence_seeds\":{\"salt\":-3,\"include_world_seed\":false,\"include_sequence_id\":true}"),
              std::string::npos)
        << json;
    EXPECT_NE(json.find("\"stopwatches\":{\"a:b\":1500}"), std::string::npos) << json;
    TempDir dir;
    std::ofstream(dir.path + "/world.json") << json;
    Settings settings;
    settings.level_name = dir.path;
    base::Workers workers(1);
    WorldInfo back;
    std::string err;
    ASSERT_TRUE(open_world(settings, workers, back, err)) << err;
    EXPECT_EQ(back.kept.sequence_seeds, kept.sequence_seeds);
    ASSERT_EQ(back.kept.stopwatches.size(), 1u);
    EXPECT_EQ(back.kept.stopwatches[0].id, "a:b");
    EXPECT_EQ(back.kept.stopwatches[0].elapsed_ms, 1500);
}

// ---------------------------------------------------------------------------- a head in a text

namespace {

struct Out {
    text::Result result;
    nbt_bytes::Bytes tag;
    bool operator==(const Out&) const = default;
};
Out transcode(const nbt_bytes::Bytes& in) {
    nbt::Doc doc;
    EXPECT_EQ(doc.parse(in), nbt::Error::kNone);
    base::ByteBuf out;
    const text::Result r = text::transcode(doc.root(), out);
    return {r, r == text::Result::kOk ? nbt_bytes::Bytes(out.data, out.data + out.len) : nbt_bytes::Bytes{}};
}
Out ok(const nbt_bytes::Bytes& tag) { return {text::Result::kOk, tag}; }
nbt_bytes::Bytes record(std::initializer_list<nbt_bytes::Bytes> entries) { return root(10, compound(entries)); }
const Out kInvalid{text::Result::kInvalid, {}};

}  // namespace

// ObjectContents: "object" says which of the two it is, or the fields do; what is written has no such word, no atlas that is the
// usual one, no hat that is on. Fields in the order of a HashMap of sixteen buckets.
TEST(SmallObjects, ASpriteAndAHead) {
    EXPECT_EQ(transcode(record({s("sprite", "item/apple")})), ok(record({s("sprite", "minecraft:item/apple")})));
    EXPECT_EQ(transcode(record({s("object", "atlas"), s("atlas", "blocks"), s("sprite", "a:b")})),
              ok(record({s("sprite", "a:b")})));
    EXPECT_EQ(transcode(record({s("type", "object"), s("sprite", "a:b"), s("atlas", "minecraft:gui")})).result,
              text::Result::kOk);
    EXPECT_EQ(transcode(record({s("player", "Steve")})), ok(record({c("player", {s("name", "Steve")})})));
    EXPECT_EQ(transcode(record({c("player", {}), b("hat", 1)})), ok(record({c("player", {})})));
    EXPECT_EQ(transcode(record({s("object", "player"), c("player", {}), b("hat", 0)})).result, text::Result::kOk);
    // Not this, nor that.
    EXPECT_EQ(transcode(record({s("object", "sprite"), s("sprite", "a:b")})), kInvalid);
    EXPECT_EQ(transcode(record({s("object", "player"), s("sprite", "a:b")})), kInvalid);
    EXPECT_EQ(transcode(record({s("sprite", "A B")})), kInvalid);
    EXPECT_EQ(transcode(record({s("player", "a name that is too long")})), kInvalid);
    EXPECT_EQ(transcode(record({s("sprite", "a:b"), b("fallback", 1)})), kInvalid);
    // What is said of it where there is only text (getString), as the console's log has it.
    const auto plain = [](const nbt_bytes::Bytes& tag) { return text::Text::encoded(tag).plain(); };
    EXPECT_EQ(plain(record({s("sprite", "minecraft:item/apple")})), "[item/apple]");
    EXPECT_EQ(plain(record({s("sprite", "a:b"), s("atlas", "minecraft:gui")})), "[a:b@gui]");
    EXPECT_EQ(plain(record({c("player", {s("name", "Steve")})})), "[Steve head]");
    EXPECT_EQ(plain(record({c("player", {})})), "[unknown player head]");
    EXPECT_EQ(plain(record({c("player", {}), s("fallback", "me")})), "me");
}

TEST(SmallObjects, ACommandThatIsRun) {
    base::ByteBuf out;
    text::Text::literal("x").run_command("say hi").encode(out);
    EXPECT_EQ(nbt_bytes::Bytes(out.data, out.data + out.len),
              record({c("click_event", {s("action", "run_command"), s("command", "say hi")}), s("text", "x")}));
}
