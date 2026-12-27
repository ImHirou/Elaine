// SPDX-License-Identifier: GPL-3.0-or-later
// The commands that change the land or hold it (26.3), each a class of net.minecraft.server.commands:
//   /clone                                CloneCommands                                    clone.cpp
//   /fillbiome                            FillBiomeCommand                                 fillbiome.cpp
//   /forceload                            ForceLoadCommand                                 forceload.cpp
//   /place feature|jigsaw|structure|template   PlaceCommand                                place.cpp
//   /save-all, /save-off, /save-on        SaveAllCommand, SaveOffCommand, SaveOnCommand    saving.cpp
//   /locate biome                         LocateCommand.locateBiome                        locate.cpp
// A line is run by the game of its source's level (docs/conventions/commands.md), so the land is this game's - but for a clone
// from or to another dimension: `in_game`.
#pragma once

#include <memory>
#include <type_traits>

#include "server/commands/command.hpp"
#include "server/game.hpp"

namespace server {

struct Game::Land {
    static i32 clone(cmd::Invocation& in);
    static i32 fillbiome(cmd::Invocation& in);
    static i32 forceload_add(cmd::Invocation& in);
    static i32 forceload_remove(cmd::Invocation& in);
    static i32 forceload_remove_all(cmd::Invocation& in);
    static i32 forceload_query(cmd::Invocation& in);
    static i32 place_feature(cmd::Invocation& in);
    static i32 place_jigsaw(cmd::Invocation& in);
    static i32 place_structure(cmd::Invocation& in);
    static i32 place_template(cmd::Invocation& in);
    static i32 save_all(cmd::Invocation& in);
    static i32 save_off(cmd::Invocation& in);
    static i32 save_on(cmd::Invocation& in);
    // What the server suggests for the arguments of these: features, pools, structures, templates.
    static void suggest(const cmd::Registry::Asked& asked, Templates& templates, std::vector<std::string>& out);

    // ---- what several of them ask
    // "BlockPos.containing(source.getPosition())"
    static proto::BlockPos source_block(const cmd::Invocation& in);
    // Coordinates.getBlockPos, of an argument: a block, wherever it is.
    static proto::BlockPos block_named(const cmd::Invocation& in, std::string_view name);
    // BlockPosArgument.getLoadedBlockPos(context, level, name), its two questions of a level - this game's: the key of what is
    // wrong, or null.
    static const char* not_loaded(Game& g, proto::BlockPos at);
    static bool loaded_block(cmd::Invocation& in, std::string_view name, proto::BlockPos& out);
    static bool placed_at(cmd::Invocation& in, std::string_view name, proto::BlockPos& at);  // ...or where the source is
    static proto::BlockPos near_world(const Game& g,
                                      proto::BlockPos at);  // ...no higher and no lower than what is placed looks for ground
    // LevelReader.hasChunksAt over (x0, z0) .. (x1, z1), whichever of two ends is the lesser; and those chunks open to changes.
    static bool chunks_there(Game& g, i32 x0, i32 z0, i32 x1, i32 z1);
    static void open_chunks(Game& g, i32 x0, i32 z0, i32 x1, i32 z1);
    // The biomes that an argument of the type biome_or_tag names, a bit each.
    // (A bit for each biome there is, those of data packs among them.)
    static std::vector<u64> biomes_named(const cmd::Value& v);
    // BlockPredicateArgument's predicate, asked of a block of that game's: the block, and - if a tag was given - a block entity
    // that saves as at least that (NbtUtils.compareNbt).
    static bool matches(Game& g, const cmd::BlockArg& filter, proto::BlockPos at, world::BlockState state);

    // `what(game)`, by the game of that dimension and at once: this one waits (Game::have), so what it is handed by reference
    // stays where it is - but a stack is a thread's (item::Patches), and never goes over as one. False: that game does not
    // answer, and nothing was done.
    template <class F>
    static bool in_game(Game& g, u32 dimension, F&& what) {
        if (dimension == g.dimension_) {
            what(g);
            return true;
        }
        return across(
            g, dimension, [](Game& there, void* with) { (*static_cast<std::remove_reference_t<F>*>(with))(there); },
            std::addressof(what));
    }

  private:
    static bool across(Game& g, u32 dimension, void (*what)(Game& there, void* with), void* with);
};

}  // namespace server
