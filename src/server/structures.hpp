// SPDX-License-Identifier: GPL-3.0-or-later
// A structure template in the live world: StructureTemplate.placeInWorld of the 26.3 jar where the level is one somebody lives in
// - `/place template`. (What generation places goes through a Region: worldgen/template.cpp. That one works on chunks nobody has
// seen, with every kind of processor; this one sets each block as Level.setBlock does, with all that follows from it.)
//
// A template is a worldgen::LooseTemplate: one of the jar's, taken out of the tables, or any other that is made the same.
#pragma once

#include "server/game.hpp"
#include "worldgen/random.hpp"
#include "worldgen/template.hpp"

namespace server {

struct Game::Structures {
    // StructurePlaceSettings, as far as somebody can ask for them.
    struct Settings {
        u32 rotation = worldgen::kRotationNone, mirror = worldgen::kMirrorNone;
        bool known_shape = false;  // setKnownShape: every block as it is to stand, and none is told of its neighbours
        bool ignore_entities = false;
        // BlockRotProcessor(integrity), and the source it draws from (setRandom): null, and nothing is left out.
        float integrity = 1.0f;
        worldgen::LegacyRandom* random = nullptr;
    };
    // `flags`: what the blocks are set with (kUpdate*); `loot`: what a container's seed is drawn from. False: nothing was placed.
    static bool place(Game& g, const worldgen::LooseTemplate& t, proto::BlockPos at, const Settings& s,
                      worldgen::LegacyRandom& loot, u32 flags);
    // StructureBlockEntity.createRandom: of a seed, or - of nought - of the clock.
    static worldgen::LegacyRandom random_of(i64 seed);

  private:
    static void load_block_entity(Game& g, proto::BlockPos at, const worldgen::LooseTemplate::Tag& tag, i64 seed);
};

}  // namespace server
