// SPDX-License-Identifier: GPL-3.0-or-later
// Structure templates in the live world, of the 26.3 jar: StructureTemplate.placeInWorld where the level is one somebody lives in
// - `/place template`, a structure block, a test - and StructureTemplate.fillFromWorld, a template out of it; what a structure
// block and a jigsaw block do (StructureBlockEntity, JigsawBlockEntity.generate). (What generation places goes through a Region:
// worldgen/template.cpp. That one works on chunks nobody has seen, with every kind of processor; this one sets each block as
// Level.setBlock does, with all that follows from it.)
//
// A template is a worldgen::LooseTemplate, wherever it is from: server/templates.hpp finds one by its name.
#pragma once

#include <string>
#include <string_view>

#include "nbt/nbt.hpp"
#include "server/game.hpp"
#include "server/templates.hpp"
#include "worldgen/random.hpp"
#include "worldgen/template.hpp"

namespace server {

// Rotation and Mirror by their constants' names (ExtraCodecs.legacyEnum); StructureMode, which is a structure block's states in
// their order.
inline constexpr std::string_view kStructureRotations[4] = {"NONE", "CLOCKWISE_90", "CLOCKWISE_180", "COUNTERCLOCKWISE_90"};
inline constexpr std::string_view kStructureMirrors[3] = {"NONE", "LEFT_RIGHT", "FRONT_BACK"};
enum StructureMode : u32 { kStructureSave, kStructureLoad, kStructureCorner, kStructureData };
inline constexpr std::string_view kStructureModes[4] = {"SAVE", "LOAD", "CORNER", "DATA"};

// StructureBlockEntity, what it has.
struct StructureBlockData {
    static constexpr i32 kMost = 48;  // MAX_OFFSET_PER_AXIS, MAX_SIZE_PER_AXIS

    std::string name, author, metadata;  // (UTF-8; `name` an identifier in full, or none)
    i32 pos[3] = {0, 1, 0}, size[3] = {0, 0, 0};
    u32 rotation = 0, mirror = 0, mode = kStructureLoad;
    bool ignore_entities = true, strict = false, powered = false, show_air = false, show_box = true;
    float integrity = 1.0f;
    i64 seed = 0;

    static StructureBlockData read(nbt::Tag tag);  // loadAdditional
    void write(nbt::Writer& w) const;              // saveAdditional: the entries
};

struct Game::Structures {
    // StructurePlaceSettings, as far as somebody can ask for them.
    struct Settings {
        u32 rotation = worldgen::kRotationNone, mirror = worldgen::kMirrorNone;
        bool known_shape = false;  // setKnownShape: every block as it is to stand, and none is told of its neighbours
        bool ignore_entities = false;
        // BlockRotProcessor(integrity), and the source it draws from (setRandom): null, and nothing is left out.
        float integrity = 1.0f;
        worldgen::LegacyRandom* random = nullptr;
        // Chunks that are not there are brought, as vanilla brings them. Not so where a signal asks: what would be in them is
        // left out. (A structure that holds the block that loads it, one step on, walks to the end of the world in one tick.)
        bool bring = true;
    };
    // `flags`: what the blocks are set with (kUpdate*); `loot`: what a container's seed is drawn from. False: nothing was placed.
    static bool place(Game& g, const worldgen::LooseTemplate& t, proto::BlockPos at, const Settings& s,
                      worldgen::LegacyRandom& loot, u32 flags);
    // StructureBlockEntity.createRandom: of a seed, or - of nought - of the clock.
    static worldgen::LegacyRandom random_of(i64 seed);

    // StructureTemplate.fillFromWorld: `size` blocks from `at` on, each at least one; its chunks are brought, as vanilla brings
    // them. A structure void is not taken, nor air where that is `no_air`. False: it is more than a template may hold
    // (template_limits), which is an end of ours.
    struct Area {
        proto::BlockPos at{};
        i32 size[3] = {0, 0, 0};
        bool ignore_entities = true, no_air = false;
    };
    static bool fill(Game& g, const Area& of, worldgen::LooseTemplate& out);
    // StructureBlockEntity.saveStructure(level, structureName, pos, size, ignoreEntities, author, saveToDisk, ignoreBlocks), up
    // to where it is kept. Null: it could not be made. Then either: `remember`, which is all that a signal does - it is the
    // template of that name from now on, and in no file (Templates::put) -; or `to_disk`, "manager.save(structureName)", by a
    // worker. `who`: the player that is told what came of it (kNone: nobody is, and what goes wrong is in the log).
    static Templates::Ptr make(Game& g, std::string_view name, const Area& of, std::string_view author);
    static void remember(Game& g, const std::string& name, Templates::Ptr what);
    static void to_disk(Game& g, const std::string& name, Templates::Ptr what, u32 who);
    static void finish(Game& g);  // every one that is out has come back: the server stops

    // JigsawPlacement.generateJigsaw: from the pool on, so that the first piece's jigsaw `target` lies at `at`. False: nothing.
    static bool jigsaw(Game& g, u32 pool, std::string_view target, i32 levels, proto::BlockPos at, bool keep_jigsaws);

    // ---- a structure block (server/blocks/game_master.cpp)
    static bool block_at(Game& g, proto::BlockPos at, StructureBlockData& out);  // false: there is none
    // `told`: whoever sees it is shown it as it is now.
    static void set_block(Game& g, proto::BlockPos at, const StructureBlockData& data, bool told = true);
    static bool area_of(proto::BlockPos at, const StructureBlockData& data, Area& out);  // false: it is in no mode to save
    static bool may_load_by_signal(Game& g, proto::BlockPos at);
    static void load_block(Game& g, proto::BlockPos at, StructureBlockData data, const worldgen::LooseTemplate& t,
                           bool by_signal);

  private:
    struct Writing;
    static void load_block_entity(Game& g, proto::BlockPos at, std::span<const u8> tag, i64 seed);
    static void place_entity(Game& g, const worldgen::LooseTemplate::Entity& e, proto::BlockPos at, const Settings& s);
    static void turn_hung(Game& g, u32 slot, u32 rotation, u32 mirror, const double at[3]);
    static void write_work(base::Task& t);
    static void write_done(base::Task& t);
};

}  // namespace server
