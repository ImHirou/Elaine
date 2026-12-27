// SPDX-License-Identifier: GPL-3.0-or-later
// Tables of the program that may come to say something else: what a data pack changes of them (docs/conventions/data-packs.md,
// "Four ways to keep a table").
//
// Two kinds of them there are. Tables by what no pack adds to - a block state, a block, an item, an entity type - are changed
// where they lie. Tables by an entry of a registry that a pack may add to are reached by a base: a word of the program that says
// where their rows are, the program's own or somebody's who has made more of them. Either way whoever reads one reads what it
// always read, with the instructions it always had - for the base (base/rows.hpp) one load more, ahead of the loop.
//
// **They are changed at two moments**: as the server starts, before there is another thread, and at a `/reload`, while every game
// and every worker stands. Whoever reads one at any other time needs no lock and asks nobody. And they
// are changed by nobody but LiveTables: all of them lie side by side, in pages which nobody may write while it does not (but for
// what is left of the last). A server that changes none has them so as well (seal).
#pragma once

#include <algorithm>
#include <array>
#include <iterator>
#include <memory>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

#include "base/rows.hpp"
#include "base/types.hpp"

// Ahead of the definition of such a table, or of a base: `LIVE_TABLE constinit u8 kFlags[] = {...};` in one .cpp,
// `extern constinit u8 kFlags[];` in the header. Not `inline`: a compiler that links the whole program
// at once forgets the section of an inline one (GCC 16). `used`: nobody in the program is seen to write it, and it is not to be
// taken for a constant for that.
#define LIVE_TABLE [[gnu::section("live_tables"), gnu::used]]

namespace base {

struct LivePatch {
    void* at;          // in such a table, or a base
    const void* with;  // what is to stand there: its owner's, and there until apply() has returned
    u32 bytes;
};

// What has been changed of the program's tables, and what stood there before.
class LiveTables {
  public:
    LiveTables() = default;
    ~LiveTables() { undo(); }
    LiveTables(const LiveTables&) = delete;
    LiveTables& operator=(const LiveTables&) = delete;

    // All that read stand, or none runs yet. More than once: one upon the other.
    void apply(std::span<const LivePatch> patches);
    // From here on whoever writes one is stopped, though nothing has been changed yet: as the server has started.
    static void seal();
    // Everything as it was before the first apply(), the last first. (Of two of these the one that was applied later is undone
    // first: what a reload changes lies on what the start did.)
    void undo();
    bool empty() const { return kept_.empty(); }

  private:
    struct Kept {
        void* at;
        u32 bytes, from;  // where in `bytes_`
    };
    std::vector<Kept> kept_;
    std::vector<u8> bytes_;
};

// Rows that somebody has made to stand in the place of the program's, and the patches that lead there: what a reader of a data
// pack's files hands back. It holds them for as long as anybody may read them - who changes the tables keeps this until they are
// changed again.
class LiveRows {
  public:
    LiveRows() = default;
    LiveRows(LiveRows&&) = default;
    LiveRows& operator=(LiveRows&&) = default;
    LiveRows(const LiveRows&) = delete;
    LiveRows& operator=(const LiveRows&) = delete;

    // The table - `damage::kTypes` - is these rows, and as many as they are. (Where a row is an array, `T kX[43][2]`, it is made
    // as a std::array.)
    template <class T>
        requires(!std::is_array_v<T>)
    void take(Rows<T>& table, std::vector<T> rows) {
        const std::span<const T> its = hold(std::move(rows));
        put(table, its.data(), its.size());
    }
    template <class T, usize N>
    void take(Rows<T[N]>& table, std::vector<std::array<T, N>> rows) {
        const std::span<const std::array<T, N>> its = hold(std::move(rows));
        put(table, reinterpret_cast<const T(*)[N]>(its.data()), its.size());
    }
    // One thing that is reached by a pointer, which is null as long as no pack has brought any: what no row can say.
    template <class T>
    void point(const T*& base, std::shared_ptr<const T> what) {
        const T* const it = what.get();
        held_.push_back(std::move(what));
        set(base, it);
    }
    // What stands in a table in its own place: one value of it, or as many as `with` has, from `at` on.
    template <class T>
    void set(T& at, const std::type_identity_t<T>& value) {
        set(&at, std::span<const T>(&value, 1));
    }
    template <class T>
    void set(T* at, std::span<const std::type_identity_t<T>> with) {
        static_assert(std::is_trivially_copyable_v<T>);
        if (with.empty()) return;
        patches_.push_back(
            {at, copy({reinterpret_cast<const u8*>(with.data()), with.size_bytes()}), static_cast<u32>(with.size_bytes())});
    }

    // Rows that nobody reaches by a base of their own: a name, a list another row points into. They stay where they are.
    template <class T>
    std::span<const T> hold(std::vector<T> rows) {
        auto all = std::make_shared<const std::vector<T>>(std::move(rows));
        const std::span<const T> its(*all);
        held_.push_back(std::move(all));
        return its;
    }

    // All of another's behind these.
    void take_all(LiveRows&& other) {
        patches_.insert(patches_.end(), other.patches_.begin(), other.patches_.end());
        made_.insert(made_.end(), other.made_.begin(), other.made_.end());
        std::move(other.held_.begin(), other.held_.end(), std::back_inserter(held_));
        other = {};
    }

    std::span<const LivePatch> patches() const { return patches_; }
    // What was made for a table: a test's question. Empty: nothing was.
    template <class T>
    std::span<const T> made_for(const Rows<T>& table) const {
        for (usize i = made_.size(); i-- > 0;)
            if (made_[i].table == &table) return {static_cast<const T*>(made_[i].rows), made_[i].count};
        return {};
    }

  private:
    const void* copy(std::span<const u8> bytes);
    template <class T>
    void put(Rows<T>& table, const T* rows, usize count) {
        set(table, Rows<T>(rows, static_cast<u32>(count)));
        made_.push_back({&table, rows, count});
    }

    struct Made {
        const void* table;
        const void* rows;
        usize count;
    };
    std::vector<LivePatch> patches_;
    std::vector<Made> made_;
    std::vector<std::shared_ptr<const void>> held_;
};

}  // namespace base
