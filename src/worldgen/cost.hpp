// SPDX-License-Identifier: GPL-3.0-or-later
// What it costs to ask a function of the density program, found before a world is made of it.
//
// A data pack is a stranger's, and a function of a few lines can be made so that nobody ever sees the end of it: one that is
// twice another that is twice another, fifty deep; one that is interpolated between places a million blocks apart, within another
// of that kind; one that looks for the ground a thousand million blocks up. Vanilla compiles them all and stands still. Here one
// is gone through once as Sampler goes through it - with the caches as they would be, and each volume no more than its size - and
// what comes to more than a server has to give is no function a world is made of.
#pragma once

#include <span>
#include <string>
#include <vector>

#include "worldgen/bounds.hpp"
#include "worldgen/noise.hpp"

namespace worldgen {

class Costs {
  public:
    // What asking may come to: nanoseconds, about, of one processor, for a chunk - of one function here, of all together in
    // Budget -, and at one place, of which a chunk asks for thousands. And how many floats may be held for it at once, in buffers
    // and in caches: 64 MiB, of each thread that makes chunks.
    static constexpr u64 kMostOfAChunk = 1'000'000'000, kMostOfAPlace = 2'000'000, kMostHeld = 1u << 24;

    // `layers`: of each noise of the registry, how many. `caches`: as many as the functions have.
    Costs(const Program& program, const Bounds& bounds, std::span<const u32> layers, u32 caches)
        : program_(program), bounds_(bounds), layers_(layers), cells_(caches) {}

    // Whether a function can be asked for over a volume, and at a place. False, with `why`: it costs too much, or its numbers run
    // over (a cell of the interpolation that is wider than the world), or all that were asked about were made of too many.
    bool over(u32 node, const Volume& v, std::string& why);
    bool at(u32 node, i32 x, i32 y, i32 z, std::string& why);
    u64 last() const { return spent_; }  // what the one asked about last came to
    const Bounds& bounds() const { return bounds_; }

  private:
    struct Cell {
        Volume volume;
        bool filled;
        i64 x, y, z;  // of the last single value; kNowhere: none
        u64 held;
    };
    bool begin(u64 most, std::string& why);
    bool finish(std::string& why);
    void volume(u32 id, const Volume& v);
    void value(u32 id, i32 x, i32 y, i32 z);
    u64 size(const Volume& v);
    void hold(u64 floats);
    bool spend(u64 n);
    u64 noise(u32 id, bool one) const;
    u64 spline(u32 at);
    u64 curves(u32 at);
    bool no(const char* what);

    Program program_;
    const Bounds& bounds_;
    std::span<const u32> layers_;
    std::vector<Cell> cells_;
    std::vector<u64> splines_, curves_;  // by row: what one costs, and how many there are in it, once that is known
    u64 spent_ = 0, most_ = 0, held_ = 0, in_caches_ = 0;
    u64 calls_ = 0;  // of all that were asked about
    const char* wrong_ = nullptr;
};

}  // namespace worldgen
