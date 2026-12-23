// SPDX-License-Identifier: GPL-3.0-or-later
// Who may come in (server/access.hpp) and whose a name is (server/names.hpp): addresses and dates as vanilla's libraries read and
// write them, the files as vanilla's classes do - written out here from those: StoredUserList, BanListEntry, NameAndId,
// CachedUserNameToIdResolver -, and the order in which a login is refused (PlayerList.canPlayerLogin).
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include "../temp_dir.hpp"
#include "crypto/auth.hpp"
#include "server/access.hpp"
#include "server/commands/command.hpp"
#include "server/names.hpp"

using namespace server;

namespace {

// The time of day where the server is, for as long as this lives: a zone written out ("ABC-3" is three hours ahead of UTC).
class Zone {
  public:
    explicit Zone(const char* tz) {
        if (const char* was = std::getenv("TZ")) was_ = was, had_ = true;
        set(tz);
    }
    ~Zone() { set(had_ ? was_.c_str() : nullptr); }

  private:
    static void set(const char* tz) {
#if defined(_WIN32)
        _putenv_s("TZ", tz ? tz : "");
        _tzset();
#else
        if (tz)
            ::setenv("TZ", tz, 1);
        else
            ::unsetenv("TZ");
        ::tzset();
#endif
    }
    std::string was_;
    bool had_ = false;
};

void put_file(const std::string& path, std::string_view text) {
    std::ofstream out(path, std::ios::binary);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}
std::string slurp(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

Address at(std::string_view text) {
    Address a{};
    EXPECT_TRUE(parse_address(text, a)) << text;
    return a;
}

const Uuid kAlice{0x0123456789ABCDEFull, 0x8EDCBA9876543210ull}, kBob{2, 2}, kCarol{3, 3};
constexpr i64 k2020 = 1577836800000;  // 2020-01-01T00:00:00Z

}  // namespace

// ---------------------------------------------------------------------------- addresses

TEST(Access, AnAddressIsReadAsGuavaReadsIt) {
    Address a{};
    for (const char* no : {"",
                           "1",
                           "localhost",
                           "Steve",
                           "1.2.3",
                           "1.2.3.4.5",
                           "1.2.3.256",
                           "1.2.3.",
                           ".1.2.3",
                           "1..2.3",
                           "01.2.3.4",
                           "1.2.3.00",
                           "1.2.3.4 ",
                           "1.2.3.4%eth0",
                           "1.2.3.a",
                           "0x1.2.3.4",
                           ":",
                           ":::",
                           "1:2:3:4:5:6:7",
                           "1:2:3:4:5:6:7:8:9",
                           "1::2::3",
                           ":1:2:3:4:5:6:7",
                           "1:2:3:4:5:6:7:",
                           "1::2:3:4:5:6:7:8",
                           "12345::",
                           "g::",
                           "1.2.3.4::",
                           "::1.2.3",
                           "::1.2.3.4%lo",
                           "::01.2.3.4",
                           "1:2:3:4:5:6:7:1.2.3.4"})
        EXPECT_FALSE(parse_address(no, a)) << no;
    EXPECT_EQ(at("127.0.0.1"), (Address{0, 0xFFFF7F000001ull}));
    EXPECT_EQ(at("255.255.255.255"), (Address{0, 0xFFFFFFFFFFFFull}));
    EXPECT_EQ(at("::1"), (Address{0, 1}));
    EXPECT_EQ(at("1::"), (Address{1ull << 48, 0}));
    EXPECT_EQ(at("1:2:3:4:5:6:7:8"), (Address{0x0001000200030004ull, 0x0005000600070008ull}));
    EXPECT_EQ(at("1::3:4:5:6:7:8"), (Address{0x0001000000030004ull, 0x0005000600070008ull}));
    EXPECT_EQ(at("::2:3:4:5:6:7:8"), (Address{0x0000000200030004ull, 0x0005000600070008ull}));
    EXPECT_EQ(at("1:2:3:4:5:6:7::"), (Address{0x0001000200030004ull, 0x0005000600070000ull}));
    EXPECT_EQ(at("FE80::ABcd%eth0"), (Address{0xFE80ull << 48, 0xABCD}));
    EXPECT_EQ(at("64:ff9b::1.2.3.4"), (Address{0x0064FF9B00000000ull, 0x01020304}));
}

// One address, however it is written and by whichever socket it came.
TEST(Access, AnIPv4AddressIsTheIPv6OneThatStandsForIt) {
    EXPECT_EQ(at("::ffff:10.0.0.7"), at("10.0.0.7"));
    EXPECT_EQ(at("::FFFF:a00:7"), at("10.0.0.7"));
    EXPECT_NE(at("::10.0.0.7"), at("10.0.0.7"));
    EXPECT_EQ(address_of_remote("10.0.0.7:51234"), at("10.0.0.7"));
    EXPECT_EQ(address_of_remote("::ffff:10.0.0.7:51234"), at("10.0.0.7"));
    EXPECT_EQ(address_of_remote("2001:db8::1:51234"), at("2001:db8::1"));
    for (const char* unknown : {"", "?", "?:0", "nonsense:1"}) EXPECT_EQ(address_of_remote(unknown), Address{}) << unknown;
}

TEST(Access, AnAddressIsWrittenAsGuavaWritesIt) {
    for (const char* text : {"127.0.0.1", "0.0.0.0", "255.255.255.255", "::1", "1::", "::", "2001:db8::1", "1:2:3:4:5:6:7:8",
                             "1:0:3:4:5:6:7:8", "1:0:0:4::", "1::4:5:0:0:8", "abcd::ef01", "::2:3:4:5:6:7", "1:2:3:4:5:6::"})
        EXPECT_EQ(address_text(at(text)), text);
    EXPECT_EQ(address_text(at("::ffff:1.2.3.4")), "1.2.3.4");
    EXPECT_EQ(address_text(at("2001:DB8:0:0:1:0:0:1")), "2001:db8::1:0:0:1");  // (of two as long the first)
}

// ---------------------------------------------------------------------------- dates

TEST(Access, ADateIsWrittenAndReadWhereTheServerIs) {
    i64 ms = 0;
    {
        const Zone east("ABC-3");
        EXPECT_EQ(format_date(k2020), "2020-01-01 03:00:00 +0300");
        EXPECT_EQ(format_told_date(k2020 + 61'999), "2020-01-01 at 03:01:01 ABC");
        // What is read says for itself how far ahead of UTC it is.
        ASSERT_TRUE(parse_date("2020-01-01 00:00:00 +0000", ms));
        EXPECT_EQ(ms, k2020);
    }
    const Zone west("XYZ4:30");
    EXPECT_EQ(format_date(k2020), "2019-12-31 19:30:00 -0430");
    ASSERT_TRUE(parse_date("2019-12-31 19:30:00 -0430", ms));
    EXPECT_EQ(ms, k2020);
    EXPECT_EQ(format_date(-1), "1969-12-31 19:29:59 -0430");
    ASSERT_TRUE(parse_date("1969-12-31 19:29:59 -0430", ms));
    EXPECT_EQ(ms, -1000);
    constexpr i64 kLastOf9999 = 253402300799000;
    ASSERT_TRUE(parse_date(format_date(kLastOf9999), ms));
    EXPECT_EQ(ms, kLastOf9999) << format_date(kLastOf9999);
}

TEST(Access, ADateIsReadLeniently) {
    i64 ms = 0;
    const auto reads = [&](std::string_view text, i64 as) {
        EXPECT_TRUE(parse_date(text, ms)) << text;
        EXPECT_EQ(ms, as) << text;
    };
    constexpr i64 kDayMs = 86'400'000;
    reads("2020-1-1 0:0:0 +0000", k2020);
    reads("  2020-01-01  00:00:00 +0000 and more", k2020);
    reads("2019-12-32 00:00:00 +0000", k2020);
    reads("2019-13-01 00:00:00 +0000", k2020);
    reads("2020-02-30 24:00:00 +0000", k2020 + 61 * kDayMs);  // (the second of March, 2020 being a leap year)
    reads("2020-01-01 00:00:00 GMT", k2020);
    reads("2020-01-01 03:00:00 GMT+3:00", k2020);
    reads("2020-01-01 03:00:00 +300", k2020);
    for (const char* no :
         {"", "forever", "2020-01-01", "2020-01-01 00:00:00", "2020-01-01 00:00:00 ", "2020-01-01 00:00:00 +2400",
          "2020-01-01 00:00:00 +0060", "2020-01-01 00:00:00 +03", "2020-01-01 00:00:00 Nowhere",
          "99999999999999999999-01-01 00:00:00 +0000", "-2020-01-01 00:00:00 +0000"})
        EXPECT_FALSE(parse_date(no, ms)) << no;
}

// ---------------------------------------------------------------------------- the files

TEST(Access, TheFilesAreVanillas) {
    const Zone utc("UTC0");
    // As GSON.setPrettyPrinting writes what the two serialize() add, and a list of nothing.
    const std::string bans = R"([
  {
    "uuid": "01234567-89ab-cdef-8edc-ba9876543210",
    "name": "Alice",
    "created": "2020-01-01 00:00:00 +0000",
    "source": "Server",
    "expires": "forever",
    "reason": "a \"reason\""
  }
])";
    UserList<Ban> list;
    std::string err;
    ASSERT_TRUE(parse_bans(bans, false, list, err)) << err;
    const Ban* ban = list.find(kAlice);
    ASSERT_TRUE(ban);
    EXPECT_EQ(ban->who, "Alice");
    EXPECT_EQ(ban->created_ms, k2020);
    EXPECT_EQ(ban->source, "Server");
    EXPECT_EQ(ban->expires_ms, kForever);
    EXPECT_TRUE(ban->has_reason);
    EXPECT_EQ(ban->reason, "a \"reason\"");
    EXPECT_EQ(bans_json(list, false, k2020), bans);

    const std::string ips = R"([
  {
    "ip": "10.0.0.7",
    "created": "2020-01-01 00:00:00 +0000",
    "source": "Alice",
    "expires": "2020-01-02 00:00:00 +0000"
  }
])";
    UserList<Ban> addresses{true};
    ASSERT_TRUE(parse_bans(ips, true, addresses, err)) << err;
    ban = addresses.find(at("10.0.0.7"));
    ASSERT_TRUE(ban);
    EXPECT_FALSE(ban->has_reason);
    EXPECT_EQ(ban->expires_ms, k2020 + 86'400'000);
    EXPECT_EQ(bans_json(addresses, true, k2020), ips);
    EXPECT_EQ(bans_json(addresses, true, ban->expires_ms), ips);       // ("this.expires.before(new Date())": not yet)
    EXPECT_EQ(bans_json(addresses, true, ban->expires_ms + 1), "[]");  // what has run out goes

    const std::string whitelist = R"([
  {
    "uuid": "01234567-89ab-cdef-8edc-ba9876543210",
    "name": "Alice"
  }
])";
    UserList<Allowed> allowed;
    ASSERT_TRUE(parse_whitelist(whitelist, allowed, err)) << err;
    ASSERT_TRUE(allowed.find(kAlice));
    EXPECT_EQ(whitelist_json(allowed), whitelist);
    EXPECT_EQ(whitelist_json({}), "[]");
    const std::vector<Op> ops{{kAlice, "Alice", 3, true}};
    EXPECT_EQ(ops_json(ops), R"([
  {
    "uuid": "01234567-89ab-cdef-8edc-ba9876543210",
    "name": "Alice",
    "level": 3,
    "bypassesPlayerLimit": true
  }
])");
}

// What stands in a file that somebody has been at.
TEST(Access, WhatIsNotThereIsWhatVanillaMakesOfIt) {
    UserList<Ban> list;
    std::string err;
    const i64 before = wall_ms();
    ASSERT_TRUE(parse_bans(R"([ // who
        {"uuid": "1-2-3-4-5", "name": "Short", "created": "yesterday", "expires": "soon", "reason": null},
        {"uuid": "no uuid", "name": "Nobody"},
        {"name": "Nameless"},
        {"uuid": "00000000-0000-0002-0000-000000000002"},
        {},
    ])",
                           false, list, err))
        << err;
    ASSERT_EQ(list.size(), 1u);
    const Ban* ban = list.find({0x0000000100020003ull, 0x0004000000000005ull});
    ASSERT_TRUE(ban);
    EXPECT_GE(ban->created_ms, before);
    EXPECT_EQ(ban->source, "(Unknown)");
    EXPECT_EQ(ban->expires_ms, kForever);  // (a date that is none is no end: the ban holds)
    EXPECT_FALSE(ban->has_reason);
    for (const char* empty : {"", " \n", "null", "[]"}) {
        UserList<Ban> none;
        EXPECT_TRUE(parse_bans(empty, false, none, err)) << empty;
        EXPECT_EQ(none.size(), 0u);
    }
    // An address that is none bans nobody and is kept.
    UserList<Ban> addresses{true};
    ASSERT_TRUE(parse_bans(R"([{"ip": "example.org"}, {"ip": "::ffff:10.0.0.7"}, {"source": "x"}])", true, addresses, err))
        << err;
    EXPECT_EQ(addresses.size(), 2u);
    EXPECT_TRUE(addresses.find(at("10.0.0.7")));
    EXPECT_NE(bans_json(addresses, true, 0).find("example.org"), std::string::npos);
}

TEST(Access, HalfAListIsAMistake) {
    UserList<Ban> list;
    UserList<Allowed> allowed;
    std::string err;
    for (const char* no : {"[{\"uuid\": \"1-2-3-4-5\", \"name\": \"Al", "{}", "12", "[1]", "[[]]", "no json"}) {
        err.clear();
        EXPECT_FALSE(parse_bans(no, false, list, err)) << no;
        EXPECT_FALSE(err.empty());
        EXPECT_FALSE(parse_whitelist(no, allowed, err)) << no;
    }
    EXPECT_EQ(list.size() + allowed.size(), 0u);
    // What stands before an entry that is none is on the list all the same (load() puts each as it reads it).
    EXPECT_FALSE(
        parse_whitelist(R"([{"uuid": "1-2-3-4-5", "name": "Al"}, 7, {"uuid": "2-2-3-4-5", "name": "Bo"}])", allowed, err));
    EXPECT_EQ(allowed.size(), 1u);
    EXPECT_FALSE(parse_bans(R"([{"ip": ["10.0.0.7"]}])", true, list, err));
}

// The order a HashMap of texts gives out: by String.hashCode, spread, in a table of sixteen.
TEST(Access, AListIsInTheOrderOfVanillasMap) {
    UserList<Ban> list{true};
    std::vector<std::string> put{"10.0.0.1", "10.0.0.2", "10.0.0.9", "9.9.9.9", "1.1.1.1"};
    for (const std::string& ip : put) {
        Ban ban;
        ban.key = at(ip), ban.who = ip;
        list.put(ban);
    }
    const auto bucket = [](const std::string& s) {
        u32 h = 0;
        for (const char c : s) h = 31 * h + static_cast<u8>(c);
        return (h ^ h >> 16) & 15;
    };
    std::vector<std::string> as_java = put;
    std::stable_sort(as_java.begin(), as_java.end(), [&](const auto& a, const auto& b) { return bucket(a) < bucket(b); });
    std::vector<std::string> got;
    for (const Ban* ban : list.all()) got.push_back(ban->who);
    EXPECT_EQ(got, as_java);
}

TEST(Access, AMegabyteOfBansIsRead) {
    std::string json = "[";
    for (u32 i = 0; i < 14000; ++i) {
        if (i) json += ',';
        json +=
            "{\"uuid\":\"" + text::uuid_string({i, ~u64{i}}) + "\",\"name\":\"Player" + std::to_string(i) + "\",\"reason\":\"\"}";
    }
    json += ']';
    ASSERT_GT(json.size(), usize{1} << 20);
    UserList<Ban> list;
    std::string err;
    ASSERT_TRUE(parse_bans(json, false, list, err)) << err;
    EXPECT_EQ(list.size(), 14000u);
    EXPECT_EQ(list.all().size(), 14000u);
    EXPECT_TRUE(list.find({13999, ~u64{13999}}));
}

// ---------------------------------------------------------------------------- what is loaded at a start

TEST(Access, AServerDoesNotStartWithoutKnowingWhoIsBanned) {
    TempDir tmp;
    Settings s;
    s.ops_file = tmp.path + "/ops.json";
    std::string err;
    {
        Access none;
        ASSERT_TRUE(load_access(s, none, err)) << err;  // no files: nobody is banned
        EXPECT_FALSE(none.use_whitelist);
        EXPECT_TRUE(none.unreadable.empty());
    }
    put_file(tmp.path + "/banned-players.json", "[{\"uuid\":\"1-2-3-4-5\",\"name\":\"A\"},");
    Access half;
    EXPECT_FALSE(load_access(s, half, err));
    EXPECT_NE(err.find("banned-players.json"), std::string::npos) << err;
    put_file(tmp.path + "/banned-players.json", "[]");
    put_file(tmp.path + "/banned-ips.json", "nonsense");
    Access ips;
    EXPECT_FALSE(load_access(s, ips, err));
    // A whitelist that cannot be read lets nobody in, and the server starts (DedicatedPlayerList.loadWhiteList).
    put_file(tmp.path + "/banned-ips.json", "[]");
    put_file(tmp.path + "/whitelist.json", "[{");
    Access open;
    ASSERT_TRUE(load_access(s, open, err)) << err;
    EXPECT_EQ(open.whitelist.size(), 0u);
    ASSERT_EQ(open.unreadable.size(), 1u);
    EXPECT_EQ(open.unreadable[0], tmp.path + "/whitelist.json");
}

// `/whitelist on` stands over `white-list=false` with the next start - and no longer than that stays what it was.
TEST(Access, WhatACommandSaidStandsUntilTheSettingIsChanged) {
    bool use = false, changed = true;
    ASSERT_TRUE(parse_door(door_json(true, false), false, use, changed));
    EXPECT_TRUE(use && !changed);
    use = changed = true;
    ASSERT_TRUE(parse_door(door_json(false, true), true, use, changed));
    EXPECT_FALSE(use || changed);
    // Somebody has written white-list=true since `/whitelist off`: it is on. And the other way about.
    ASSERT_TRUE(parse_door(door_json(false, false), true, use, changed));
    EXPECT_TRUE(use && changed);
    ASSERT_TRUE(parse_door(door_json(true, true), false, use, changed));
    EXPECT_TRUE(!use && changed);
    for (const char* no : {"", "[]", "{}", "{\"white-list\":true}", "{\"white-list\":1,\"over\":0}"})
        EXPECT_FALSE(parse_door(no, false, use, changed)) << no;
    // One that cannot be read closes the door.
    TempDir tmp;
    Settings s;
    s.ops_file = tmp.path + "/ops.json";
    put_file(tmp.path + "/access.json", "{");
    Access access;
    std::string err;
    ASSERT_TRUE(load_access(s, access, err)) << err;
    EXPECT_TRUE(access.use_whitelist);
}

// Every order of three starts, each with either setting and with either command, or none, said after it: held against vanilla's
// one line - a start reads it, a command writes it, and whoever changes the setting in the file writes it over.
TEST(Access, TheLastWordIsWhoeverSaidItLast) {
    enum Said : u32 { kNothing, kOn, kOff };
    for (u32 way = 0; way < 6 * 6 * 6; ++way) {
        TempDir tmp;
        Settings s;
        s.ops_file = tmp.path + "/ops.json";
        std::string told;
        bool line = false, setting = false;  // vanilla's `white-list`, and what the owner's own file says here
        u32 rest = way;
        for (u32 start = 0; start < 3; ++start, rest /= 6) {
            const bool wants = rest % 2;
            const Said said = static_cast<Said>(rest % 6 / 2);
            if (start == 0 || wants != setting) line = wants;
            setting = s.white_list = wants;
            told += std::string(told.empty() ? "" : ", ") + (wants ? "true" : "false") +
                    (said == kOn    ? " + on"
                     : said == kOff ? " + off"
                                    : "");
            Access access;
            std::string err;
            ASSERT_TRUE(load_access(s, access, err)) << err;
            EXPECT_EQ(access.use_whitelist, line) << told;
            if (said != kNothing) line = access.use_whitelist = said == kOn;
            // (What the hub does: HubAccess.ASettingThatWasChangedIsWritten.)
            if (access.door_is_old || said != kNothing)
                put_file(tmp.path + "/access.json", door_json(access.use_whitelist, s.white_list));
        }
    }
}

// Files somebody has been at with an editor: a byte order mark (Gson skips it), a text in another encoding (Files.newReader puts
// U+FFFD where it is no UTF-8). Neither is a reason not to start, nor to let nobody in.
TEST(Access, AFileOfNotepadsIsRead) {
    UserList<Ban> bans;
    std::string err;
    ASSERT_TRUE(parse_bans("\xEF\xBB\xBF[{\"uuid\":\"1-2-3-4-5\",\"name\":\"A\",\"reason\":\"tr\xE8s mal\"}]", false, bans, err))
        << err;
    ASSERT_EQ(bans.size(), 1u);
    EXPECT_EQ(bans.all()[0]->reason, "tr\xEF\xBF\xBDs mal");
    UserList<Allowed> list;
    ASSERT_TRUE(parse_whitelist("\xEF\xBB\xBF[{\"uuid\":\"1-2-3-4-5\",\"name\":\"A\"}]", list, err)) << err;
    EXPECT_EQ(list.size(), 1u);
    EXPECT_FALSE(parse_whitelist("\xEF\xBB\xBF\xEF\xBB\xBF[]", list, err));  // (one is a mark, two are not)
    bool use = false, changed = false;
    ASSERT_TRUE(parse_door("\xEF\xBB\xBF" + door_json(true, false), false, use, changed));
    EXPECT_TRUE(use);
    EXPECT_EQ(file_text("\xEF\xBB\xBFx"), "x");
    EXPECT_EQ(file_text(""), "");
}

// Calendar.add(MONTH, 1): the same day, or the last there is.
TEST(Access, AMonthIsTheCalendars) {
    const Zone utc("UTC0");
    const auto later = [](const char* from) {
        i64 ms = 0;
        EXPECT_TRUE(parse_date(from, ms));
        EXPECT_EQ(month_later(ms + 7) % 1000, 7);
        return format_date(month_later(ms));
    };
    EXPECT_EQ(later("2026-12-23 10:20:30 +0000"), "2027-01-23 10:20:30 +0000");
    EXPECT_EQ(later("2027-01-31 23:59:59 +0000"), "2027-02-28 23:59:59 +0000");
    EXPECT_EQ(later("2028-01-31 00:00:00 +0000"), "2028-02-29 00:00:00 +0000");
    EXPECT_EQ(later("2026-11-30 00:00:00 +0000"), "2026-12-30 00:00:00 +0000");
    // Over the night the clocks are put forward: the hour of the day stays.
    const Zone berlin("CET-1CEST,M3.5.0,M10.5.0/3");
    EXPECT_EQ(later("2026-03-15 12:00:00 +0100"), "2026-04-15 12:00:00 +0200");
    EXPECT_EQ(later("2026-10-15 12:00:00 +0200"), "2026-11-15 12:00:00 +0100");
}

TEST(Access, OperatorsAreReadAsBefore) {
    TempDir tmp;
    std::vector<Op> ops;
    EXPECT_TRUE(load_ops(tmp.path + "/ops.json", ops));
    put_file(tmp.path + "/ops.json",
             R"([{"uuid":"1-2-3-4-5","name":"A","level":9,"bypassesPlayerLimit":true},{"uuid":"2-2-3-4-5","name":"B"}])");
    ASSERT_TRUE(load_ops(tmp.path + "/ops.json", ops));
    ASSERT_EQ(ops.size(), 2u);
    EXPECT_EQ(ops[0].level, 4);
    EXPECT_TRUE(ops[0].bypasses_player_limit);
    EXPECT_EQ(ops[1].level, 0);  // "PermissionLevel.ALL"
    put_file(tmp.path + "/ops.json", "[{");
    EXPECT_FALSE(load_ops(tmp.path + "/ops.json", ops));
    EXPECT_TRUE(ops.empty());
}

// ---------------------------------------------------------------------------- words of a change

TEST(Access, AChangeIsTheSameInEveryCopy) {
    Access a;
    Ban ban;
    ban.key = kAlice, ban.who = "Alice", ban.source = "Server", ban.reason = "", ban.has_reason = true;
    ban.created_ms = 5, ban.expires_ms = 7;
    EXPECT_TRUE(a.apply(Setting::kBanned, kAlice, ban_word(ban)));
    ASSERT_TRUE(a.bans.find(kAlice));
    EXPECT_EQ(a.bans.find(kAlice)->source, "Server");
    EXPECT_TRUE(a.bans.find(kAlice)->has_reason);
    EXPECT_EQ(a.bans.find(kAlice)->expires_ms, 7);
    EXPECT_FALSE(a.banned(kAlice, 8));
    EXPECT_TRUE(a.banned(kAlice, 7));
    EXPECT_FALSE(a.ip_bans.find(kAlice));
    EXPECT_TRUE(a.apply(Setting::kBanned, kAlice, ban_word()));
    EXPECT_FALSE(a.bans.find(kAlice));
    // A word that is cut short changes nothing.
    std::vector<u8> word = ban_word(ban);
    for (usize n = 0; n < word.size() - ban.reason.size(); ++n)
        a.apply(Setting::kBannedIp, kBob, std::span<const u8>(word).first(n));
    EXPECT_EQ(a.ip_bans.size(), 0u);
    EXPECT_TRUE(a.apply(Setting::kWhitelisted, kBob, allowed_word(true, "Bob")));
    EXPECT_TRUE(a.apply(Setting::kWhitelisted, kCarol, allowed_word(true, "")));
    std::vector<Allowed> all;
    ASSERT_TRUE(read_whitelist_word(whitelist_word(a.whitelist), all));
    EXPECT_EQ(all.size(), 2u);
    EXPECT_FALSE(read_whitelist_word(std::span<const u8>(whitelist_word(a.whitelist)).subspan(1), all));
    EXPECT_TRUE(a.apply(Setting::kWhitelisted, kBob, allowed_word(false, {})));
    EXPECT_FALSE(a.whitelist.find(kBob));
    const i64 on = 1;
    EXPECT_TRUE(a.apply(Setting::kUseWhitelist, {}, {reinterpret_cast<const u8*>(&on), sizeof on}));
    EXPECT_TRUE(a.use_whitelist);
    EXPECT_FALSE(a.apply(Setting::kDifficulty, {}, {}));
}

// ---------------------------------------------------------------------------- at the door

TEST(Access, ALoginIsRefusedInVanillasOrder) {
    const Zone utc("UTC0");
    const Address home = at("10.0.0.7");
    const i64 now = k2020;
    Access a;
    std::vector<Op> ops{{kBob, "Bob", 4, false}};
    const auto key = [&](const Uuid& who, const Address& from) { return std::string(refusal(a, ops, who, from, now).key); };
    EXPECT_EQ(key(kAlice, home), "");
    // By address, for ever and without a reason.
    Ban ban;
    ban.key = home, ban.who = "10.0.0.7";
    a.ip_bans.put(ban);
    EXPECT_EQ(key(kAlice, home), "multiplayer.disconnect.banned_ip.reason");
    EXPECT_EQ(key(kAlice, at("::ffff:10.0.0.7")), "multiplayer.disconnect.banned_ip.reason");
    EXPECT_EQ(key(kAlice, at("10.0.0.8")), "");
    EXPECT_EQ(key(kAlice, Address{}), "");  // (it is not known: whoever asks says what that means)
    EXPECT_EQ(
        refusal(a, ops, kAlice, home, now).json(),
        R"({"translate":"multiplayer.disconnect.banned_ip.reason","with":[{"translate":"multiplayer.disconnect.banned.reason.default"}]})");
    // The whitelist is asked before that: of who is on it, and of an operator, it is nothing.
    a.use_whitelist = true;
    EXPECT_EQ(key(kAlice, home), "multiplayer.disconnect.not_whitelisted");
    EXPECT_EQ(refusal(a, ops, kAlice, home, now).json(), R"({"translate":"multiplayer.disconnect.not_whitelisted"})");
    EXPECT_EQ(key(kBob, at("10.0.0.8")), "");
    EXPECT_EQ(key(kBob, home), "multiplayer.disconnect.banned_ip.reason");
    a.whitelist.put({kAlice, "Alice"});
    EXPECT_EQ(key(kAlice, home), "multiplayer.disconnect.banned_ip.reason");
    EXPECT_EQ(key(kAlice, at("10.0.0.8")), "");
    // Who is banned is told that before anything else, an operator too: why, and until when.
    ban = {};
    ban.key = kBob, ban.who = "Bob", ban.has_reason = true, ban.reason = "say \"please\"\n", ban.expires_ms = now;
    a.bans.put(ban);
    const Refusal no = refusal(a, ops, kBob, home, now);
    EXPECT_EQ(no.json(),
              R"({"translate":"multiplayer.disconnect.banned.reason","with":["say \"please\"\n"],)"
              R"("extra":[{"translate":"multiplayer.disconnect.banned.expiration","with":["2020-01-01 at 00:00:00 UTC"]}]})");
    EXPECT_NE(no.text().plain().find("say \"please\""), std::string::npos) << no.text().plain();
    EXPECT_NE(no.text().plain().find("2020-01-01 at 00:00:00 UTC"), std::string::npos) << no.text().plain();
    // ...and a millisecond later it is over.
    EXPECT_FALSE(refusal(a, ops, kBob, at("10.0.0.8"), now + 1));
    EXPECT_FALSE(bypasses_limit(ops, kBob));
    ops[0].bypasses_player_limit = true;
    EXPECT_TRUE(bypasses_limit(ops, kBob));
    EXPECT_FALSE(bypasses_limit(ops, kAlice));
}

TEST(Access, WhatIsTypedIsKeptAsText) {
    EXPECT_EQ(kept_text("as it is \xC3\xA9"), "as it is \xC3\xA9");
    EXPECT_EQ(kept_text("half \xC3"), "half \xEF\xBF\xBD");
    std::string longest(kMostTyped - 1, 'x');
    EXPECT_EQ(kept_text(longest + "\xC3\xA9"), longest);  // (not half a letter)
    EXPECT_EQ(kept_text(longest + "y").size(), kMostTyped);
    // What a login is told of a reason somebody wrote into the file is no longer than that either.
    Access a;
    Ban ban;
    ban.key = kAlice, ban.has_reason = true, ban.reason = std::string(300'000, 'r');
    a.bans.put(ban);
    EXPECT_LT(refusal(a, {}, kAlice, {}, 0).json().size(), kMostTyped + 200);
}

// ---------------------------------------------------------------------------- names

TEST(Names, ANameIsKnownByWhoCameWithIt) {
    TempDir tmp;
    Names names;
    names.open(tmp.path + "/usercache.json", false, "");
    Profile who;
    EXPECT_FALSE(names.cached("alice", who));
    EXPECT_EQ(names.joined(kAlice, "Alice"), "Alice");
    ASSERT_TRUE(names.cached("aLICE", who));
    EXPECT_EQ(who.uuid, kAlice);
    EXPECT_EQ(who.name, "Alice");
    // She comes back under another name: that is said, and both lead to her.
    EXPECT_EQ(names.joined(kAlice, "Alicia"), "Alice");
    ASSERT_TRUE(names.cached("alicia", who));
    EXPECT_EQ(who.uuid, kAlice);
    ASSERT_TRUE(names.cached("alice", who));
    EXPECT_EQ(who.uuid, kAlice);
    // Another takes the old one.
    EXPECT_EQ(names.joined(kBob, "alice"), "alice");
    ASSERT_TRUE(names.cached("Alice", who));
    EXPECT_EQ(who.uuid, kBob);
    // In offline mode a name nobody came with is a profile, that of the name as it is written, and known from then on.
    EXPECT_FALSE(names.worth_asking("Carol"));
    ASSERT_TRUE(names.offline("Carol", who));
    EXPECT_EQ(who.uuid, crypto::offline_uuid("Carol"));
    ASSERT_TRUE(names.cached("CAROL", who));
    EXPECT_EQ(who.name, "Carol");
}

TEST(Names, TheFileIsVanillas) {
    const Zone utc("UTC0");
    TempDir tmp;
    const std::string path = tmp.path + "/usercache.json";
    // (writeGameProfile, in one line; who was asked for last stands first.)
    put_file(path, R"([{"uuid":"01234567-89ab-cdef-8edc-ba9876543210","name":"Alice","expiresOn":"2999-01-01 00:00:00 +0000"},)"
                   R"({"uuid":"00000000-0000-0002-0000-000000000002","name":"Bob","expiresOn":"2020-01-01 00:00:00 +0000"},)"
                   R"({"uuid":"00000000-0000-0003-0000-000000000003","name":"alice","expiresOn":"2999-01-01 00:00:00 +0000"},)"
                   R"({"uuid":"nobody","name":"x","expiresOn":"2999-01-01 00:00:00 +0000"},{"name":"y"},7])");
    Names names;
    names.open(path, false, "");
    std::string json;
    EXPECT_FALSE(names.take_unsaved(json));  // (nothing is new)
    Profile who;
    ASSERT_TRUE(names.cached("alice", who));
    EXPECT_EQ(who.uuid, kAlice);             // of two with one name the one that was asked for last
    EXPECT_FALSE(names.cached("bob", who));  // ...and one that is over is asked for again
    ASSERT_TRUE(names.take_unsaved(json));
    EXPECT_EQ(json, R"([{"uuid":"01234567-89ab-cdef-8edc-ba9876543210","name":"Alice","expiresOn":"2999-01-01 00:00:00 +0000"},)"
                    R"({"uuid":"00000000-0000-0003-0000-000000000003","name":"alice","expiresOn":"2999-01-01 00:00:00 +0000"}])");
    EXPECT_FALSE(names.take_unsaved(json));
    put_file(path, "[{");
    Names anew;
    anew.open(path, false, "");  // a cache that cannot be read is an empty one
    EXPECT_FALSE(anew.cached("alice", who));
}

// Names without end - an offline server takes any - do not stay without end, and a thousand are written.
TEST(Names, OnlySoManyAreHeld) {
    TempDir tmp;
    Names names;
    names.open(tmp.path + "/usercache.json", false, "");
    for (u32 i = 1; i <= 4100; ++i) names.joined({i, i}, "P" + std::to_string(i));
    Profile who;
    EXPECT_FALSE(names.cached("P1", who));
    EXPECT_FALSE(names.cached("P3001", who));
    EXPECT_TRUE(names.cached("P3002", who));
    EXPECT_TRUE(names.cached("P4100", who));
    std::string json;
    ASSERT_TRUE(names.take_unsaved(json));
    usize n = 0;
    for (usize i = json.find("expiresOn"); i != std::string::npos; i = json.find("expiresOn", i + 1)) ++n;
    EXPECT_EQ(n, 1000u);
}

// Online, and nobody there to be asked (the port is one that refuses: the discard service's, on this machine): an answer comes
// all the same, and it is that nobody is known by that name.
TEST(Names, WhoCannotBeAskedForIsNobody) {
    TempDir tmp;
    Names names;
    names.open(tmp.path + "/usercache.json", true, "http://127.0.0.1:9");
    Profile who;
    EXPECT_FALSE(names.offline("Carol", who));
    EXPECT_TRUE(names.worth_asking("Carol"));
    for (const char* no : {"", ".", "..", "a name", "seventeen_letters", "Zo\xC3\xAB"})
        EXPECT_FALSE(names.worth_asking(no)) << no;
    const u64 question = names.ask("Carol");
    for (u32 i = 0; i < 20000 && !names.answered(question); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    EXPECT_TRUE(names.answered(question));
    EXPECT_FALSE(names.cached("Carol", who));
}

// ---------------------------------------------------------------------------- what is suggested

// `=@banned`: the game is asked for the list by its name, and each of its texts is held against what is typed, whatever the case
// (SharedSuggestionProvider.suggest: from the beginning, or behind a '_', a '.' or a '/').
TEST(Access, AListOfTheGamesIsSuggested) {
    cmd::Registry r;
    r.add("pardon <targets:profile=@banned>", cmd::kAdmins, [](cmd::Invocation&) { return 1; });
    const auto ask = [](void* ctx, const cmd::Registry::Asked& asked, std::vector<std::string>& out) {
        *static_cast<std::string*>(ctx) = asked.list;
        out = {"Bob", "alice", "Al_Bobson"};
    };
    std::string list;
    cmd::Registry::Suggestions got;
    r.suggest("pardon ", cmd::kAdmins, ask, &list, got);
    EXPECT_EQ(list, "banned");
    EXPECT_EQ(got.start, 7u);
    EXPECT_EQ(got.texts, (std::vector<std::string>{"Al_Bobson", "alice", "Bob"}));
    r.suggest("pardon b", cmd::kAdmins, ask, &list, got);
    EXPECT_EQ(got.texts, (std::vector<std::string>{"Al_Bobson", "Bob"}));
    r.suggest("pardon ", cmd::kGamemasters, ask, &list, got);
    EXPECT_TRUE(got.texts.empty());
}
