// SPDX-License-Identifier: GPL-3.0-or-later
// Grid: which entities stand in which square of the world. The spatial index behind "what could
// this player see from here" once there are more entities than it pays to test one by one.
//
// A cell is a 64 x 64 block column of the world, holding the dense indices of the entities in it.
// The size follows the question, not the chunk: a player sees entities up to its view distance
// (160 blocks at the default 10 chunks), so a query touches 6 x 6 cells; chunk-sized cells would
// make that 21 x 21 lookups for the same handful of entities, and section-sized ones (16^3) more
// still - measured in bench "tracker" (32 / 64 / 128 block cells: see docs/architecture.md).
// Small-radius queries want small cells of their own, which is why the cell size is a parameter:
// `Grid` (64 blocks) is the tracker's; the game keeps items in a BasicGrid<1> (2 blocks) for
// "what lies within reach of this player".
//
// Two levels, like world::ChunkMap and for the same reason: a region is a dense 8 x 8 array of
// cells (512 x 512 blocks), found through a small hash; a query box spans at most a few regions,
// and inside one, neighbouring cells are neighbouring array slots. A region is made when something
// enters it, and is given back when nothing has stood in it for a while (tidy).
//
// Only entities that are not players are kept here: players are few, contiguous in the entity
// table, and move every tick - scanning them is cheaper than keeping them sorted.
//
// Tick thread only.
#pragma once

#include <algorithm>
#include <cstdlib>
#include <vector>

#include "base/types.hpp"

namespace entity {

template <u32 kShift>
class BasicGrid {
  public:
    static constexpr u32 kCellShift = kShift;  // log2(cell edge in blocks)
    static constexpr u32 kRegionShift = 3;     // log2(cells per region edge)
    static constexpr u32 kRegionCells = 1u << kRegionShift;

    struct Cell {
        u32* items = nullptr;  // dense entity indices, in no order
        u32 n = 0, cap = 0;
    };

    BasicGrid() { table_.resize(64); }
    BasicGrid(const BasicGrid&) = delete;
    BasicGrid& operator=(const BasicGrid&) = delete;
    ~BasicGrid() {
        for (Slot& s : table_) {
            if (!s.region) continue;
            for (Cell& c : s.region->cells) std::free(c.items);
            delete s.region;
        }
    }

    // The cell coordinate of a block coordinate.
    static constexpr i32 cell_of(i32 block) { return block >> kCellShift; }

    // Puts entity `e` into cell (cx, cz); returns its position in the cell, to be remembered.
    u32 add(i32 cx, i32 cz, u32 e) {
        Region& r = region_of(cx, cz);
        Cell& c = r.cells[cell_in_region(cx, cz)];
        if (UNLIKELY(c.n == c.cap)) {
            c.cap = c.cap ? c.cap * 2 : 4;
            c.items = static_cast<u32*>(std::realloc(c.items, c.cap * sizeof(u32)));
            if (UNLIKELY(!c.items)) std::abort();
        }
        c.items[c.n] = e;
        ++size_;
        ++r.n;
        return c.n++;
    }
    // Takes out the entity at `pos` of cell (cx, cz). The cell's last entity fills the gap: its
    // index is returned so that its remembered position can be set to `pos` (~0u if none moved).
    u32 remove(i32 cx, i32 cz, u32 pos) {
        Region& r = region_of(cx, cz);
        Cell& c = r.cells[cell_in_region(cx, cz)];
        DCHECK(pos < c.n);
        --size_;
        --r.n;
        const u32 last = --c.n;
        if (pos == last) return ~0u;
        return c.items[pos] = c.items[last];
    }
    // The entity at `pos` of cell (cx, cz) has a new dense index.
    void rename(i32 cx, i32 cz, u32 pos, u32 e) {
        Cell& c = region_of(cx, cz).cells[cell_in_region(cx, cz)];
        DCHECK(pos < c.n);
        c.items[pos] = e;
    }

    // f(e) for every entity in the cells [cx0, cx1] x [cz0, cz1]: region after region and, in each, cell after cell, z
    // before x. (f neither adds to this grid nor takes out of it.)
    //
    // A box is a few regions, and each is looked up. Where it is more of them than the table has places, the table is
    // gone through instead, so that no question costs more than what the grid holds: the ends of a box may be a
    // client's word - a step across the world, which is millions of regions a side.
    template <class F>
    void for_each(i32 cx0, i32 cz0, i32 cx1, i32 cz1, F&& f) const {
        const i32 rx0 = cx0 >> kRegionShift, rz0 = cz0 >> kRegionShift;
        const i32 rx1 = cx1 >> kRegionShift, rz1 = cz1 >> kRegionShift;
        if (UNLIKELY((i64{rx1} - rx0 + 1) * (i64{rz1} - rz0 + 1) > static_cast<i64>(table_.size())))
            return for_each_of_many(cx0, cz0, cx1, cz1, f);
        for (i32 rz = rz0; rz <= rz1; ++rz)
            for (i32 rx = rx0; rx <= rx1; ++rx)
                if (const Region* r = find(rx, rz)) for_each_in(*r, rx, rz, cx0, cz0, cx1, cz1, f);
    }

    usize size() const { return size_; }
    usize regions() const { return regions_; }  // (tests: how many there are, whatever stands in them)

  private:
    struct Region {
        Cell cells[kRegionCells * kRegionCells];
        u32 n = 0;  // entities in all of them
    };
    struct Slot {
        u64 key = 0;
        Region* region = nullptr;
    };

    // for_each, of one region: what stands in those of its cells that are in the box.
    template <class F>
    ALWAYS_INLINE static void for_each_in(const Region& r, i32 rx, i32 rz, i32 cx0, i32 cz0, i32 cx1, i32 cz1, F& f) {
        const i32 bx = rx << kRegionShift, bz = rz << kRegionShift;  // first cell of the region
        const i32 x0 = std::max(cx0 - bx, 0), x1 = std::min<i32>(cx1 - bx, kRegionCells - 1);
        const i32 z0 = std::max(cz0 - bz, 0), z1 = std::min<i32>(cz1 - bz, kRegionCells - 1);
        for (i32 z = z0; z <= z1; ++z) {
            for (i32 x = x0; x <= x1; ++x) {
                const Cell& c = r.cells[(z << kRegionShift) | x];
                for (u32 i = 0; i < c.n; ++i) f(c.items[i]);
            }
        }
    }
    // for_each, of a box of more regions than the table has places: the regions there are, in the order in which they
    // would have been looked up.
    template <class F>
    NOINLINE void for_each_of_many(i32 cx0, i32 cz0, i32 cx1, i32 cz1, F& f) const {
        struct At {
            i32 rz, rx;
            const Region* region;
        };
        std::vector<At> in;
        for (const Slot& s : table_) {
            const i32 rx = static_cast<i32>(s.key >> 32), rz = static_cast<i32>(s.key & 0xFFFFFFFFu);
            if (s.region && rx >= cx0 >> kRegionShift && rx <= cx1 >> kRegionShift && rz >= cz0 >> kRegionShift &&
                rz <= cz1 >> kRegionShift)
                in.push_back({rz, rx, s.region});
        }
        std::sort(in.begin(), in.end(), [](const At& a, const At& b) { return a.rz != b.rz ? a.rz < b.rz : a.rx < b.rx; });
        for (const At& at : in) for_each_in(*at.region, at.rx, at.rz, cx0, cz0, cx1, cz1, f);
    }

    static u64 key_of(i32 rx, i32 rz) { return (static_cast<u64>(static_cast<u32>(rx)) << 32) | static_cast<u32>(rz); }
    static u32 hash(u64 key) { return static_cast<u32>((key * 0x9E3779B97F4A7C15ull) >> 32); }

    const Region* find(i32 rx, i32 rz) const {
        const u64 key = key_of(rx, rz);
        if (LIKELY(last_.region && last_.key == key)) return last_.region;  // queries and moves are local
        const u32 mask = static_cast<u32>(table_.size()) - 1;
        for (u32 i = hash(key) & mask;; i = (i + 1) & mask) {
            const Slot& s = table_[i];
            if (!s.region) return nullptr;
            if (s.key == key) {
                last_ = s;
                return s.region;
            }
        }
    }
    static u32 cell_in_region(i32 cx, i32 cz) {
        return ((static_cast<u32>(cz) & (kRegionCells - 1)) << kRegionShift) | (static_cast<u32>(cx) & (kRegionCells - 1));
    }
    // The region of cell (cx, cz), made if there is none.
    Region& region_of(i32 cx, i32 cz) {
        const i32 rx = cx >> kRegionShift, rz = cz >> kRegionShift;
        Region* r = const_cast<Region*>(find(rx, rz));
        if (UNLIKELY(!r)) {
            tidy();
            if ((regions_ + 1) * 2 > table_.size()) rehash(table_.size() * 2);
            r = new Region();
            place(table_, key_of(rx, rz), r);
            ++regions_;
        }
        return *r;
    }
    // A region that is made pays for a look at eight places of the table, one after another and round again, and one that
    // nothing stands in is given back. So the empty ones stay few - as many as are made while the look goes round once, an
    // eighth of the table - wherever entities have been, and no tick gives back at once what a day has left. (Not the
    // moment it is empty: who is alone in a region and goes from cell to cell in it would make it anew every time.)
    void tidy() {
        const u32 mask = static_cast<u32>(table_.size()) - 1;
        for (u32 k = 0; k < 8; ++k) {
            const u32 i = look_ & mask;
            if (table_[i].region && table_[i].region->n == 0)
                give_back(i);  // (what moves up into its place is looked at next)
            else
                ++look_;
        }
    }
    void give_back(u32 i) {
        Region* r = table_[i].region;
        if (last_.region == r) last_ = {};
        for (Cell& c : r->cells) std::free(c.items);
        delete r;
        --regions_;
        // Linear probing without tombstones: what stands behind the hole and belongs before it moves up.
        const u32 mask = static_cast<u32>(table_.size()) - 1;
        for (u32 j = (i + 1) & mask; table_[j].region; j = (j + 1) & mask) {
            const u32 home = hash(table_[j].key) & mask;
            if (((j - home) & mask) < ((j - i) & mask)) continue;
            table_[i] = table_[j];
            i = j;
        }
        table_[i] = {};
    }
    static void place(std::vector<Slot>& t, u64 key, Region* r) {
        const u32 mask = static_cast<u32>(t.size()) - 1;
        u32 i = hash(key) & mask;
        while (t[i].region) i = (i + 1) & mask;
        t[i] = {key, r};
    }
    void rehash(usize n) {
        std::vector<Slot> t(n);
        for (const Slot& s : table_)
            if (s.region) place(t, s.key, s.region);
        table_.swap(t);
    }

    std::vector<Slot> table_;  // power-of-two size, at most half full
    mutable Slot last_;        // the region asked for last
    u32 look_ = 0;             // the place of the table that tidy() looks at next
    usize regions_ = 0;
    usize size_ = 0;
};

// The tracker's grid: 64-block cells (see top).
using Grid = BasicGrid<6>;

}  // namespace entity
