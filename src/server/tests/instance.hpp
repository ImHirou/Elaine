// SPDX-License-Identifier: GPL-3.0-or-later
// A test instance block, and the room its test has: TestInstanceBlockEntity and StructureUtils (net.minecraft.gametest.framework)
// of the 26.3 jar. What its screen sends is read in server/blocks/game_master.cpp; what a runner of tests does with one asks
// here. docs/conventions/game-tests.md.
//
// The block entity's fields are its Gadget's kept tag, like those of the other blocks of a game master: `at` reads them, `set`
// writes them. Its structure lies a block up and a block to the south of it, whichever way it is turned.
#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "nbt/nbt.hpp"
#include "server/game.hpp"
#include "server/tests/registry.hpp"
#include "text/text.hpp"
#include "worldgen/box.hpp"

namespace server {

// Rotation.CODEC, TestInstanceBlockEntity.Status.CODEC: by their numbers.
inline constexpr std::string_view kRotationNames[4] = {"none", "clockwise_90", "180", "counterclockwise_90"};
enum TestStatus : u32 { kTestCleared, kTestRunning, kTestFinished };
inline constexpr std::string_view kTestStatuses[3] = {"cleared", "running", "finished"};

// TestInstanceBlockEntity.Data. Whatever it says came from a client or a tag: a size is any three numbers.
struct TestBlockData {
    std::string test;  // an identifier in full; empty: none
    i32 size[3] = {0, 0, 0};
    u32 rotation = 0;
    bool ignore_entities = false;
    u32 status = kTestCleared;
    std::vector<u8> error;  // a component as a tag, type and payload; empty: none

    void write(nbt::Writer& w) const;  // Data.CODEC: the entry `data`
};

inline constexpr u32 kTestPowered = 1, kTestTriggered = 2;  // of a test block's Gadget (Gadget::value)

struct Game::TestBlocks {
    using Say = std::function<void(const text::Text& what)>;  // "Consumer<Component> feedbackOutput"

    static bool at(Game& g, proto::BlockPos block, TestBlockData& out);  // false: there is none
    // set(data), and what follows from it (setChanged): the errors it has marked stay.
    static void set(Game& g, proto::BlockPos block, const TestBlockData& data);
    static void mark_error(Game& g, proto::BlockPos block, proto::BlockPos where, const text::Text& what);
    static void clear_errors(Game& g, proto::BlockPos block);

    // getRotation: the test's own turn, and the block's behind it. getStructurePos, getStartCorner: the least corner of the room,
    // and where the template's own corner lies in it. getStructureBoundingBox; getTestBoundingBox: with the test's padding.
    static u32 rotation_of(const TestBlockData& data);
    static proto::BlockPos structure_pos(proto::BlockPos block, const TestBlockData& data);
    static proto::BlockPos start_corner(proto::BlockPos block, const TestBlockData& data);
    static worldgen::Box structure_box(proto::BlockPos block, const TestBlockData& data);
    static worldgen::Box test_box(proto::BlockPos block, const TestBlockData& data);
    // Whether this server walks through a box of that size in one tick: vanilla walks through any. (Three hundred and four blocks
    // a side are 48 and a padding of 128.)
    static bool walkable(const worldgen::Box& box);
    // ...and how much it empties in one go, for a screen or a line: 0.8 to 1.6 s of one tick (128 blocks a side, `/test
    // clearall`, on the laptop of kBlocksATick with a load of 22 beside it, 2026-12-27). What a run needs it empties by and by.
    static constexpr i64 kAtOnce = i64{1} << 21;
    static i64 blocks_in(const worldgen::Box& box);  // more than any may have, where it is not walkable

    // placeStructure: its chunks forced, its room emptied, everybody in it gone, and the structure of its test placed as it is.
    // False: it has no test, or that has no structure - or it is more than kAtOnce.
    static bool place_structure(Game& g, proto::BlockPos block);
    // ...its parts, for who does it by and by. forceLoadChunks: they stay so. put_down: the template into the room.
    static void force_chunks(Game& g, const worldgen::Box& structure);
    static void put_down(Game& g, proto::BlockPos block, const TestBlockData& data, const worldgen::LooseTemplate& structure);
    // StructureUtils.clearSpaceForStructure: stone under its floor and air over it. By and by: `at` is how many blocks of it have
    // been set, `left` what may still be; true: all of it is done, with what comes behind the blocks. Its chunks are open.
    static void clear_space(Game& g, const worldgen::Box& box);
    static void sweep(Game& g, const worldgen::Box& box);
    static bool clear_some(Game& g, const worldgen::Box& box, u64& at, i64& left);
    static void empty_again(Game& g, const worldgen::Box& box);   // ...of one that has been: what has come into it since goes
    static void discard(Game& g, const std::vector<u32>& rows);   // Entity.discard, of those of them that are no players
    static void encase(Game& g, proto::BlockPos block);           // encaseStructure
    static void remove_barriers(Game& g, proto::BlockPos block);  // removeBarriers

    // The test blocks of a mode (TestBlockMode) in a structure that is turned so, by where they lie in its template; whether one
    // is triggered, and what it is set to say.
    enum Mode : u32 { kStarts, kLogs, kFails, kAccepts };
    static std::vector<proto::BlockPos> blocks_of(Game& g, const worldgen::Box& structure, u32 turn, Mode mode);
    static bool triggered(Game& g, proto::BlockPos at);
    static std::string message_of(Game& g, proto::BlockPos at);

    // What its screen asks for: resetTest, saveTest, exportTest, runTest.
    static void reset(Game& g, proto::BlockPos block, const Say& say);
    static bool save(Game& g, proto::BlockPos block, const Say& say);  // false: it has no name to save it by
    static void export_test(Game& g, proto::BlockPos block, const Say& say);
    static void run(Game& g, proto::BlockPos block, const Say& say);

  private:
    template <class F>
    static void each_of_the_shell(proto::BlockPos block, const TestBlockData& data, F&& fn);  // processStructureBoundary
    static void rewrite(Game& g, proto::BlockPos block, const TestBlockData* data, const std::vector<u8>* errors);
};

}  // namespace server
