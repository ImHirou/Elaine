// SPDX-License-Identifier: GPL-3.0-or-later
// BlockPool: fixed-size, cache-line-aligned blocks carved from large slabs.
//
// The world allocates a handful of sizes over and over (one per palette width, light arrays): a
// free list per size is O(1), has no per-block header, cannot fragment across sizes, and gives the
// 64-byte alignment the SIMD kernels want for free. NOT thread-safe - a pool belongs to the thread
// that owns the world data (today: the tick thread).
//
// Under ASan freed blocks are poisoned, so a stale Section or light pointer still faults.
#pragma once

#include <algorithm>
#include <cstdlib>
#include <vector>

#include "base/aligned.hpp"
#include "base/types.hpp"

#if defined(__SANITIZE_ADDRESS__)
#include <sanitizer/asan_interface.h>
#define WORLD_POISON(p, n) ASAN_POISON_MEMORY_REGION(p, n)
#define WORLD_UNPOISON(p, n) ASAN_UNPOISON_MEMORY_REGION(p, n)
#else
#define WORLD_POISON(p, n) ((void)0)
#define WORLD_UNPOISON(p, n) ((void)0)
#endif

namespace world {

class BlockPool {
  public:
    BlockPool() = default;
    explicit BlockPool(u32 block_bytes) { init(block_bytes); }
    BlockPool(const BlockPool&) = delete;
    BlockPool& operator=(const BlockPool&) = delete;
    ~BlockPool() { give_back(); }

    void init(u32 block_bytes) {
        DCHECK(slabs_.empty() && block_bytes >= sizeof(Node));
        size_ = (block_bytes + 63u) & ~63u;
        per_slab_ = std::max<u32>(8, kSlabBytes / size_);
    }

    ALWAYS_INLINE void* alloc() {
        if (UNLIKELY(!free_)) refill();
        Node* n = free_;
        WORLD_UNPOISON(n, size_);
        free_ = n->next;
        ++live_;
        return n;
    }
    ALWAYS_INLINE void free(void* p) {
        Node* n = static_cast<Node*>(p);
        n->next = free_;
        WORLD_POISON(n + 1, size_ - sizeof(Node));
        free_ = n;
        --live_;
    }

    // Its slabs back to where they came from, if no block is in use: of a world that everybody has left. (How many of a slab's
    // blocks are, nobody counts: it is all of them or none.)
    void shrink() {
        if (live_ == 0) give_back();
    }

    u32 block_bytes() const { return size_; }
    usize live() const { return live_; }
    usize reserved_bytes() const { return slabs_.size() * static_cast<usize>(size_) * per_slab_; }

  private:
    static constexpr u32 kSlabBytes = 256 * 1024;
    struct Node {
        Node* next;
    };

    void give_back() {
        for (void* s : slabs_) {
            WORLD_UNPOISON(s, static_cast<usize>(size_) * per_slab_);
            base::aligned_delete(s);
        }
        slabs_ = {};
        free_ = nullptr;
    }
    NOINLINE void refill() {
        u8* slab = static_cast<u8*>(base::aligned_new(64, static_cast<usize>(size_) * per_slab_));
        if (UNLIKELY(!slab)) std::abort();
        slabs_.push_back(slab);
        // Thread the blocks in address order so consecutive allocations are neighbours in memory.
        for (u32 i = per_slab_; i-- > 0;) {
            Node* n = reinterpret_cast<Node*>(slab + static_cast<usize>(i) * size_);
            n->next = free_;
            WORLD_POISON(n + 1, size_ - sizeof(Node));
            free_ = n;
        }
    }

    Node* free_ = nullptr;
    std::vector<void*> slabs_;
    u32 size_ = 0;
    u32 per_slab_ = 0;
    usize live_ = 0;
};

// ChunkArena: memory for something that is built in one place and given away whole - a chunk a worker
// reads from disk or generates. Blocks are 64-byte aligned, never freed one by one, and all go
// with the arena. No pool, no free list: whoever ends up owning the arena may be another thread
// than the one that filled it.
class ChunkArena {
  public:
    ChunkArena() = default;
    ChunkArena(const ChunkArena&) = delete;
    ChunkArena& operator=(const ChunkArena&) = delete;
    ~ChunkArena() {
        for (void* s : slabs_) base::aligned_delete(s);
    }

    void* alloc(usize bytes) {
        bytes = (bytes + 63u) & ~usize{63};
        if (UNLIKELY(bytes > left_)) refill(bytes);
        void* p = at_;
        at_ += bytes;
        left_ -= bytes;
        return p;
    }
    usize reserved_bytes() const { return reserved_; }
    // What the two hold changes hands; pointers into either stay good.
    void swap(ChunkArena& o) {
        std::swap(at_, o.at_);
        std::swap(left_, o.left_);
        std::swap(reserved_, o.reserved_);
        slabs_.swap(o.slabs_);
    }
    // Everything `o` holds becomes this arena's, beside what it has; pointers into either stay
    // good, and `o` is left empty.
    void absorb(ChunkArena& o) {
        slabs_.insert(slabs_.end(), o.slabs_.begin(), o.slabs_.end());
        reserved_ += o.reserved_;
        if (o.left_ > left_) {  // (go on in whichever slab has more room)
            at_ = o.at_;
            left_ = o.left_;
        }
        o.slabs_.clear();
        o.at_ = nullptr;
        o.left_ = o.reserved_ = 0;
    }

  private:
    static constexpr usize kSlabBytes = 64 * 1024;
    NOINLINE void refill(usize need) {
        const usize n = std::max(need, kSlabBytes);
        at_ = static_cast<u8*>(base::aligned_new(64, n));
        if (UNLIKELY(!at_)) std::abort();
        slabs_.push_back(at_);
        left_ = n;
        reserved_ += n;
    }

    u8* at_ = nullptr;
    usize left_ = 0, reserved_ = 0;
    std::vector<void*> slabs_;
};

}  // namespace world
