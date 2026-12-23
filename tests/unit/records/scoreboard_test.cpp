// SPDX-License-Identifier: GPL-3.0-or-later
// The scoreboard's store (server/records/scoreboard.hpp): that whoever is told its log, all at once or a piece now and then, has
// what is in it; that several threads may write it; its orders, its file, a vanilla world's, its packets field by field.
#include "server/records/scoreboard.hpp"

#include <gtest/gtest.h>

#include <map>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "../nbt_bytes.hpp"
#include "nbt/nbt.hpp"
#include "proto/packets.hpp"
#include "server/records/name_table.hpp"

using namespace server;
namespace nb = nbt_bytes;
namespace cb = proto::cb;

namespace {

std::vector<u8> text(std::string_view s) { return nb::root(8, nb::str(s)); }  // a component that is plain text

Objective objective(std::string name, criterion::Id of = criterion::kDummy) {
    Objective o;
    o.name = std::move(name);
    o.criterion = of;
    o.title = text("T " + o.name);
    return o;
}

// ---- a client: what these packets make of a vanilla client's Scoreboard (ClientPacketListener.handleSetObjective, ...), read
// field by field. What would make one throw, or what it would pass over without a word, is a failure.
struct Client {
    struct Shown {
        std::vector<u8> title;
        u32 render = 0;
        bool operator==(const Shown&) const = default;
    };
    struct Mark {
        i32 value = 0;
        std::vector<u8> display;
        i32 format = -1;
        bool operator==(const Mark&) const = default;
    };
    std::map<std::string, Shown> objectives;
    std::map<u32, std::string> slots;
    std::map<std::pair<std::string, std::string>, Mark> scores;  // by owner, objective
    std::map<std::string, std::set<std::string>> teams;
    bool operator==(const Client&) const = default;

    static std::vector<u8> tag(proto::Reader& r) {
        nbt::Doc doc;
        EXPECT_EQ(doc.parse({r.p, r.remaining()}, nbt::Form::kNameless, nbt::kTrusted), nbt::Error::kNone);
        const std::span<const u8> bytes = r.bytes(doc.size());
        return {bytes.begin(), bytes.end()};
    }
    static i32 format(proto::Reader& r) {  // none: -1
        if (r.u8v() == 0) return -1;
        const u32 kind = r.varint();
        if (kind != 0) tag(r);
        return static_cast<i32>(kind);
    }
    void hear(std::span<const u8> body) {
        proto::Reader r(body);
        const u32 id = r.varint();
        if (id == cb::SetObjective::kId) {
            const std::string name(r.str(1000));
            const u8 method = r.u8v();
            if (method == 1) {
                EXPECT_EQ(objectives.erase(name), 1u) << name;
                std::erase_if(scores, [&](const auto& s) { return s.first.second == name; });
                std::erase_if(slots, [&](const auto& s) { return s.second == name; });
            } else {
                EXPECT_EQ(objectives.contains(name), method == 2) << name;
                Shown& o = objectives[name];
                o.title = tag(r), o.render = r.varint();
                format(r);
            }
        } else if (id == cb::SetDisplayObjective::kId) {
            const u32 slot = r.varint();
            const std::string name(r.str(1000));
            if (objectives.contains(name))
                slots[slot] = name;
            else
                slots.erase(slot);  // (of one it does not know: null, as of an empty name)
        } else if (id == cb::SetScore::kId) {
            const std::string owner(r.str(1000)), name(r.str(1000));
            Mark m;
            m.value = static_cast<i32>(r.varint());
            if (r.u8v()) m.display = tag(r);
            m.format = format(r);
            EXPECT_TRUE(objectives.contains(name)) << name;
            scores[{owner, name}] = m;
        } else if (id == cb::ResetScore::kId) {
            const std::string owner(r.str(1000));
            if (r.u8v()) {
                scores.erase({owner, std::string(r.str(1000))});
            } else {
                std::erase_if(scores, [&](const auto& s) { return s.first.first == owner; });
            }
        } else if (id == cb::SetPlayerTeam::kId) {
            const std::string name(r.str(1000));
            const u8 method = r.u8v();
            if (method == 0 || method == 2) {
                tag(r), tag(r), tag(r), r.varint(), r.varint();
                if (r.u8v()) r.varint();
                r.u8v();
            }
            if (method == 1) {
                EXPECT_EQ(teams.erase(name), 1u) << name;
            } else if (method == 2) {
                EXPECT_TRUE(teams.contains(name)) << name;
            } else {
                EXPECT_EQ(teams.contains(name), method != 0) << name;
                for (u32 n = r.varint(); n > 0; --n) {
                    const std::string who(r.str(1000));
                    if (method == 4)
                        EXPECT_EQ(teams[name].erase(who), 1u) << who;
                    else
                        teams[name].insert(who);
                }
                teams[name];
            }
        } else {
            ADD_FAILURE() << "packet " << id;
        }
        EXPECT_TRUE(r.ok);
        EXPECT_EQ(r.remaining(), 0u);
    }
    void hear(Scoreboard::Reading& reading) {
        if (reading.lost) *this = {};  // (Game::Scores::forget)
        reading.each([&](std::span<const u8> body) { hear(body); });
    }
};

// What everybody who was told all of it has.
Client all_of(Scoreboard& board) {
    Client c;
    Scoreboard::Reading r;
    Scoreboard::Held(board).all(r);
    c.hear(r);
    return c;
}
// ...by what the store itself says of each score, and not by its packets.
Client expected(Scoreboard& board) {
    const Scoreboard::Held held(board);
    Client c;
    for (u32 slot = 0; slot < display_slot::kCount; ++slot) {
        const Objective* o = held.shown(slot);
        if (!o) continue;
        c.slots[slot] = o->name;
        c.objectives[o->name] = {o->title, o->hearts};
        for (const std::string& who : held.tracked())
            if (const Score* s = held.score(who, o->name))
                c.scores[{who, o->name}] = {s->value,
                                            {s->display().begin(), s->display().end()},
                                            s->format().kind == NumberFormat::kNone ? -1 : static_cast<i32>(s->format().kind)};
    }
    held.each_team([&](const Team& t) {
        const std::vector<std::string> who = held.members(t.name);
        c.teams[t.name] = {who.begin(), who.end()};
    });
    return c;
}

std::vector<u8> file_of(Scoreboard& board) {
    base::ByteBuf out;
    Scoreboard::Held(board).write(out);
    return {out.data, out.data + out.len};
}

}  // namespace

// Whatever is done to it, in whatever order: who hears every change at once, who listens now and then - and so is told of a score
// that was written ten times its last value alone -, and who comes and is told everything, all have what is there.
TEST(Scoreboard, WhoeverIsToldOfItHasWhatIsThere) {
    for (u32 seed = 1; seed <= 30; ++seed) {
        std::mt19937 random(seed);
        const auto below = [&](u32 n) { return static_cast<u32>(random() % n); };
        Scoreboard board;
        Client always, seldom;
        u64 heard_always = 0, heard_seldom = 0;
        std::map<std::pair<std::string, std::string>, i32> model;  // by holder, objective
        std::map<std::string, std::string> of_team;
        std::set<std::string> objectives, teams;
        for (u32 step = 0; step < 600; ++step) {
            const std::string o = "o" + std::to_string(below(5)), who = "p" + std::to_string(below(7)),
                              t = "t" + std::to_string(below(4));
            {
                Scoreboard::Held held(board);
                switch (below(14)) {
                    case 0:
                    case 1: EXPECT_EQ(held.add_objective(objective(o)), objectives.insert(o).second); break;
                    case 2:
                        if (below(3)) break;
                        held.remove_objective(o);
                        objectives.erase(o);
                        std::erase_if(model, [&](const auto& s) { return s.first.second == o; });
                        break;
                    case 3: held.show(below(4), objectives.contains(o) ? o : std::string()); break;
                    case 4:
                        held.change_objective(
                            o, [&](Objective& to) { to.title = text("t" + std::to_string(step)), to.hearts = step % 2; });
                        break;
                    case 5:
                        held.reset(who);
                        std::erase_if(model, [&](const auto& s) { return s.first.first == who; });
                        break;
                    case 6:
                        held.reset(who, o);
                        model.erase({who, o});
                        break;
                    case 7:
                        EXPECT_EQ(held.add_team([&] {
                            Team made;
                            made.name = t;
                            return made;
                        }()),
                                  teams.insert(t).second);
                        break;
                    case 8:
                        if (below(3)) break;
                        held.remove_team(t);
                        teams.erase(t);
                        std::erase_if(of_team, [&](const auto& m) { return m.second == t; });
                        break;
                    case 9:
                        EXPECT_EQ(held.join_team(who, t), teams.contains(t));
                        if (teams.contains(t)) of_team[who] = t;
                        break;
                    case 10: EXPECT_EQ(held.leave_team(who), of_team.erase(who) == 1); break;
                    default: {
                        const Objective* const of = held.objective(o);
                        EXPECT_EQ(of != nullptr, objectives.contains(o));
                        if (!of) break;
                        const i32 n = static_cast<i32>(below(9)) - 4;
                        Scoreboard::Held::Access score = held.access(who, *of);
                        if (below(2))
                            score.set(n), model[{who, o}] = n;
                        else
                            score.add(n), model[{who, o}] += n;
                        if (below(6) == 0) score.display(text("d" + std::to_string(n)));
                        if (below(6) == 0) score.format({NumberFormat::kBlank, {}});
                    }
                }
                if (heard_always != board.logged()) {
                    Scoreboard::Reading r;
                    held.read(heard_always, r);
                    EXPECT_FALSE(r.lost);
                    always.hear(r);
                    heard_always = r.to;
                }
                if (below(40) == 0) {
                    Scoreboard::Reading r;
                    held.read(heard_seldom, r);
                    seldom.hear(r);
                    heard_seldom = r.to;
                }
            }
            if (step % 50 == 49) {
                const Client is = expected(board);
                ASSERT_EQ(always, is) << "seed " << seed << " step " << step;
                ASSERT_EQ(all_of(board), is) << "seed " << seed << " step " << step;
            }
        }
        const Scoreboard::Held held(board);
        Scoreboard::Reading r;
        held.read(heard_seldom, r);
        seldom.hear(r);
        EXPECT_EQ(seldom, always) << "seed " << seed;
        for (const auto& [at, value] : model) {
            const Score* const s = held.score(at.first, at.second);
            ASSERT_NE(s, nullptr) << at.first << ' ' << at.second;
            EXPECT_EQ(s->value, value);
        }
        for (const auto& [who, team] : of_team) EXPECT_EQ(held.team_of(who), team);
    }
}

// A score that is written a hundred times before somebody listens is one packet to that one.
TEST(Scoreboard, OfManyWritesOfAScoreTheLastIsTold) {
    Scoreboard board;
    Scoreboard::Held held(board);
    held.add_objective(objective("a"));
    held.show(display_slot::kSidebar, "a");
    const u64 before = board.logged();
    for (i32 n = 1; n <= 100; ++n) held.access("Steve", *held.objective("a")).set(n);
    Scoreboard::Reading r;
    held.read(before, r);
    u32 packets = 0;
    r.each([&](std::span<const u8> body) {
        ++packets;
        proto::Reader in(body);
        EXPECT_EQ(in.varint(), cb::SetScore::kId);
        EXPECT_EQ(in.str(16), "Steve");
        EXPECT_EQ(in.str(16), "a");
        EXPECT_EQ(in.varint(), 100u);
        EXPECT_EQ(in.u8v(), 0);  // no name of its own
        EXPECT_EQ(in.u8v(), 0);  // no format
        EXPECT_EQ(in.remaining(), 0u);
    });
    EXPECT_EQ(packets, 1u);
}

// What is not shown nobody is told of, and what does not change is told nobody.
TEST(Scoreboard, OnlyWhatIsShownAndChangesIsTold) {
    Scoreboard board;
    Scoreboard::Held held(board);
    held.add_objective(objective("a"));
    held.access("Steve", *held.objective("a")).set(5);
    EXPECT_EQ(board.logged(), 0u);
    held.show(display_slot::kList, "a");
    const u64 before = board.logged();
    EXPECT_GT(before, 0u);
    held.access("Steve", *held.objective("a")).set(5);
    EXPECT_EQ(board.logged(), before);
    held.access("Alex", *held.objective("a")).set(0);  // (a new one is told, though it is nought)
    EXPECT_GT(board.logged(), before);
}

// The log keeps the last few MiB: who stood still for longer is told everything anew, and has what is there.
TEST(Scoreboard, WhoComesBackForMoreThanIsKeptIsToldAnew) {
    Scoreboard board;
    Client late;
    u64 heard = 0;
    {
        Scoreboard::Held held(board);
        for (const char* name : {"a", "gone"}) held.add_objective(objective(name));
        held.show(0, "a"), held.show(1, "gone");
        Scoreboard::Reading r;
        held.read(heard, r);
        late.hear(r);
        heard = r.to;
        held.remove_objective("gone");
        const std::string who(200, 'x');
        for (i32 n = 0; board.logged() < heard + 2 * ScoreLog::kKept; ++n) held.access(who, *held.objective("a")).set(n);
        Scoreboard::Reading more;
        held.read(heard, more);
        EXPECT_TRUE(more.lost);
        late.hear(more);
        EXPECT_EQ(more.to, board.logged());
    }
    EXPECT_EQ(late, expected(board));
    EXPECT_EQ(late.objectives.size(), 1u);
}

// Two dimensions that add at once, while a third thread listens and a fourth asks what may be asked without the mutex.
TEST(Scoreboard, ThreadsThatAddAtOnceLoseNothing) {
    Scoreboard board;
    {
        Scoreboard::Held held(board);
        held.add_objective(objective("sum", criterion::kTotalKillCount));
        held.show(display_slot::kSidebar, "sum");
        Team red;
        red.name = "red";
        held.add_team(std::move(red));
    }
    constexpr i32 kEach = 20000;
    std::atomic<u32> done{0};
    const auto adds = [&](const char* own) {
        for (i32 n = 0; n < kEach; ++n) {
            Scoreboard::Held held(board);
            const auto one_more = [](Scoreboard::Held::Access& score) { score.add(1); };
            held.of_criterion(criterion::kTotalKillCount, "both", one_more);
            held.of_criterion(criterion::kTotalKillCount, own, one_more);
            if (n % 64 == 0) held.join_team(own, "red");
        }
        done.fetch_add(1);
    };
    Client heard;
    u64 to = 0;
    std::thread one(adds, "one"), two(adds, "two");
    std::thread asks([&] {
        TeamsSeen seen;
        while (done.load() < 2) {
            EXPECT_TRUE(board.wants(criterion::kTotalKillCount));
            EXPECT_FALSE(board.wants(criterion::kDeathCount) || board.knows_uuids());
            board.teams(seen);
            EXPECT_EQ(seen.view->teams.size(), 2u);
        }
    });
    i32 last = 0;
    for (bool over = false; !over;) {
        over = done.load() == 2;
        if (board.logged() == to) continue;
        Scoreboard::Reading r;
        Scoreboard::Held(board).read(to, r);
        heard.hear(r);  // (without the mutex, while the two go on writing)
        to = r.to;
        if (const auto at = heard.scores.find({"both", "sum"}); at != heard.scores.end()) {
            EXPECT_GE(at->second.value, last);
            last = at->second.value;
        }
    }
    one.join(), two.join(), asks.join();
    EXPECT_EQ(heard.scores.at({"both", "sum"}).value, 2 * kEach);
    EXPECT_EQ(heard.scores.at({"one", "sum"}).value, kEach);
    EXPECT_EQ(heard, expected(board));
}

// fastutil's Object2ObjectOpenHashMap, at a load of a half (objectives, holders) and of three quarters (teams): the orders below
// are those of a model written from that class and not from ours, for these names put in in this order.
TEST(Scoreboard, ItsTablesHaveTheOrderOfVanillas) {
    Scoreboard board;
    Scoreboard::Held held(board);
    for (const char* name : {"kills", "deaths", "health", "jump", "sidebar", "a", "b", "c"}) held.add_objective(objective(name));
    std::vector<std::string> names;
    held.each_objective([&](const Objective& o) { names.push_back(o.name); });
    EXPECT_EQ(names, (std::vector<std::string>{"c", "a", "jump", "sidebar", "b", "health", "kills", "deaths"}));
    for (const char* name : {"red", "blue", "green", "yellow", "mods", "vip"}) {
        Team t;
        t.name = name;
        held.add_team(std::move(t));
    }
    names.clear();
    held.each_team([&](const Team& t) { names.push_back(t.name); });
    EXPECT_EQ(names, (std::vector<std::string>{"yellow", "blue", "mods", "green", "vip", "red"}));
}

TEST(Scoreboard, HashesAsJavaDoes) {
    EXPECT_EQ(java_string_hash(""), 0u);
    EXPECT_EQ(java_string_hash("a"), 97u);
    EXPECT_EQ(java_string_hash("hello"), 99162322u);
    EXPECT_EQ(java_string_hash("\xD0\x96"), 0x416u);                          // one unit of UTF-16
    EXPECT_EQ(java_string_hash("\xF0\x9F\x98\x80"), 0xD83Du * 31 + 0xDE00u);  // two
}

// ServerScoreboard, what an own class of it says: a new trigger is locked, a read-only score is written by the game alone.
TEST(Scoreboard, WhatIsLockedAndWhatIsReadOnly) {
    Scoreboard board;
    Scoreboard::Held held(board);
    held.add_objective(objective("t", criterion::kTrigger));
    held.add_objective(objective("h", criterion::kHealth));
    Scoreboard::Held::Access t = held.access("Steve", *held.objective("t"));
    EXPECT_TRUE(t.locked());
    t.lock(false);
    EXPECT_FALSE(held.score("Steve", "t")->locked);
    Scoreboard::Held::Access h = held.access("Steve", *held.objective("h"));
    EXPECT_FALSE(h.set(3));
    EXPECT_EQ(h.get(), 0);
    held.of_criterion(criterion::kHealth, "Steve", [](Scoreboard::Held::Access& s) { EXPECT_TRUE(s.set(17)); });
    EXPECT_EQ(h.get(), 17);
    // Java's int: past the most it is the least
    held.add_objective(objective("d"));
    Scoreboard::Held::Access d = held.access("Steve", *held.objective("d"));
    d.set(INT32_MAX);
    d.add(1);
    EXPECT_EQ(d.get(), INT32_MIN);
}

// displayAutoUpdate: a score that is written is shown under what its holder is called by then - and only of such an objective is
// that asked.
TEST(Scoreboard, AScoreIsShownUnderWhatItsHolderIsCalled) {
    Scoreboard board;
    Scoreboard::Held held(board);
    held.add_objective(objective("a", criterion::kDeathCount));
    EXPECT_FALSE(board.wants_names(criterion::kDeathCount));
    held.access("Steve", *held.objective("a")).set(1, text("Stevie"));
    EXPECT_TRUE(held.score("Steve", "a")->display().empty());
    held.change_objective("a", [](Objective& o) { o.auto_update = true; });
    EXPECT_TRUE(board.wants_names(criterion::kDeathCount));
    EXPECT_FALSE(board.wants_names(criterion::kDummy));
    held.access("Steve", *held.objective("a")).set(1, text("Stevie"));  // (the same number: its name is written still)
    EXPECT_EQ(std::vector<u8>(held.score("Steve", "a")->display().begin(), held.score("Steve", "a")->display().end()),
              text("Stevie"));
    held.remove_objective("a");
    EXPECT_FALSE(board.wants(criterion::kDeathCount) || board.wants_names(criterion::kDeathCount));
}

// Scoreboard.entityRemoved: what is kept by the UUID of who is gone goes. A name that only looks like nobody's stays.
TEST(Scoreboard, WhoIsGoneHasNoScore) {
    constexpr std::string_view kWho = "11111111-2222-3333-4444-555555555555";
    Scoreboard board;
    Scoreboard::Held held(board);
    held.add_objective(objective("a"));
    held.access("#fake", *held.objective("a")).set(1);
    EXPECT_FALSE(board.knows_uuids());
    held.access(kWho, *held.objective("a")).set(1);
    Team t;
    t.name = "t";
    held.add_team(std::move(t));
    held.join_team(kWho, "t");
    EXPECT_TRUE(board.knows_uuids());
    held.entity_gone(kWho);
    EXPECT_FALSE(board.knows_uuids());
    EXPECT_EQ(held.tracked(), (std::vector<std::string>{"#fake"}));
    EXPECT_TRUE(held.members("t").empty());
}

// ---------------------------------------------------------------------------- criteria

TEST(ScoreboardCriteria, AreFoundByTheirNames) {
    const auto id = [](std::string_view name) {
        criterion::Id out = criterion::kEnd;
        return criterion::by_name(name, out) ? out : criterion::kEnd;
    };
    EXPECT_EQ(id("dummy"), criterion::kDummy);
    EXPECT_EQ(id("teamkill.black"), criterion::kTeamKill);
    EXPECT_EQ(id("killedByTeam.white"), criterion::kKilledByTeam + 15);
    EXPECT_EQ(id("minecraft.custom:minecraft.jump"), stat::custom(stat::gen::kJump));
    EXPECT_EQ(id("custom:jump"), stat::custom(stat::gen::kJump));  // Identifier.bySeparator: "minecraft" where none is said
    EXPECT_EQ(id("Dummy"), criterion::kEnd);
    EXPECT_EQ(id("teamkill.mauve"), criterion::kEnd);
    EXPECT_EQ(id("minecraft.mined:minecraft.nothing"), criterion::kEnd);
    EXPECT_EQ(id(""), criterion::kEnd);
    criterion::Id out;
    std::string why;
    EXPECT_FALSE(criterion::by_name("minecraft.mined:Stone", out, &why));
    EXPECT_EQ(why, "Non [a-z0-9/._-] character in path of location: minecraft:Stone");
    // Every one that is suggested is one, has the name it was suggested by, and has an index of its own.
    std::set<u32> seen;
    u32 count = 0;
    criterion::each_name([&](const std::string& name) {
        const criterion::Id of = id(name);
        ASSERT_TRUE(of != criterion::kEnd && criterion::valid(of)) << name;
        EXPECT_EQ(criterion::name(of), name);
        seen.insert(criterion::index_of(of));
        ++count;
    });
    EXPECT_EQ(count, criterion::kIndices);
    EXPECT_EQ(seen.size(), count);
    EXPECT_LT(*seen.rbegin(), criterion::kIndices);
}

// ---------------------------------------------------------------------------- the file

namespace {

void fill(Scoreboard& board) {
    Scoreboard::Held held(board);
    Objective hearts = objective("health", criterion::kHealth);
    hearts.hearts = true, hearts.auto_update = true;
    hearts.format = {NumberFormat::kFixed, text("*")};
    held.add_objective(std::move(hearts));
    held.add_objective(objective("mined", stat::mined(1)));
    held.add_objective(objective("t", criterion::kTrigger));
    held.access("Steve", *held.objective("t")).lock(false);
    Scoreboard::Held::Access s = held.access("Alex", *held.objective("mined"));
    s.set(-7);
    s.display(text("A"));
    s.format({NumberFormat::kStyled, nb::root(10, nb::compound({nb::s("color", "red")}))});
    held.access("#total", *held.objective("mined")).set(INT32_MIN);
    held.show(display_slot::kSidebar, "mined");
    held.show(display_slot::kTeam + 12, "health");
    Team t;
    t.name = "red";
    t.color = 12, t.friendly_fire = false, t.name_tags = Team::kNever, t.death_messages = Team::kHideForOwnTeam;
    t.collision = Team::kPushOwnTeam, t.prefix = text("[R] ");
    held.add_team(std::move(t));
    held.join_team("Steve", "red"), held.join_team("Alex", "red");
}

}  // namespace

TEST(ScoreboardFile, IsReadAsItWasWritten) {
    Scoreboard board, again;
    fill(board);
    const std::vector<u8> bytes = file_of(board);
    ASSERT_TRUE(Scoreboard::Held(again).read(bytes));
    EXPECT_EQ(again.logged(), 0u);  // (nobody is told what it was filled with)
    EXPECT_EQ(file_of(again), bytes);
    EXPECT_EQ(all_of(again), all_of(board));
    const Scoreboard::Held held(again);
    EXPECT_FALSE(held.score("Steve", "t")->locked);
    EXPECT_EQ(held.score("Alex", "mined")->value, -7);
    EXPECT_EQ(held.score("Alex", "mined")->format().kind, NumberFormat::kStyled);
    EXPECT_EQ(held.score("#total", "mined")->value, INT32_MIN);
    EXPECT_TRUE(held.objective("health")->auto_update && held.objective("health")->hearts);
    const Team* const red = held.team("red");
    ASSERT_NE(red, nullptr);
    EXPECT_TRUE(!red->friendly_fire && red->see_friendly_invisibles && red->color == 12 && red->name_tags == Team::kNever &&
                red->death_messages == Team::kHideForOwnTeam && red->collision == Team::kPushOwnTeam);
    EXPECT_EQ(held.team_of("Alex"), "red");
}

// By hand: one objective, one score of it, shown in the sidebar, no team.
TEST(ScoreboardFile, Layout) {
    using namespace nbt_bytes;
    const auto bytes = [](std::string_view s) { return Bytes{static_cast<u8>(s.size())} + raw(s); };
    const Bytes title = root(8, nbt_bytes::str("A"));
    const Bytes file = Bytes{1} + Bytes{1} + bytes("a") + bytes("dummy") + Bytes{static_cast<u8>(title.size())} + title +
                       Bytes{0} + Bytes{NumberFormat::kNone} + Bytes{1} + bytes("Steve") + Bytes{1, 0} + be32(300) + Bytes{1} +
                       Bytes{1, 1, 0} + Bytes{0};
    Scoreboard board;
    {
        Scoreboard::Held held(board);
        ASSERT_TRUE(held.read(file));
        EXPECT_EQ(held.score("Steve", "a")->value, 300);
        EXPECT_TRUE(held.score("Steve", "a")->locked);
        EXPECT_EQ(held.shown(display_slot::kSidebar), held.objective("a"));
    }
    EXPECT_EQ(file_of(board), file);
}

// What is no file of ours leaves the store as it was, wherever it stops being one.
TEST(ScoreboardFile, WhatIsNoneIsRefused) {
    Scoreboard board;
    fill(board);
    const std::vector<u8> whole = file_of(board);
    for (usize n = 0; n < whole.size(); ++n) {
        Scoreboard empty;
        Scoreboard::Held held(empty);
        EXPECT_FALSE(held.read({whole.data(), n})) << n;
        EXPECT_EQ(held.objectives() + held.holders(), 0u) << n;
    }
    std::vector<u8> more = whole, newer = whole;
    more.push_back(0), newer[0] = 2;
    Scoreboard empty;
    Scoreboard::Held held(empty);
    EXPECT_FALSE(held.read(more));
    EXPECT_FALSE(held.read(newer));
    // Any byte of it another one: read or refused, never worse (the sanitizers' to say).
    std::mt19937 random(5);
    for (u32 n = 0; n < 4000; ++n) {
        std::vector<u8> bad = whole;
        bad[random() % bad.size()] = static_cast<u8>(random());
        Scoreboard other;
        Scoreboard::Held(other).read(bad);
    }
}

TEST(ScoreboardFile, IsWrittenWhereSomethingChanged) {
    Scoreboard board;
    base::ByteBuf out;
    EXPECT_FALSE(board.save(out));
    Scoreboard::Held(board).add_objective(objective("a"));
    EXPECT_TRUE(board.save(out));
    EXPECT_FALSE(board.save(out));
    {
        Scoreboard::Held held(board);
        held.access("Steve", *held.objective("a")).set(1);
    }
    EXPECT_TRUE(board.save(out));
}

// ScoreboardSaveData.Packed, by hand: what is left out is its default, what cannot be read is left out, and the rest is there.
TEST(ScoreboardFile, AVanillaWorldsIsTakenOver) {
    using namespace nbt_bytes;
    const Bytes data = root(
        10, compound(
                {l("Objectives", 10,
                   {compound({s("Name", "kills"), s("CriteriaName", "playerKillCount"), s("DisplayName", "Kills"),
                              s("RenderType", "hearts"), b("display_auto_update", 1),
                              c("format", {s("type", "minecraft:styled"), s("color", "red"), b("bold", 1)})}),
                    compound({s("Name", "plain"), s("DisplayName", "P"), c("format", {s("type", "fixed"), s("value", "x")})}),
                    compound({s("Name", "bad"), s("CriteriaName", "nonsense"), s("DisplayName", "B")})}),
                 l("PlayerScores", 10,
                   {compound({s("Name", "Steve"), s("Objective", "kills"), i("Score", 12), b("Locked", 1)}),
                    compound({s("Name", "Steve"), s("Objective", "plain"), s("display", "S"), c("format", {s("type", "blank")})}),
                    compound({s("Name", "Steve"), s("Objective", "bad"), i("Score", 1)})}),
                 c("DisplaySlots", {s("sidebar", "kills"), s("sidebar.team.red", "plain"), s("nowhere", "plain")}),
                 l("Teams", 10,
                   {compound({s("Name", "reds"), s("DisplayName", "Reds"), s("TeamColor", "red"), b("AllowFriendlyFire", 0),
                              s("NameTagVisibility", "hideForOwnTeam"), s("CollisionRule", "pushOtherTeams"),
                              l("Players", 8, {nbt_bytes::str("Steve"), nbt_bytes::str("Alex")})}),
                    compound({s("Name", "others")})})}));
    nbt::Doc doc;
    ASSERT_EQ(doc.parse(data, nbt::Form::kNameless), nbt::Error::kNone);
    Scoreboard board;
    Scoreboard::Held held(board);
    EXPECT_EQ(held.import(doc.root()), 3u);  // the objective "bad", the score of it, the slot
    EXPECT_EQ(held.objectives(), 2u);
    const Objective* const kills = held.objective("kills");
    ASSERT_NE(kills, nullptr);
    EXPECT_TRUE(kills->criterion == criterion::kPlayerKillCount && kills->hearts && kills->auto_update);
    EXPECT_EQ(kills->format.kind, NumberFormat::kStyled);
    EXPECT_EQ(held.objective("plain")->format, (NumberFormat{NumberFormat::kFixed, text("x")}));
    EXPECT_EQ(held.score("Steve", "kills")->value, 12);
    EXPECT_TRUE(held.score("Steve", "kills")->locked);
    EXPECT_FALSE(held.score("Steve", "plain")->locked);  // (its default there, though a new score's is locked)
    EXPECT_EQ(held.score("Steve", "plain")->format().kind, NumberFormat::kBlank);
    EXPECT_EQ(held.shown(display_slot::kSidebar), kills);
    EXPECT_EQ(held.shown(display_slot::kTeam + 12), held.objective("plain"));
    EXPECT_TRUE(held.team("reds")->color == 12 && !held.team("reds")->friendly_fire);
    EXPECT_EQ(held.team("others")->color, Team::kNoColor);
    EXPECT_EQ(held.team_of("Alex"), "reds");
    EXPECT_EQ(board.logged(), 0u);
}

// ---------------------------------------------------------------------------- packets

namespace {

template <class P>
nb::Bytes encoded(const P& p) {
    std::vector<u8> out(p.bound() + 64);
    out.resize(static_cast<usize>(p.encode(out.data()) - out.data()));
    EXPECT_LE(out.size(), p.bound());
    return out;
}
using nb::operator+;
nb::Bytes word(std::string_view s) { return nb::Bytes{static_cast<u8>(s.size())} + nb::raw(s); }

}  // namespace

TEST(ScoreboardPackets, Layouts) {
    using nb::Bytes;
    const Bytes title = text("T"), red = nb::root(10, nb::compound({nb::s("color", "red")}));
    using O = cb::SetObjective;
    EXPECT_EQ(encoded(O{"o", O::kAdd, title, true, {}}), (word("o") + Bytes{0} + title + Bytes{1, 0}));
    EXPECT_EQ(encoded(O{"o", O::kChange, title, false, {cb::NumberFormatView::kStyled, red}}),
              (word("o") + Bytes{2} + title + Bytes{0, 1, 1} + red));
    EXPECT_EQ(encoded(O{"o", O::kRemove, {}, false, {}}), (word("o") + Bytes{1}));
    EXPECT_EQ(encoded(cb::SetDisplayObjective{15, "o"}), (Bytes{15} + word("o")));
    EXPECT_EQ(encoded(cb::SetDisplayObjective{1, {}}), (Bytes{1, 0}));
    EXPECT_EQ(encoded(cb::SetScore{"w", "o", 300, {}, {}}), (word("w") + word("o") + Bytes{0xAC, 0x02, 0, 0}));
    EXPECT_EQ(encoded(cb::SetScore{"w", "o", -1, title, {cb::NumberFormatView::kBlank, {}}}),
              (word("w") + word("o") + Bytes{0xFF, 0xFF, 0xFF, 0xFF, 0x0F, 1} + title + Bytes{1, 0}));
    EXPECT_EQ(encoded(cb::SetScore{"w", "o", 0, {}, {cb::NumberFormatView::kFixed, title}}),
              (word("w") + word("o") + Bytes{0, 0, 1, 2} + title));
    EXPECT_EQ(encoded(cb::ResetScore{"w", false, {}}), (word("w") + Bytes{0}));
    EXPECT_EQ(encoded(cb::ResetScore{"w", true, "o"}), (word("w") + Bytes{1} + word("o")));
    using P = cb::SetPlayerTeam;
    const std::string_view who[2] = {"a", "bc"};
    EXPECT_EQ(encoded(P{"t", P::kAdd, title, title, title, 3, 2, 12, 3, who}),
              (word("t") + Bytes{0} + title + title + title + Bytes{3, 2, 1, 12, 3, 2} + word("a") + word("bc")));
    EXPECT_EQ(encoded(P{"t", P::kChange, title, title, title, 0, 1, P::kNoColor, 0, {}}),
              (word("t") + Bytes{2} + title + title + title + Bytes{0, 1, 0, 0}));
    EXPECT_EQ(encoded(P{"t", P::kRemove, {}, {}, {}, 0, 0, P::kNoColor, 0, {}}), (word("t") + Bytes{1}));
    EXPECT_EQ(encoded(P{"t", P::kJoin, {}, {}, {}, 0, 0, P::kNoColor, 0, who}),
              (word("t") + Bytes{3, 2} + word("a") + word("bc")));
    EXPECT_EQ(encoded(P{"t", P::kLeave, {}, {}, {}, 0, 0, P::kNoColor, 0, {who, 1}}), (word("t") + Bytes{4, 1} + word("a")));
}
