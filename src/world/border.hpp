// SPDX-License-Identifier: GPL-3.0-or-later
// The world border of one dimension: where it is, how it moves, and what is within it.
//
// Ports of vanilla (26.3), read from the jar: WorldBorder, with its StaticBorderExtent, MovingBorderExtent and Settings.
// Every level has a border of its own. Who is told of a change, what it does to whom, and what is kept of it is
// server/world_border.cpp; how it stands in the way of what moves is world/collide.hpp (`source`).
//
// It is two things that are not the same: a line that may lie anywhere in a block, which everything is held against that asks
// whether a place is within it (within()) - and a wall that stands on the lines between blocks, outside of that one
// (WorldBorder.getCollisionShape: "Math.floor(getMinX()), ... Math.ceil(getMaxX())"), which stops what moves.
//
// One that moves is asked for its sides with a partial tick of nought, and so has them where they were a tick ago
// (MovingBorderExtent.getMinX: "Mth.lerp(deltaPartialTick, getPreviousSize(), getSize())").
#pragma once

#include <algorithm>
#include <cmath>

#include "base/types.hpp"

namespace world {

// WorldBorder.Settings: what is kept of one, in the order of its codec. As a new level has it (Settings.DEFAULT).
struct BorderSettings {
    double center_x = 0, center_z = 0;
    double damage_per_block = 0.2, safe_zone = 5.0;
    i32 warning_blocks = 5, warning_time = 300;  // (ticks)
    double size = 5.9999968E7;
    i64 lerp_time = 0;  // how many ticks it still moves, to...
    double lerp_target = 0;
    bool operator==(const BorderSettings&) const = default;
};

class Border {
  public:
    static constexpr double kMaxSize = 5.9999968E7;          // MAX_SIZE
    static constexpr double kMaxCenter = 2.9999984E7;        // MAX_CENTER_COORDINATE
    static constexpr i32 kAbsoluteMaxSize = 29999984;        // MinecraftServer.getAbsoluteMaxWorldSize
    static constexpr double kInside = 9.999999747378752E-6;  // (double) 1.0E-5f: how far within the far sides a place is put
    static constexpr double kFar = double{kAbsoluteMaxSize};

    Border() { place(size_); }
    explicit Border(const BorderSettings& s) { restore(s); }

    // WorldBorder.applyInitialSettings. (Vanilla's codec holds the centre within MAX_CENTER_COORDINATE and takes any other number
    // there is; what makes no border at all - no number, a size below one, which no command can set - is as in a new level.)
    void restore(const BorderSettings& s) {
        const BorderSettings as_new;
        const auto in = [](double v, double lo, double hi, double otherwise) { return v >= lo && v <= hi ? v : otherwise; };
        center_x = in(s.center_x, -kMaxCenter, kMaxCenter, as_new.center_x);
        center_z = in(s.center_z, -kMaxCenter, kMaxCenter, as_new.center_z);
        damage_per_block = std::isfinite(s.damage_per_block) ? s.damage_per_block : as_new.damage_per_block;
        safe_zone = std::isfinite(s.safe_zone) ? s.safe_zone : as_new.safe_zone;
        warning_blocks = s.warning_blocks, warning_time = s.warning_time;
        const double size = in(s.size, 1.0, kMaxSize, as_new.size);
        if (s.lerp_time > 0)
            lerp_size(size, in(s.lerp_target, 1.0, kMaxSize, size), s.lerp_time);
        else
            set_size(size);
    }
    BorderSettings settings() const {
        return {center_x, center_z, damage_per_block, safe_zone, warning_blocks, warning_time, size_, lerp_time(), lerp_target()};
    }

    // ---- what a command sets; the first two by set_center and set_size alone
    double center_x = 0, center_z = 0;
    double damage_per_block = 0.2, safe_zone = 5.0;
    i32 warning_blocks = 5, warning_time = 300;

    void set_center(double x, double z) {
        center_x = x, center_z = z;
        place(moves() ? previous_ : size_);
    }
    void set_size(double size) {
        left_ = 0;
        size_ = to_ = previous_ = size;
        place(size);
    }
    // lerpSizeBetween: from one size to another in so many ticks (above none).
    void lerp_size(double from, double to, i64 ticks) {
        if (from == to) return set_size(to);
        from_ = from, to_ = to;
        duration_ = static_cast<double>(ticks), left_ = ticks;
        size_ = previous_ = size_now();
        place(previous_);
    }
    // tick(): a step of one that moves. True: its sides are not where they were.
    bool tick() {
        if (LIKELY(left_ == 0)) return false;
        --left_;
        previous_ = size_;
        size_ = size_now();
        if (left_ <= 0)
            set_size(to_);
        else
            place(previous_);
        return true;
    }

    bool moves() const { return left_ > 0; }
    double size() const { return size_; }
    double lerp_target() const { return to_; }
    i64 lerp_time() const { return left_; }
    double min_x() const { return min_x_; }
    double max_x() const { return max_x_; }
    double min_z() const { return min_z_; }
    double max_z() const { return max_z_; }

    // isWithinBounds
    ALWAYS_INLINE bool within(double x, double z, double margin = 0.0) const {
        return x >= min_x_ - margin && x < max_x_ + margin && z >= min_z_ - margin && z < max_z_ + margin;
    }
    ALWAYS_INLINE bool within_block(i32 x, i32 z) const { return within(static_cast<double>(x), static_cast<double>(z)); }
    // ...of a box, by its sides
    bool within_box(double x0, double z0, double x1, double z1) const {
        return within(x0, z0) && within(x1 - kInside, z1 - kInside);
    }
    // ...of a chunk: by its first block and its last
    bool within_chunk(i32 cx, i32 cz) const { return within_block(cx * 16, cz * 16) && within_block(cx * 16 + 15, cz * 16 + 15); }

    // getDistanceToBorder: to the nearest side; below nought, of what is outside.
    ALWAYS_INLINE double distance(double x, double z) const {
        return std::min(std::min(std::min(x - min_x_, max_x_ - x), z - min_z_), max_z_ - z);
    }
    // isInsideCloseToBorder(source, box): is the wall anything to somebody at (x, z) who asks about a box so wide? (Not, to who
    // is further outside than that.)
    ALWAYS_INLINE bool close_to(double x, double z, double x_size, double z_size) const {
        const double most = std::max(std::max(std::fabs(x_size), std::fabs(z_size)), 1.0);
        return !(distance(x, z) >= most * 2.0) && within(x, z, most);
    }
    // clampVec3ToBound
    double clamp_x(double x) const { return x < min_x_ ? min_x_ : std::min(x, max_x_ - kInside); }
    double clamp_z(double z) const { return z < min_z_ ? min_z_ : std::min(z, max_z_ - kInside); }

    // getCollisionShape: everything but what is between these, from the bottom of all to the top.
    struct Hole {
        double x0, z0, x1, z1;
    };
    const Hole& hole() const { return hole_; }

  private:
    // MovingBorderExtent.calculateSize
    double size_now() const {
        const double progress = (duration_ - static_cast<double>(left_)) / duration_;
        return progress < 1 ? from_ + progress * (to_ - from_) : to_;
    }
    // StaticBorderExtent.updateBox; getMinX and its like of one that moves
    void place(double size) {
        const auto clamp = [](double v) { return v < -kFar ? -kFar : std::min(v, kFar); };
        min_x_ = clamp(center_x - size / 2.0), min_z_ = clamp(center_z - size / 2.0);
        max_x_ = clamp(center_x + size / 2.0), max_z_ = clamp(center_z + size / 2.0);
        hole_ = {std::floor(min_x_), std::floor(min_z_), std::ceil(max_x_), std::ceil(max_z_)};
    }

    double min_x_, min_z_, max_x_, max_z_;
    Hole hole_;
    double size_ = kMaxSize, previous_ = kMaxSize;
    double from_ = kMaxSize, to_ = kMaxSize, duration_ = 0;
    i64 left_ = 0;  // MovingBorderExtent.lerpProgress; none: it stands
};

}  // namespace world
