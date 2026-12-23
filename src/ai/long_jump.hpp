// SPDX-License-Identifier: GPL-3.0-or-later
// A long jump worked out (net.minecraft.world.entity.ai.behavior, 26.3): which block a mob tries to land on, and the
// velocity that takes it there. Arithmetic that knows neither a game nor a brain: who jumps, and when, is
// server/mobs/behaviors_jump.cpp.
//   JumpCandidates   LongJumpToRandomPos.jumpCandidates - every block of a box about the mob, each by its weight - and
//                    WeightedRandom.getRandomItem, which takes one of them
//   PreferredJumps   LongJumpToPreferredBlock.getJumpCandidate - which of them is asked about next by who wants to land
//                    on some blocks before any other
//   jump_vector      LongJumpUtil.calculateJumpVectorForAngle, isClearTransition
#pragma once

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <type_traits>
#include <utility>

#include "proto/entity_codec.hpp"
#include "world/collide.hpp"
#include "worldgen/jmath.hpp"

namespace ai {

// LongJumpToRandomPos.start's list: "BlockPos.betweenClosedStream(...)" - x runs fastest, then y, then z - without
// the mob's own block, each of a weight of "Mth.ceil(mobPos.distSqr(pos))": whole numbers, the square of how far
// it is. One is drawn as WeightedRandom.getRandomItem draws it - one draw below the sum of the weights that are
// left, and the first in the list's order whose weight takes what is left of it below nought - and is removed.
// (Vanilla walks its list for the sum, for the draw and to remove one: of 1330 candidates drawn until none is left -
// what a mob does that finds no landing - that is n + n/2 + n/2 steps a draw, 1.8 million in all. The sums are a
// Fenwick tree's here, eleven steps a draw, and the same draw is the same block.)
class JumpCandidates {
  public:
    static constexpr i32 kMost = 11 * 11 * 11;  // a goat's: five blocks up and down, five to every side
    // `height`, `width`: maxLongJumpHeight, maxLongJumpWidth.
    JumpCandidates(proto::BlockPos mob, i32 height, i32 width)
        : mob_(mob), height_(height), width_(width), n_((2 * width + 1) * (2 * height + 1) * (2 * width + 1)) {
        if (n_ > kMost) std::abort();
        for (i32 i = 0; i < n_; ++i) total_ += sum_[i + 1] = weight(block(i));
        for (i32 i = 1; i <= n_; ++i)
            if (const i32 up = i + (i & -i); up <= n_) sum_[up] += sum_[i];
    }
    bool empty() const { return total_ == 0; }
    i32 total() const { return total_; }
    // getRandomItem, and List.remove. `next_int`: u32(u32 bound). Not of an empty list.
    template <class NextInt>
    proto::BlockPos take(NextInt&& next_int) {
        i32 left = static_cast<i32>(next_int(static_cast<u32>(total_))), i = 0;
        for (i32 step = static_cast<i32>(std::bit_floor(static_cast<u32>(n_))); step; step >>= 1)
            if (i + step <= n_ && sum_[i + step] <= left) i += step, left -= sum_[i];
        const proto::BlockPos p = block(i);
        const i32 gone = weight(p);
        for (i32 k = i + 1; k <= n_; k += k & -k) sum_[k] -= gone;
        total_ -= gone;
        return p;
    }

  private:
    proto::BlockPos block(i32 i) const {  // BlockPos.betweenClosed: x is i % width, y is i / width % height, z the rest
        const i32 across = 2 * width_ + 1, up = 2 * height_ + 1, slice = i / across;
        return {mob_.x - width_ + i % across, mob_.y - height_ + slice % up, mob_.z - width_ + slice / up};
    }
    i32 weight(proto::BlockPos p) const {  // (its own block's is nought: it is never drawn)
        const i32 dx = p.x - mob_.x, dy = p.y - mob_.y, dz = p.z - mob_.z;
        return dx * dx + dy * dy + dz * dz;
    }
    proto::BlockPos mob_;
    i32 height_, width_, n_, total_ = 0;
    i32 sum_[kMost + 1];  // [1 ..]: sum_[i] is the weight of the (i & -i) candidates that end with the i-th
};

// Math.sin and Math.cos of an angle on either side of nought (worldgen::jmath: of nought and up).
inline double jump_sin(double x) { return x < 0 ? -worldgen::jmath::sin(-x) : worldgen::jmath::sin(x); }
inline double jump_cos(double x) { return worldgen::jmath::cos(std::fabs(x)); }

// "checkCollision = false" (a Breeze's: what is in its way it finds out), for `clear` below.
struct Unchecked {
    bool operator()(const world::Aabb&) const { return true; }
};
// LongJumpUtil.calculateJumpVectorForAngle(body, targetPos, maxJumpVelocity, angle, checkCollision): the
// velocity something at `from` leaves the ground with, `angle` degrees up from it, to come down half a block short of
// `to` - if it is no faster than `max_velocity` and the way there is clear of the first samples to the last. `width`,
// `height`: getDimensions(Pose.LONG_JUMPING). `clear(box)`: Level.noCollision(body, box) - Unchecked: no way is looked at.
// False: there is none.
// (Math.atan2 is the C library's here: HotSpot's may be another double in its last bit.)
template <class Clear>
bool jump_vector(const double from[3], const double to[3], float max_velocity, i32 angle, double gravity, float width,
                 float height, Clear&& clear, double out[3]) {
    // "new Vec3(targetPos.x - mobPos.x, 0.0, targetPos.z - mobPos.z).normalize().scale(0.5)"
    double px = to[0] - from[0], pz = to[2] - from[2];
    const double flat = std::sqrt(px * px + pz * pz);
    if (flat < 9.999999747378752E-6)  // Vec3.normalize
        px = pz = 0.0;
    else
        px = px / flat * 0.5, pz = pz / flat * 0.5;
    const double dx = to[0] - px - from[0], y = to[1] - from[1], dz = to[2] - pz - from[2];
    const float rad = static_cast<float>(angle) * 3.1415927f / 180.0f;
    const double plane = std::atan2(dz, dx);
    const double r2 = dx * dx + dz * dz, r = std::sqrt(r2);
    const double sin_2 = jump_sin(static_cast<double>(2.0f * rad)), sin_up = jump_sin(static_cast<double>(rad)),
                 cos_up = jump_cos(static_cast<double>(rad));
    const double sin_plane = jump_sin(plane), cos_plane = jump_cos(plane);
    const double v0_sqr = r2 * gravity / (r * sin_2 - 2.0 * y * (cos_up * cos_up));  // (Math.pow(x, 2.0) is x * x)
    // (As the two are asked: what is no number passes both - and is no velocity, below.)
    if (v0_sqr < 0.0) return false;
    const double v0 = std::sqrt(v0_sqr);
    if (v0 > static_cast<double>(max_velocity)) return false;
    const double v0_r = v0 * cos_up, v0_y = v0 * sin_up;
    out[0] = v0_r * cos_plane * 0.949999988079071, out[1] = v0_y * 0.949999988079071;
    out[2] = v0_r * sin_plane * 0.949999988079071;
    if constexpr (std::is_same_v<std::remove_cvref_t<Clear>, Unchecked>) return true;
    // "Mth.ceil(r / v0r) * 2": twice the ticks it is in the air. (A mob's gravity is an attribute, and a tag may say one
    // that is next to nothing: what would be in the air for longer than 256 ticks - a goat is for some twenty - does not
    // jump here. With none at all it does not ask: Entity.move has on the ground only what "delta.y < 0" brought there.)
    const double flight = std::ceil(r / v0_r);
    if (flight > 256.0) return false;
    const i32 samples = proto::java_int(flight) * 2;
    double ri = 0.0, last[3] = {0, 0, 0};
    const double least = static_cast<double>(std::min(width, height));
    for (i32 i = 0; i < samples - 1; ++i) {
        ri += r / static_cast<double>(samples);
        const double yi = sin_up / cos_up * ri - ri * ri * gravity / (2.0 * v0_sqr * (cos_up * cos_up));
        const double at[3] = {from[0] + ri * cos_plane, from[1] + yi, from[2] + ri * sin_plane};
        if (i > 0) {
            // isClearTransition: its box at places nine tenths of its least side apart, the last of them where it goes.
            const double way[3] = {at[0] - last[0], at[1] - last[1], at[2] - last[2]};
            const double length = std::sqrt(way[0] * way[0] + way[1] * way[1] + way[2] * way[2]);
            const i32 checks = proto::java_int(std::ceil(length / least));
            double unit[3] = {0, 0, 0}, next[3] = {last[0], last[1], last[2]};
            if (!(length < 9.999999747378752E-6))
                for (u32 k = 0; k < 3; ++k) unit[k] = way[k] / length;
            for (i32 c = 0; c < checks; ++c) {
                for (u32 k = 0; k < 3; ++k) next[k] = c == checks - 1 ? at[k] : next[k] + unit[k] * (least * 0.8999999761581421);
                if (!clear(world::entity_box(next[0], next[1], next[2], width, height))) return false;
            }
        }
        for (u32 k = 0; k < 3; ++k) last[k] = at[k];
    }
    return true;
}

// LongJumpToPreferredBlock.getJumpCandidate, of one that wants what it prefers (currentlyWantingPreferredOnes): drawn as
// any candidate is, one after another, until one of them is preferred. The others are put aside
// (notPrefferedJumpCandidates), and when there is none left to draw the first of those is what it is offered - and the
// last thing: who looks through the candidates stops where jumpCandidates is empty (pickCandidate), so the second put
// aside is never asked for, and is not kept here. False: nothing.
struct PreferredJumps {
    proto::BlockPos aside{};
    bool has_aside = false;
    // `next_int`: u32(u32 bound). `preferred(pos)`: is the block below it one of those.
    template <class NextInt, class Preferred>
    bool next(JumpCandidates& left, NextInt&& next_int, Preferred&& preferred, proto::BlockPos& pos) {
        while (!left.empty()) {
            pos = left.take(next_int);
            if (preferred(pos)) return true;
            if (!has_aside) aside = pos, has_aside = true;
        }
        pos = aside;
        return std::exchange(has_aside, false);
    }
};

}  // namespace ai
