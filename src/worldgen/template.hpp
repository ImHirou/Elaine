// SPDX-License-Identifier: GPL-3.0-or-later
// Structure templates: what StructureTemplate.placeInWorld does with one, for whoever places it - a
// feature (the desert's well, a fossil) or a piece of a structure (an igloo, a shipwreck).
//
// The game's templates are tables (tools/mcgen/gen_templates.py): the jar's .nbt as the game holds them
// once they are loaded - each palette's blocks in the order StructureTemplate keeps them, which is
// the order they are processed and set in, draw by draw; what a block entity saves once it has read
// the tag its block carries; the entities as the tags they are made of. A template is named by its
// row (proto::gen::worldgen::tpl::kTemplates), which the tables of whoever places it hold. What of a file
// has the same form (worldgen/template_view.hpp).
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "worldgen/box.hpp"
#include "worldgen/feature.hpp"
#include "worldgen/names.hpp"

namespace worldgen {

// Rotation and Mirror, by their ordinals.
enum : u32 { kRotationNone, kClockwise90, kClockwise180, kCounterclockwise90 };
enum : u32 { kMirrorNone, kMirrorLeftRight, kMirrorFrontBack };

// StructurePlaceSettings.
struct TemplateSettings {
    u32 rotation = kRotationNone, mirror = kMirrorNone;
    Pos pivot{0, 0, 0};
    bool ignore_entities = false;
    bool boxed = false;  // boundingBox: nothing is set beyond `box`...
    Box box{};
    bool waterlog = true;  // LiquidSettings.APPLY_WATERLOGGING: water stays in what is put into it
    // knownShape: the blocks are as they are to stand - none is told of its neighbours once it is set.
    bool known_shape = false;
    // finalizeEntities: a mob of the template is made as one that spawns (Mob.finalizeSpawn).
    bool finalize_entities = false;
    // setRandom: the source a palette and a processor draw from. None: one made of the place asked
    // about - the template's for its palette, a block's for what becomes of it.
    FeatureRandom* random = nullptr;
    // The place the template's structure refers to (StructureStart.placeInChunk: the middle of its first
    // piece, at that piece's foot) - what a rule that goes by a block's distance measures from.
    Pos reference{0, 0, 0};
    // In their order; those behind the eighth, which only a data pack's list has, in `more`.
    static constexpr u32 kNear = 8;
    ft::Processor near[kNear];
    std::vector<ft::Processor> more;
    u32 processor_count = 0;

    const ft::Processor& processor(u32 i) const { return LIKELY(i < kNear) ? near[i] : more[i - kNear]; }
    void add(const ft::Processor& processor) {
        if (LIKELY(processor_count < kNear))
            near[processor_count] = processor;
        else
            more.push_back(processor);
        ++processor_count;
    }
    void no_processors() { processor_count = 0, more.clear(); }
    void add(ft::ProcessorList list) {
        for (u32 i = list.first; i < u32{list.first} + list.count; ++i) add(ft::kProcessors[i]);
    }
};

struct TemplateView;  // worldgen/template_view.hpp

// StructureTemplate.getSize
Pos template_size(u32 id);
// (Their names: worldgen/names.hpp.)

// A template as the game holds one once it is loaded (StructureTemplate), out of whatever it came from - a file (a pack's, the
// world's own: server/templates.hpp), the jar's tables, the world itself -: what is placed in the live world
// (server/structures.hpp) and what is written to a file. Nothing in it is a thread's own.
struct LooseTemplate {
    struct Block {  // StructureBlockInfo
        Pos at;
        u16 state;
        i32 tag = -1;  // of `tags`; -1: it carries none
    };
    struct Entity {  // StructureEntityInfo
        double x = 0, y = 0, z = 0;
        Pos block{0, 0, 0};
        std::vector<u8> tag;  // what it saved itself as: a compound, in the network form; an empty one of who rode on another
    };
    Pos size{0, 0, 0};
    std::string author = "?";
    std::vector<std::vector<Block>> palettes;  // the blocks of each, in the order they are kept and placed in
    std::vector<std::vector<u8>> tags;         // compounds, in the network form
    std::vector<Entity> entities;
};
void take_template(u32 id, LooseTemplate& out);
// What a template says of an entity, taken apart: the entries of its tag but for where it stands and how it is turned, for its
// UUID and for who rides on it.
struct TemplateEntity {
    base::ByteBuf entries;
    std::string id;
    float yaw = 0.0f, pitch = 0.0f;
    bool hangs = false;  // it says which block it hangs at (block_pos)
    bool bonus = false;  // it was saved with the bonus of a mob that has spawned (SpawnedBy::has_bonus)
};
bool read_template_entity(const LooseTemplate::Entity& e, TemplateEntity& out);  // false: it is none
// "blockEntity instanceof RandomizableContainer": a block entity that draws a seed for its loot as a template is placed.
bool draws_loot(u32 block_entity_type);
// StructureTemplate.placeEntities, of one of them: the tag it is made of where the template lies at `position`, turned and
// mirrored so - appended to `tag` - and in which block it is then (`block`), and where it stands (`at`). False: it is none.
bool template_entity_tag(const LooseTemplate::Entity& e, Pos position, u32 mirror, u32 rotation, Pos pivot, base::ByteBuf& tag,
                         Pos& block, double at[3]);
// A jigsaw block of a template, as StructureTemplate.JigsawBlockInfo has it: where it is, its state
// (which way it looks and where its top is), its name and the name it looks for - as hashes, and as they
// are written: two templates of packs know nothing of each other's words -, the pool it draws from, a word of
// the template tables (0xFFFF: none of a pool, and of nothing that stands for one), whether what joins it may
// be turned about it, and its priorities.
struct TemplateJigsaw {
    struct Words {
        std::string_view name, target;
        bool rollable;
    };
    Pos pos{0, 0, 0};
    u16 state = 0;
    u16 pool = 0xFFFF;
    i32 placement_priority = 0, selection_priority = 0;
    u32 name = 0, target = 0;  // (name 0: it has none, and whatever looks its way may take it)
    const Words* words = nullptr;
};
static_assert(sizeof(TemplateJigsaw) == 40);  // (a start copies them by the hundred thousand)
// Those of one palette of a template that stands at the origin, turned each of the four ways.
struct TurnedJigsaws {
    std::vector<TemplateJigsaw> by_rotation[4];
    std::vector<TemplateJigsaw::Words> words;  // (which the others point into)
};
// StructureTemplate.getJigsaws(position, rotation): the jigsaws of a template that lies there, turned
// so, in the template's order - added to `out`.
void template_jigsaws(u32 id, Pos position, u32 rotation, std::vector<TemplateJigsaw>& out);

// StructureTemplate.transform: where a block of a template comes to lie, from the template's place.
Pos transform(Pos p, u32 mirror, u32 rotation, Pos pivot);
// StructureTemplate.getBoundingBox(position, rotation, pivot, mirror)
Box template_box(u32 id, Pos position, u32 rotation, Pos pivot, u32 mirror);
// BlockState.mirror, then BlockState.rotate.
u16 turned_state(u16 state, u32 mirror, u32 rotation);

class TemplatePlacer {
  public:
    TemplatePlacer(Region& region, FeatureWork& work) : region_(region), work_(work) {}

    // StructureTemplate.placeInWorld: the template `id` at `position`, its blocks set with `flags`.
    // `random` is what a container's seed is drawn from. False: nothing of it was placed.
    bool place(u32 id, Pos position, const TemplateSettings& settings, FeatureRandom& random, u32 flags);
    bool place(const TemplateView& of, Pos position, const TemplateSettings& settings, FeatureRandom& random, u32 flags);

    // StructureTemplate.filterBlocks(position, settings, Blocks.STRUCTURE_BLOCK), as far as
    // TemplateStructurePiece reads it: the template's structure blocks that mark a place
    // (StructureMode.DATA) within the settings' box, in the template's order - where each lies, and
    // the word it carries.
    template <class F>
    void markers(u32 id, Pos position, const TemplateSettings& settings, F&& found) {
        for (u32 i = 0, n = marker_count(id, position, settings); i < n; ++i)
            found(work_.template_marks[i], work_.template_words[i]);
    }
    // ...and of Blocks.JIGSAW: each becomes the state it names (TemplateStructurePiece.postProcess).
    void replace_jigsaws(u32 id, Pos position, const TemplateSettings& settings);

  private:
    u32 marker_count(u32 id, Pos position, const TemplateSettings& settings);

    Region& region_;
    FeatureWork& work_;
};

}  // namespace worldgen
