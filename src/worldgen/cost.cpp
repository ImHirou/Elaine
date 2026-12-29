// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/cost.hpp"

#include <algorithm>
#include <limits>

#include "worldgen/density.hpp"
#include "worldgen/upscale.hpp"

namespace worldgen {

namespace wg = proto::gen::worldgen;
using wg::Node;
using wg::Op;

namespace {

constexpr i64 kNowhere = std::numeric_limits<i64>::max();
// Calls of a function by another, for all that a world asks: how long the going through may take itself.
constexpr u64 kMostCalls = 20'000'000;
// (Math.floorDiv and floorMod, of whole numbers that no int may hold.)
constexpr i64 floor_div64(i64 a, i64 b) { return a / b - (a % b != 0 && (a ^ b) < 0); }
constexpr i64 floor_mod64(i64 a, i64 b) { return a - floor_div64(a, b) * b; }
// How far down find_top_surface may have to look: from the upper bound to the lower, or where nobody can say what that comes to
// as far as Sampler goes.
u64 steps_down(const Node& n, const Bound& upper) {
    const double most = upper.plain() ? static_cast<double>(upper.most) : 2147483648.0;
    return static_cast<u64>(
        std::clamp((most - static_cast<double>(n.i0)) / static_cast<double>(n.i1) + 1.0, 1.0, static_cast<double>(kMostProbes)));
}
constexpr const char* kTooMuch = "It takes longer to work out than a server has";
constexpr const char* kTooLarge = "It is worked out over more places at once than there is room for";

}  // namespace

bool Costs::no(const char* what) {
    if (!wrong_) wrong_ = what;
    return false;
}
bool Costs::spend(u64 n) {
    spent_ += std::min(n, u64{1} << 60);
    if (++calls_ > kMostCalls || spent_ > most_) no(kTooMuch);
    return !wrong_;
}

bool Costs::begin(u64 most, std::string& why) {
    why.clear();
    spent_ = held_ = in_caches_ = 0;
    most_ = most;
    wrong_ = nullptr;
    for (Cell& c : cells_) c = {{}, false, kNowhere, 0, 0, 0};
    return true;
}
bool Costs::finish(std::string& why) {
    if (wrong_) why = wrong_;
    return !wrong_;
}
bool Costs::over(u32 node, const Volume& v, std::string& why) {
    begin(kMostOfAChunk, why);
    volume(node, v);
    return finish(why);
}
bool Costs::at(u32 node, i32 x, i32 y, i32 z, std::string& why) {
    begin(kMostOfAPlace, why);
    value(node, x, y, z);
    return finish(why);
}

// How many places a volume has: nought, and it is said, of one that has more than are ever held, or that ends beyond an int.
u64 Costs::size(const Volume& v) {
    u64 all = 1;
    const i64 along[3][3] = {{v.size_x, v.min_x, v.step_x}, {v.size_y, v.min_y, v.step_y}, {v.size_z, v.min_z, v.step_z}};
    for (const auto& [n, from, step] : along) {
        if (n <= 0 || step <= 0 || from + n * step > INT32_MAX) return no(kTooLarge), 0;
        all *= static_cast<u64>(n);
        if (all > kMostHeld) return no(kTooLarge), 0;
    }
    return all;
}
void Costs::hold(u64 floats) {
    held_ += floats;
    if (held_ + in_caches_ > kMostHeld) no(kTooLarge);
}

// What a noise costs at one place among many, and at one alone.
u64 Costs::noise(u32 id, bool one) const {
    const u32 kBlended[3] = {wg::kBlendedMinLimit, wg::kBlendedMaxLimit, wg::kBlendedMain};
    if (id >= wg::kBlendedNoise) return u64{kBlended[(id - wg::kBlendedNoise) % 3]} * (one ? 40 : 5);
    return u64{id < layers_.size() ? layers_[id] : 0} * (one ? 25 : 2) + 1;
}

// What a curve costs at a place: a search among its points, and what the two around it cost.
u64 Costs::spline(u32 at) {
    if (splines_.size() < program_.splines.size()) splines_.assign(program_.splines.size(), 0);
    if (splines_[at] != 0) return splines_[at];
    const wg::Spline& s = program_.splines[at];
    u64 last = 0, most = 0;
    for (u32 i = 0; i < s.points; ++i) {
        const i32 inner = program_.points[s.first_point + i].spline;
        const u64 here = inner < 0 ? 0 : spline(static_cast<u32>(inner));
        most = std::max(most, last + here);
        last = here;
    }
    return splines_[at] = std::min<u64>(20 + most, u64{1} << 40);
}

// How many curves there are in one, itself among them.
u64 Costs::curves(u32 at) {
    if (curves_.size() < program_.splines.size()) curves_.assign(program_.splines.size(), 0);
    if (curves_[at] != 0) return curves_[at];
    const wg::Spline& s = program_.splines[at];
    u64 all = 1;
    for (u32 i = 0; i < s.points; ++i)
        if (const i32 inner = program_.points[s.first_point + i].spline; inner >= 0) all += curves(static_cast<u32>(inner));
    return curves_[at] = std::min<u64>(all, u64{1} << 30);
}

void Costs::volume(u32 id, const Volume& v) {
    const u64 count = size(v);
    if (wrong_) return;
    const Node& n = program_.nodes[id];
    const u64 held = held_;
    const auto two = [&](u32 a, u32 b) { volume(a, v), hold(count), volume(b, v); };
    switch (n.op) {
        case Op::kConstant:
        case Op::kGradient:
        case Op::kGradientRepeat:
        case Op::kGradientMirror: spend(count); break;
        case Op::kDistanceToPoint: spend(3 * count); break;
        case Op::kEndIslands: spend(count + 6000 * static_cast<u64>(v.size_x) * static_cast<u64>(v.size_z)); break;
        case Op::kNoise: spend(noise(n.noise, false) * count); break;
        case Op::kShiftB: spend(count + noise(n.noise, false) * static_cast<u64>(v.size_x) * static_cast<u64>(v.size_z)); break;
        case Op::kShiftedXzNoise:
            two(n.a, n.b);
            spend(3 * noise(n.noise, false) * count);
            break;
        case Op::kShiftedXyzNoise:
            two(n.a, n.c);
            hold(count), volume(n.b, v);
            spend(noise(n.noise, true) * count);
            break;
        case Op::kAdd:
        case Op::kSub:
        case Op::kMul:
        case Op::kDiv:
        case Op::kMin:
        case Op::kMax:
        case Op::kRoundTo:
        case Op::kLerpConstFirst:
        case Op::kLerpConstSecond:
            two(n.a, n.b);
            spend(count);
            break;
        case Op::kPow:
            two(n.a, n.b);
            spend(60 * count);
            break;
        case Op::kLog:
        case Op::kPowConstBase:
        case Op::kPowConstExponent:
            volume(n.a, v);
            spend(50 * count);
            break;
        case Op::kRangeChoice:
        case Op::kLerp:
            two(n.a, n.b);
            hold(count), volume(n.c, v);
            spend(count);
            break;
        case Op::kIntervalSelect:
            hold(count), volume(n.a, v);
            for (u32 k = 0; k < n.count && !wrong_; ++k) hold(count), volume(program_.select[n.list + k], v);
            spend((1 + n.count / 4) * count);
            break;
        case Op::kSpline:
            for (u32 k = 0; k < n.count && !wrong_; ++k) hold(count), volume(program_.coordinates[static_cast<u32>(n.i0) + k], v);
            spend(spline(n.list) * count);
            break;
        case Op::kSliceX:
        case Op::kSliceY:
        case Op::kSliceZ:
        case Op::kSliceXz: {
            Volume part = v;
            if (n.op == Op::kSliceX || n.op == Op::kSliceXz) part.size_x = 1, part.min_x = n.i0;
            if (n.op == Op::kSliceY) part.size_y = 1, part.min_y = n.i0;
            if (n.op == Op::kSliceZ) part.size_z = 1, part.min_z = n.i0;
            if (n.op == Op::kSliceXz) part.size_z = 1, part.min_z = n.i1;
            if (!(part == v)) hold(size(part));
            volume(n.a, part);
            spend(count);
            break;
        }
        case Op::kUpscale: {
            // (Sampler::upscaled_volume: the corners themselves, the cells about the blocks, or those about every block of a
            // box.)
            const auto of_corners = [](i32 size, i32 min, i32 step, i32 cell, Upscale mode) {
                return (step % cell == 0 || size == 1) && floor_mod64(i64{min}, cell) == 0 && exact_on_corner(mode);
            };
            const Upscale mx = upscale_of(n.list, 0), my = upscale_of(n.list, 1), mz = upscale_of(n.list, 2);
            if (of_corners(v.size_x, v.min_x, v.step_x, n.i0, mx) && of_corners(v.size_y, v.min_y, v.step_y, n.i1, my) &&
                of_corners(v.size_z, v.min_z, v.step_z, n.i2, mz)) {
                volume(n.a, v);
                break;
            }
            u64 blocks = 1;
            Volume cells{};
            const auto along = [&](i32 size, i32 min, i32 step, i32 cell, Upscale mode, i32& count_of, i32& from, i32& apart) {
                // (As many as there are at the most: of one that lies on corners alone those are its own.)
                const i64 last = i64{min} + (i64{size} - 1) * step, first = floor_div64(i64{min}, cell) - samples_before(mode);
                const i64 least = first * cell, cells_of = floor_div64(last, cell) - first + sample_count(mode);
                if (least < INT32_MIN || last + 3 * i64{cell} > INT32_MAX) no(kTooLarge);
                count_of = static_cast<i32>(std::min<i64>(cells_of, INT32_MAX));
                from = static_cast<i32>(std::max<i64>(least, INT32_MIN)), apart = cell;
                blocks = std::min(blocks * ((static_cast<u64>(size) - 1) * static_cast<u64>(step) + 1), u64{1} << 40);
            };
            along(v.size_x, v.min_x, v.step_x, n.i0, mx, cells.size_x, cells.min_x, cells.step_x);
            along(v.size_y, v.min_y, v.step_y, n.i1, my, cells.size_y, cells.min_y, cells.step_y);
            along(v.size_z, v.min_z, v.step_z, n.i2, mz, cells.size_z, cells.min_z, cells.step_z);
            if (v.step_x != 1 || v.step_y != 1 || v.step_z != 1) hold(blocks);
            hold(size(cells));
            if (!wrong_) volume(n.a, cells);
            spend((my >= Upscale::kCosine ? 5 : 2) * blocks + 4 * size(cells));
            break;
        }
        case Op::kUpscaleNearest: {
            Volume cells{};
            const auto along = [&](i32 size, i32 min, i32 step, i32 cell, i32& count_of, i32& from, i32& apart) {
                const i64 last = i64{min} + (i64{size} - 1) * step, first = floor_div64(i64{min}, cell);
                if (first * cell < INT32_MIN || last > INT32_MAX) no(kTooLarge);
                count_of = static_cast<i32>(std::min<i64>(floor_div64(last, cell) - first + 1, INT32_MAX));
                from = static_cast<i32>(std::max<i64>(first * cell, INT32_MIN)), apart = cell;
            };
            along(v.size_x, v.min_x, v.step_x, n.i0, cells.size_x, cells.min_x, cells.step_x);
            along(v.size_y, v.min_y, v.step_y, n.i1, cells.size_y, cells.min_y, cells.step_y);
            along(v.size_z, v.min_z, v.step_z, n.i2, cells.size_z, cells.min_z, cells.step_z);
            hold(size(cells));
            if (!wrong_) volume(n.a, cells);
            spend(3 * count);
            break;
        }
        case Op::kDomainWarp:
        case Op::kDomainWarpFlat: {
            // (Each place by itself, or a box of up to sixteen times as many: what that costs hangs on what the offsets say.)
            hold((n.op == Op::kDomainWarp ? 3 : 2) * count);
            volume(n.b, v), volume(n.c, v);
            if (n.op == Op::kDomainWarp) volume(n.list, v);
            const u64 most = std::min(16 * count, u64{1} << 30);
            hold(most);
            if (wrong_) break;
            const u64 before = spent_;
            value(n.a, v.min_x, v.min_y, v.min_z);
            const u64 one = std::min(spent_ - before, u64{1} << 30);
            volume(n.a, Volume{static_cast<i32>(most), 1, 1, v.min_x, v.min_y, v.min_z});
            spend(one * count + 10 * count);
            break;
        }
        case Op::kDomainWarpConst: {
            Volume moved = v;
            const auto move = [&](i32& at, i32 size, i32 step, i32 by) {
                const i64 to = i64{at} + by;
                if (to < INT32_MIN || to + (i64{size} - 1) * step > INT32_MAX) no(kTooLarge);
                at = java_add(at, by);
            };
            move(moved.min_x, v.size_x, v.step_x, n.i0), move(moved.min_y, v.size_y, v.step_y, n.i1);
            move(moved.min_z, v.size_z, v.step_z, n.i2);
            if (!wrong_) volume(n.a, moved);
            break;
        }
        case Op::kFindTopSurface: {
            volume(n.b, v), hold(9 * count);
            const Bound upper = bounds_[n.b];
            const u64 steps = steps_down(n, upper);
            const u64 before = spent_;
            value(n.a, v.min_x, n.i0, v.min_z);
            const u64 one = spent_ - before;
            spend(std::min(one, u64{1} << 30) * std::min<u64>(count * steps, u64{1} << 30));
            break;
        }
        case Op::kCache: {
            if (static_cast<u32>(n.i0) >= cells_.size()) break;  // (no cache of this world's)
            Cell& c = cells_[static_cast<u32>(n.i0)];
            if (!c.filled || !(c.volume == v)) {
                c.volume = v, c.filled = true;
                if (count > c.held) in_caches_ += count - c.held, c.held = count, hold(0);
                volume(n.a, v);
            }
            spend(count);
            break;
        }
        default:  // (of one other, a number at a time)
            volume(n.a, v);
            spend(count);
            break;
    }
    held_ = held;
}

// (Of every branch, for one place takes the one and another the other.)
void Costs::value(u32 id, i32 x, i32 y, i32 z) {
    if (wrong_ || !spend(5)) return;
    const Node& n = program_.nodes[id];
    switch (n.op) {
        case Op::kConstant:
        case Op::kGradient:
        case Op::kGradientRepeat:
        case Op::kGradientMirror:
        case Op::kDistanceToPoint: break;
        case Op::kEndIslands: spend(6000); break;
        case Op::kNoise:
        case Op::kShiftB: spend(noise(n.noise, true)); break;
        case Op::kShiftedXyzNoise: value(n.c, x, y, z); [[fallthrough]];
        case Op::kShiftedXzNoise: value(n.a, x, y, z), value(n.b, x, y, z), spend(noise(n.noise, true)); break;
        case Op::kAdd:
        case Op::kSub:
        case Op::kMul:
        case Op::kDiv:
        case Op::kMin:
        case Op::kMax:
        case Op::kRoundTo:
        case Op::kLerpConstFirst:
        case Op::kLerpConstSecond: value(n.a, x, y, z), value(n.b, x, y, z); break;
        case Op::kPow: value(n.a, x, y, z), value(n.b, x, y, z), spend(60); break;
        case Op::kLog:
        case Op::kPowConstBase:
        case Op::kPowConstExponent: value(n.a, x, y, z), spend(50); break;
        case Op::kRangeChoice:
        case Op::kLerp: value(n.a, x, y, z), value(n.b, x, y, z), value(n.c, x, y, z); break;
        case Op::kIntervalSelect:
            value(n.a, x, y, z);
            for (u32 k = 0; k < n.count && !wrong_; ++k) value(program_.select[n.list + k], x, y, z);
            break;
        case Op::kSpline:
            for (u32 k = 0; k < n.count && !wrong_; ++k) {
                const u32 coordinate = program_.coordinates[static_cast<u32>(n.i0) + k];
                const u64 before = spent_;
                value(coordinate, x, y, z);
                // (PointInput: one that is no number is asked for again by every curve that has it, where that may come to
                // another.)
                if (bounds_[coordinate].nan && !bounds_.steady_by_value(coordinate))
                    spend(std::min(spent_ - before, u64{1} << 30) * curves(n.list));
            }
            spend(spline(n.list));
            break;
        case Op::kSliceX: value(n.a, n.i0, y, z); break;
        case Op::kSliceY: value(n.a, x, n.i0, z); break;
        case Op::kSliceZ: value(n.a, x, y, n.i0); break;
        case Op::kSliceXz: value(n.a, n.i0, y, n.i1); break;
        case Op::kUpscale: {
            const auto corner = [&](i32 at, i32 cell, u32 axis) {
                const i64 from = at - floor_mod64(at, cell) - i64{samples_before(upscale_of(n.list, axis))} * cell;
                if (from < INT32_MIN || i64{at} + 3 * i64{cell} > INT32_MAX) no(kTooLarge);
                return static_cast<i32>(std::max<i64>(from, INT32_MIN));
            };
            const auto of = [&](u32 axis) { return sample_count(upscale_of(n.list, axis)); };
            const Volume corners{of(0), of(1), of(2), corner(x, n.i0, 0), corner(y, n.i1, 1), corner(z, n.i2, 2),
                                 n.i0,  n.i1,  n.i2};
            const u64 held = held_;
            hold(64);
            if (!wrong_) volume(n.a, corners);
            spend(100);
            held_ = held;
            break;
        }
        case Op::kUpscaleNearest: {
            const auto corner = [&](i32 at, i32 cell) {
                const i64 from = floor_div64(at, cell) * cell;
                if (from < INT32_MIN) no(kTooLarge);
                return static_cast<i32>(std::max<i64>(from, INT32_MIN));
            };
            value(n.a, corner(x, n.i0), corner(y, n.i1), corner(z, n.i2));
            break;
        }
        // (An offset moves the place about as an int is moved: it stays one.)
        case Op::kDomainWarp: value(n.list, x, y, z); [[fallthrough]];
        case Op::kDomainWarpFlat: value(n.b, x, y, z), value(n.c, x, y, z), value(n.a, x, y, z); break;
        case Op::kDomainWarpConst: value(n.a, java_add(x, n.i0), java_add(y, n.i1), java_add(z, n.i2)); break;
        case Op::kFindTopSurface: {
            value(n.b, x, y, z);
            const Bound upper = bounds_[n.b];
            const u64 steps = steps_down(n, upper);
            const u64 before = spent_;
            value(n.a, x, n.i0, z);
            spend(std::min(spent_ - before, u64{1} << 30) * steps);
            break;
        }
        case Op::kCache: {
            if (static_cast<u32>(n.i0) >= cells_.size()) break;
            Cell& c = cells_[static_cast<u32>(n.i0)];
            if (c.x == x && c.y == y && c.z == z) break;
            if (c.filled && c.volume.index_of_block(x, y, z) != -1) break;
            value(n.a, x, y, z);
            c.x = x, c.y = y, c.z = z;
            break;
        }
        default: value(n.a, x, y, z); break;
    }
}

}  // namespace worldgen
