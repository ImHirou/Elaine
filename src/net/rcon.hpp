// SPDX-License-Identifier: GPL-3.0-or-later
// What the remote console speaks, and the server list's old question: the bytes, and who is let near the password. Nothing here
// has a socket or a clock (server/remote_console.cpp has both): docs/conventions/remote-console.md.
//
// RCON (net.minecraft.server.rcon.thread.RconClient): a packet is its length, an id that comes back with the answer, a type - all
// three little endian -, a text and two noughts. The query (QueryThreadGs4: GameSpy's protocol, the fourth): datagrams, big
// endian but for one port.
#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "base/types.hpp"

namespace net::rcon {

enum Type : i32 {
    kResponseValue = 0,  // SERVERDATA_RESPONSE_VALUE
    kExecCommand = 2,    // SERVERDATA_EXECCOMMAND
    kAuthResponse = 2,   // SERVERDATA_AUTH_RESPONSE
    kAuth = 3,           // SERVERDATA_AUTH
};
inline constexpr i32 kAuthFailure = -1;  // SERVERDATA_AUTH_FAILURE: the id of an answer to who is not let in

// The most a packet's length may say. Vanilla reads 1460 bytes at once and hangs up on what is longer, or is there in two pieces
// (PktUtils.MAX_PACKET_SIZE). Until the password has been given it is the same here; whoever has given it may send a line as
// long as the server's own console takes.
inline constexpr u32 kMostOfStranger = 1460 - 4;
inline constexpr u32 kMostText = 32500;
inline constexpr u32 kMostKnown = kMostText + 10;

struct Request {
    i32 id = 0;
    i32 type = 0;
    // "new String(b, offset, i - offset)": what stands before the first nought, and never the packet's last byte. False: the
    // packet ends where its text would begin, and vanilla, which counts one less than nothing there, hangs up when it wants it.
    bool has_text = false;
    std::string_view text;  // a view of what was read
};
enum class Read : u8 {
    kMore,    // the packet is not all there yet
    kPacket,  // `out`, in the first `used` bytes
    kBad,     // no packet begins like this: its connection is closed
};
// The packet `in` begins with; `most`: how long it may say it is.
Read read(std::span<const u8> in, u32 most, Request& out, usize& used);

// RconClient.send: one packet behind what `out` has.
void put(std::string& out, i32 id, i32 type, std::string_view text);
// RconClient.sendCmdResponse: 4096 characters a packet, the last of them what is left; one that says nothing where there is
// nothing to say. A character is a Java one: beyond the BMP a letter is two, and where vanilla would cut such a letter in half
// (and send a '?' for either half), it is the next packet's here.
inline constexpr u32 kMostInAnswer = 4096;
void put_answer(std::string& out, i32 id, std::string_view text);

// Whether `given` is `kept`, in a time that says nothing of how much of it is right. (Of how long `given` is, whoever sent it
// knows.)
bool same_secret(std::string_view given, std::string_view kept);

// Whose an address is, to whoever counts by them: one IPv4 address, or an IPv6 network of 64 bits - whoever has one has all of
// it.
Uuid network_of(const Uuid& address);

// Who has tried a wrong password, and how long the next one from there waits before it is looked at - ours: vanilla answers as
// fast as it is asked. The first few wrong ones cost nothing; each behind them doubles the wait of the next, whichever connection
// it comes by, a right one's too. One that was wrong already is not counted again: it teaches nobody anything, and is what a
// program does that was given an old password - on the machine, as a rule, that its admin comes from as well. And of all of them
// together so many are counted a second, and then nobody's is looked at until it is over: whoever has a million networks has no
// more tries by that.
class Door {
  public:
    static constexpr u32 kFree = 5;
    static constexpr u64 kFirstWaitNs = 1'000'000'000ull, kLongestWaitNs = 16'000'000'000ull;
    static constexpr u64 kForgottenNs = 600'000'000'000ull;  // as long without a wrong one
    static constexpr usize kMostKept = 256;  // (of more networks than this, whose last wrong one is the longest ago is let go)
    static constexpr usize kKnownWrong = 8;  // of each network the last of them, by their digests
    static constexpr u32 kMostASecond = 10;

    u64 opens_at(const Uuid& address) const;  // 0, or a time that has passed: at once
    void wrong(const Uuid& address, std::string_view given, u64 now);
    void right(const Uuid& address);

  private:
    struct Tried {
        Uuid from;
        u32 wrong = 0;
        u64 last = 0, opens = 0;
        u64 known[kKnownWrong] = {};  // (0: none)
    };
    std::vector<Tried> tried_;
    u64 second_ = 0, shut_until_ = 0;  // since when `in_second_` are counted, and until when nobody's is looked at
    u32 in_second_ = 0;
};

}  // namespace net::rcon

namespace net::query {

// QueryThreadGs4.processPacket.
enum class Asks : u8 {
    kNothing,    // no question of this protocol: there is no answer
    kChallenge,  // type 9: a token, which every other question has to bring along
    kStatus,     // type 0
    kRules,      // type 0 of fifteen bytes ("15 != packet.getLength()"): all there is to know
};
struct Question {
    Asks asks = Asks::kNothing;
    u8 ident[4] = {};  // whatever the asker calls this conversation by
    i32 token = 0;
};
Question read(std::span<const u8> datagram);

// What is told. (`names`: in the order of PlayerList.players.)
struct Server {
    std::string motd, world, version, plugins, host_ip;
    u32 max_players = 0;
    u16 port = 0;
};
// RequestChallenge: "\t", the ident, the token in digits, a nought.
std::string challenge(const u8 (&ident)[4], i32 token);
std::string status(const u8 (&ident)[4], const Server& s, usize online);
// buildRuleResponse. Of names that do not fit a datagram the rest is left out (vanilla: the send fails, and nobody is answered).
inline constexpr usize kMostAnswer = 65000;
std::string rules(const u8 (&ident)[4], const Server& s, const std::vector<std::string>& names);

// The tokens: none is kept. One is what a secret of this server's makes of who asks and of the half minute it is in, and is good
// until the next is over - so nobody can fill a table, and nobody is told anything at an address where a token was not read.
// (Vanilla draws a number, keeps it by the address, and means to throw it away within half a minute; it compares two clocks there
// that have nothing to do with one another - "new Date().getTime()", "Util.getMillis()" - and never does.)
class Tokens {
  public:
    Tokens();
    static constexpr u64 kStepNs = 30'000'000'000ull;
    i32 make(const Uuid& address, u16 port, u64 now) const { return at(address, port, now / kStepNs); }
    bool holds(i32 token, const Uuid& address, u16 port, u64 now) const {
        const u64 step = now / kStepNs;
        return token == at(address, port, step) || (step > 0 && token == at(address, port, step - 1));
    }

  private:
    i32 at(const Uuid& address, u16 port, u64 step) const;
    u8 secret_[32];
};

}  // namespace net::query
