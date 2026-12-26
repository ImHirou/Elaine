// SPDX-License-Identifier: GPL-3.0-or-later
// The spread itself of `/spreadplayers`: SpreadPlayersCommand (26.3) without its world - where so many positions come to lie
// that no two are nearer than so much, each over ground that can be stood on. createInitialPositions, spreadPositions and what
// setPlayerPositions measures, number for number, and SpreadPlayersCommand.Position.
//
// Vanilla does all of it before the next thing happens: ten thousand rounds at the most, each of every position with every
// other, and what ground it asks about it has loaded or made meanwhile. Here it is done in parts: run() goes on until its
// budget is used up or a column is asked for that is not there, and goes on from that very place when it is called again
// (server/commands/spreadplayers.cpp). What it comes to is the same.
#pragma once

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

#include "base/types.hpp"

namespace server {

// Position.getSpawnY and isSafe, of one column.
struct Landing {
    i32 y = 0;  // getSpawnY: where its feet come to be
    bool safe = false;
};
// `air(y)`: the block there is air - as whatever lies outside of the world is. `stands(y)`: it is no liquid and one of
// #entities_can_teleport_to. `top`: nothing but air lies above it (the world's last layer, or less).
//
// "under" may be any int. Vanilla counts down from there block by block - and from an INT_MAX, whose "maxHeight + 1" wraps, two
// thousand million of them; what is above `top` is air, so here that is passed over.
template <class Air, class Stands>
Landing landing(i32 max_height, i32 min_y, i32 top, Air&& air, Stands&& stands) {
    Landing out;
    i32 at = java_add(max_height, 1);
    bool above2 = air(at);
    at = java_sub(at, 1);
    bool above1 = air(at);
    if (at > top + 1) at = top + 1, above1 = above2 = true;
    out.y = java_add(max_height, 1);
    while (at > min_y) {
        --at;
        const bool here = air(at);
        if (!here && above1 && above2) {
            out.y = at + 1;
            break;
        }
        above2 = above1;
        above1 = here;
    }
    const i32 on = java_sub(out.y, 1);
    out.safe = on < max_height && stands(on);
    return out;
}

class Spread {
  public:
    struct Position {
        double x = 0, z = 0;
        double length() const { return std::sqrt(x * x + z * z); }
        double dist(const Position& to) const {
            const double dx = x - to.x, dz = z - to.z;
            return std::sqrt(dx * dx + dz * dz);
        }
    };
    enum Step : u8 {
        kDone,
        kFailed,  // ten thousand rounds were not enough: min_distance()
        kMore,    // its budget is used up
        kWaits,   // for the ground at waits_for()
    };
    static constexpr i32 kMostRounds = 10000;              // MAX_ITERATION_COUNT
    static constexpr u64 kColumnCost = 64;                 // of a budget, where a position measured against another is one
    static constexpr double kFar = 3.4028234663852886e38;  // "(double) Float.MAX_VALUE"

    // `next`: RandomSource.nextDouble.
    template <class Next>
    Spread(u32 count, float x, float z, float distance, float range, Next&& next)
        : min_x_(static_cast<double>(x - range)),
          min_z_(static_cast<double>(z - range)),
          max_x_(static_cast<double>(x + range)),
          max_z_(static_cast<double>(z + range)),
          apart_(static_cast<double>(distance)),
          at_(count),
          ground_(count),
          known_(count, 0) {
        for (Position& p : at_) randomize(p, next);
    }

    // `ground(position, landing)`: what is under it; false: that is not known yet. A budget is for every() at the least.
    template <class Next, class Ground>
    Step run(u64 budget, Next&& next, Ground&& ground) {
        const u32 n = static_cast<u32>(at_.size());
        for (;;) {
            switch (phase_) {
                case Phase::kApart:
                    for (; i_ < n; ++i_) {
                        if (budget < n) return kMore;
                        budget -= n;
                        move_apart(i_, next);
                    }
                    i_ = 0;
                    if (!collided_) {
                        phase_ = Phase::kGround;
                    } else if (!next_round()) {
                        return kFailed;
                    }
                    break;
                case Phase::kGround:
                    for (; i_ < n; ++i_) {
                        if (!known_[i_]) {
                            if (budget < kColumnCost) return kMore;
                            budget -= kColumnCost;
                            if (!ground(at_[i_], ground_[i_])) return kWaits;
                            known_[i_] = 1;
                        }
                        if (ground_[i_].safe) continue;
                        randomize(at_[i_], next);
                        known_[i_] = 0;
                        collided_ = true;
                    }
                    i_ = 0;
                    // (The last round there may be is one too many, whatever came of it: "if (iteration >= 10000)" throws.)
                    if (!next_round()) return kFailed;
                    if (!was_collided_) phase_ = Phase::kMeasure, nearest_.assign(n, std::numeric_limits<double>::max());
                    break;
                case Phase::kMeasure:
                    for (; i_ < n; ++i_) {
                        if (budget < n) return kMore;
                        budget -= n;
                        for (u32 j = 0; j < n; ++j)
                            if (j != i_) nearest_[i_] = java_min(at_[i_].dist(at_[j]), nearest_[i_]);
                    }
                    return kDone;  // (and again, until look_again() says otherwise)
            }
        }
    }

    // kDone, and some time has gone by since the first of them was looked at: what is under each now, as setPlayerPositions asks
    // it once more for each that it sends ("position.getSpawnY(level, maxHeight)"). False: one is not there any more, or is no
    // ground to stand on - run() goes on from the ground, and looks for another place where it has to.
    template <class Ground>
    bool look_again(Ground&& ground) {
        bool as_it_was = true;
        for (u32 i = 0; i < at_.size(); ++i) {
            known_[i] = ground(at_[i], ground_[i]);
            as_it_was = as_it_was && known_[i] && ground_[i].safe;
        }
        if (!as_it_was) phase_ = Phase::kGround, i_ = 0, collided_ = false;
        return as_it_was;
    }

    u64 every() const { return std::max<u64>(at_.size(), kColumnCost); }  // the least a budget may be
    u32 size() const { return static_cast<u32>(at_.size()); }
    const std::vector<Position>& positions() const { return at_; }
    // kDone: what lies under each, and how far each is from the one nearest to it.
    i32 y(u32 position) const { return ground_[position].y; }
    double nearest(u32 position) const { return nearest_[position]; }
    // kFailed: how near the nearest two lay ("%.2f": "try using spread of at most").
    double min_distance() const { return least_ == kFar ? 0.0 : least_; }
    // kWaits: the first whose ground is not known, and those behind it are asked for next, where they lie now.
    u32 waits_for() const { return i_; }
    bool known(u32 position) const { return known_[position] != 0; }

  private:
    enum class Phase : u8 { kApart, kGround, kMeasure };

    // Math.min: a NaN stays one (of a centre that is no number of blocks: "1" and forty noughts, which is no error of the line).
    static double java_min(double a, double b) { return a != a ? a : b != b ? b : std::min(a, b); }

    // Mth.nextDouble(random, min, max): no draw where there is nothing to choose.
    template <class Next>
    static double between(Next& next, double min, double max) {
        return min < max ? next() * (max - min) + min : min;
    }
    template <class Next>
    void randomize(Position& p, Next& next) const {
        p.x = between(next, min_x_, max_x_);
        p.z = between(next, min_z_, max_z_);
    }

    // The end of a round: false, there is no other.
    bool next_round() {
        was_collided_ = collided_;
        ++round_;
        if (round_ >= kMostRounds) return false;
        if (collided_) phase_ = Phase::kApart, collided_ = false, least_ = kFar;
        return true;
    }

    template <class Next>
    void move_apart(u32 i, Next& next) {
        Position& p = at_[i];
        u32 neighbours = 0;
        Position average;
        for (u32 j = 0; j < at_.size(); ++j) {
            if (j == i) continue;
            const Position& other = at_[j];
            const double dist = p.dist(other);
            least_ = java_min(dist, least_);
            if (!(dist < apart_)) continue;
            ++neighbours;
            average.x = average.x + (other.x - p.x);
            average.z = average.z + (other.z - p.z);
        }
        if (neighbours > 0) {
            average.x = average.x / static_cast<double>(neighbours);
            average.z = average.z / static_cast<double>(neighbours);
            if (const double length = average.length(); length > 0.0) {
                p.x = p.x - average.x / length;
                p.z = p.z - average.z / length;
            } else {
                randomize(p, next);
            }
            collided_ = true;
            known_[i] = 0;
        }
        if (clamp(p)) collided_ = true, known_[i] = 0;
    }

    bool clamp(Position& p) const {
        bool changed = false;
        const auto within = [&](double& v, double min, double max) {
            if (v < min)
                v = min, changed = true;
            else if (v > max)
                v = max, changed = true;
        };
        within(p.x, min_x_, max_x_);
        within(p.z, min_z_, max_z_);
        return changed;
    }

    double min_x_, min_z_, max_x_, max_z_, apart_;
    std::vector<Position> at_;
    std::vector<Landing> ground_;
    std::vector<u8> known_;  // ground_ is that of where the position lies now
    std::vector<double> nearest_;
    Phase phase_ = Phase::kApart;
    u32 i_ = 0;
    i32 round_ = 0;  // "iteration"
    bool collided_ = false, was_collided_ = false;
    double least_ = kFar;  // "minDistance"
};

}  // namespace server
