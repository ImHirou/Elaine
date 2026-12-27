// SPDX-License-Identifier: GPL-3.0-or-later
// The level, as a provider of blocks and a predicate about them ask it (server/packs/state_provider.hpp): what an item of a data
// pack's makes of a block (Game::transform_by_packs), and what an enchantment of one puts somewhere (Game::Enchants).
#pragma once

#include <algorithm>

#include "server/game.hpp"
#include "server/packs/state_provider.hpp"

namespace server {

// What the questions cost above a look at a block (StateLevel::left). Whether a place is free is asked of everybody near it, and
// of all the lit TNT and the falling blocks of the dimension. (Measured 2026-12-27, a click a tick on a busy machine: 21 ns for
// each that is looked at, 300 for a biome and for a place that nobody is near, 120 for whether a cactus lives. Paid as one
// question each, a thousand TNT made it ticks of 340 ms; so they are 4.5.)
struct Game::Here final : packs::StateLevel {
    static constexpr i64 kSurvives = 4, kBiome = 8, kUnobstructed = 8;
    static constexpr u32 kLookedAUnit = 2;
    explicit Here(Game& game) : g(game) {
        min_y = g.world_.min_y(), height = static_cast<i32>(g.world_.sections() * 16), sea_level = g.sea_level_;
        // WorldGenerationContext(generator, level): "Math.max(level.getMinY(), generator.getMinY())", "Math.min(
        // level.getHeight(), generator.getGenDepth())" - of a flat world 0 and 384, wherever its layers begin, and so of a world
        // of every state there is.
        const auto& noise = worldgen::settings::kPresets[g.dim_.preset];
        const bool plain = g.of_no_noise();
        gen_min_y = std::max(min_y, plain ? 0 : noise.min_y), gen_height = std::min(height, plain ? 384 : noise.height);
    }
    // (Level.getBlockState: above and below the world there is VOID_AIR.)
    world::BlockState state(proto::BlockPos p) override { return g.state_for_client(p); }
    bool survives(world::BlockState s, proto::BlockPos p) override { return pay(kSurvives) && g.can_survive(s, p); }
    bool sturdy(proto::BlockPos p, u32 dir) override { return g.face_sturdy_at(p, dir); }
    u32 biome(proto::BlockPos p) override { return pay(kBiome) ? g.biome_at(p.x, p.y, p.z) : ~0u; }
    bool unobstructed(proto::BlockPos p) override {
        const world::Box cell{{static_cast<double>(p.x), static_cast<double>(p.y), static_cast<double>(p.z)},
                              {p.x + 1.0, p.y + 1.0, p.z + 1.0}};
        constexpr double kWhereItIs[3] = {0.0, 0.0, 0.0};
        u32 looked = 0;
        const bool free = !g.anybody_in({&cell, 1}, kWhereItIs, &looked);
        return pay(kUnobstructed + looked / kLookedAUnit) && free;
    }
    Game& g;
};

}  // namespace server
