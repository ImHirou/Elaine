// SPDX-License-Identifier: GPL-3.0-or-later
// BlockState.canSurvive, for the blocks world generation places: whether a block could stay
// where a feature is about to put it.
//
// Forty classes of vanilla's answer that question, and nearly all of them by one thing only - what
// one block is, the one below for most. Those are not ported: the extractor runs the method
// against every block state there is (tools/mcgen/extract/WorldgenSurvive.java), and what comes of
// it is a set of states, a bit a state. The few that ask more - a cactus about its four sides, sugar
// cane about the water beside its ground, a mushroom about the light - are rules written from their
// classes, over sets made of the tags they name (tools/mcgen/gen_features.py, `_survive_row`).
//
// What a data pack places may be any block at all, and its tags may say other things than the jar's: that is asked of the
// block's own rule, which is the game's (world/stay.hpp), by the tags as the server started with them.
//
// A template over whoever can say what block is where: the generator's Region, and a test's few
// blocks (tests/unit/feature_test.cpp holds every rule to the jar's answers in worlds drawn at
// random).
#pragma once

#include "base/types.hpp"
#include "proto/gen/current.hpp"
#include "world/chunk.hpp"
#include "world/stay.hpp"

#include PROTO_GEN_WORLDGEN_FEATURES_HPP

namespace worldgen {

// (worldgen/feature.hpp has it too: the same tables.)
ALWAYS_INLINE bool state_in(u32 set, u32 state) {
    namespace ft = proto::gen::worldgen::feature;
    return ft::kStateSets[usize{set} * ft::kStateSetBytes + (state >> 3)] >> (state & 7) & 1;
}

// A level here as world::can_stay asks one.
template <class Level>
struct StayLevel : world::StayByState<StayLevel<Level>> {
    Level& level;
    explicit StayLevel(Level& of) : level(of) {}
    world::BlockState block(i32 x, i32 y, i32 z) { return static_cast<world::BlockState>(level.block(x, y, z)); }
    i32 raw_brightness(i32 x, i32 y, i32 z) { return level.raw_brightness(x, y, z); }
    const world::StayTables& tables() const { return world::start_tables.stay; }
};
// BlockState.canSurvive, of any state there is.
template <class Level>
NOINLINE bool stays_by_rule(Level& level, u32 state, i32 x, i32 y, i32 z) {
    StayLevel<Level> of(level);
    return world::can_stay(of, static_cast<world::BlockState>(state), x, y, z);
}

// `level`: block(x, y, z) and raw_brightness(x, y, z). `state`: the one that is asked about, whose rule this is.
template <class Level>
bool survives(Level& level, const proto::gen::worldgen::feature::Survive& rule, u32 state, i32 x, i32 y, i32 z) {
    namespace ft = proto::gen::worldgen::feature;
    switch (rule.op) {
        case ft::SurviveOp::kAlways: return true;
        case ft::SurviveOp::kNever: return false;
        case ft::SurviveOp::kAll:
            for (u32 i = rule.a; i < rule.a + rule.b; ++i) {
                const ft::SurvivePair& p = ft::kSurvivePairs[i];
                if (!state_in(p.set, level.block(x + p.dx, y + p.dy, z + p.dz))) return false;
            }
            return true;
        case ft::SurviveOp::kSugarCane: {
            // SugarCaneBlock: on sugar cane, or on ground that has water (or frosted ice) on one of its sides.
            const u32 below = level.block(x, y - 1, z);
            if (state_in(rule.a, below)) return true;
            if (!state_in(rule.b, below)) return false;
            return state_in(rule.c, level.block(x, y - 1, z - 1)) || state_in(rule.c, level.block(x + 1, y - 1, z)) ||
                   state_in(rule.c, level.block(x, y - 1, z + 1)) || state_in(rule.c, level.block(x - 1, y - 1, z));
        }
        case ft::SurviveOp::kSmallDripleaf: {
            // SmallDripleafBlock.mayPlaceOn: on clay and the like, or in water on what plants stand on.
            const u32 below = level.block(x, y - 1, z);
            return state_in(rule.a, below) || (state_in(rule.b, level.block(x, y, z)) && state_in(rule.c, below));
        }
        case ft::SurviveOp::kMushroom: {
            // MushroomBlock: on mycelium and the like whatever the light, else in the dark on a whole block.
            const u32 below = level.block(x, y - 1, z);
            if (state_in(rule.a, below)) return true;
            return level.raw_brightness(x, y, z) < 13 && state_in(rule.b, below);
        }
        case ft::SurviveOp::kCrop:
            // CropBlock: in the light, on farmland.
            return level.raw_brightness(x, y, z) >= 8 && state_in(rule.a, level.block(x, y - 1, z));
        case ft::SurviveOp::kFire:
            // FireBlock: on a face that holds it up, or beside something that burns (isValidFireLocation).
            return state_in(rule.a, level.block(x, y - 1, z)) || state_in(rule.b, level.block(x, y - 1, z)) ||
                   state_in(rule.b, level.block(x, y + 1, z)) || state_in(rule.b, level.block(x, y, z - 1)) ||
                   state_in(rule.b, level.block(x, y, z + 1)) || state_in(rule.b, level.block(x - 1, y, z)) ||
                   state_in(rule.b, level.block(x + 1, y, z));
        case ft::SurviveOp::kUnported:
        case ft::SurviveOp::kByRule: break;
    }
    return stays_by_rule(level, state, x, y, z);
}

}  // namespace worldgen
