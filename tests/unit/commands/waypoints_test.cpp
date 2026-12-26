// SPDX-License-Identifier: GPL-3.0-or-later
// The locator bar without a game (server/waypoints.hpp): its packet, which of the three kinds a pair is and when it gives way to
// another, how far one goes before its receivers hear of it - and the table, which asks nobody it need not, against a plain
// double loop over every pair, on random walks.
#include <gtest/gtest.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <map>
#include <random>
#include <string>
#include <vector>

#include "entity/waypoint_icon.hpp"
#include "phys/mth.hpp"
#include "proto/packets.hpp"
#include "server/waypoints.hpp"

using namespace server;
using Wp = proto::cb::TrackedWaypoint;

namespace {

constexpr i32 kThreshold = 256;  // as server.properties has it

std::string hex(std::span<const u8> bytes) {
    std::string s;
    char one[4];
    for (const u8 b : bytes) std::snprintf(one, sizeof one, "%02x", b), s += one;
    return s;
}
std::string encoded(const Wp& packet) {
    std::vector<u8> bytes(packet.bound() + 64);
    const u8* const end = packet.encode(bytes.data());
    EXPECT_LE(static_cast<usize>(end - bytes.data()), packet.bound());
    return hex({bytes.data(), end});
}

// ClientboundTrackedWaypointPacket, read field by field: a line for each.
std::vector<std::string> read(base::ByteBuf& stream) {
    std::vector<std::string> lines;
    proto::Reader r(stream.data, stream.len);
    while (r.ok && r.remaining()) {
        const u32 n = r.varint();
        proto::Reader f(r.bytes(n));
        EXPECT_EQ(f.u8v(), 0);  // stored, not deflated
        EXPECT_EQ(f.varint(), proto::ids::play::cb::kWaypoint);
        static constexpr const char* kOperations[] = {"track", "untrack", "update"};
        const u32 op = f.varint();
        std::string line = op < 3 ? kOperations[op] : "?";
        EXPECT_TRUE(f.boolean());
        const Uuid id = f.uuid();
        EXPECT_EQ(id.hi, 0xABCDull);
        line += " " + std::to_string(id.lo);
        const u32 length = f.varint();
        const std::span<const u8> style = f.bytes(length);
        line += " " + std::string(style.begin(), style.end());
        if (f.boolean()) {
            const u32 red = f.u8v(), green = f.u8v(), blue = f.u8v();
            line += " #" + std::to_string(red << 16 | green << 8 | blue);
        }
        switch (f.varint()) {
            case 0: line += " empty"; break;
            case 1:
                line += " block";
                for (u32 i = 0; i < 3; ++i) line += " " + std::to_string(static_cast<i32>(f.varint()));
                break;
            case 2:
                line += " chunk";
                for (u32 i = 0; i < 2; ++i) line += " " + std::to_string(static_cast<i32>(f.varint()));
                break;
            case 3: line += " azimuth " + std::to_string(std::bit_cast<u32>(f.f32())); break;
            default: line += " ?";
        }
        EXPECT_TRUE(f.ok && f.remaining() == 0) << line;
        lines.push_back(std::move(line));
    }
    EXPECT_TRUE(r.ok);
    stream.clear();
    return lines;
}

// ServerWaypointManager and WaypointTransmitter as they are written: a connection a pair, every pair asked. A pass asks each
// once, where everybody is by then.
class Plain {
  public:
    struct Receiver {
        double x = 0, y = 0, z = 0, range = 6.0E7;
        i32 cx = 0, cz = 0, view = 10;
        bool in = false, spectator = false, asked = false, anew = false;
        std::vector<u32> on;
        i64 self = -1;
        std::vector<std::string> told;
    };
    struct Source {
        double x = 0, y = 0, z = 0, range = 6.0E7;
        bool live = false, ticked = false, spectator = false, moved = false, anew = false;
        std::string look = "minecraft:default";
        i32 bx() const { return static_cast<i32>(std::floor(x)); }
        i32 by() const { return static_cast<i32>(std::floor(y)); }
        i32 bz() const { return static_cast<i32>(std::floor(z)); }
    };
    struct Connection {
        enum { kBlock, kChunk, kAzimuth } kind;
        i32 x, y, z;
        float angle;
    };
    std::vector<Receiver> receivers;
    std::vector<Source> sources;
    std::map<std::pair<u32, u32>, Connection> connections;

    void untrack(u32 s) {
        for (u32 r = 0; r < receivers.size(); ++r) disconnect(r, s);
        sources[s] = {};
        for (Receiver& r : receivers)
            if (r.self == s) r.self = -1;
    }
    void remove_player(u32 r) {
        for (u32 s = 0; s < sources.size(); ++s) disconnect(r, s);
        receivers[r].in = receivers[r].asked = receivers[r].anew = false;
    }
    void pass() {
        for (u32 r = 0; r < receivers.size(); ++r) {
            for (u32 s = 0; s < sources.size(); ++s) {
                Receiver& to = receivers[r];
                const Source& of = sources[s];
                if (!of.live || to.self == s) continue;
                const auto had = connections.find({r, s});
                if (to.anew || (of.anew && to.in))
                    create(r, s);
                else if (had != connections.end() && (of.moved || to.asked))
                    update(r, s, had->second);
                else if (had == connections.end() && ((of.moved && to.in) || to.asked))
                    create(r, s);
            }
        }
        for (Receiver& r : receivers) r.asked = r.anew = false;
        for (Source& s : sources) s.moved = s.anew = false;
    }

  private:
    void disconnect(u32 r, u32 s) {
        if (connections.erase({r, s})) say(r, "untrack " + std::to_string(s + 1) + " minecraft:default empty");
    }
    void say(u32 r, std::string line) { receivers[r].told.push_back(std::move(line)); }
    static float distance(const Source& s, const Receiver& r) {
        const float xd = static_cast<float>(s.x - r.x), yd = static_cast<float>(s.y - r.y), zd = static_cast<float>(s.z - r.z);
        return static_cast<float>(std::sqrt(static_cast<double>(xd * xd + yd * yd + zd * zd)));
    }
    bool ignores(u32 s, const Receiver& r) const {
        if (r.spectator) return false;
        const Source& of = sources[s];
        if (of.spectator || std::find(r.on.begin(), r.on.end(), s) != r.on.end()) return true;
        return !(static_cast<double>(distance(of, r)) < std::min(of.range, r.range));
    }
    static bool visible(i32 cx, i32 cz, const Receiver& r) {
        const i64 dx = std::max(0, std::abs(cx - r.cx) - 1), dz = std::max(0, std::abs(cz - r.cz) - 1);
        return dx * dx + dz * dz < i64{r.view} * r.view;
    }
    static float azimuth(const Source& s, const Receiver& r) {
        return static_cast<float>(phys::mth_atan2(r.x - s.x, -(r.z - s.z)));
    }
    std::string contents(const Connection& c) const {
        if (c.kind == Connection::kBlock)
            return " block " + std::to_string(c.x) + " " + std::to_string(c.y) + " " + std::to_string(c.z);
        if (c.kind == Connection::kChunk) return " chunk " + std::to_string(c.x) + " " + std::to_string(c.z);
        return " azimuth " + std::to_string(std::bit_cast<u32>(c.angle));
    }
    void create(u32 r, u32 s) {
        const Source& of = sources[s];
        const Receiver& to = receivers[r];
        if (!of.ticked || ignores(s, to)) return disconnect(r, s);
        Connection c{};
        if (!(distance(of, to) <= 332.0f))
            c = {Connection::kAzimuth, 0, 0, 0, azimuth(of, to)};
        else if (!visible(of.bx() >> 4, of.bz() >> 4, to))
            c = {Connection::kChunk, of.bx() >> 4, 0, of.bz() >> 4, 0};
        else
            c = {Connection::kBlock, of.bx(), of.by(), of.bz(), 0};
        connections[{r, s}] = c;
        say(r, "track " + std::to_string(s + 1) + " " + of.look + contents(c));
    }
    void update(u32 r, u32 s, Connection& c) {
        const Source& of = sources[s];
        const Receiver& to = receivers[r];
        const i32 cx = of.bx() >> 4, cz = of.bz() >> 4;
        bool broken = ignores(s, to), news = false;
        Connection now = c;
        if (c.kind == Connection::kBlock) {
            const i32 far = std::abs(of.bx() - c.x) + std::abs(of.by() - c.y) + std::abs(of.bz() - c.z);
            broken |= far > 1, news = far > 0;
            now.x = of.bx(), now.y = of.by(), now.z = of.bz();
        } else if (c.kind == Connection::kChunk) {
            const i32 far = std::max(std::abs(cx - c.x), std::abs(cz - c.z));
            broken |= far > 1 || visible(c.x, c.z, to), news = far > 0;
            now.x = cx, now.z = cz;
        } else {
            broken |= visible(cx, cz, to) || distance(of, to) <= 332.0f;
            now.angle = azimuth(of, to);
            news = std::fabs(now.angle - c.angle) > 0.008726646f;
        }
        if (broken) return create(r, s);
        if (!news) return;
        c = now;
        say(r, "update " + std::to_string(s + 1) + " " + of.look + contents(c));
    }
};

// The two side by side: what is done to the one is done to the other, and after every pass everybody was told the same.
struct Both {
    Waypoints table;
    Plain plain;
    std::vector<base::ByteBuf> streams;
    std::vector<base::ByteBuf*> outs;
    u64 said = 0;

    explicit Both(u32 receivers) : plain{}, streams(receivers) {
        for (u32 r = 0; r < receivers; ++r) table.seat(), outs.push_back(&streams[r]);
        plain.receivers.resize(receivers);
        for (u32 r = 0; r < receivers; ++r) table.set_receive_range(r, 6.0E7), receive(r);
    }
    void receive(u32 r) {
        table.receive(r);
        plain.receivers[r].in = plain.receivers[r].anew = true;
    }
    u32 add(double x, double y, double z, i64 self = -1) {
        u32 s = 0;
        while (s < plain.sources.size() && plain.sources[s].live) ++s;
        if (s == plain.sources.size()) plain.sources.emplace_back();
        plain.sources[s] = {};
        plain.sources[s].x = x, plain.sources[s].y = y, plain.sources[s].z = z;
        plain.sources[s].live = plain.sources[s].anew = true;
        EXPECT_EQ(table.add(s, {0xABCD, s + 1}, x, y, z, self < 0 ? Waypoints::kNone : static_cast<u32>(self)), s);
        table.set_transmit_range(s, 6.0E7);
        table.remake(s);
        if (self >= 0) plain.receivers[static_cast<usize>(self)].self = s;
        return s;
    }
    void tick(u32 s) { table.set_ticked(s), plain.sources[s].ticked = true; }
    void remove(u32 s) { table.remove(s, outs.data(), kThreshold), plain.untrack(s); }
    void place(u32 s, double x, double y, double z) {
        Plain::Source& of = plain.sources[s];
        of.moved |= x != of.x || y != of.y || z != of.z;
        of.x = x, of.y = y, of.z = z;
        table.place(s, x, y, z);
    }
    // Where a receiver is; its view is around it - or around where it was, if that is a chunk away at the most (`behind`: who is
    // carried has its view follow with the next loop).
    void hear(u32 r, double x, double y, double z, bool nudged = false, bool behind = false) {
        Plain::Receiver& to = plain.receivers[r];
        to.asked |= to.range > 0 && (nudged || x != to.x || y != to.y || z != to.z);
        to.x = x, to.y = y, to.z = z;
        const i32 cx = static_cast<i32>(std::floor(x / 16)), cz = static_cast<i32>(std::floor(z / 16));
        if (!behind || std::abs(cx - to.cx) > 1 || std::abs(cz - to.cz) > 1) to.cx = cx, to.cz = cz;
        if (nudged) table.nudge(r);
        table.hear(r, x, y, z, to.cx, to.cz, to.view, to.spectator);
        for (const u32 s : to.on) table.carriers(r).push_back(s);
    }
    void range(u32 s, double range) { plain.sources[s].range = range, table.set_transmit_range(s, range); }
    void spectator(u32 s, bool on) { plain.sources[s].spectator = on, table.set_spectator(s, on); }

    ::testing::AssertionResult pass() {
        table.pass(outs.data(), kThreshold);
        plain.pass();
        return same();
    }
    ::testing::AssertionResult same() {
        for (u32 r = 0; r < plain.receivers.size(); ++r) {
            std::vector<std::string> is = read(streams[r]), wants = std::exchange(plain.receivers[r].told, {});
            said += wants.size();
            std::sort(is.begin(), is.end()), std::sort(wants.begin(), wants.end());
            if (is == wants) continue;
            ::testing::AssertionResult no = ::testing::AssertionFailure();
            no << "receiver " << r << "\n";
            for (const std::string& l : is)
                if (!std::binary_search(wants.begin(), wants.end(), l)) no << "  told, and should not be: " << l << "\n";
            for (const std::string& l : wants)
                if (!std::binary_search(is.begin(), is.end(), l)) no << "  not told: " << l << "\n";
            if (is.size() != wants.size()) no << "  " << is.size() << " packets for " << wants.size() << "\n";
            return no;
        }
        return ::testing::AssertionSuccess();
    }
    // One receiver, and what it is told by the next pass.
    std::vector<std::string> told(u32 r = 0) {
        table.pass(outs.data(), kThreshold);
        plain.pass();
        const std::vector<std::string> wants = std::exchange(plain.receivers[r].told, {}), is = read(streams[r]);
        EXPECT_EQ(is, wants);
        return is;
    }
};

using Lines = std::vector<std::string>;

}  // namespace

TEST(Waypoints, PacketLayout) {
    const Uuid who{0x0123456789ABCDEFull, 0xFEDCBA9876543210ull};
    const std::string id = "010123456789abcdeffedcba9876543210";
    const std::string standard = "116d696e6563726166743a64656661756c74";  // 17, "minecraft:default"
    EXPECT_EQ(encoded({Wp::kTrack, who, "minecraft:default", false, 0, Wp::kBlock, 1, -1, 300, 0}),
              "00" + id + standard + "00" + "01" + "01" + "ffffffff0f" + "ac02");
    EXPECT_EQ(encoded({Wp::kUpdate, who, "minecraft:bowtie", true, 0xFF8040C0, Wp::kChunk, -2, 77, 5, 0}),
              "02" + id + "106d696e6563726166743a626f77746965" + "018040c0" + "02" + "feffffff0f" + "05");
    EXPECT_EQ(encoded({Wp::kTrack, who, "minecraft:default", false, 0, Wp::kAzimuth, 0, 0, 0, -1.5f}),
              "00" + id + standard + "00" + "03" + "bfc00000");
    EXPECT_EQ(encoded({Wp::kUntrack, who, "minecraft:default", false, 0, Wp::kEmpty}), "01" + id + standard + "00" + "00");
}

// makeWaypointConnectionWith: farther than 332 blocks the way there, else out of view the chunk, else the block.
TEST(Waypoints, TheKindGoesByHowFar) {
    Both b(1);
    b.hear(0, 0.5, 64, 0.5);
    const u32 near = b.add(100.5, 70, -3.5), out_of_view = b.add(200.5, 64, 0.5), far = b.add(0.5, 64, 332.75);
    for (const u32 s : {near, out_of_view, far}) b.tick(s);
    // (atan2(0, 332.25): straight ahead)
    EXPECT_EQ(b.told(), (Lines{"track 1 minecraft:default block 100 70 -4", "track 2 minecraft:default chunk 12 0",
                               "track 3 minecraft:default azimuth 0"}));
    EXPECT_EQ(b.table.kind(0, near), Waypoints::kBlock);
    EXPECT_EQ(b.table.kind(0, out_of_view), Waypoints::kChunk);
    EXPECT_EQ(b.table.kind(0, far), Waypoints::kAzimuth);
    // Three hundred and thirty-two are not really far; and from below, a height is as far as anything.
    b.place(far, 0.5, 64, 332.5);
    EXPECT_EQ(b.told(), (Lines{"track 3 minecraft:default chunk 0 20"}));
    b.place(near, 0.5, 400, 0.5);
    EXPECT_EQ(b.table.kind(0, near), Waypoints::kBlock);
    EXPECT_EQ(b.told().size(), 1u);
    EXPECT_EQ(b.table.kind(0, near), Waypoints::kAzimuth);
    // ...which is in view, and so is told anew whenever it is asked (EntityAzimuthConnection.isBroken: isChunkVisible).
    b.hear(0, 0.5, 64, 0.5, true);
    EXPECT_EQ(b.told(), (Lines{"track 1 minecraft:default azimuth 0"}));
}

// Nobody is told of who has had no tick, of itself, or of who is out of a range; and whoever is no more in it is forgotten.
TEST(Waypoints, WhoIsNotOnTheBar) {
    Both b(2);
    b.hear(0, 0.5, 64, 0.5), b.hear(1, 5.5, 64, 0.5);
    const u32 self = b.add(0.5, 64, 0.5, 0), fresh = b.add(3.5, 64, 0.5), hidden = b.add(4.5, 64, 0.5);
    b.tick(self), b.tick(hidden);
    b.range(hidden, 0.0);
    ASSERT_TRUE(b.pass());
    EXPECT_EQ(b.table.kind(0, self), Waypoints::kNobody);
    EXPECT_EQ(b.table.kind(1, self), Waypoints::kBlock);
    EXPECT_EQ(b.table.kind(0, fresh), Waypoints::kNobody);
    EXPECT_EQ(b.table.kind(0, hidden), Waypoints::kNobody);
    b.range(self, 5.0);  // "source.distanceTo(receiver) < broadcastRange": five blocks away is out of five
    b.hear(1, 5.5, 64, 0.5, true);
    EXPECT_EQ(b.told(1), (Lines{"untrack 1 minecraft:default empty"}));
    b.range(self, 5.001);
    EXPECT_EQ(b.told(1), Lines{});  // (nothing is asked where nobody moves)
    b.hear(1, 5.5, 64, 0.5, true);
    EXPECT_EQ(b.told(1), (Lines{"track 1 minecraft:default block 0 64 0"}));
    // A spectator sees who is out of every range, and is seen by spectators alone.
    b.plain.receivers[1].spectator = true;
    b.hear(1, 5.5, 64, 0.5, true);
    EXPECT_EQ(b.told(1), (Lines{"track 3 minecraft:default block 4 64 0"}));
    b.spectator(self, true);
    b.hear(1, 5.5, 64, 0.5, true);
    EXPECT_EQ(b.told(1), Lines{});
    b.plain.receivers[1].spectator = false;
    b.hear(1, 5.5, 64, 0.5, true);
    EXPECT_EQ(b.told(1), (Lines{"untrack 1 minecraft:default empty", "untrack 3 minecraft:default empty"}));
}

// EntityBlockConnection: a block further is an update, two at once - a corner is that too - a new one.
TEST(Waypoints, ABlockAtATime) {
    Both b(1);
    b.hear(0, 0.5, 64, 0.5);
    const u32 s = b.add(10.1, 64, 10.1);
    b.tick(s);
    ASSERT_TRUE(b.pass());
    b.place(s, 10.9, 64.9, 10.9);
    EXPECT_EQ(b.told(), Lines{});
    b.place(s, 11.0, 64.9, 10.9);
    EXPECT_EQ(b.told(), (Lines{"update 1 minecraft:default block 11 64 10"}));
    b.place(s, 12.0, 64.9, 11.0);
    EXPECT_EQ(b.told(), (Lines{"track 1 minecraft:default block 12 64 11"}));
    // One that goes away step by step stays a block, however far: nothing of that connection asks for the view.
    for (i32 x = 13; x <= 400; ++x) {
        b.place(s, x + 0.5, 64.9, 11.0);
        ASSERT_EQ(b.told().size(), 1u);
    }
    EXPECT_EQ(b.table.kind(0, s), Waypoints::kBlock);
    b.place(s, 402.5, 64.9, 11.0);
    ASSERT_TRUE(b.pass());
    EXPECT_EQ(b.table.kind(0, s), Waypoints::kAzimuth);
}

// EntityChunkConnection: broken where the chunk it was told last is one of the view - so who walks into that is told of as a
// chunk once more, and as a block with the next step.
TEST(Waypoints, AChunkAtATime) {
    Both b(1);
    b.hear(0, 8.0, 64, 8.0);
    const u32 s = b.add(193.0, 64, 8.0);  // chunk 12: one more than ten, and one that is not counted
    b.tick(s);
    EXPECT_EQ(b.told(), (Lines{"track 1 minecraft:default chunk 12 0"}));
    b.place(s, 192.1, 64, 8.0);
    EXPECT_EQ(b.told(), Lines{});
    b.place(s, 176.0, 64, 8.0);
    EXPECT_EQ(b.told(), (Lines{"update 1 minecraft:default chunk 11 0"}));
    b.place(s, 175.9, 64, 8.0);
    EXPECT_EQ(b.told(), (Lines{"update 1 minecraft:default chunk 10 0"}));
    b.place(s, 175.8, 64, 8.0);
    EXPECT_EQ(b.told(), (Lines{"track 1 minecraft:default block 175 64 8"}));
}

// EntityAzimuthConnection: told where the way there has turned by more than half a degree since it was told - and, as an angle is
// compared and not a way, where it goes over from half a turn to minus that.
TEST(Waypoints, AnAngleAtATime) {
    Both b(1);
    b.hear(0, 0, 64, 0);
    const double r = 1000;
    const auto at = [&](double angle) { return std::pair{-r * std::sin(angle), r * std::cos(angle)}; };
    const auto [x, z] = at(1.0);
    const u32 s = b.add(x, 64, z);
    b.tick(s);
    ASSERT_EQ(b.told().size(), 1u);
    const auto turn = [&](double angle) {
        const auto [nx, nz] = at(angle);
        b.place(s, nx, 64, nz);
        return b.told().size();
    };
    EXPECT_EQ(turn(1.0086), 0u);
    EXPECT_EQ(turn(0.9914), 0u);
    EXPECT_EQ(turn(1.0088), 1u);
    EXPECT_EQ(turn(1.0088 - 0.0086), 0u);
    EXPECT_EQ(turn(1.0088 - 0.0088), 1u);
    turn(3.1415);
    EXPECT_EQ(turn(-3.1415), 1u);
    EXPECT_EQ(turn(-3.1414), 0u);
}

// Eight who are far are asked again when one of them, or whoever looks, can have come to something: to where the angle jumps, to
// what is no more really far, into a view that has grown.
TEST(Waypoints, WhoIsFarIsAskedInTime) {
    Both b(1);
    const auto pace = [&](u32 s, double x, double z, u32 paces) {  // to and fro in one place, until it has been asked there again
        for (u32 i = 0; i < paces; ++i) {
            b.place(s, x + (i & 1 ? 0.2 : 0.0), 64, z);
            ASSERT_EQ(b.told(), Lines{});
        }
        b.place(s, x, 64, z);
        ASSERT_EQ(b.told(), Lines{});
    };
    b.hear(0, 0, 64, 0);
    const u32 s = b.add(6.0, 64, 1000);
    b.tick(s);
    ASSERT_EQ(b.told().size(), 1u);
    for (u32 paces = 40; paces < 60; ++paces) {
        b.place(s, 6.0, 64, 1000);
        ASSERT_TRUE(b.pass());
        b.place(s, 6.0, 64, -1000);
        ASSERT_EQ(b.told().size(), 1u);
        pace(s, 0.5, -1000, paces);
        for (const double x :
             {-0.2, 0.01, -0.01, 0.01}) {  // (atan2(-x, -1000): from nearly minus half a turn to nearly half a turn)
            b.place(s, x, 64, -1000);
            ASSERT_EQ(b.told().size(), 1u) << x;
        }
    }
    for (double z = 332.6; z < 336; z += 0.1) {
        b.place(s, 5, 64, 1000);
        ASSERT_TRUE(b.pass());
        b.place(s, 5, 64, z);
        ASSERT_EQ(b.told().size(), 1u);
        pace(s, 5, z, 40);
        for (double nearer = z; nearer > 331; nearer -= 0.7) {
            b.place(s, 5, 64, nearer);
            ASSERT_TRUE(b.pass()) << z << ", " << nearer;
        }
        ASSERT_EQ(b.table.kind(0, s), Waypoints::kChunk);
    }
    b.place(s, 5, 64, 400);
    ASSERT_TRUE(b.pass());
    b.hear(0, 0, 64, 0, true);
    ASSERT_EQ(b.told(), Lines{});
    b.plain.receivers[0].view = 32;
    b.hear(0, 0, 64, 0, true);
    EXPECT_EQ(b.told().size(), 1u);  // (it is one of its view now, and really far all the same: told anew)
}

// One in view that is really far is told whole whenever it is asked. Out of view it hears of half a degree again - from what it
// was told last, however long ago that was.
TEST(Waypoints, AWayInViewIsToldWhole) {
    Both b(1);
    b.plain.receivers[0].view = 32;
    b.hear(0, 0, 64, 0);
    const u32 s = b.add(0, 64, 400), other = b.add(300, 64, 300);
    b.tick(s), b.tick(other);
    ASSERT_EQ(b.told().size(), 2u);
    for (u32 i = 0; i < 5; ++i) {
        b.hear(0, 0, 64, 0, true);
        const std::vector<std::string> is = b.told();
        ASSERT_EQ(is.size(), 2u);
        EXPECT_EQ(is[0].substr(0, 7), "track 1");
        EXPECT_EQ(is[1].substr(0, 7), "track 2");
    }
    b.place(s, 1.0, 64, 400);
    ASSERT_EQ(b.told().size(), 1u);
    b.plain.receivers[0].view = 10;
    for (u32 i = 0; i < 40; ++i) {  // (three blocks aside, and no more: 0.0087 of 400 is 3.49)
        b.place(s, 1.0 + (i % 7) * 0.5, 64, 400);
        b.hear(0, 0, 64, 0, true);
        ASSERT_EQ(b.told(), Lines{}) << i;
    }
    b.place(s, 4.6, 64, 400);
    EXPECT_EQ(b.told().size(), 1u);
    b.place(s, 1.2, 64, 400);
    EXPECT_EQ(b.told(), Lines{});
    // The other has been told nothing since. The way it was told is the angle it was told: to its mirror image is a turn.
    b.place(other, 300, 64, -300);
    EXPECT_EQ(b.told().size(), 1u);
}

// A style is any name: a packet with a long one is another size, and says the same.
TEST(Waypoints, AStyleMayBeLong) {
    Both b(1);
    b.hear(0, 0, 64, 0);
    for (const u32 length : {1u, 13u, 14u, 15u, 30u, 60u, 90u, 91u, 120u, 200u}) {
        const u32 s = b.add(5, 64, 400);
        const std::string style = "a:" + std::string(length, 'b');
        b.plain.sources[s].look = style;
        b.table.dress(s, style, false, 0);
        b.tick(s);
        ASSERT_EQ(b.told().size(), 1u) << length;
        b.place(s, 15, 64, 400);
        ASSERT_EQ(b.told().size(), 1u) << length;
        b.plain.sources[s].look = style + " #7";  // (dressed anew: the next packet has it)
        b.table.dress(s, style, true, 7);
        b.place(s, 25, 64, 400);
        ASSERT_EQ(b.told().size(), 1u) << length;
        b.remove(s);
        ASSERT_TRUE(b.same());
    }
}

// Ten thousand come and go: what was made for them goes with them, and who stays knows whom it knew.
TEST(Waypoints, WhatHasGrownIsGivenBack) {
    Both b(2);
    b.hear(0, 0, 64, 0), b.hear(1, 10, 64, 0);
    b.tick(b.add(0, 64, 0, 0)), b.tick(b.add(10, 64, 0, 1));
    b.tick(b.add(500, 64, 0));
    ASSERT_TRUE(b.pass());
    const u64 before = b.table.memory_bytes();
    std::vector<u32> more;
    for (u32 i = 0; i < 1200; ++i) more.push_back(b.add(400 + i, 64, 700)), b.tick(more.back());
    ASSERT_TRUE(b.pass());
    EXPECT_GT(b.table.memory_bytes(), before * 8);
    for (const u32 s : more) b.remove(s);
    ASSERT_TRUE(b.same());
    EXPECT_LE(b.table.memory_bytes(), before * 3);
    b.place(2, 500, 64, 6), b.place(1, 11, 64, 0), b.hear(1, 11, 64, 0);
    ASSERT_TRUE(b.pass());
    EXPECT_EQ(b.table.kind(0, 2), Waypoints::kAzimuth);
    EXPECT_EQ(b.table.kind(0, 1), Waypoints::kBlock);
}

// What a pass passes over goes by no arc tangent: it passes over nobody who has turned as far as vanilla's says. All around, near
// the angle where it is decided, at every distance.
TEST(Waypoints, NoTurnIsPassedOver) {
    Both b(1);
    std::mt19937_64 draw(7);
    std::uniform_real_distribution<double> unit(-1.0, 1.0);
    std::vector<double> angle(256), far(256);
    for (u32 s = 0; s < 256; ++s) b.tick(b.add(1000 + s, 64, 0));
    b.hear(0, 0.3, 64, 0.7);
    ASSERT_TRUE(b.pass());
    for (u32 round = 0; round < 40; ++round) {
        for (u32 s = 0; s < 256; ++s) {  // told anew, at a new place
            angle[s] = unit(draw) * 3.1415926, far[s] = 340 * std::pow(10.0, 2.5 * (unit(draw) + 1));
            b.place(s, 0.3 - far[s] * std::sin(angle[s]), 64, 0.7 + far[s] * std::cos(angle[s]));
        }
        ASSERT_TRUE(b.pass());
        for (u32 s = 0; s < 256; ++s) {
            const double by = (unit(draw) < 0 ? -1 : 1) * (0.008726646 + 1.0e-4 * unit(draw) * unit(draw) * unit(draw));
            b.place(s, 0.3 - far[s] * std::sin(angle[s] + by), 64, 0.7 + far[s] * std::cos(angle[s] + by));
        }
        ASSERT_TRUE(b.pass()) << "round " << round;
    }
    EXPECT_GT(b.said, 10000u);
}

// ---------------------------------------------------------------------------- walks

namespace {

struct Walk {
    double spread;    // how far from the middle they begin
    double step;      // how far one goes in a tick
    double teleport;  // how often one is somewhere else
    double turmoil;   // how often something else about somebody changes
    double range;     // the ranges some of them have
    i32 view = 10;
};

void walk(const Walk& how, u32 players, u32 mobs, u32 ticks, u64 seed) {
    Both b(players);
    std::mt19937_64 draw(seed);
    std::uniform_real_distribution<double> unit(-1.0, 1.0), chance(0.0, 1.0);
    const auto pick = [&](u32 n) { return static_cast<u32>(draw() % n); };
    const auto somewhere = [&](double* at) {
        at[0] = unit(draw) * how.spread, at[1] = 64 + unit(draw) * (chance(draw) < 0.1 ? 400 : 5),
        at[2] = unit(draw) * how.spread;
    };
    // `at`: of the players, then of the mobs. A player is a row, and its column is where it was put.
    std::vector<std::array<double, 3>> at(players + mobs);
    std::vector<i64> column(players + mobs, -1);
    for (auto& a : at) somewhere(a.data());
    for (Plain::Receiver& r : b.plain.receivers) r.view = how.view;
    const auto appear = [&](u32 i) {
        column[i] = b.add(at[i][0], at[i][1], at[i][2], i < players ? static_cast<i64>(i) : -1);
        if (chance(draw) < 0.7) b.tick(static_cast<u32>(column[i]));
        if (chance(draw) < 0.3) b.range(static_cast<u32>(column[i]), chance(draw) < 0.3 ? 0.0 : chance(draw) * how.range);
        if (chance(draw) < 0.3) {
            b.plain.sources[static_cast<usize>(column[i])].look = "minecraft:bowtie #1056816";
            b.table.dress(static_cast<u32>(column[i]), "minecraft:bowtie", true, 0xFF102030);
        }
    };
    for (u32 i = 0; i < at.size(); ++i)
        if (chance(draw) < 0.9) appear(i);
    for (u32 tick = 0; tick < ticks; ++tick) {
        for (u32 i = 0; i < at.size(); ++i) {
            if (chance(draw) < how.teleport)
                somewhere(at[i].data());
            else if (chance(draw) < 0.7)
                for (u32 a = 0; a < 3; a += 1 + (chance(draw) < 0.8)) at[i][a] += unit(draw) * how.step;
        }
        for (u32 n = 0; n < players + mobs; ++n) {
            if (chance(draw) >= how.turmoil) continue;
            const u32 i = pick(static_cast<u32>(at.size())), r = pick(players);
            Plain::Receiver& to = b.plain.receivers[r];
            if (column[i] < 0) {
                appear(i);
                continue;
            }
            const u32 s = static_cast<u32>(column[i]);
            switch (pick(11)) {
                case 0: b.remove(s), column[i] = -1; break;
                case 1: b.tick(s); break;
                case 2: b.spectator(s, !b.plain.sources[s].spectator); break;
                case 3: to.spectator = !to.spectator; break;
                case 4: b.range(s, chance(draw) < 0.5 ? 6.0E7 : chance(draw) * how.range); break;
                case 5:
                    to.range = chance(draw) < 0.5 ? 6.0E7 : chance(draw) < 0.2 ? 0.0 : chance(draw) * how.range;
                    b.table.set_receive_range(r, to.range);
                    break;
                case 6: to.view = static_cast<i32>(2 + pick(31)); break;
                case 7: b.table.remake(s), b.plain.sources[s].anew = true; break;
                case 8:
                    b.table.deafen(r, *b.outs[r], kThreshold);
                    b.plain.remove_player(r);
                    break;
                case 9: b.receive(r); break;
                case 10:  // (carried by it, or by nobody any more)
                    if (to.on.empty() && to.self != s)
                        to.on.push_back(s);
                    else
                        to.on.clear();
                    break;
            }
        }
        for (Plain::Receiver& to : b.plain.receivers) std::erase_if(to.on, [&](u32 s) { return !b.plain.sources[s].live; });
        for (u32 i = 0; i < at.size(); ++i) {
            if (i < players) b.hear(i, at[i][0], at[i][1], at[i][2], chance(draw) < 0.3, chance(draw) < 0.3);
            if (column[i] >= 0) b.place(static_cast<u32>(column[i]), at[i][0], at[i][1], at[i][2]);
        }
        ASSERT_TRUE(b.pass()) << "tick " << tick << " of seed " << seed;
        ASSERT_EQ(b.table.count(), static_cast<u32>(std::count_if(column.begin(), column.end(), [](i64 c) { return c >= 0; })));
    }
    EXPECT_GT(b.said, static_cast<u64>(ticks) * players / 4);
}

}  // namespace

TEST(Waypoints, WalksInACrowd) {
    for (u64 seed = 1; seed <= 2; ++seed) walk({40, 0.5, 0.002, 0.0, 6.0E7}, 9, 130, 20, seed);
}
TEST(Waypoints, WalksAtTheEdgeOfAView) {
    for (u64 seed = 1; seed <= 3; ++seed) walk({350, 6, 0.01, 0.01, 400}, 9, 62, 60, seed);
}
TEST(Waypoints, WalksFarApart) {
    for (u64 seed = 1; seed <= 3; ++seed) walk({5000, 2, 0.002, 0.003, 4000}, 12, 90, 60, seed);
}
// ...and step by step, as players go: most of what is far is asked once in some seconds, and hears of nothing late.
TEST(Waypoints, WalksFarApartStepByStep) {
    for (u64 seed = 1; seed <= 2; ++seed) walk({1500, 0.6, 0.0, 0.0005, 4000}, 10, 90, 150, seed);
}
// Where a view is wider than what is really far: whoever is in the one and beyond the other is told whole with each step.
TEST(Waypoints, WalksInAWideView) {
    for (u64 seed = 1; seed <= 2; ++seed) walk({450, 3, 0.003, 0.01, 900, 32}, 8, 90, 40, seed);
    for (u64 seed = 1; seed <= 2; ++seed) walk({420, 0.4, 0.0, 0.003, 900, 24}, 6, 70, 80, seed);
}
// Out where a range that is the most there is ends, and where the square of a chunk's distance does not fit an int.
TEST(Waypoints, WalksAtTheEndOfTheWorld) {
    for (u64 seed = 1; seed <= 2; ++seed) walk({2.9E7, 100, 0.05, 0.02, 6.0E7}, 10, 40, 40, seed);
}
TEST(Waypoints, WalksInTurmoil) {
    for (u64 seed = 1; seed <= 4; ++seed) walk({250, 3, 0.05, 0.2, 300}, 8, 60, 50, seed);
}

// Everybody forgets everybody at once, and knows them again when they are asked for.
TEST(Waypoints, SilencedAndAskedForAgain) {
    Both b(3);
    for (u32 r = 0; r < 3; ++r) b.hear(r, r * 10, 64, 0), b.tick(b.add(r * 10, 64, 0, r));
    ASSERT_TRUE(b.pass());
    b.table.silence(b.outs.data(), kThreshold);
    for (u32 r = 0; r < 3; ++r) EXPECT_EQ(read(b.streams[r]).size(), 2u);
    b.table.pass(b.outs.data(), kThreshold);
    for (u32 r = 0; r < 3; ++r) EXPECT_EQ(b.streams[r].len, 0u);
    for (u32 r = 0; r < 3; ++r) b.table.ask(r);
    b.table.pass(b.outs.data(), kThreshold);
    for (u32 r = 0; r < 3; ++r) EXPECT_EQ(read(b.streams[r]).size(), 2u);
}

// A row that goes gives its place to the last one, with all it knows.
TEST(Waypoints, TheLastRowTakesThePlaceOfOneThatGoes) {
    Both b(3);
    for (u32 r = 0; r < 3; ++r) b.hear(r, r * 10, 64, 0), b.tick(b.add(r * 10, 64, 0, r));
    ASSERT_TRUE(b.pass());
    b.table.deafen(0, *b.outs[0], kThreshold);
    b.table.remove(0, b.outs.data(), kThreshold);
    b.table.unseat(0);
    EXPECT_EQ(b.table.receivers(), 2u);
    EXPECT_EQ(b.table.kind(0, 1), Waypoints::kBlock);   // (who was the third knows the second)
    EXPECT_EQ(b.table.kind(0, 2), Waypoints::kNobody);  // (...and is not on its own bar)
    EXPECT_EQ(b.table.kind(1, 2), Waypoints::kBlock);
}
