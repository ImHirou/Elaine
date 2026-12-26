// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/waypoints.hpp"

#include <immintrin.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <utility>

#include "phys/mth.hpp"
#include "proto/entity_codec.hpp"
#include "proto/frame.hpp"
#include "proto/packets.hpp"

namespace server {

namespace cb = proto::cb;

namespace {

// Two who are no farther from the middle of the world than this, either way, are within 6.0E7 of each other: a range that is the
// most there is (which every player has as it is made) has nobody of those outside of it, and is not asked.
constexpr double kHome = 1.7E7;

// How much less than half a degree the way to somebody has to have turned to be asked for: Mth.atan2 is off by as much as 1.1e-5
// (one step of an inverse square root), twice, a way that is kept in twice sixteen bits by 2.2e-5, and the rest is what floats
// round. tests/unit/commands/waypoints_test.cpp looks for more.
constexpr float kTurnMargin = 8.0e-5f;
// The sine of what is left. (Of so little it is the angle, but for a hundred-thousandth of it.)
constexpr float kTurnSine = Waypoints::kAzimuthThreshold - kTurnMargin;
constexpr float kToldLength = 32767.0f;

// ...and of a square of a distance that is worked out of floats, from the one that is compared.
constexpr float kSquareMargin = 1.0e-5f;

double across(double dx, double dz) { return std::sqrt(dx * dx + dz * dz); }

// A vector of the length kToldLength at the most, in sixteen bits each. The sign of its x says on which side of the jump it is.
u32 packed(double x, double z) {
    i32 to = static_cast<i32>(std::lrint(x));
    if (to == 0 && x < 0) to = -1;
    return static_cast<u16>(to) | static_cast<u32>(std::lrint(z)) << 16;
}

}  // namespace

// ---------------------------------------------------------------------------- rows and columns

template <class T>
void Waypoints::Lane<T>::resize(u32 kept, u32 now) {
    T* const more = static_cast<T*>(base::aligned_new(64, static_cast<usize>(now) * sizeof(T)));
    if (UNLIKELY(!more)) std::abort();
    copy_bytes(more, at, static_cast<usize>(kept) * sizeof(T));
    std::memset(more + kept, 0, static_cast<usize>(now - kept) * sizeof(T));
    base::aligned_delete(at);
    at = more;
}

// Twice as many columns, or half as many where nobody has one of the others. (Its cost is one's who is transmitted as there were
// never as many before, or one's who goes when three in four have gone.)
void Waypoints::resize(u32 now) {
    const u32 had = words_, kept = std::min(had, now);
    for (std::vector<u64>* bits : {&live_, &ticked_, &spectators_, &limited_, &moved_, &stepped_, &jumped_, &crossed_, &anew_})
        bits->resize(now, 0), bits->shrink_to_fit();
    for (Lane<double>* lane : {&x_, &y_, &z_}) lane->resize(kept * 64, now * 64);
    for (Lane<i32>* lane : {&cx_, &cz_}) lane->resize(kept * 64, now * 64);
    reach_.resize(kept * 64, now * 64);
    gone_.resize(kept * 8, now * 8), stride_.resize(kept * 8, now * 8);
    range_.resize(now * 64, 0.0), range_.shrink_to_fit();
    meta_.resize(now * 64), meta_.shrink_to_fit();
    ways_.resize(now * 64), ways_.shrink_to_fit();
    step_at_.resize(now * 64 + 1, 0), step_at_.shrink_to_fit();
    for (Row& row : rows_) {
        if (row.bits.empty()) continue;
        std::vector<u64> bits(static_cast<usize>(now) * kKinds, 0);
        for (u32 k = 0; k < kKinds; ++k) std::copy_n(row.bits.begin() + k * had, kept, bits.begin() + k * now);
        row.bits = std::move(bits);
        if (!row.angle.at) continue;
        row.angle.resize(kept * 64, now * 64), row.told.resize(kept * 64, now * 64);
        row.due.resize(kept * 8, now * 8);
    }
    words_ = now;
}

void Waypoints::unseat(u32 r) {
    DCHECK(rows_[r].known == 0 && rows_[r].self == kNone);
    set_enters(r, false);
    if (r + 1 != rows_.size()) rows_[r] = std::move(rows_.back());
    rows_.pop_back();
}

void Waypoints::set_enters(u32 r, bool on) {
    if (rows_[r].enters == on) return;
    rows_[r].enters = on;
    entering_ += on ? 1 : ~0u;
}

void Waypoints::receive(u32 r) { rows_[r].in = rows_[r].anew = news_ = true; }

void Waypoints::set_receive_range(u32 r, double range) { rows_[r].range = range; }

void Waypoints::hear(u32 r, double x, double y, double z, i32 cx, i32 cz, i32 view, bool spectator) {
    Row& row = rows_[r];
    // "if (player.isReceivingWaypoints()) getWaypointManager().updatePlayer(player)"
    const bool moved = std::exchange(row.nudged, false) || x != row.x || y != row.y || z != row.z;
    if (moved && row.range > 0.0) row.asked = news_ = true;
    row.gone += across(x - row.x, z - row.z);
    if (UNLIKELY(view != row.view) && row.due.at) std::fill_n(row.due.at, words_ * 8, 0.0);  // (what is close is another matter)
    row.x = x, row.y = y, row.z = z;
    row.cx = cx, row.cz = cz, row.view = view;
    row.spectator = spectator;
    row.on.clear();
}

void Waypoints::deafen(u32 r, base::ByteBuf& out, i32 threshold) {
    Row& row = rows_[r];
    row.in = row.asked = row.anew = false;
    if (row.known == 0) return;
    for (u32 w = 0; w < words_; ++w) {
        u64 known = 0;
        for (u32 k = 1; k <= kKinds; ++k) known |= std::exchange(row_of(row, k)[w], 0);
        for (; known; known &= known - 1)
            tell(out, threshold, cb::TrackedWaypoint::kUntrack, w * 64 + static_cast<u32>(std::countr_zero(known)), kNobody, 0);
    }
    row.known = 0;
    row.angle = {}, row.told = {}, row.due = {};  // (nine bytes a column, for as long as it knows a way)
}

void Waypoints::silence(base::ByteBuf* const* outs, i32 threshold) {
    for (u32 r = 0; r < rows_.size(); ++r) {
        const bool in = rows_[r].in;
        deafen(r, *outs[r], threshold);
        rows_[r].in = in;
    }
}

u32 Waypoints::add(u64 whose, const Uuid& id, double x, double y, double z, u32 self) {
    u32 w = 0;
    while (w < words_ && live_[w] == ~0ull) ++w;
    if (w == words_) resize(words_ ? words_ * 2 : 1);
    const u32 s = w * 64 + static_cast<u32>(std::countr_one(live_[w]));
    put(live_, s, true);
    ++count_;
    top_ = std::max(top_, s + 1);
    Meta& meta = meta_[s];
    meta = {};
    ways_[s] = {};
    meta.whose = whose, meta.id = id;
    x_[s] = x, y_[s] = y, z_[s] = z;
    meta.bx = proto::floor_int(x), meta.by = proto::floor_int(y), meta.bz = proto::floor_int(z);
    meta.was_cx = cx_[s] = meta.bx >> 4, meta.was_cz = cz_[s] = meta.bz >> 4;
    range_[s] = 0.0, reach_[s] = 0.0f;
    limit(s);
    if (self != kNone) rows_[self].self = s;
    return s;
}

void Waypoints::remove(u32 s, base::ByteBuf* const* outs, i32 threshold) {
    DCHECK(live(s));
    for (u32 r = 0; r < rows_.size(); ++r) {
        Row& row = rows_[r];
        if (row.self == s) row.self = kNone;
        if (const Kind had = kind_of(row, s); had != kNobody) {
            tell(*outs[r], threshold, cb::TrackedWaypoint::kUntrack, s, kNobody, 0);
            set_kind(row, s, had, kNobody);
        }
    }
    for (std::vector<u64>* bits : {&live_, &ticked_, &spectators_, &limited_, &moved_, &stepped_, &jumped_, &crossed_, &anew_})
        put(*bits, s, false);
    meta_[s] = {};
    --count_;
    while (top_ > 0 && !live(top_ - 1)) --top_;
    u32 enough = words_;
    while (enough > 1 && top_ <= enough * 16) enough /= 2;
    if (UNLIKELY(enough != words_)) resize(enough);
}

void Waypoints::remake(u32 s) {
    put(anew_, s, true);
    news_ = true;
}

bool Waypoints::out_there(double x, double y, double z) {
    return !(std::fabs(x) <= kHome && std::fabs(y) <= kHome && std::fabs(z) <= kHome);
}

void Waypoints::limit(u32 s) { put(limited_, s, range_[s] < kMostRange || out_there(x_[s], y_[s], z_[s])); }

void Waypoints::set_transmit_range(u32 s, double range) {
    range_[s] = range;
    reach_[s] = static_cast<float>(range * range);
    limit(s);
}

void Waypoints::dress(u32 s, std::string_view style, bool has_color, u32 rgb) {
    Meta& meta = meta_[s];
    if (style == entity::WaypointIcon::kDefaultStyle) style = {};
    if (meta.style == style && meta.has_color == has_color && meta.rgb == rgb) return;
    meta.style = style, meta.has_color = has_color, meta.rgb = rgb;
    ways_[s] = {};
}

// Entity.setPosRaw, of where somebody has come to since the last pass - by however many steps: what lies between was never told.
void Waypoints::place(u32 s, double x, double y, double z) {
    if (x == x_[s] && y == y_[s] && z == z_[s]) return;
    // (Of eight the one that went farthest: each is placed once from pass to pass, but where the bar is off.)
    const double stride = across(x - x_[s], z - z_[s]);
    double& most = stride_[s >> 3];
    most = UNLIKELY((moved_[s >> 6] >> (s & 63)) & 1) ? most + stride : std::max(most, stride);
    x_[s] = x, y_[s] = y, z_[s] = z;
    put(moved_, s, true);
    news_ = true;
    limit(s);
    Meta& meta = meta_[s];
    const i32 bx = proto::floor_int(x), by = proto::floor_int(y), bz = proto::floor_int(z);
    const i64 went = std::abs(static_cast<i64>(bx) - meta.bx) + std::abs(static_cast<i64>(by) - meta.by) +
                     std::abs(static_cast<i64>(bz) - meta.bz);  // BlockPos.distManhattan
    if (LIKELY(went == 0)) return;
    meta.bx = bx, meta.by = by, meta.bz = bz;
    put(went == 1 ? stepped_ : jumped_, s, true);
    cx_[s] = bx >> 4, cz_[s] = bz >> 4;
    put(crossed_, s, cx_[s] != meta.was_cx || cz_[s] != meta.was_cz);
}

u64 Waypoints::memory_bytes() const {
    u64 bytes = rows_.capacity() * sizeof(Row) +
                static_cast<u64>(words_) * 64 * (3 * 8 + 2 * 4 + 4 + 2 + 8 + sizeof(Meta) + sizeof(Way) + 4);
    for (const Row& row : rows_) bytes += row.bits.capacity() * 8 + (row.angle.at ? static_cast<u64>(words_) * 64 * 9 : 0);
    return bytes;
}

// ---------------------------------------------------------------------------- one pair

Waypoints::Kind Waypoints::kind_of(const Row& row, u32 s) const {
    if (row.known == 0) return kNobody;
    for (u32 k = 1; k <= kKinds; ++k)
        if ((row_of(row, k)[s >> 6] >> (s & 63)) & 1) return static_cast<Kind>(k);
    return kNobody;
}

void Waypoints::set_kind(Row& row, u32 s, Kind had, Kind now) {
    if (had == now) return;
    if (row.bits.size() < static_cast<usize>(words_) * kKinds) row.bits.resize(static_cast<usize>(words_) * kKinds, 0);
    const u64 bit = 1ull << (s & 63);
    if (had != kNobody) row_of(row, had)[s >> 6] &= ~bit, --row.known;
    if (now != kNobody) row_of(row, now)[s >> 6] |= bit, ++row.known;
}

// Entity.distanceTo, of who is transmitted to who receives: in floats, but for the root.
float Waypoints::distance(const Row& row, u32 s) const {
    const float xd = static_cast<float>(x_[s] - row.x), yd = static_cast<float>(y_[s] - row.y),
                zd = static_cast<float>(z_[s] - row.z);
    return static_cast<float>(std::sqrt(static_cast<double>(xd * xd + yd * yd + zd * zd)));
}

// "receiver.isSpectator() ? false : source.isSpectator() || source.hasIndirectPassenger(receiver) ? true : !(source.distanceTo(
// receiver) < Math.min(source's waypoint_transmit_range, receiver's waypoint_receive_range))"
bool Waypoints::ignores(const Row& row, u32 s) const {
    if (row.spectator) return false;
    if ((spectators_[s >> 6] >> (s & 63)) & 1) return true;
    if (UNLIKELY(!row.on.empty()) && std::find(row.on.begin(), row.on.end(), s) != row.on.end()) return true;
    return !(static_cast<double>(distance(row, s)) < std::min(range_[s], row.range));
}

// "direction = receiver.position().subtract(source.position()).rotateClockwise90(); (float) Mth.atan2(direction.z(),
// direction.x())" - which has turned (x, z) into (-z, x).
float Waypoints::angle_to(const Row& row, u32 s) const {
    return static_cast<float>(phys::mth_atan2(row.x - x_[s], -(row.z - z_[s])));
}

// Closer than this, across, and an azimuth may have to give way to another kind, or be told whole: what is really far, or the
// last chunk that can be seen. That one is no farther from the chunk the view is around than the view and a corner; and who is
// carried may be a chunk further by now than its view, which follows with the next loop (Game::move_riders, view_behind).
float Waypoints::edge(const Row& row) {
    return std::max(kReallyFar, 16.0f * (static_cast<float>(row.view) + 5.0f)) * (1.0f + kSquareMargin);
}

// It is told this angle, and hears of no other before the two have gone so far that it may be half a degree more or less: of the
// eight it is of, that is the first to be asked again if none was to be sooner.
void Waypoints::point(Row& row, u32 s, float angle) const {
    if (!row.angle.at) {
        row.angle.resize(0, words_ * 64), row.told.resize(0, words_ * 64);
        row.due.resize(0, words_ * 8);
    }
    row.angle[s] = angle;
    const double x = row.x - x_[s], z = row.z - z_[s], far = across(x, z);
    double& due = row.due[s >> 3];
    if (!(far > 0)) {
        row.told[s] = 0, due = 0.0;
        return;
    }
    const double length = static_cast<double>(kToldLength) / far;
    row.told[s] = packed(x * length, z * length);
    const double slack = std::min(
        {far * static_cast<double>(kTurnSine) * 0.99, far - static_cast<double>(edge(row)) - 0.01, std::max(std::fabs(x), -z)});
    due = std::min(due, row.gone + gone_[s >> 3] + std::max(slack, 0.0) * 0.999);
}

// `angle`: of the way as it is now.
void Waypoints::turn(Row& row, u32 s, float angle, base::ByteBuf& out, i32 threshold) {
    const float was = row.angle[s];
    if (std::fabs(angle - was) <= kAzimuthThreshold) {
        row.due[s >> 3] = 0.0;  // (it is about to be: asked again with the next step)
        // (It was told whole while it was in view, and which way that was is not written down there: `pass`.)
        if (UNLIKELY(row.told[s] == 0))
            row.told[s] = packed(std::sin(static_cast<double>(was)) * static_cast<double>(kToldLength),
                                 -std::cos(static_cast<double>(was)) * static_cast<double>(kToldLength));
        return;
    }
    point(row, s, angle);
    tell_way(out, threshold, cb::TrackedWaypoint::kUpdate, s, angle);
}

// "receiver.getChunkTrackingView().isInViewDistance(x, z)": ChunkTrackingView.isWithinDistance(..., includeNeighbors = false).
// (Vanilla's ints wrap: a chunk some fifty thousand chunks away is one that it takes for seen, and whoever is there is told of
// anew whenever one of the two moves. Not here: it comes to the same on the bar.)
bool Waypoints::sees(const Row& row, i32 cx, i32 cz) {
    const i64 dx = std::max(0, std::abs(cx - row.cx) - 1), dz = std::max(0, std::abs(cz - row.cz) - 1);
    return dx * dx + dz * dz < static_cast<i64>(row.view) * row.view;
}

void Waypoints::tell(base::ByteBuf& out, i32 threshold, u8 operation, u32 s, Kind kind, float angle) const {
    const Meta& meta = meta_[s];
    const auto op = static_cast<cb::TrackedWaypoint::Operation>(operation);
    cb::TrackedWaypoint packet{op, meta.id, entity::WaypointIcon::kDefaultStyle, false, 0, cb::TrackedWaypoint::kEmpty, 0, 0,
                               0,  0};
    if (op != cb::TrackedWaypoint::kUntrack) {  // (TrackedWaypoint.empty: of Icon.NULL)
        if (!meta.style.empty()) packet.style = meta.style;
        packet.has_color = meta.has_color, packet.color = meta.rgb;
        switch (kind) {
            case kNobody: break;
            case kBlock:
                packet.kind = cb::TrackedWaypoint::kBlock;
                packet.x = meta.bx, packet.y = meta.by, packet.z = meta.bz;
                break;
            case kChunk:
                packet.kind = cb::TrackedWaypoint::kChunk;
                packet.x = cx_[s], packet.z = cz_[s];
                break;
            case kAzimuth:
                packet.kind = cb::TrackedWaypoint::kAzimuth;
                packet.angle = angle;
                break;
        }
    }
    proto::write_packet(out, threshold, packet);
}

void Waypoints::tell_way(base::ByteBuf& out, i32 threshold, u8 operation, u32 s, float angle) {
    Way& way = ways_[s];
    if (UNLIKELY(way.len == 0)) {
        if (!way.too_long) {
            scratch_.clear();
            tell(scratch_, threshold, cb::TrackedWaypoint::kUpdate, s, kAzimuth, 0);
            // A frame whose length is one byte, and that is stored: what is behind that stands in it as it is.
            const u8* const b = scratch_.data;
            if (scratch_.len <= sizeof way.bytes && b[0] + 1u == scratch_.len && (threshold < 0 || b[1] == 0)) {
                static_assert(cb::TrackedWaypoint::kId >= 0x80 && cb::TrackedWaypoint::kId < 0x4000);  // (two bytes)
                way.len = static_cast<u8>(scratch_.len), way.operation_at = threshold < 0 ? 3 : 4;
                std::memcpy(way.bytes, b, scratch_.len);
            }
            way.too_long = way.len == 0;
        }
        if (way.len == 0) return tell(out, threshold, operation, s, kAzimuth, angle);
    }
    u8* const p = out.reserve(sizeof way.bytes);
    std::memcpy(p, way.bytes, sizeof way.bytes);
    p[way.operation_at] = operation;
    out.commit(proto::put_f32(p + way.len - 4, angle));
}

// One pair, as vanilla asks it. `make`: createConnection - what there was gives way to what there is now; else updateConnection -
// what there is is told of what is new, unless it is broken: then it is made anew too.
void Waypoints::step(Row& row, u32 s, bool make, base::ByteBuf& out, i32 threshold) {
    const u32 w = s >> 6;
    const u64 bit = 1ull << (s & 63);
    const Kind had = kind_of(row, s);
    if (!make && had != kNobody) {
        bool broken = true, news = false;
        switch (had) {
            case kNobody: break;
            case kBlock:  // EntityBlockConnection: "distanceManhattan() > 1 || super.isBroken()"
                broken = (jumped_[w] & bit) || ignores(row, s);
                news = stepped_[w] & bit;
                break;
            case kChunk: {  // EntityChunkConnection: of the chunk it was told last
                const Meta& meta = meta_[s];
                const i32 far = std::max(std::abs(cx_[s] - meta.was_cx), std::abs(cz_[s] - meta.was_cz));
                broken = far > 1 || ignores(row, s) || sees(row, meta.was_cx, meta.was_cz);
                news = far > 0;
                break;
            }
            case kAzimuth:  // EntityAzimuthConnection
                if (ignores(row, s) || sees(row, cx_[s], cz_[s]) || distance(row, s) <= kReallyFar) break;
                return turn(row, s, angle_to(row, s), out, threshold);
        }
        if (!broken) {
            if (news) tell(out, threshold, cb::TrackedWaypoint::kUpdate, s, had, 0);
            return;
        }
    }
    // LivingEntity.makeWaypointConnectionWith
    Kind now = kNobody;
    if (row.self != s && (ticked_[w] & bit) && !ignores(row, s))
        now = !(distance(row, s) <= kReallyFar) ? kAzimuth : !sees(row, cx_[s], cz_[s]) ? kChunk : kBlock;
    set_kind(row, s, had, now);
    if (now == kNobody) {
        if (had != kNobody) tell(out, threshold, cb::TrackedWaypoint::kUntrack, s, kNobody, 0);
        return;
    }
    if (now != kAzimuth) return tell(out, threshold, cb::TrackedWaypoint::kTrack, s, now, 0);
    const float angle = angle_to(row, s);
    point(row, s, angle);
    tell_way(out, threshold, cb::TrackedWaypoint::kTrack, s, angle);
}

// ---------------------------------------------------------------------------- all of them

namespace {

// Eight differences to one place, as floats: what is far apart is no less exact for where in the world it is.
ALWAYS_INLINE __m256 from(double at, const double* those) {
    const __m256d here = _mm256_set1_pd(at);
    return _mm256_set_m128(_mm256_cvtpd_ps(_mm256_sub_pd(here, _mm256_load_pd(those + 4))),
                           _mm256_cvtpd_ps(_mm256_sub_pd(here, _mm256_load_pd(those))));
}
ALWAYS_INLINE u32 bits_of(__m256 mask) { return static_cast<u32>(_mm256_movemask_ps(mask)); }

// phys::mth_atan2 of four, statement by statement: the same doubles to the last bit.
ALWAYS_INLINE __m256d four_atan2(__m256d y, __m256d x) {
    const phys::AtanTables& tab = phys::atan_tables();
    const auto all = [](double v) { return _mm256_set1_pd(v); };
    const __m256d sign = all(-0.0), none = _mm256_setzero_pd();
    const __m256d square = _mm256_add_pd(_mm256_mul_pd(x, x), _mm256_mul_pd(y, y));
    const __m256d neg_y = _mm256_cmp_pd(y, none, _CMP_LT_OQ), neg_x = _mm256_cmp_pd(x, none, _CMP_LT_OQ);
    y = _mm256_xor_pd(y, _mm256_and_pd(neg_y, sign)), x = _mm256_xor_pd(x, _mm256_and_pd(neg_x, sign));
    const __m256d steep = _mm256_cmp_pd(y, x, _CMP_GT_OQ);
    const __m256d less = _mm256_blendv_pd(y, x, steep), more = _mm256_blendv_pd(x, y, steep);
    const __m256i halved = _mm256_srli_epi64(_mm256_castpd_si256(square), 1);  // (of a square: its sign is none)
    __m256d inverse = _mm256_castsi256_pd(_mm256_sub_epi64(_mm256_set1_epi64x(6910469410427058090LL), halved));
    inverse = _mm256_mul_pd(
        inverse, _mm256_sub_pd(all(1.5), _mm256_mul_pd(_mm256_mul_pd(_mm256_mul_pd(all(0.5), square), inverse), inverse)));
    const __m256d sine = _mm256_mul_pd(less, inverse), cosine = _mm256_mul_pd(more, inverse);
    const __m256d bias = _mm256_castsi256_pd(_mm256_set1_epi64x(4805340802404319232LL));
    const __m256d rounded = _mm256_add_pd(bias, sine);
    const __m256i at = _mm256_and_si256(_mm256_castpd_si256(rounded), _mm256_set1_epi64x(0xFFFFFFFFLL));
    const __m256d phi = _mm256_i64gather_pd(tab.asin, at, 8), cos_phi = _mm256_i64gather_pd(tab.cos, at, 8);
    const __m256d sin_phi = _mm256_sub_pd(rounded, bias);
    const __m256d sd = _mm256_sub_pd(_mm256_mul_pd(sine, cos_phi), _mm256_mul_pd(cosine, sin_phi));
    const __m256d d = _mm256_mul_pd(_mm256_mul_pd(_mm256_add_pd(all(6.0), _mm256_mul_pd(sd, sd)), sd), all(0.16666666666666666));
    __m256d theta = _mm256_add_pd(phi, d);
    theta = _mm256_blendv_pd(theta, _mm256_sub_pd(all(1.5707963267948966), theta), steep);
    theta = _mm256_blendv_pd(theta, _mm256_sub_pd(all(3.141592653589793), theta), neg_x);
    return _mm256_xor_pd(theta, _mm256_and_pd(neg_y, sign));
}

}  // namespace

void Waypoints::eight_angles(const Row& row, u32 first, float* out) const {
    for (u32 four = 0; four < 8; four += 4) {
        const __m256d x = _mm256_sub_pd(_mm256_set1_pd(row.x), _mm256_load_pd(x_.at + first + four));
        const __m256d z = _mm256_sub_pd(_mm256_set1_pd(row.z), _mm256_load_pd(z_.at + first + four));
        _mm_storeu_ps(out + four, _mm256_cvtpd_ps(four_atan2(x, _mm256_xor_pd(z, _mm256_set1_pd(-0.0)))));
    }
}

// The angle between the way there was and the way there is, by its sine: "|told x now| > sin(half a degree) * |told| * |now|"; or
// it is a quarter turn and more; or (x, -z) has gone over from half a turn to minus that, where an angle jumps. Of who is no way
// at all - right above, or told of as that - it may be anything. Close: `edge`.
//
// Slack: who goes d blocks turns the way to one that is h away by a sine of d / h at the most. So it takes h * sin(half a degree)
// - |told x now| of them, or as many as there are to what is close, or to the line behind it where the angle jumps.
ALWAYS_INLINE Waypoints::Turned Waypoints::turned(const Row& row, u32 first, u32 all) const {
    const __m256 sign = _mm256_set1_ps(-0.0f);
    const __m256 x = from(row.x, x_.at + first), z = from(row.z, z_.at + first);
    const __m256i told = _mm256_load_si256(reinterpret_cast<const __m256i*>(row.told.at + first));
    const __m256 was_x = _mm256_cvtepi32_ps(_mm256_srai_epi32(_mm256_slli_epi32(told, 16), 16));
    const __m256 was_z = _mm256_cvtepi32_ps(_mm256_srai_epi32(told, 16));
    const __m256 square = _mm256_add_ps(_mm256_mul_ps(x, x), _mm256_mul_ps(z, z));
    const __m256 far = _mm256_sqrt_ps(square);
    const __m256 cross = _mm256_andnot_ps(sign, _mm256_fmsub_ps(was_x, z, _mm256_mul_ps(was_z, x)));
    const __m256 along = _mm256_fmadd_ps(was_x, x, _mm256_mul_ps(was_z, z));
    const __m256 most = _mm256_mul_ps(far, _mm256_set1_ps(kTurnSine * kToldLength));
    const __m256 wide =
        _mm256_or_ps(_mm256_cmp_ps(cross, most, _CMP_NLE_UQ), _mm256_cmp_ps(along, _mm256_setzero_ps(), _CMP_NGT_UQ));
    const __m256 over = _mm256_andnot_ps(z, _mm256_xor_ps(x, was_x));  // (by their signs)
    const u32 has = bits_of(_mm256_or_ps(wide, over)) & all;
    const __m256 to_close = _mm256_sub_ps(far, _mm256_set1_ps(edge(row)));

    const __m256 to_turn = _mm256_mul_ps(_mm256_sub_ps(most, cross), _mm256_set1_ps(1.0f / kToldLength));
    const __m256 to_jump = _mm256_max_ps(_mm256_andnot_ps(sign, x), _mm256_xor_ps(z, sign));
    const __m256 slack = _mm256_max_ps(_mm256_min_ps(_mm256_min_ps(to_turn, to_close), to_jump), _mm256_setzero_ps());
    const __m256i lanes = _mm256_setr_epi32(1, 2, 4, 8, 16, 32, 64, 128);
    const __m256i asks = _mm256_cmpeq_epi32(_mm256_and_si256(_mm256_set1_epi32(static_cast<i32>(all & ~has)), lanes), lanes);
    const __m256 held = _mm256_blendv_ps(_mm256_set1_ps(1.0e9f), slack, _mm256_castsi256_ps(asks));
    __m128 least = _mm_min_ps(_mm256_castps256_ps128(held), _mm256_extractf128_ps(held, 1));
    least = _mm_min_ps(least, _mm_movehl_ps(least, least));
    least = _mm_min_ss(least, _mm_shuffle_ps(least, least, 1));
    return {has, bits_of(_mm256_cmp_ps(to_close, _mm256_setzero_ps(), _CMP_NGT_UQ)), _mm_cvtss_f32(least) * 0.999f};
}

// Of the columns of a word, those whose eight are to be asked by now.
ALWAYS_INLINE u64 Waypoints::due(const Row& row, u32 w) const {
    const __m256d gone = _mm256_set1_pd(row.gone);
    const auto four = [&](u32 g) {
        const __m256d now = _mm256_add_pd(gone, _mm256_load_pd(gone_.at + g));
        return static_cast<u64>(_mm256_movemask_pd(_mm256_cmp_pd(_mm256_load_pd(row.due.at + g), now, _CMP_LE_OQ)));
    };
    return _pdep_u64(four(w * 8) | four(w * 8 + 4) << 4, 0x0101010101010101ull) * 0xFF;
}

ALWAYS_INLINE Waypoints::Reach Waypoints::reach(const Row& row, u32 first) const {
    const __m256 x = from(row.x, x_.at + first), y = from(row.y, y_.at + first), z = from(row.z, z_.at + first);
    const __m256 square = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(x, x), _mm256_mul_ps(y, y)), _mm256_mul_ps(z, z));
    const __m256 most =
        _mm256_min_ps(_mm256_load_ps(reach_.at + first), _mm256_set1_ps(static_cast<float>(row.range * row.range)));
    return {bits_of(_mm256_cmp_ps(square, _mm256_mul_ps(most, _mm256_set1_ps(1.0f - kSquareMargin)), _CMP_GE_OQ)),
            bits_of(_mm256_cmp_ps(square, _mm256_mul_ps(most, _mm256_set1_ps(1.0f + kSquareMargin)), _CMP_LE_OQ))};
}

ALWAYS_INLINE u32 Waypoints::close(const Row& row, u32 first) const {
    const __m256 x = from(row.x, x_.at + first), y = from(row.y, y_.at + first), z = from(row.z, z_.at + first);
    const __m256 square = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(x, x), _mm256_mul_ps(y, y)), _mm256_mul_ps(z, z));
    return bits_of(_mm256_cmp_ps(square, _mm256_set1_ps(kReallyFar * kReallyFar * (1.0f + kSquareMargin)), _CMP_LE_OQ));
}

ALWAYS_INLINE u32 Waypoints::seen(const Row& row, u32 first) const {
    const auto over = [](i32 at, const i32* those) {
        const __m256i away =
            _mm256_abs_epi32(_mm256_sub_epi32(_mm256_load_si256(reinterpret_cast<const __m256i*>(those)), _mm256_set1_epi32(at)));
        const __m256i more = _mm256_max_epi32(_mm256_sub_epi32(away, _mm256_set1_epi32(1)), _mm256_setzero_si256());
        const __m256i held = _mm256_min_epi32(more, _mm256_set1_epi32(32767));  // (two squares of that still fit)
        return _mm256_mullo_epi32(held, held);
    };
    const __m256i square = _mm256_add_epi32(over(row.cx, cx_.at + first), over(row.cz, cz_.at + first));
    return bits_of(_mm256_castsi256_ps(_mm256_cmpgt_epi32(_mm256_set1_epi32(row.view * row.view), square)));
}

// "ClientboundTrackedWaypointPacket.updateWaypointPosition(source.getUUID(), icon, currentPosition)", of each who has gone a
// block further: the same bytes to everybody.
void Waypoints::frame_steps(i32 threshold) {
    steps_.clear();
    for (u32 w = 0; w * 64 < top_; ++w) {
        u32 s = w * 64;
        for (u64 left = stepped_[w]; left; left &= left - 1) {
            const u32 at = w * 64 + static_cast<u32>(std::countr_zero(left));
            for (; s <= at; ++s) step_at_[s] = steps_.len;
            tell(steps_, threshold, cb::TrackedWaypoint::kUpdate, at, kBlock, 0);
        }
        for (; s < w * 64 + 64; ++s) step_at_[s] = steps_.len;
    }
    step_at_[(top_ + 63) / 64 * 64] = steps_.len;
}

void Waypoints::pass(base::ByteBuf* const* outs, i32 threshold) {
    if (!news_) return;
    news_ = false;
    const u32 words = (top_ + 63) / 64;
    if (words != 0) frame_steps(threshold);
    for (u32 g = 0; g < words * 8; ++g) gone_[g] += std::exchange(stride_[g], 0.0);
    for (u32 r = 0; r < rows_.size(); ++r) {
        Row& row = rows_[r];
        const bool asked = std::exchange(row.asked, false), anew = std::exchange(row.anew, false);
        if (!row.in && !asked && row.known == 0) continue;
        if (row.bits.size() < static_cast<usize>(words_) * kKinds) row.bits.resize(static_cast<usize>(words_) * kKinds, 0);
        base::ByteBuf& out = *outs[r];
        const bool limited = row.range < kMostRange || out_there(row.x, row.y, row.z);
        // Of the packets that are the same to everybody those of neighbours lie side by side: copied as one.
        u32 from = 0, to = 0;
        const auto copy = [&](u32 begin, u32 end) {
            if (begin != to) {
                out.append(steps_.data + from, to - from);
                from = begin;
            }
            to = end;
        };
        for (u32 w = 0; w < words; ++w) {
            const u64 block = row_of(row, kBlock)[w], chunk = row_of(row, kChunk)[w], way = row_of(row, kAzimuth)[w];
            const u64 known = block | chunk | way;
            // createConnection: of who is made known anew, and of who is not known and moved, or whose receiver did.
            u64 make = anew ? ~0ull : row.in ? anew_[w] | (moved_[w] & ~known) : 0;
            if (asked) make |= ~known;
            make &= live_[w] & ticked_[w];
            if (row.self >> 6 == w) make &= ~(1ull << (row.self & 63));
            // updateConnection: of the others, of who is known.
            const u64 update = known & ~make & (asked ? ~0ull : moved_[w]);
            if (!(make | update)) continue;

            // Which of them are to be asked one by one: where a kind may give way to another, or more is to be said than to all.
            u64 one = (make & known) | (update & ((block & jumped_[w]) | (chunk & crossed_[w])));
            u64 maybe = make & ~known, near = update & block;
            if (UNLIKELY(row.spectator)) {  // (nobody is out of its range)
                one |= maybe;
                maybe = near = 0;
            } else {
                one |= update & spectators_[w];
                maybe &= ~spectators_[w];
                for (const u32 s : row.on)
                    if (s >> 6 == w) one |= (make | update) & (1ull << (s & 63));
                if (LIKELY(!limited)) {
                    one |= maybe & ~limited_[w];
                    maybe &= limited_[w], near &= limited_[w];
                }
            }
            const u64 ways = update & way & ~one, chunks = update & chunk & ~one;
            const u64 ends = row.spectator ? 0 : limited ? ways | chunks : (ways | chunks) & limited_[w];
            const auto eights = [](u64 of, auto&& ask) {  // ask(first of eight, which of them): a bit of each for `one`
                u64 found = 0;
                while (of) {
                    const u32 g = static_cast<u32>(std::countr_zero(of)) & ~7u;
                    const u32 these = static_cast<u32>((of >> g) & 0xFF);
                    found |= static_cast<u64>(ask(g, these) & these) << g;
                    of &= ~(0xFFull << g);
                }
                return found;
            };
            u64 found = 0;
            // Of these it is known that nothing else can be news: neither out of range, nor close - `again` in view, and really
            // far all the same: broken, and made once more as what it was.
            u64 turns = 0, again = 0;
            if (ways)
                turns = eights(ways & due(row, w), [&](u32 g, u32 these) {
                    const Turned is = turned(row, w * 64 + g, (way >> g) & 0xFF);
                    double& next = row.due[w * 8 + (g >> 3)];
                    next = row.gone + gone_[w * 8 + (g >> 3)] + static_cast<double>(is.slack);
                    if (is.turned & ~these) next = 0.0;  // (of one that is not asked now: it stands, and so does its receiver)
                    if (UNLIKELY(is.close & these)) {
                        const u32 closer = close(row, w * 64 + g) & these;
                        found |= static_cast<u64>(closer) << g;
                        again |= static_cast<u64>(seen(row, w * 64 + g) & these & ~closer) << g;
                    }
                    return is.turned;
                });
            if (chunks) found |= eights(chunks, [&](u32 g, u32) { return seen(row, w * 64 + g); });
            if (near | ends) found |= eights(near | ends, [&](u32 g, u32) { return reach(row, w * 64 + g).out; });
            if (maybe) found |= eights(maybe & ~one, [&](u32 g, u32) { return reach(row, w * 64 + g).in; });
            one |= found;
            again &= ~one, turns &= ~(one | again);

            const u64 same = update & block & stepped_[w] & ~one, others = stepped_[w] & ~same;
            for (u64 left = same; left;) {
                const u32 begin = static_cast<u32>(std::countr_zero(left));
                const u64 behind = others & ~((2ull << begin) - 1);
                const u32 end = behind ? static_cast<u32>(std::countr_zero(behind)) : 64;
                copy(step_at_[w * 64 + begin], step_at_[w * 64 + end]);
                left &= end == 64 ? 0 : ~0ull << end;
            }
            for (u64 left = turns | again; left;) {
                const u32 g = static_cast<u32>(std::countr_zero(left)) & ~7u;
                u32 these = static_cast<u32>((left >> g) & 0xFF);
                left &= ~(0xFFull << g);
                float angles[8];
                if (these & (these - 1))
                    eight_angles(row, w * 64 + g, angles);
                else
                    angles[std::countr_zero(these)] = angle_to(row, w * 64 + g + static_cast<u32>(std::countr_zero(these)));
                for (; these; these &= these - 1) {
                    const u32 i = static_cast<u32>(std::countr_zero(these)), s = w * 64 + g + i;
                    if (LIKELY(!((again >> (g + i)) & 1))) {
                        turn(row, s, angles[i], out, threshold);
                        continue;
                    }
                    // (Which way that is is asked for when it is out of view: until then it is told again whatever it is.)
                    row.angle[s] = angles[i], row.told[s] = 0, row.due[s >> 3] = 0.0;
                    tell_way(out, threshold, cb::TrackedWaypoint::kTrack, s, angles[i]);
                }
            }
            for (; one; one &= one - 1) {
                const u32 s = w * 64 + static_cast<u32>(std::countr_zero(one));
                step(row, s, (make >> (s & 63)) & 1, out, threshold);
            }
        }
        out.append(steps_.data + from, to - from);
    }
    for (u32 w = 0; w < words; ++w) {
        for (u64 left = crossed_[w]; left; left &= left - 1) {
            const u32 s = w * 64 + static_cast<u32>(std::countr_zero(left));
            meta_[s].was_cx = cx_[s], meta_[s].was_cz = cz_[s];
        }
        moved_[w] = stepped_[w] = jumped_[w] = crossed_[w] = anew_[w] = 0;
    }
}

}  // namespace server
