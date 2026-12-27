// SPDX-License-Identifier: GPL-3.0-or-later
// A structure template as whoever places one looks at it: the jar's, which is rows of the generated tables, and one that was read
// out of a file, which has rows of the same kinds with arrays of its own. What places, turns and searches one (template.cpp)
// knows the view alone.
#pragma once

#include <atomic>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "proto/gen/current.hpp"
#include "worldgen/feature.hpp"

#include PROTO_GEN_WORLDGEN_TEMPLATES_HPP

namespace worldgen {

namespace tpl = proto::gen::worldgen::tpl;

// A block of a template that a row of the tables has no room for: further out than a byte counts, or with more tags in its
// template than 16 bits do. (tpl::Block is 8 bytes, and all the jar's fit; a template of a pack may have a million.)
struct WideBlock {
    i16 x, y, z;
    u16 state;
    u32 tag;  // 0: none
};

struct TemplateView {
    Pos size{0, 0, 0};
    std::span<const tpl::Palette> palettes;  // none: there is no such template
    std::span<const tpl::Entity> entities;
    // The blocks of all palettes: of these two one.
    const tpl::Block* blocks = nullptr;
    const WideBlock* wide = nullptr;
    // What a block's tag t is: tags[t - 1]; and what the rows of tags and entities name.
    const tpl::Tag* tags = nullptr;
    const tpl::Jigsaw* jigsaws = nullptr;
    const u8* bytes = nullptr;
    const std::string_view* names = nullptr;

    const tpl::Tag& tag(u32 t) const { return tags[t - 1]; }
    std::span<const u8> bytes_of(const tpl::Tag& t) const { return {bytes + t.bytes, t.len}; }
    std::span<const u8> bytes_of(const tpl::Entity& e) const { return {bytes + e.bytes, e.len}; }

    // f(where, state, tag) of every block of a palette, in the order they are processed and set in.
    template <class F>
    void each_block(const tpl::Palette& palette, F&& f) const {
        if (LIKELY(!wide)) {
            for (const tpl::Block *b = blocks + palette.first, *end = b + palette.count; b != end; ++b)
                f(Pos{b->x, b->y, b->z}, b->state, u32{b->tag});
        } else {
            for (const WideBlock *b = wide + palette.first, *end = b + palette.count; b != end; ++b)
                f(Pos{b->x, b->y, b->z}, b->state, b->tag);
        }
    }
};

// One that came out of a file (server/loaded_template.hpp makes it): it never changes once it is made, and every thread may
// read it.
struct LoadedTemplate {
    LoadedTemplate() = default;
    LoadedTemplate(const LoadedTemplate&) = delete;
    LoadedTemplate& operator=(const LoadedTemplate&) = delete;

    TemplateView view;  // of what is below

    std::vector<tpl::Palette> palettes;
    std::vector<tpl::Block> blocks;
    std::vector<WideBlock> wide;
    std::vector<tpl::Tag> tags;
    std::vector<tpl::Jigsaw> jigsaws;
    std::vector<tpl::Entity> entities;
    std::vector<u8> bytes;
    std::string letters;  // of the names
    std::vector<std::string_view> names;

    usize weighs() const {
        return sizeof *this + blocks.size() * sizeof(tpl::Block) + wide.size() * sizeof(WideBlock) +
               tags.size() * sizeof(tpl::Tag) + jigsaws.size() * sizeof(tpl::Jigsaw) + entities.size() * sizeof(tpl::Entity) +
               bytes.size() + letters.size() + names.size() * sizeof(std::string_view);
    }
};

// The templates that data packs have brought world generation, each read when a chunk first needs it: a pack may have thousands,
// and most of them stand nowhere for hours. (server/packs/world_templates.cpp makes one of these as the server starts.)
//
// **A slot is the one thing that two tasks may both write** (AGENTS.md, rule 10; docs/conventions/world-generation.md,
// "Structures of data packs"). It is empty, or it holds what never changes again and is a function of the file's bytes alone; it
// is filled by one compare-and-swap. Who finds it empty reads the file, whether another is at it or not; who comes second throws
// its own away. Nobody waits, nothing is locked, and nobody sees half of one.
class PackTemplates {
  public:
    PackTemplates(u32 slots, u32 pools);
    virtual ~PackTemplates();
    PackTemplates(const PackTemplates&) = delete;
    PackTemplates& operator=(const PackTemplates&) = delete;

    const LoadedTemplate& get(u32 slot) const {
        const LoadedTemplate* const there = slots_[slot].load(std::memory_order_acquire);
        return LIKELY(there != nullptr) ? *there : fill(slot);
    }
    u32 slots() const { return count_; }

    // StructureTemplatePool.getMaxSize, of a pool whose tallest element nobody knows before its templates are read: a number that
    // whoever works it out finds the same.
    std::atomic<i32>& pool_size(u32 pool) const { return pool_sizes_[pool]; }
    static constexpr i32 kUnknown = -1;

    // The word (of tpl::kNames) that is a name of a pool, or of what stands for one: 0xFFFF for any other. A template's own
    // words are no words of the tables.
    std::unordered_map<std::string_view, u16> words;

  protected:
    // The template of that slot; never null: one that cannot be had is one without a block.
    virtual std::unique_ptr<const LoadedTemplate> load(u32 slot) const = 0;

  private:
    const LoadedTemplate& fill(u32 slot) const;

    std::unique_ptr<std::atomic<const LoadedTemplate*>[]> slots_;
    std::unique_ptr<std::atomic<i32>[]> pool_sizes_;
    u32 count_;
};
// Null: no pack has one that world generation comes to. (Put in place as the server starts, with the rows.)
extern constinit const PackTemplates* pack_templates;

// The template of a row of tpl::kTemplates, whoever's it is; and what the jar has in the row of that number.
TemplateView view_of(u32 id);
TemplateView view_of_the_jars(u32 id);

}  // namespace worldgen
