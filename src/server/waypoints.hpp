// SPDX-License-Identifier: GPL-3.0-or-later
// Waypoints: who is on whose locator bar, in one dimension (net.minecraft.server.waypoints.ServerWaypointManager and
// WaypointTransmitter, 26.3) - docs/conventions/waypoints.md.
//
// Vanilla has a table of connections, an object for each pair of one who is transmitted and one who receives, and goes through a
// row or a column of it in the middle of every step anybody makes: five hundred players in a dimension are a quarter of a million
// pairs, each of them asked twice for every step. Here nothing is asked where somebody moves. Once a tick everybody is said to be
// where they are (place, hear), and `pass` tells every receiver what is news to it.
//
// What a pair has to remember is one of four things - nothing; that its receiver knows the block; the chunk; or the way there,
// and then which angle it was told last. Which of them is a bit in one of three rows of bits a receiver has, sixty-four of those
// who are transmitted to a word; the angle is a float, and no receiver has any before it has one that is far off. All else is the
// one's who is transmitted, and it is the same to everybody:
//
//   the block     who has gone a block further is told of in one packet, written once and copied to everybody who knows its block
//                 (a word of them at a time: in a crowd that is all of them, and the packets lie side by side);
//   the chunk     changes once in some sixty ticks of walking: asked pair by pair where it did;
//   the way       every pair has its own. Eight of them at a time are asked whether one points elsewhere than it did when its
//                 receiver was told of it, by nearly as much as vanilla says nothing of: two products say so, and no arc tangent.
//                 The answer comes with how many blocks the nearest of the eight is from that - and until the two sides have gone
//                 so far, together, the eight are not asked again (`due`): of who is a thousand blocks away for some seconds.
//
// The dearest of all is a way to somebody in view, which there is where a view is wider than what is really far (332 blocks: a
// view distance of nineteen and more): vanilla makes that one anew each time it is asked, so with every step of either it is told
// whole. All that can be done about it here is to say it cheaply: a packet about a way is the same to everybody but for its last
// four bytes, so it is written once and copied, and the angles are worked out four at a time.
//
// Where a pair may be news, and where anything else could make another kind of it, that one pair is asked as vanilla asks it
// (`step`).
//
// So what is decided is decided in one place, method by method as in the jar, and what stands before it only spares it the pairs
// of which it would say nothing: tests/unit/commands/waypoints_test.cpp holds the two against each other.
//
// Knows nothing of the game: rows of receivers in the order of its players, columns of who is transmitted. Tick thread only.
#pragma once

#include <span>
#include <string>
#include <vector>

#include "base/aligned.hpp"
#include "base/buf.hpp"
#include "base/types.hpp"
#include "entity/waypoint_icon.hpp"

namespace server {

class Waypoints {
  public:
    static constexpr u32 kNone = ~0u;
    static constexpr double kMostRange = 6.0E7;               // of either attribute: what a player has of both
    static constexpr float kReallyFar = 332.0f;               // WaypointTransmitter.REALLY_FAR_DISTANCE
    static constexpr float kAzimuthThreshold = 0.008726646f;  // half a degree: EntityAzimuthConnection.update

    Waypoints() = default;
    Waypoints(const Waypoints&) = delete;
    Waypoints& operator=(const Waypoints&) = delete;

    // ---- who receives: a row for each player of the game, in its order - whoever leaves has the last one put in its place
    void seat() { rows_.emplace_back(); }
    void unseat(u32 r);  // (it is on nobody's bar and has nobody on its own any more: silence, remove)
    u32 receivers() const { return static_cast<u32>(rows_.size()); }
    bool receives(u32 r) const { return rows_[r].in; }    // ServerWaypointManager.players has it
    bool enters(u32 r) const { return rows_[r].enters; }  // it is in the level since the last pass, and still to be looked at
    void set_enters(u32 r, bool on);
    bool any_enters() const { return entering_ != 0; }
    // addPlayer: everybody who is transmitted is made known to it anew, with the next pass.
    void receive(u32 r);
    // removePlayer, but for "untrackWaypoint(player)": whom it knew of it is told to forget.
    void deafen(u32 r, base::ByteBuf& out, i32 threshold);
    void set_receive_range(u32 r, double range);
    double receive_range(u32 r) const { return rows_[r].range; }
    // Where it is, and what it sees (ChunkTrackingView): updatePlayer, of one that is elsewhere than it was, or was nudged since
    // - moved, as far as the level knows, wherever it is by now (ServerChunkCache.move, which every movement packet ends in).
    void hear(u32 r, double x, double y, double z, i32 cx, i32 cz, i32 view, bool spectator);
    void nudge(u32 r) { rows_[r].nudged = true; }
    // updatePlayer, whether it receives or not: the rule `locator_bar` was switched on.
    void ask(u32 r) { rows_[r].asked = news_ = true; }
    // Whom it sits on, and whom that sits on (Entity.hasIndirectPassenger): who carries it is not on its bar. Said anew each
    // tick.
    std::vector<u32>& carriers(u32 r) { return rows_[r].on; }

    // ---- who is transmitted (ServerWaypointManager.waypoints): a column each, which is another's once it is given back. `self`:
    // the row of a player's own, who is not on its own bar.
    u32 add(u64 whose, const Uuid& id, double x, double y, double z, u32 self = kNone);
    void remove(u32 s, base::ByteBuf* const* outs, i32 threshold);  // untrackWaypoint
    u32 count() const { return count_; }
    u32 columns() const { return top_; }  // one past the highest there is
    bool live(u32 s) const { return (live_[s >> 6] >> (s & 63)) & 1; }
    u64 whose(u32 s) const { return meta_[s].whose; }
    // trackWaypoint, remakeConnections: everybody who receives is made to know of it anew, with the next pass.
    void remake(u32 s);
    void place(u32 s, double x, double y, double z);
    void set_transmit_range(u32 s, double range);
    void set_spectator(u32 s, bool on) { put(spectators_, s, on); }
    // "if (firstTick) return Optional.empty()": nobody is told of who has not had a tick yet.
    bool ticked(u32 s) const { return (ticked_[s >> 6] >> (s & 63)) & 1; }
    void set_ticked(u32 s) { put(ticked_, s, true); }
    // What it is shown as from here on: its icon, in the colour it has or its team's (Waypoint.Icon.cloneAndAssignStyle).
    void dress(u32 s, std::string_view style, bool has_color, u32 rgb);
    u64& mark(u32 s) { return meta_[s].mark; }  // (its owner's: what its team was as it was last looked at)
    template <class F>
    void each(F&& fn) const {  // fn(column), upwards; it may give that column back
        for (u32 w = 0; w * 64 < top_; ++w)
            for (u64 left = live_[w]; left; left &= left - 1) fn(w * 64 + static_cast<u32>(__builtin_ctzll(left)));
    }

    // What is news since the last pass, to everybody: outs[r] is the stream of the receiver r.
    void pass(base::ByteBuf* const* outs, i32 threshold);
    // breakAllConnections: everybody forgets everybody. (Who receives and who is transmitted stays as it is.)
    void silence(base::ByteBuf* const* outs, i32 threshold);

    // What the pair is (for a test, and for whoever asks).
    enum Kind : u8 { kNobody, kBlock, kChunk, kAzimuth };
    Kind kind(u32 r, u32 s) const { return kind_of(rows_[r], s); }
    u64 memory_bytes() const;

  private:
    // An array that is walked by the vector: aligned, and as long as there are columns.
    template <class T>
    struct Lane {
        T* at = nullptr;
        Lane() = default;
        Lane(const Lane&) = delete;
        Lane& operator=(const Lane&) = delete;
        Lane(Lane&& o) noexcept : at(o.at) { o.at = nullptr; }
        Lane& operator=(Lane&& o) noexcept {
            std::swap(at, o.at);
            return *this;
        }
        ~Lane() { base::aligned_delete(at); }
        T& operator[](u32 i) { return at[i]; }
        const T& operator[](u32 i) const { return at[i]; }
        void resize(u32 kept, u32 now);
    };
    enum : u32 { kKinds = 3 };  // the three rows of bits: kBlock - 1, kChunk - 1, kAzimuth - 1
    struct Row {
        double x = 0, y = 0, z = 0;
        double range = 0;
        i32 cx = 0, cz = 0, view = 0;
        bool in = false, enters = false, spectator = false;
        bool nudged = false;
        bool asked = false;     // updatePlayer: since the last pass
        bool anew = false;      // addPlayer: since the last pass
        u32 known = 0;          // of how many it knows
        u32 self = kNone;       // its own column
        std::vector<u32> on;    // the columns of who carries it
        std::vector<u64> bits;  // kKinds rows of words_
        // Of those it knows the way to - none of these is there before there is one: the angle it was told last; and which way
        // that is, as `turned` reads it: a vector of the length 32767, x and z in sixteen bits each (of who is right above:
        // none).
        Lane<float> angle;
        Lane<u32> told;
        Lane<double> due;  // ...and of each eight of them: not to be asked before it and they have `gone` so far, together
        double gone = 0;   // how far it has gone in all, across
    };
    struct Meta {
        u64 whose = 0, mark = 0;
        Uuid id{};
        i32 bx = 0, by = 0, bz = 0;  // Entity.blockPosition
        i32 was_cx = 0, was_cz = 0;  // the chunk it was in at the last pass: lastPosition of every ChunkConnection there is
        std::string style;           // empty: the default
        bool has_color = false;
        u32 rgb = 0;
    };
    static void put(std::vector<u64>& bits, u32 s, bool on) {
        const u64 bit = 1ull << (s & 63);
        bits[s >> 6] = on ? bits[s >> 6] | bit : bits[s >> 6] & ~bit;
    }
    u64* row_of(Row& row, u32 kind) { return row.bits.data() + (kind - 1) * words_; }
    const u64* row_of(const Row& row, u32 kind) const { return row.bits.data() + (kind - 1) * words_; }
    Kind kind_of(const Row& row, u32 s) const;
    void set_kind(Row& row, u32 s, Kind had, Kind now);
    void resize(u32 words);
    void limit(u32 s);
    static bool out_there(double x, double y, double z);

    bool ignores(const Row& row, u32 s) const;    // doesSourceIgnoreReceiver
    float distance(const Row& row, u32 s) const;  // Entity.distanceTo
    float angle_to(const Row& row, u32 s) const;
    void point(Row& row, u32 s, float angle) const;
    void turn(Row& row, u32 s, float angle, base::ByteBuf& out, i32 threshold);  // EntityAzimuthConnection.update
    void tell_way(base::ByteBuf& out, i32 threshold, u8 operation, u32 s, float angle);
    void eight_angles(const Row& row, u32 first, float* out) const;  // `angle_to`, to the bit
    u64 due(const Row& row, u32 w) const;
    static bool sees(const Row& row, i32 cx, i32 cz);                          // isChunkVisible
    void step(Row& row, u32 s, bool make, base::ByteBuf& out, i32 threshold);  // createConnection, updateConnection
    void tell(base::ByteBuf& out, i32 threshold, u8 operation, u32 s, Kind kind, float angle) const;
    // Of the eight pairs of a row with the columns from `first` on, a bit each:
    struct Turned {
        u32 turned;   // the way there may be another than it was told
        u32 close;    // ...or it may be so close that the pair is of another kind
        float slack;  // how far the two of one of `all` have to go, together, for either: of those that are not `turned`
    };
    Turned turned(const Row& row, u32 first, u32 all) const;
    static float edge(const Row& row);
    struct Reach {
        u32 out;  // it may be out of range...
        u32 in;   // ...and it may be within it: of who is close to where that ends, both
    };
    Reach reach(const Row& row, u32 first) const;
    u32 close(const Row& row, u32 first) const;  // it may be no farther than what is really far
    u32 seen(const Row& row, u32 first) const;   // its chunk is one of the receiver's view (`sees`: this is no maybe)
    void frame_steps(i32 threshold);

    // The packet about the way to somebody, framed: to be copied, with what is to be done and the angle - its last four bytes -
    // put into it. `len` 0: it is still to be written, or is of a size (a style is any name) that is written anew each time.
    struct Way {
        u8 len = 0;
        u8 operation_at = 0;
        bool too_long = false;
        u8 bytes[61] = {};
    };

    std::vector<Row> rows_;
    u32 entering_ = 0;

    // ---- the columns: bits by the word, and what the vectors read of each
    u32 words_ = 0, top_ = 0, count_ = 0;
    std::vector<u64> live_, ticked_, spectators_;
    std::vector<u64> limited_;  // it may be out of somebody's range: that is less than the most, or it is very far out
    std::vector<u64> moved_, stepped_, jumped_,
        crossed_;            // since the last pass: it moved, by one block, by more, into another chunk
    std::vector<u64> anew_;  // trackWaypoint, remakeConnections: since the last pass
    Lane<double> x_, y_, z_;
    Lane<i32> cx_, cz_;
    Lane<float> reach_;    // the square of its range
    Lane<double> gone_;    // of each eight: no less than any of them has gone in all, across...
    Lane<double> stride_;  // ...and since the last pass
    std::vector<double> range_;
    std::vector<Meta> meta_;
    std::vector<Way> ways_;
    bool news_ = false;  // ...any of those, or a row's `asked`, `anew`

    // The packets of this pass that are the same to everybody (stepped_), one behind the other, and where in it each begins: of a
    // column that has none, where the next one's would.
    base::ByteBuf steps_, scratch_;
    std::vector<u32> step_at_;
};

}  // namespace server
