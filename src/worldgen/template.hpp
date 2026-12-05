// SPDX-License-Identifier: GPL-3.0-or-later
// Structure templates: what StructureTemplate.placeInWorld does with one, for whoever places it - a
// feature (the desert's well, a fossil) or a piece of a structure (an igloo, a shipwreck).
//
// The templates are tables (tools/mcgen/gen_templates.py): the jar's .nbt as the game holds them
// once they are loaded - each palette's blocks in the order StructureTemplate keeps them, which is
// the order they are processed and set in, draw by draw; what a block entity saves once it has read
// the tag its block carries; the entities as the tags they are made of. A template is named by its
// row (proto::gen::worldgen::tpl::kTemplates), which the tables of whoever places it hold.
#pragma once

#include <string_view>

#include "worldgen/box.hpp"
#include "worldgen/feature.hpp"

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
    // setRandom: the source a palette and a processor draw from. None: one made of the place asked
    // about - the template's for its palette, a block's for what becomes of it.
    FeatureRandom* random = nullptr;
    ft::Processor processors[8];
    u32 processor_count = 0;

    void add(const ft::Processor& processor) {
        DCHECK(processor_count < 8);
        processors[processor_count++] = processor;
    }
    void add(ft::ProcessorList list) {
        for (u32 i = list.first; i < u32{list.first} + list.count; ++i) add(ft::kProcessors[i]);
    }
};

// StructureTemplate.getSize
Pos template_size(u32 id);
// The name a template goes by, without its namespace ("igloo/top").
std::string_view template_name(u32 id);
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
