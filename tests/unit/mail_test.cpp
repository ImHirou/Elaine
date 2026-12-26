// SPDX-License-Identifier: GPL-3.0-or-later
// Mail between the hub and the games (server/mail.hpp), what crosses with a connection
// (server/travel.hpp), and which of the hub's words about a setting a game applies (server/setting.hpp).
#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <thread>
#include <vector>

#include "base/clock.hpp"
#include "item/components.hpp"
#include "server/mail.hpp"
#include "server/setting.hpp"
#include "server/travel.hpp"

using namespace server;

namespace {

struct Got {
    MailKind kind;
    std::string bytes;
    bool parcel;
};

std::vector<Got> read_all(Mail::Box& box, u32 from, u32 before = Mail::kEverything) {
    std::vector<Got> out;
    box.read(from, before, [&](MailKind kind, std::span<const u8> bytes, std::unique_ptr<Parcel>& parcel) {
        out.push_back({kind, std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()), parcel != nullptr});
    });
    return out;
}

std::span<const u8> text(std::string_view s) { return {reinterpret_cast<const u8*>(s.data()), s.size()}; }

// A parcel that says when it is freed.
struct Counted final : Parcel {
    explicit Counted(int& freed) : freed_(freed) {}
    ~Counted() override { ++freed_; }
    int& freed_;
};

}  // namespace

TEST(Mail, NothingIsSeenBeforeTheFlushAndTheOrderIsTheSenders) {
    Mail mail(3);
    Mail::Box& hub = mail.box(kHub);
    Mail::Box& game = mail.box(1);
    game.send(kHub, MailKind::kSet, text("one"));
    game.send(kHub, MailKind::kLeft, text("two"));
    EXPECT_TRUE(read_all(hub, 1).empty());
    const u32 rung = mail.bell(kHub).seen();
    game.flush();
    EXPECT_NE(mail.bell(kHub).seen(), rung);  // whoever was sent something is rung
    const std::vector<Got> got = read_all(hub, 1);
    ASSERT_EQ(got.size(), 2u);
    EXPECT_EQ(got[0].kind, MailKind::kSet);
    EXPECT_EQ(got[0].bytes, "one");
    EXPECT_EQ(got[1].kind, MailKind::kLeft);
    EXPECT_EQ(got[1].bytes, "two");
    EXPECT_TRUE(read_all(hub, 1).empty());
    EXPECT_TRUE(read_all(hub, 2).empty());  // a ring each way between any two
    EXPECT_TRUE(read_all(mail.box(2), 1).empty());
}

TEST(Mail, APlainStructAndWhatIsBehindIt) {
    Mail mail(2);
    mail.box(kHub).send_as(1, MailKind::kKick, Kick{{3, 4, 5}}, text("why"));
    mail.box(kHub).flush();
    const std::vector<Got> got = read_all(mail.box(1), kHub);
    ASSERT_EQ(got.size(), 1u);
    ASSERT_EQ(got[0].bytes.size(), sizeof(Kick) + 3);
    Kick kick;
    std::memcpy(&kick, got[0].bytes.data(), sizeof kick);
    EXPECT_EQ(kick.conn, (ConnId{3, 4, 5}));
    EXPECT_EQ(got[0].bytes.substr(sizeof kick), "why");
}

TEST(Mail, AParcelIsTheReadersAndOneNobodyReadIsFreedWithTheRings) {
    int freed = 0;
    {
        Mail mail(2);
        Mail::Box& hub = mail.box(kHub);
        hub.send(1, MailKind::kArrival, {}, std::make_unique<Counted>(freed));
        hub.send(1, MailKind::kArrival, {}, std::make_unique<Counted>(freed));
        hub.send(1, MailKind::kArrival, {}, std::make_unique<Counted>(freed));
        std::unique_ptr<Parcel> kept;
        u32 seen = 0;
        hub.flush();
        mail.box(1).read(kHub, Mail::kEverything, [&](MailKind, std::span<const u8>, std::unique_ptr<Parcel>& parcel) {
            ASSERT_TRUE(parcel);
            if (seen++ == 0) kept = std::move(parcel);  // taken: the reader's from here on
        });
        EXPECT_EQ(seen, 3u);
        EXPECT_EQ(freed, 2);  // what the reader left in place is freed
        kept.reset();
        EXPECT_EQ(freed, 3);
        hub.send(1, MailKind::kArrival, {}, std::make_unique<Counted>(freed));  // in the ring, read by nobody
        hub.flush();
        hub.send(1, MailKind::kArrival, {}, std::make_unique<Counted>(freed));  // sent, and not even flushed
    }
    EXPECT_EQ(freed, 5);
}

// A game that is led reads what was mailed before its loop began, and no more.
TEST(Mail, ALedGameReadsOnlyWhatIsOlderThanItsLoop) {
    Mail mail(2);
    Mail::Box& hub = mail.box(kHub);
    Mail::Box& game = mail.box(1);
    hub.send(1, MailKind::kConsole, text("in loop 0"));
    EXPECT_EQ(game.begun(), 0u);
    hub.begin(1, 1);  // flushes what was mailed before it
    hub.set_loop(1);
    EXPECT_EQ(game.begun(), 1u);
    hub.send(1, MailKind::kConsole, text("in loop 1"));
    hub.send(1, MailKind::kConsole, text("in loop 1 too"));
    hub.flush();
    std::vector<Got> got = read_all(game, kHub, game.begun());
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0].bytes, "in loop 0");
    EXPECT_TRUE(read_all(game, kHub, game.begun()).empty());  // however often it looks
    hub.begin(1, 2);
    hub.set_loop(2);
    got = read_all(game, kHub, game.begun());
    ASSERT_EQ(got.size(), 2u);
    EXPECT_EQ(got[0].bytes, "in loop 1");
    EXPECT_EQ(got[1].bytes, "in loop 1 too");
    // ...and a game that paces itself reads everything.
    hub.send(1, MailKind::kConsole, text("in loop 2"));
    hub.flush();
    EXPECT_EQ(read_all(game, kHub).size(), 1u);
}

// A sender never waits: what does not fit is kept, and goes out later in its place.
TEST(Mail, AFullRingKeepsTheOrder) {
    Mail mail(2, 4 * Mail::kMaxBytes);
    Mail::Box& game = mail.box(1);
    Mail::Box& hub = mail.box(kHub);
    std::string big(Mail::kMaxBytes - 8, 'x');
    int freed = 0;
    constexpr u32 kSent = 12;  // three rings' worth
    for (u32 i = 0; i < kSent; ++i) {
        big[0] = static_cast<char>('a' + i);
        game.send(kHub, MailKind::kSave, text(big), i % 2 ? std::make_unique<Counted>(freed) : nullptr);
    }
    game.send(kHub, MailKind::kStopped, text("last"));
    EXPECT_FALSE(game.settled());
    u32 seen = 0;
    bool last = false;
    for (u32 round = 0; round < 64 && !last; ++round) {
        game.flush();
        hub.read(1, Mail::kEverything, [&](MailKind kind, std::span<const u8> bytes, std::unique_ptr<Parcel>& parcel) {
            if (kind == MailKind::kStopped) {
                EXPECT_EQ(seen, kSent);
                last = true;
                return;
            }
            ASSERT_EQ(bytes.size(), big.size());
            EXPECT_EQ(bytes[0], static_cast<u8>('a' + seen));
            EXPECT_EQ(parcel != nullptr, seen % 2 == 1);
            ++seen;
        });
    }
    EXPECT_TRUE(last);
    EXPECT_TRUE(game.settled());
    EXPECT_EQ(freed, static_cast<int>(kSent / 2));
}

// A game says that its loop has ended behind all that it said in it, and sleeps until the hub begins the next: what found no room
// is sent on while it sleeps, or the hub would wait for the word and the game for the hub, for good.
TEST(Mail, AnOwnerThatSleepsSendsWhatFoundNoRoom) {
    constexpr u64 kLong = 1'000'000'000ull;
    Mail mail(2, 4 * Mail::kMaxBytes);
    Mail::Box &game = mail.box(1), &hub = mail.box(kHub);
    EXPECT_EQ(game.before_sleep(kLong), kLong);
    constexpr u32 kSaid = 500;  // (of 130 bytes: four rings' worth)
    const std::string said(130, 's');
    for (u32 i = 0; i < kSaid; ++i) game.send(kHub, MailKind::kTell, text(said));
    game.send(kHub, MailKind::kLoopEnded, text("end"));
    game.flush();
    usize heard = 0;
    bool ended = false;
    const auto hub_reads = [&] {
        for (const Got& got : read_all(hub, 1)) {
            EXPECT_FALSE(ended);  // (the last of all)
            ended = got.kind == MailKind::kLoopEnded;
            heard += !ended;
        }
    };
    hub_reads();
    ASSERT_FALSE(ended);
    ASSERT_LT(heard, usize{kSaid});
    for (u32 round = 0; round < 16 && !ended; ++round) {
        const u64 sleeps = game.before_sleep(kLong);
        // (What there is room for now is in the ring; while anything is not, it looks again soon.)
        EXPECT_EQ(sleeps == kLong, game.settled());
        EXPECT_LE(game.before_sleep(1), 1u);
        hub_reads();
    }
    EXPECT_TRUE(ended);
    EXPECT_EQ(heard, usize{kSaid});
    EXPECT_EQ(game.before_sleep(kLong), kLong);
}

// Whatever is sent arrives, however long it is: a record the ring could never hold would be waited for by everything
// sent after it, and its sender would never be settled - a game that leaves its loop waits for that.
TEST(Mail, ARecordLargerThanTheRingArrivesInItsPlace) {
    int freed = 0;
    {
        Mail mail(2, 4 * Mail::kMaxBytes);
        Mail::Box& game = mail.box(1);
        Mail::Box& hub = mail.box(kHub);
        // (the longest a ring carries itself, one byte more, and more than the whole ring holds)
        const std::vector<usize> sizes{3, Mail::kMaxBytes, Mail::kMaxBytes + 1, 9 * Mail::kMaxBytes, 0, 5 * Mail::kMaxBytes, 4};
        const auto byte_at = [](usize record, usize i) { return static_cast<char>('a' + (record * 7 + i / 1000) % 26); };
        for (usize r = 0; r < sizes.size(); ++r) {
            std::string bytes(sizes[r], ' ');
            for (usize i = 0; i < bytes.size(); ++i) bytes[i] = byte_at(r, i);
            // (in two parts, as a struct and what is behind it are sent; every other one with a parcel)
            const std::string_view all(bytes);
            game.send(kHub, r + 1 == sizes.size() ? MailKind::kStopped : MailKind::kNote, text(all.substr(0, all.size() / 3)),
                      text(all.substr(all.size() / 3)), r % 2 ? std::make_unique<Counted>(freed) : nullptr);
        }
        usize seen = 0;
        for (u32 round = 0; round < 64 && seen < sizes.size(); ++round) {
            game.flush();
            hub.read(1, Mail::kEverything, [&](MailKind kind, std::span<const u8> bytes, std::unique_ptr<Parcel>& parcel) {
                ASSERT_LT(seen, sizes.size());
                EXPECT_EQ(kind, seen + 1 == sizes.size() ? MailKind::kStopped : MailKind::kNote);
                ASSERT_EQ(bytes.size(), sizes[seen]);
                bool same = true;
                for (usize i = 0; i < bytes.size(); ++i) same &= bytes[i] == static_cast<u8>(byte_at(seen, i));
                EXPECT_TRUE(same) << seen;
                EXPECT_EQ(parcel != nullptr, seen % 2 == 1);
                ++seen;
            });
        }
        EXPECT_EQ(seen, sizes.size());
        EXPECT_TRUE(game.settled());
        EXPECT_EQ(freed, 3);  // (read, and left where they were)
        // One that nobody reads is freed with the rings, and its parcel with it: in the ring, and not even flushed.
        const std::string big(6 * Mail::kMaxBytes, 'x');
        game.send(kHub, MailKind::kNote, text(big), std::make_unique<Counted>(freed));
        game.flush();
        game.send(kHub, MailKind::kNote, text(big), std::make_unique<Counted>(freed));
    }
    EXPECT_EQ(freed, 5);
}

// ...and is of the loop it was sent in, as any other: a game that is led reads it when that is over.
TEST(Mail, ALongRecordIsReadInItsLoop) {
    Mail mail(2);
    Mail::Box& hub = mail.box(kHub);
    Mail::Box& game = mail.box(1);
    hub.begin(1, 1);
    hub.set_loop(1);
    const std::string big(3u << 20, 'x');  // three of the rings a server has
    hub.send(1, MailKind::kNote, text(big));
    hub.send(1, MailKind::kConsole, text("behind it"));
    hub.flush();
    EXPECT_TRUE(read_all(game, kHub, game.begun()).empty());
    hub.begin(1, 2);
    const std::vector<Got> got = read_all(game, kHub, game.begun());
    ASSERT_EQ(got.size(), 2u);
    EXPECT_TRUE(got[0].bytes == big);
    EXPECT_FALSE(got[0].parcel);
    EXPECT_EQ(got[1].bytes, "behind it");
}

// A game reads its rings once a loop: what one loop sends goes out together however much of it is long, or what is said
// behind it - the chat, that the server stops - would come later with every loop.
TEST(Mail, AsManyLongRecordsAsThereAreGoOutTogether) {
    Mail mail(2);
    Mail::Box& game = mail.box(1);
    const std::string map(16'488, 'm');  // (all of a map, as one game tells it another; eight rings' worth of them)
    for (u32 i = 0; i < 500; ++i) game.send(kHub, MailKind::kNote, text(map));
    game.send(kHub, MailKind::kStopped, text("behind them"));
    game.flush();
    EXPECT_TRUE(game.settled());
    const std::vector<Got> got = read_all(mail.box(kHub), 1);
    ASSERT_EQ(got.size(), 501u);
    EXPECT_TRUE(std::all_of(got.begin(), got.end() - 1, [&](const Got& g) { return g.bytes == map; }));
    EXPECT_EQ(got.back().bytes, "behind them");
}

// A long record that finds no room waits as any other does: behind what was sent before it, in front of what was sent
// after. And what has gone out is let go of then, not when the last has.
TEST(Mail, ALongRecordThatHasToWaitKeepsItsPlace) {
    int freed = 0;
    Mail mail(2, 4 * Mail::kMaxBytes);
    Mail::Box& game = mail.box(1);
    Mail::Box& hub = mail.box(kHub);
    std::string full(Mail::kMaxBytes - 8, 'f');  // (three of these fill the ring: with their heads they are 4104 bytes)
    const std::string big(5 * Mail::kMaxBytes, 'b');
    std::vector<std::string> sent;
    const auto send = [&](const std::string& bytes, bool parcel = false) {
        game.send(kHub, MailKind::kNote, text(bytes), parcel ? std::make_unique<Counted>(freed) : nullptr);
        sent.push_back(bytes);
    };
    for (char c = '0'; c <= '9'; ++c) {
        full[0] = c;
        send(full);
    }
    send(big, true);
    send("short");
    send(big);
    EXPECT_EQ(game.waiting(), 10u);
    game.flush();
    EXPECT_EQ(game.waiting(), 10u);  // (nothing was read yet)
    std::vector<Got> got;
    for (const usize left : {7u, 4u, 0u, 0u}) {
        for (Got& g : read_all(hub, 1)) got.push_back(std::move(g));
        game.flush();
        EXPECT_EQ(game.waiting(), left);
    }
    EXPECT_TRUE(game.settled());
    ASSERT_EQ(got.size(), sent.size());
    for (usize i = 0; i < sent.size(); ++i) {
        EXPECT_TRUE(got[i].bytes == sent[i]) << i;
        EXPECT_EQ(got[i].parcel, i == 10) << i;
    }
    EXPECT_EQ(freed, 1);
}

TEST(Mail, TwoThreads) {
    Mail mail(2);
    constexpr u32 kN = 200'000;
    std::thread sender([&] {
        Mail::Box& game = mail.box(1);
        for (u32 i = 0; i < kN; ++i) {
            game.send_as(kHub, MailKind::kSet, i);
            if (i % 7 == 0) game.flush();
        }
        while (!game.settled()) {
            game.flush();
            std::this_thread::yield();
        }
        game.flush();
    });
    Mail::Box& hub = mail.box(kHub);
    u32 expect = 0;
    while (expect < kN) {
        const u32 seen = hub.bell().seen();
        const u32 n = hub.read(1, Mail::kEverything, [&](MailKind, std::span<const u8> bytes, std::unique_ptr<Parcel>&) {
            u32 v;
            ASSERT_EQ(bytes.size(), sizeof v);
            std::memcpy(&v, bytes.data(), sizeof v);
            ASSERT_EQ(v, expect);
            ++expect;
        });
        if (n == 0) hub.bell().sleep(seen, 10 * base::kNsPerMs);
    }
    sender.join();
}

// ---------------------------------------------------------------------------- what crosses with a connection

namespace {
std::vector<std::string> packets(const Strays& strays) {
    std::vector<std::string> out;
    strays.each([&](const u8* body, u32 n) {
        out.emplace_back(reinterpret_cast<const char*>(body), n);
        return true;
    });
    return out;
}
bool add(Strays& strays, std::string_view packet) {
    return strays.add(reinterpret_cast<const u8*>(packet.data()), static_cast<u32>(packet.size()));
}
}  // namespace

TEST(Strays, KeepTheOrderAndTheirBound) {
    Strays strays;
    EXPECT_TRUE(add(strays, "first"));
    EXPECT_TRUE(add(strays, ""));
    EXPECT_TRUE(add(strays, "third"));
    EXPECT_EQ(packets(strays), (std::vector<std::string>{"first", "", "third"}));
    // A walk ends where its player does.
    u32 walked = 0;
    strays.each([&](const u8*, u32) { return ++walked < 2; });
    EXPECT_EQ(walked, 2u);
    // More than is kept for one that is no player yet: refused, and from then on everything is.
    const std::string big(Strays::kMaxBytes / 2, 'x');
    EXPECT_TRUE(add(strays, big));
    EXPECT_FALSE(strays.full);
    EXPECT_FALSE(add(strays, big));
    EXPECT_TRUE(strays.full);
    EXPECT_FALSE(add(strays, "small"));
    EXPECT_TRUE(packets(strays).empty());  // (it is closed for it, and nothing of it is run: nothing is kept)
}

// What the game a player leaves has read of it behind the packet that sent it on may be a saved hotbar of the heaviest stacks
// that are kept, and what a client says of itself in a loop or two.
TEST(Strays, ASavedHotbarGoesAlong) {
    Strays strays;
    const std::string stack(item::kMaxPatchBytes + 16, 'x'), move(34, 'm');
    const auto along = [&](const std::string& packet) {
        return strays.add(reinterpret_cast<const u8*>(packet.data()), static_cast<u32>(packet.size()), Strays::kMaxCrossing);
    };
    for (u32 slot = 0; slot < 9; ++slot) EXPECT_TRUE(along(stack));
    for (u32 i = 0; i < 100; ++i) ASSERT_TRUE(along(move));
    EXPECT_FALSE(strays.full);
    EXPECT_EQ(packets(strays).size(), 109u);
}

// Those who wait for the other side of a portal have so much room for what they brought together: whose is over it is closed when
// it arrives - and never one that brought little, or that does not wait.
TEST(Strays, ThoseWhoWaitShareWhatIsKeptOfThem) {
    std::vector<std::unique_ptr<Traveller>> arrivals;
    const std::string heavy(Strays::kMaxBytes + 1, 'x'), light(Strays::kMaxBytes / 2, 'x');
    for (u32 i = 0; i < 8; ++i) {
        Traveller& t = *arrivals.emplace_back(std::make_unique<Traveller>());
        const std::string& packet = i % 2 ? light : heavy;
        ASSERT_TRUE(
            t.strays.add(reinterpret_cast<const u8*>(packet.data()), static_cast<u32>(packet.size()), Strays::kMaxCrossing));
        t.waits = i != 2;
    }
    bound_strays(arrivals, 2 * (Strays::kMaxBytes + 100));
    for (u32 i = 0; i < 8; ++i) EXPECT_EQ(arrivals[i]->strays.full, i == 6) << i;  // (0, 4 and 6 are heavy and wait)
}

// The new owner of a connection: its Routed and the packets behind it may come before the player's
// mail, or after - and what the connection sent is run once, in its order, either way.
TEST(Routed, TheRingBeforeTheMail) {
    Routed routed;
    const ConnId conn{0, 7, 3}, other{0, 8, 1};
    const auto packet = [&](ConnId c, std::string_view body) {
        return routed.packet(c, reinterpret_cast<const u8*>(body.data()), static_cast<u32>(body.size()));
    };
    EXPECT_TRUE(routed.none());
    EXPECT_EQ(packet(conn, "nobody's"), Routed::Kept::kNo);  // never routed here: a player that was put out
    routed.begin(conn);
    EXPECT_FALSE(routed.none());
    EXPECT_EQ(packet(conn, "a"), Routed::Kept::kYes);
    EXPECT_EQ(packet(other, "x"), Routed::Kept::kNo);
    EXPECT_EQ(packet(conn, "b"), Routed::Kept::kYes);
    Strays kept;
    EXPECT_TRUE(routed.take(conn, kept));  // the player is here
    EXPECT_EQ(packets(kept), (std::vector<std::string>{"a", "b"}));
    EXPECT_FALSE(kept.left);
    EXPECT_TRUE(routed.none());
    EXPECT_EQ(packet(conn, "c"), Routed::Kept::kNo);  // (held now: the game runs it)
    EXPECT_EQ(routed.early(), 0u);
}

TEST(Routed, TheMailBeforeTheRing) {
    Routed routed;
    const ConnId conn{1, 7, 3};
    Strays kept;
    EXPECT_FALSE(routed.take(conn, kept));  // the player came first
    EXPECT_TRUE(packets(kept).empty());
    EXPECT_EQ(routed.early(), 1u);
    routed.begin(conn);  // ...and its Routed finds it here: nothing is kept for it
    EXPECT_TRUE(routed.none());
    EXPECT_EQ(routed.early(), 0u);
    EXPECT_EQ(routed.left(conn), Routed::Kept::kNo);
    // The same slot again, another connection: it is kept for.
    const ConnId next{1, 7, 4};
    routed.begin(next);
    EXPECT_EQ(routed.waiting(), 1u);
}

TEST(Routed, AConnectionThatClosedOrSentTooMuchBeforeItsPlayerCame) {
    Routed routed;
    const ConnId conn{0, 1, 1}, greedy{0, 2, 1};
    routed.begin(conn);
    routed.begin(greedy);
    EXPECT_EQ(routed.packet(conn, reinterpret_cast<const u8*>("a"), 1), Routed::Kept::kYes);
    EXPECT_EQ(routed.left(conn), Routed::Kept::kYes);
    const std::string big(Strays::kMaxBytes / 2, 'x');
    const auto send_big = [&] {
        return routed.packet(greedy, reinterpret_cast<const u8*>(big.data()), static_cast<u32>(big.size()));
    };
    EXPECT_EQ(send_big(), Routed::Kept::kYes);
    EXPECT_EQ(send_big(), Routed::Kept::kFull);  // said once: its owner closes it
    EXPECT_EQ(send_big(), Routed::Kept::kYes);   // ...and what else it sends is dropped with it
    Strays kept;
    EXPECT_TRUE(routed.take(conn, kept));
    EXPECT_TRUE(kept.left);
    EXPECT_EQ(packets(kept), (std::vector<std::string>{"a"}));
    Strays too_much;
    EXPECT_TRUE(routed.take(greedy, too_much));
    EXPECT_TRUE(too_much.full);
    EXPECT_TRUE(packets(too_much).empty());
}

// ---------------------------------------------------------------------------- settings

// Two games change one setting in the same loop. The hub hears game 1 first, and passes both
// changes on to both, in that order: both end with what it heard last.
TEST(Unheard, TwoGamesEndWithWhatTheHubHeardLast) {
    struct Copy {
        Unheard unheard;
        int value = 0;
        void change(int to) {
            value = to;
            unheard.changed(Setting::kDifficulty);
        }
        void hear(int word, bool own) {
            if (unheard.heard(Setting::kDifficulty, 0, 0, own)) value = word;
        }
    } one, two, three;
    one.change(1);
    two.change(2);
    // The hub's words, in its order: game 1's change, then game 2's.
    one.hear(1, true), one.hear(2, false);
    two.hear(1, false), two.hear(2, true);
    three.hear(1, false), three.hear(2, false);
    EXPECT_EQ(one.value, 2);
    EXPECT_EQ(two.value, 2);  // never 1: its own change was on the way, and is newer than what came first
    EXPECT_EQ(three.value, 2);
    EXPECT_TRUE(one.unheard.settled() && two.unheard.settled() && three.unheard.settled());
}

TEST(Unheard, AGameThatChangesTwiceNeverSeesItsFirstValueAgain) {
    Unheard unheard;
    int value = 0;
    const auto hear = [&](int word, bool own) {
        if (unheard.heard(Setting::kTickRate, 0, 0, own)) value = word;
    };
    value = 1, unheard.changed(Setting::kTickRate);
    value = 2, unheard.changed(Setting::kTickRate);
    hear(1, true);
    EXPECT_EQ(value, 2);
    EXPECT_FALSE(unheard.settled());
    hear(9, false);  // another's, heard between this game's two: this game's second is newer
    EXPECT_EQ(value, 2);
    hear(2, true);
    EXPECT_EQ(value, 2);
    EXPECT_TRUE(unheard.settled());
    hear(5, false);
    EXPECT_EQ(value, 5);
}

TEST(Unheard, ASettingThereAreManyOfIsKeptByItsKey) {
    Unheard unheard;
    unheard.changed(Setting::kOperator, 1, 2);
    EXPECT_FALSE(unheard.heard(Setting::kOperator, 1, 2, false));  // this operator: this game's change is on the way
    EXPECT_TRUE(unheard.heard(Setting::kOperator, 1, 3, false));   // another operator
    EXPECT_TRUE(unheard.heard(Setting::kDifficulty, 1, 2, false));
    EXPECT_FALSE(unheard.heard(Setting::kOperator, 1, 2, true));
    EXPECT_TRUE(unheard.settled());
}
