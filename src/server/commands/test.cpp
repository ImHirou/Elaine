// SPDX-License-Identifier: GPL-3.0-or-later
// /test: TestCommand (26.3), but for `export` and what is like it, which that class has where it runs in an IDE alone.
#include "server/commands/test.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <unordered_map>

#include "server/commands/land.hpp"
#include "server/tests/registry.hpp"
#include "text/text.hpp"
#include "world/collide.hpp"
#include "world/poi.hpp"

#include PROTO_GEN_ENTITIES_HPP

namespace server {

using cmd::Invocation;
using proto::BlockPos;
using text::Text;
using worldgen::Box;
namespace gen = proto::gen;

namespace {

Text tr(std::string_view key) { return Text::translatable(key); }

// Ours, all of them: vanilla has no end of any.
constexpr usize kMostTests = 65536;     // of one run, copies and all
constexpr usize kMostVerified = 250;    // tests of `verify`, each of which is four hundred
constexpr usize kMostRead = 256;        // structures that one line reads to know whether they are there
constexpr usize kMostComplaints = 100;  // structures that are not there, each named as often as its test was wanted
constexpr i32 kStructureSide = 48;      // StructureBlockEntity's, of `create`
constexpr i32 kPerRow = 8, kPerRowVerified = 10, kCopiesVerified = 100;

BlockPos on_from(BlockPos p, u32 rotation, i32 by) {  // relative(rotation.rotate(Direction.NORTH), by)
    static constexpr i8 kX[4] = {0, 1, 0, -1}, kZ[4] = {-1, 0, 1, 0};
    return {p.x + kX[rotation & 3] * by, p.y, p.z + kZ[rotation & 3] * by};
}

}  // namespace

void Game::Testing::enter(cmd::Registry& r) {
    constexpr cmd::Level kLevel = cmd::kGamemasters;
    const std::string retries = "[<numberOfTimes:int(0)> [<untilFailed:bool>",
                      info = " [<rotationSteps:int(0,3)> [<testsPerRow:int>]]";
    r.add("test run <tests:tests> " + retries + info + "]]", kLevel, &run);
    r.add("test runmultiple <tests:tests> [<amount:int>]", kLevel, &run);
    for (const char* where : {"runthese", "runclosest", "runthat"})
        r.add("test " + std::string(where) + " " + retries + "]]", kLevel, &run);
    r.add("test runfailed <onlyRequiredTests:bool> " + retries + info + "]]", kLevel, &run);
    r.add("test runfailed " + retries + info + "]]", kLevel, &run);
    r.add("test verify <tests:tests>", kLevel, &verify);
    r.add("test locate <tests:tests>", kLevel, &locate);
    for (const char* where : {"resetclosest", "resetthese", "resetthat"}) r.add("test " + std::string(where), kLevel, &reset);
    for (const char* where : {"clearthat", "clearthese", "clearall [<radius:int>]"})
        r.add("test " + std::string(where), kLevel, &clear);
    r.add("test stop", kLevel, &stop);
    r.add("test pos [<var:word>]", kLevel, &pos);
    r.add("test create <id:identifier> [<width:int>]", kLevel, &create);
    r.add("test create <id:identifier> <width:int> <height:int> <depth:int>", kLevel, &create);
}

// ---------------------------------------------------------------------------- which tests

// Commands.performCommand, of what is no CommandSyntaxException.
i32 Game::Testing::threw(Invocation& in, std::string_view what) {
    return in.fail(tr("command.failed").hover_text(Text::literal(what)));
}

// ResourceSelectorArgument.getAndLookupSelectedResources. False: there is none, and that is said.
bool Game::Testing::selected(Invocation& in, std::vector<const TestInstance*>& out) {
    const std::string_view pattern = in.string("tests");
    for (const TestInstance& t : all_tests())
        if (test_matches(t.id, pattern)) out.push_back(&t);
    if (!out.empty()) return true;
    in.fail(tr("argument.resource_selector.not_found").arg(pattern).arg("minecraft:test_instance"));
    return false;
}

// "finder.findTests().filter(test -> verifyStructureExists(source, test.structure()))", each `times` over. `most`: how many those
// may be, asked before a structure is looked for. False: they are more, and that is said.
bool Game::Testing::with_structure(Invocation& in, const std::vector<const TestInstance*>& tests, i64 times, usize most,
                                   std::vector<const TestInstance*>& out) {
    if (times > 0 && static_cast<i64>(tests.size()) > static_cast<i64>(most) / times)
        return in.fail(Text::literal("Those are more tests than one command may run here: " + std::to_string(most))), false;
    // "structureTemplateManager.get(structure).isEmpty()" reads each. Where they are very many it is asked whether there is one
    // of that name; one that cannot be read fails its test then.
    std::unordered_map<std::string_view, bool> there;
    Templates& templates = in.game.shared_.templates();
    for (const TestInstance* t : tests)
        if (const auto at = there.try_emplace(t->structure, false); at.second)
            at.first->second =
                there.size() <= kMostRead ? templates.get(t->structure) != nullptr : templates.exists(t->structure);
    usize complaints = 0;
    for (i64 n = 0; n < times; ++n)
        for (const TestInstance* t : tests) {
            if (there[t->structure])
                out.push_back(t);
            else if (complaints++ < kMostComplaints)
                in.game.command_failure(in.source, tr("commands.test.error.structure_not_found").arg(t->structure));
        }
    return true;
}

bool Game::Testing::dimension_of(Invocation& in, const TestInstance& test, u32& out) {
    out = in.game.there_.named(test.dimension);
    if (out != kNoDimension) return true;
    in.game.command_failure(in.source, Text::literal("Could not resolve level for dimension: " + test.dimension));
    return false;
}

// StructureUtils.findTestBlocks, in the order of its walk.
std::vector<BlockPos> Game::Testing::blocks_about(Game& g, BlockPos center, i32 radius) {
    std::vector<world::poi::Record> found;
    g.poi_.find_all(world::poi::only(world::poi::kTestInstance), center, radius, world::poi::Occupancy::kAny, found,
                    [](BlockPos) { return true; });
    std::vector<BlockPos> out;
    out.reserve(found.size());
    for (const world::poi::Record& r : found) out.push_back(r.pos);
    return out;
}

// "level.getBlockEntity(pos)": its chunk is brought.
bool Game::Testing::block_at(Game& g, BlockPos at, TestBlockData& out) {
    if (!g.world_.find(at.x >> 4, at.z >> 4)) {
        g.world_.load(at.x >> 4, at.z >> 4);
        g.pump_chunks(0);
    }
    return TestBlocks::at(g, at, out);
}

void Game::Testing::look_there(Game& g, Look& look) {
    for (u32 pi = 0; pi < g.players_.size(); ++pi) {
        if (g.players_[pi].uuid != look.player) continue;
        look.there = true;
        u32 row = pi;
        if (const entity::Handle camera = g.players_[pi].camera; look.through_camera && camera != Player::kNoCamera)
            if (const u32 other = g.ents_.resolve(camera); other != kNone) row = other;
        look.from[0] = g.ents_.x[row], look.from[2] = g.ents_.z[row];
        look.from[1] = row < g.players_.size()
                           ? g.eye_y(row)
                           : g.ents_.y[row] + static_cast<double>(gen::entity_type::kInfo[g.ents_.type[row]].eye_height);
        g.look_of(row, g.ents_.yaw[row], look.along);
        double to[3];
        for (u32 i = 0; i < 3; ++i) to[i] = look.from[i] + look.along[i] * 10.0;
        const world::ClipHit hit = world::clip(g.world_, look.from, to, world::ClipBlock::kOutline, world::ClipFluid::kNone);
        look.at = hit.hit ? BlockPos{hit.x, hit.y, hit.z}
                          : BlockPos{proto::floor_int(to[0]), proto::floor_int(to[1]), proto::floor_int(to[2])};
    }
}
Game::Testing::Look Game::Testing::look_of(Game& g, const cmd::Source& source, bool through_camera) {
    Look look;
    look.player = source.uuid, look.through_camera = through_camera;
    if (g.elsewhere(source))
        g.have(entity::handle_dimension(source.entity), &look_there, look);
    else
        look_there(g, look);
    return look;
}

bool Game::Testing::places(Invocation& in, Where where, i32 radius, std::vector<BlockPos>& out) {
    Game& g = in.game;
    const BlockPos center = Land::source_block(in);
    if (where == kLookedAt && !in.source.is_player) {
        threw(in,
              "Cannot invoke \"net.minecraft.server.level.ServerPlayer.getCamera()\" because the return value of "
              "\"net.minecraft.commands.CommandSourceStack.getPlayer()\" is null");
        return false;
    }
    const auto off = [&](BlockPos p) {
        return std::abs(i64{p.x} - center.x) + std::abs(i64{p.y} - center.y) + std::abs(i64{p.z} - center.z);
    };
    switch (where) {
        case kAbout: out = blocks_about(g, center, radius); break;
        case kNear: out = blocks_about(g, center, kFar); break;
        case kNearest: {  // findNearestTest: "min(Comparator.comparingInt(pos -> pos.distManhattan(relativeToPos)))"
            const std::vector<BlockPos> all = blocks_about(g, center, kNearby);
            if (!all.empty()) out.push_back(*std::ranges::min_element(all, {}, off));
            break;
        }
        case kLookedAt: {  // lookedAtTestPos: the nearest of those whose structure its look goes into, 250 blocks along
            const Look look = look_of(g, in.source, true);
            double to[3];
            for (u32 i = 0; i < 3; ++i) to[i] = look.from[i] + look.along[i] * 250.0;
            std::vector<BlockPos> all;
            for (const BlockPos p : blocks_about(g, center, kFar)) {
                TestBlockData d;
                if (!look.there || !block_at(g, p, d)) continue;
                const Box b = TestBlocks::structure_box(p, d);
                const world::Aabb box{{static_cast<double>(b.x0), static_cast<double>(b.y0), static_cast<double>(b.z0)},
                                      {b.x1 + 1.0, b.y1 + 1.0, b.z1 + 1.0}};
                if (double at[3]; world::clip_box(box, look.from, to, at)) all.push_back(p);
            }
            const auto far = [&](BlockPos p) {
                const double x = static_cast<double>(p.x) - center.x, y = static_cast<double>(p.y) - center.y,
                             z = static_cast<double>(p.z) - center.z;
                return x * x + y * y + z * z;
            };
            if (!all.empty()) out.push_back(*std::ranges::min_element(all, {}, far));
            break;
        }
    }
    return true;
}

// createGameTestInfo: what the block at a place would run. False, and said: it has no test, or that has no structure.
bool Game::Testing::planned(Invocation& in, BlockPos at, PlannedTest& out) {
    Game& g = in.game;
    TestBlockData d;
    const auto no = [&](Text why) { return g.command_failure(in.source, why), false; };
    if (!block_at(g, at, d)) return no(tr("commands.test.error.test_instance_not_found.position").arg(at.x).arg(at.y).arg(at.z));
    const TestInstance* const test = d.test.empty() ? nullptr : find_test(d.test);
    if (!test)
        return no(tr("commands.test.error.non_existant_test")
                      .arg(d.test.empty() ? tr("test_instance_block.invalid_test") : Text::literal(d.test)));
    if (!g.shared_.templates().get(test->structure))
        return no(tr("commands.test.error.structure_not_found").arg(test->structure));
    out.test = test;
    out.rotation = TestBlocks::rotation_of(d);  // (its test's turn is in it, and comes once more on top: vanilla's)
    out.dimension = static_cast<u8>(g.dimension_);
    out.stands = true, out.at = at;
    return true;
}

// More room than one line empties here - or a room that is none anybody walks through.
bool Game::Testing::too_much(Invocation& in, const std::vector<BlockPos>& all) {
    i64 blocks = 0;
    for (const BlockPos p : all)
        if (TestBlockData d; block_at(in.game, p, d)) blocks += TestBlocks::blocks_in(TestBlocks::test_box(p, d));
    if (blocks <= TestBlocks::kAtOnce) return false;
    in.fail(
        Text::literal("That is more room than one command may clear here: " + std::to_string(TestBlocks::kAtOnce) + " blocks"));
    return true;
}

// ---------------------------------------------------------------------------- what is done with them

i32 Game::Testing::stop(Invocation& in) {
    TestRunner::stop(in.game);
    return 1;
}

i32 Game::Testing::run(Invocation& in) {
    Game& g = in.game;
    // (TestFinder.Builder.build reads which tests are meant now, and where blocks stand when it is asked.)
    const bool by_name = in.has("run") || in.has("runmultiple");
    std::vector<const TestInstance*> tests;
    if (by_name) {
        if (!selected(in, tests)) return 0;
    } else if (in.has("runfailed")) {
        const bool required = in.boolean("onlyRequiredTests", false);
        for (const std::string& id : g.shared_.tests().failed())
            if (const TestInstance* const t = find_test(id); t && (!required || t->required)) tests.push_back(t);
    }
    TestRunner::stop(g);

    std::vector<PlannedTest> all;
    // RetryOptions: "noRetries()", "new RetryOptions(numberOfTimes, false)", "new RetryOptions(numberOfTimes, untilFailed)"
    const TestRetries retries{in.integer("numberOfTimes", 1), in.boolean("untilFailed", !in.value("numberOfTimes"))};
    if (!by_name && !in.has("runfailed")) {
        std::vector<BlockPos> at;
        if (!places(in, in.has("runthese") ? kNear : in.has("runclosest") ? kNearest : kLookedAt, 0, at)) return 0;
        for (const BlockPos p : at) {
            PlannedTest plan;
            if (planned(in, p, plan)) plan.retries = retries, all.push_back(plan);
        }
    }
    const i64 times = in.value("amount") ? in.integer("amount") : 1;
    const i32 steps = in.integer("rotationSteps", 0);
    std::vector<const TestInstance*> there;
    if (!with_structure(in, tests, times, kMostTests, there)) return 0;
    for (const TestInstance* const t : there) {
        u32 dimension = 0;
        if (!dimension_of(in, *t, dimension)) continue;
        PlannedTest plan;
        plan.test = t, plan.rotation = static_cast<u32>(steps), plan.retries = retries,
        plan.dimension = static_cast<u8>(dimension);
        all.push_back(plan);
    }
    if (all.empty()) {
        in.success(tr("commands.test.no_tests"), false);
        return 0;
    }
    // What is manual (TestData.manualOnly) is run where nothing else is meant.
    const auto manual = [](const PlannedTest& p) { return p.test->manual_only; };
    if (!std::ranges::all_of(all, manual)) std::erase_if(all, manual);
    if (all.size() > kMostTests)
        return in.fail(Text::literal("Those are more tests than one command may run here: " + std::to_string(kMostTests)));
    g.shared_.tests().forget_failed();
    in.success(tr("commands.test.run.running").arg_long(static_cast<i64>(all.size())), false);
    if (!TestRunner::start(g, g.for_later(in.source, false), std::move(all), in.integer("testsPerRow", kPerRow)))
        return in.fail(Text::literal("The dimension of these tests does not tick, or another run has just begun"));
    return 1;
}

i32 Game::Testing::verify(Invocation& in) {
    Game& g = in.game;
    std::vector<const TestInstance*> tests;
    if (!selected(in, tests)) return 0;
    TestRunner::stop(g);
    const auto run = std::make_shared<TestRun>();
    std::vector<const TestInstance*> there;
    if (!with_structure(in, tests, 1, kMostVerified, there)) return 0;
    g.shared_.tests().forget_failed();
    for (const TestInstance* const t : there) {
        u32 dimension = 0;
        if (!dimension_of(in, *t, dimension)) continue;
        for (u32 rotation = 0; rotation < 4; ++rotation) {
            TestBatch batch;
            batch.index = static_cast<i32>(rotation);
            for (i32 i = 0; i < kCopiesVerified; ++i) {
                PlannedTest plan;
                plan.test = t, plan.rotation = rotation, plan.dimension = static_cast<u8>(dimension);
                plan.report = static_cast<u32>(run->total++);
                batch.tests.push_back(plan);
            }
            run->batches.push_back(std::move(batch));
        }
    }
    run->reports.resize(run->total);
    run->source = in.game.for_later(in.source, false);
    run->source.signing.reset();
    run->asker = TestRunner::asker_of(g, in.source);
    // "new StructureGridSpawner(testPos, 10, true)", for new ones and for those that stand; haltOnError(), clearBetweenBatches()
    run->per_row = kPerRowVerified, run->most_in_batch = kCopiesVerified;
    run->grid_clears = run->all_in_grid = run->halts_on_error = run->clears_between = true;
    if (!TestRunner::begin(g, run))
        return in.fail(Text::literal("The dimension of these tests does not tick, or another run has just begun"));
    return 1;
}

i32 Game::Testing::reset(Invocation& in) {
    Game& g = in.game;
    TestRunner::stop(g);
    std::vector<BlockPos> all;
    if (!places(in, in.has("resetthese") ? kNear : in.has("resetclosest") ? kNearest : kLookedAt, 0, all) || too_much(in, all))
        return 0;
    i32 count = 0;
    for (const BlockPos p : all) {
        PlannedTest plan;
        if (!planned(in, p, plan)) continue;
        TestBlocks::reset(g, p, [&](const Text& what) { g.command_message(in.source, what); });
        ++count;
    }
    if (count == 0) return in.fail(tr("commands.test.clear.error.no_tests"));  // (vanilla has one for this, and does not use it)
    in.success(tr("commands.test.reset.success").arg(count));
    return count;
}

i32 Game::Testing::clear(Invocation& in) {
    Game& g = in.game;
    TestRunner::stop(g);
    const i32 radius = std::clamp(in.integer("radius", kFar), 0, kFarthest);
    std::vector<BlockPos> all;
    if (!places(in, in.has("clearall") ? kAbout : in.has("clearthese") ? kNear : kLookedAt, radius, all) || too_much(in, all))
        return 0;
    i32 count = 0;
    for (const BlockPos p : all) {
        TestBlockData d;
        if (!block_at(g, p, d)) continue;
        TestBlocks::clear_space(g, TestBlocks::test_box(p, d));
        TestBlocks::remove_barriers(g, p);
        g.break_block(p, false);
        ++count;
    }
    if (count == 0) return in.fail(tr("commands.test.clear.error.no_tests"));
    in.success(tr("commands.test.clear.success").arg(count));
    return count;
}

i32 Game::Testing::locate(Invocation& in) {
    Game& g = in.game;
    struct Asked {
        std::vector<const TestInstance*> tests;
        BlockPos center;
        std::vector<std::pair<BlockPos, u32>> found;  // and which way each faces
    } ask{{}, Land::source_block(in), {}};
    if (!selected(in, ask.tests)) return 0;
    g.command_message(in.source, tr("commands.test.locate.started"));
    std::vector<u32> dimensions;
    i32 count = 0;
    for (const u32 dimension : g.there_) {  // findSelectedTestPositionsAcrossDimensions
        ask.found.clear();
        g.have(
            dimension,
            +[](Game& there, Asked& a) {
                for (const BlockPos p : blocks_about(there, a.center, kFar)) {
                    TestBlockData d;
                    if (block_at(there, p, d) &&
                        std::ranges::any_of(a.tests, [&](const TestInstance* t) { return t->id == d.test; }))
                        a.found.emplace_back(p, TestBlocks::rotation_of(d));
                }
            },
            ask);
        if (!ask.found.empty()) dimensions.push_back(dimension);
        const std::string name(kDimensions[dimension].name);
        for (const auto& [p, rotation] : ask.found) {
            // To before it, looking at it: "(int) facingDirection.getOpposite().toYRot()"
            static constexpr i32 kBack[4] = {0, 90, 180, 270};
            const BlockPos to = on_from(p, rotation, 3);
            const std::string line = "/execute in " + name + " run tp @s " + std::to_string(to.x) + " " + std::to_string(to.y) +
                                     " " + std::to_string(to.z) + " " + std::to_string(kBack[rotation & 3]) + " 0";
            const i32 dx = java_sub(ask.center.x, p.x), dz = java_sub(ask.center.z, p.z);
            const float square = static_cast<float>(java_add(java_mul(dx, dx), java_mul(dz, dz)));
            const std::string distance =
                dimension == g.dimension_ ? std::to_string(proto::floor_int(static_cast<double>(std::sqrt(square)))) : "N/A";
            Text at = tr("chat.coordinates").arg(p.x).arg(p.y).arg(p.z);
            at.append(Text::literal(" ->[" + name.substr(name.find(':') + 1) + "]"));
            in.success(tr("commands.test.locate.found")
                           .arg(std::move(tr("chat.square_brackets")
                                              .arg(std::move(at))
                                              .color(text::Color::kGreen)
                                              .suggest_command(line)
                                              .hover_text(tr("chat.coordinates.tooltip"))))
                           .arg(distance),
                       false);
            ++count;
        }
    }
    if (count == 0) return in.fail(tr("commands.test.error.no_test_instances"));
    TestRunner::tell_player_place(g, in.source, TestRunner::asker_of(g, in.source), dimensions);
    in.success(tr("commands.test.locate.done").arg(count));
    return count;
}

// showPos: the block she looks at, by its place in the structure of a test it is in.
i32 Game::Testing::pos(Invocation& in) {
    Game& g = in.game;
    if (!in.source.is_player) return in.fail(tr("permissions.requires.player"));
    const BlockPos at = look_of(g, in.source, false).at;
    TestBlockData d;
    BlockPos block{};
    const auto inside = [&](i32 radius) {  // findTestContainingPos
        for (const BlockPos p : blocks_about(g, at, radius))
            if (block_at(g, p, d) && TestBlocks::structure_box(p, d).contains(at.x, at.y, at.z)) return block = p, true;
        return false;
    };
    if (!inside(kNearby) && !inside(kFar))
        return in.fail(tr("commands.test.error.no_test_containing_pos").arg(at.x).arg(at.y).arg(at.z));
    const BlockPos origin = TestBlocks::structure_pos(block, d);
    const BlockPos in_it{at.x - origin.x, at.y - origin.y, at.z - origin.z};
    const std::string words = std::to_string(in_it.x) + ", " + std::to_string(in_it.y) + ", " + std::to_string(in_it.z);
    const std::string var(in.string("var", "pos"));
    Text shown = tr("commands.test.coordinates").arg(in_it.x).arg(in_it.y).arg(in_it.z);
    shown.bold().color(text::Color::kGreen);
    shown.hover_text(tr("commands.test.coordinates.copy"))
        .copy_to_clipboard("final BlockPos " + var + " = new BlockPos(" + words + ");");
    // "testBlockEntity.getTestName().getString()"
    const std::string name = d.test.empty() ? tr("test_instance_block.invalid_test").plain() : d.test;
    in.success(tr("commands.test.relative_position").arg(name).arg(std::move(shown)), false);
    struct Shown {
        Uuid player;
        BlockPos at, in_it;
    } show{in.source.uuid, at, in_it};
    const auto highlight = +[](Game& there, Shown& s) {
        for (u32 pi = 0; pi < there.players_.size(); ++pi)
            if (there.players_[pi].uuid == s.player) there.send(pi, proto::cb::GameTestHighlightPos{s.at, s.in_it});
    };
    if (g.elsewhere(in.source))
        g.have(entity::handle_dimension(in.source.entity), highlight, show);
    else
        highlight(g, show);
    return 1;
}

// createNewStructure: a room of that size for a test of that name - whether or not there is one -, and a floor in it.
i32 Game::Testing::create(Invocation& in) {
    Game& g = in.game;
    const i32 x = in.integer("width", 5), y = in.integer("height", x), z = in.integer("depth", x);
    if (x > kStructureSide || y > kStructureSide || z > kStructureSide)
        return in.fail(tr("commands.test.error.too_large").arg(kStructureSide));
    const TestAsker asker = TestRunner::asker_of(g, in.source);
    const i32 at_x = proto::floor_int(asker.x), at_z = proto::floor_int(asker.z);
    i32 ground = 0;
    TestRunner::surface(g, g.dimension_, at_x, at_z, ground);
    const BlockPos at{at_x, ground, java_add(at_z, 3)};
    // createNewEmptyTest. (Its room is a block up and one to the south, whatever padding its test asks for: what comes behind it
    // asks its block, which knows.)
    TestBlockData bare, d;
    bare.size[0] = x, bare.size[1] = y, bare.size[2] = z;
    d = bare;
    d.test = in.string("id");
    // StructureUtils.getStructureBoundingBox: the two corners, whichever is the lesser - of no size at all the one is a block
    // before the other -, and so moved that x and z begin where the structure does.
    Box room = TestBlocks::structure_box(at, bare);
    const BlockPos begins = TestBlocks::structure_pos(at, bare);
    room.x1 += begins.x - room.x0, room.x0 = begins.x;
    room.z1 += begins.z - room.z0, room.z0 = begins.z;
    if (!TestBlocks::walkable(room) || !TestBlocks::walkable(TestBlocks::test_box(at, d)))
        return in.fail(Text::literal("A structure of that size has no room here"));
    TestBlocks::clear_space(g, room);
    Land::open_chunks(g, at.x, at.z, at.x, at.z);
    g.set_block(at, static_cast<world::BlockState>(gen::block::kTestInstanceBlock), kUpdateNeighbors | kUpdateClients);
    if (TestBlockData there; !TestBlocks::at(g, at, there)) return in.fail(tr("commands.test.error.test_instance_not_found"));
    TestBlocks::set(g, at, d);
    const BlockPos low = TestBlocks::structure_pos(at, d);
    const i32 far_x = low.x + x - 1, far_z = low.z + z - 1;
    Land::open_chunks(g, std::min(low.x, far_x), std::min(low.z, far_z), std::max(low.x, far_x), std::max(low.z, far_z));
    for (i32 bz = std::min(low.z, far_z); bz <= std::max(low.z, far_z); ++bz)
        for (i32 bx = std::min(low.x, far_x); bx <= std::max(low.x, far_x); ++bx)
            g.set_block({bx, low.y, bz}, static_cast<world::BlockState>(gen::block::kBedrock), kUpdateNeighbors | kUpdateClients);
    in.success(tr("commands.test.create.success").arg(d.test));
    return 1;
}

}  // namespace server
