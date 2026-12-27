// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/tests/instance.hpp"

#include <algorithm>
#include <limits>
#include <tuple>

#include "nbt/snbt.hpp"
#include "server/commands/land.hpp"
#include "server/save/tag_values.hpp"
#include "server/structures.hpp"
#include "server/tests/runner.hpp"

namespace server {

using proto::BlockPos;
using text::Text;
using world::BlockState;
using worldgen::Box;
namespace gen = proto::gen;
namespace block_kind = proto::gen::block_kind;

namespace {

constexpr i32 kStructureOffset[3] = {0, 1, 1};  // STRUCTURE_OFFSET

Text red(Text t) { return std::move(t.color(text::Color::kRed)); }
Text at_block(std::string_view key, BlockPos p) { return red(std::move(Text::translatable(key).arg(p.x).arg(p.y).arg(p.z))); }

template <usize N>
u32 number_of(const std::string_view (&names)[N], std::string_view s) {
    const auto it = std::ranges::find(names, s);
    return it == std::end(names) ? 0 : static_cast<u32>(it - std::begin(names));
}

const TestInstance* test_of(const TestBlockData& d) { return d.test.empty() ? nullptr : find_test(d.test); }
i32 padding_of(const TestBlockData& d) {
    const TestInstance* t = test_of(d);
    return t ? t->padding : 0;
}
// getTestName
Text name_of(const TestBlockData& d) {
    return d.test.empty() ? Text::translatable("test_instance_block.invalid_test") : Text::literal(d.test);
}

}  // namespace

void TestBlockData::write(nbt::Writer& w) const {
    w.begin_compound("data");
    if (!test.empty()) w.put_string("test", test);
    w.put_int_array("size", size);
    w.put_string("rotation", kRotationNames[rotation & 3]);
    w.put_byte("ignore_entities", ignore_entities ? 1 : 0);
    w.put_string("status", kTestStatuses[status]);
    if (!error.empty()) w.put_raw("error_message", static_cast<nbt::Type>(error[0]), {error.data() + 1, error.size() - 1});
    w.end_compound();
}

bool Game::TestBlocks::at(Game& g, BlockPos block, TestBlockData& out) {
    if (world::block_info_of(g.world_.block(block.x, block.y, block.z)).kind != block_kind::kTestInstance) return false;
    base::ByteBuf bytes;
    nbt::Doc doc;
    const nbt::Tag all = g.game_master_entries(block, bytes, doc);
    if (!all) return false;
    // (Its own entry, as it was kept: read_game_master has seen to what a tag may say.)
    const nbt::Tag d = all.get("data");
    out = {};
    out.test = nbt::to_utf8(str_or(d, "test", ""));
    three_ints(d.get("size"), out.size);
    out.rotation = number_of(kRotationNames, str_or(d, "rotation", ""));
    out.ignore_entities = bool_or(d, "ignore_entities", false);
    out.status = number_of(kTestStatuses, str_or(d, "status", ""));
    if (const nbt::Tag error = d.get("error_message")) {
        const std::span<const u8> payload = error.bytes();
        out.error.push_back(error.type);
        out.error.insert(out.error.end(), payload.begin(), payload.end());
    }
    return true;
}

// `data`, `errors` (the entry's payload, a list): what is null stays what it is; an empty list of errors is none.
void Game::TestBlocks::rewrite(Game& g, BlockPos block, const TestBlockData* data, const std::vector<u8>* errors) {
    base::ByteBuf bytes, made;
    nbt::Doc doc;
    const nbt::Tag old = g.game_master_entries(block, bytes, doc);
    if (!old) return;
    nbt::Writer w(made);
    if (data)
        data->write(w);
    else if (const nbt::Tag d = old.get("data"))
        w.put_raw("data", d.type, d.bytes());
    if (errors) {
        if (!errors->empty()) w.put_raw("errors", nbt::kList, *errors);
    } else if (const nbt::Tag e = old.get("errors")) {
        w.put_raw("errors", e.type, e.bytes());
    }
    g.keep_game_master(block, {made.data, made.len});
}

void Game::TestBlocks::set(Game& g, BlockPos block, const TestBlockData& data) { rewrite(g, block, &data, nullptr); }

void Game::TestBlocks::mark_error(Game& g, BlockPos block, BlockPos where, const Text& what) {
    base::ByteBuf bytes, list, text;
    nbt::Doc doc;
    const nbt::Tag old = g.game_master_entries(block, bytes, doc).get("errors");
    what.encode(text);
    if (text.len == 0) return;
    nbt::Writer w(list);
    w.begin_list(nbt::kCompound, (old.type == nbt::kList ? old.size() : 0) + 1);
    if (old.type == nbt::kList)
        for (const nbt::Tag e : old.elements()) w.put_raw(e.bytes());
    const i32 pos[3] = {where.x, where.y, where.z};
    w.put_int_array("pos", pos);
    w.put_raw("text", static_cast<nbt::Type>(text.data[0]), {text.data + 1, text.len - 1});
    w.end_compound();
    const std::vector<u8> errors(list.data, list.data + list.len);
    rewrite(g, block, nullptr, &errors);
}

void Game::TestBlocks::clear_errors(Game& g, BlockPos block) {
    base::ByteBuf bytes;
    nbt::Doc doc;
    if (!g.game_master_entries(block, bytes, doc).get("errors")) return;
    const std::vector<u8> none;
    rewrite(g, block, nullptr, &none);
}

// ---------------------------------------------------------------------------- where it lies

// "getTestHolder().map(GameTestInstance::rotation).orElse(Rotation.NONE).getRotated(this.data.rotation())"
u32 Game::TestBlocks::rotation_of(const TestBlockData& d) {
    const TestInstance* t = test_of(d);
    return ((t ? t->rotation : 0) + d.rotation) & 3;
}

BlockPos Game::TestBlocks::structure_pos(BlockPos block, const TestBlockData& d) {
    const i32 padding = padding_of(d);
    return {block.x + padding + kStructureOffset[0], block.y + padding + kStructureOffset[1],
            block.z + padding + kStructureOffset[2]};
}

BlockPos Game::TestBlocks::start_corner(BlockPos block, const TestBlockData& d) {
    BlockPos p = structure_pos(block, d);
    switch (rotation_of(d)) {
        case worldgen::kClockwise90: p.x = java_add(p.x, java_sub(d.size[2], 1)); break;
        case worldgen::kClockwise180:
            p.x = java_add(p.x, java_sub(d.size[0], 1)), p.z = java_add(p.z, java_sub(d.size[2], 1));
            break;
        case worldgen::kCounterclockwise90: p.z = java_add(p.z, java_sub(d.size[0], 1)); break;
        default: break;
    }
    return p;
}

Box Game::TestBlocks::structure_box(BlockPos block, const TestBlockData& d) {
    // getTransformedSize: x and z change places with a quarter of a turn. "BoundingBox.fromCorners(corner1, corner2)"
    const bool quarter = (rotation_of(d) & 1) != 0;
    const i32 size[3] = {quarter ? d.size[2] : d.size[0], d.size[1], quarter ? d.size[0] : d.size[2]};
    const BlockPos a = structure_pos(block, d);
    const BlockPos b{java_add(a.x, java_sub(size[0], 1)), java_add(a.y, java_sub(size[1], 1)),
                     java_add(a.z, java_sub(size[2], 1))};
    return {std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z),
            std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)};
}

Box Game::TestBlocks::test_box(BlockPos block, const TestBlockData& d) {
    const Box b = structure_box(block, d);
    const i32 by = padding_of(d);  // BoundingBox.inflatedBy
    return {java_sub(b.x0, by), java_sub(b.y0, by), java_sub(b.z0, by),
            java_add(b.x1, by), java_add(b.y1, by), java_add(b.z1, by)};
}

bool Game::TestBlocks::walkable(const Box& b) {
    constexpr i64 kSide = 768, kCells = i64{1} << 25;
    const i64 x = i64{b.x1} - b.x0 + 1, y = i64{b.y1} - b.y0 + 1, z = i64{b.z1} - b.z0 + 1;
    if (x < 1 || y < 1 || z < 1 || x > kSide || y > kSide || z > kSide || x * y * z > kCells) return false;
    return b.x0 >= -29'999'984 && b.z0 >= -29'999'984 && b.x1 < 29'999'984 && b.z1 < 29'999'984;
}

i64 Game::TestBlocks::blocks_in(const Box& b) {
    if (!walkable(b)) return std::numeric_limits<i32>::max();
    return i64{b.x1 - b.x0 + 1} * (b.y1 - b.y0 + 1) * (b.z1 - b.z0 + 1);
}

// processStructureBoundary: the blocks of the shell about its structure - its sides and its floor, and its ceiling unless its
// test is to see the sky -, as BlockPos.betweenClosed goes through them: x first, then y, then z.
template <class F>
void Game::TestBlocks::each_of_the_shell(BlockPos block, const TestBlockData& d, F&& fn) {
    const Box in = structure_box(block, d);
    if (!walkable(in)) return;
    const TestInstance* const test = test_of(d);
    const bool ceiling = !(test && test->sky_access);
    const Box b = in.inflated(1);
    for (i32 z = b.z0; z <= b.z1; ++z) {
        for (i32 y = b.y0; y <= b.y1; ++y) {
            const bool whole = z == b.z0 || z == b.z1 || y == b.y0 || (y == b.y1 && ceiling);
            for (i32 x = b.x0; x <= b.x1; x += whole ? 1 : b.x1 - b.x0) fn(BlockPos{x, y, z});
        }
    }
}

void Game::TestBlocks::remove_barriers(Game& g, BlockPos block) {
    TestBlockData d;
    if (!at(g, block, d)) return;
    const u32 barrier = world::block_of(static_cast<BlockState>(gen::block::kBarrier));
    each_of_the_shell(block, d, [&](BlockPos p) {
        if (world::block_of(g.world_.block(p.x, p.y, p.z)) == barrier)
            g.set_block(p, world::kAir, kUpdateNeighbors | kUpdateClients);
    });
}

void Game::TestBlocks::encase(Game& g, BlockPos block) {
    TestBlockData d;
    if (!at(g, block, d)) return;
    each_of_the_shell(block, d, [&](BlockPos p) {
        if (world::block_info_of(g.world_.block(p.x, p.y, p.z)).kind != block_kind::kTestInstance)
            g.set_block(p, static_cast<BlockState>(gen::block::kBarrier), kUpdateNeighbors | kUpdateClients);
    });
}

// ---------------------------------------------------------------------------- its room

void Game::TestBlocks::clear_space(Game& g, const Box& box) {
    if (!walkable(box)) return;
    Land::open_chunks(g, box.x0 - 1, box.z0 - 1, box.x1 + 1, box.z1 + 1);
    g.pump_chunks(0);  // (what they hold of the game's is made before anything takes its place)
    u64 at = 0;
    i64 left = std::numeric_limits<i64>::max();
    clear_some(g, box, at, left);
}

bool Game::TestBlocks::clear_some(Game& g, const Box& box, u64& at, i64& left) {
    if (!walkable(box)) return true;
    // clearBlock: "int airIfAboveThisY = structureBoundingBox.minY() - 1" - so that no block of the box is ever stone.
    constexpr u32 kFlags = kUpdateClients | kUpdateKnownShape | kUpdateSuppressDrops | kUpdateSkipContainer | kUpdateSkipOnPlace;
    static_assert(kFlags == 818);
    const i32 ground = box.y0 - 1, y0 = std::max(box.y0, g.world_.min_y()), y1 = std::min(box.y1, g.world_.max_y());
    // By rows of x, y for y and z for z, as BlockPos.betweenClosed goes.
    const u64 wide = static_cast<u64>(box.x1 - box.x0 + 1), high = y1 >= y0 ? static_cast<u64>(y1 - y0 + 1) : 0;
    const u64 rows_of_it = high * static_cast<u64>(box.z1 - box.z0 + 1);
    for (; at < rows_of_it; ++at) {
        if (left <= 0) return false;
        left -= static_cast<i64>(wide);
        const i32 y = y0 + static_cast<i32>(at % high), z = box.z0 + static_cast<i32>(at / high);
        const BlockState state = y < ground ? static_cast<BlockState>(gen::block::kStone) : BlockState{world::kAir};
        for (i32 x = box.x0; x <= box.x1; ++x) {
            g.set_block({x, y, z}, state, kFlags);
            g.update_neighbors_at({x, y, z}, world::block_of(state));
        }
    }
    sweep(g, box);
    return true;
}

void Game::TestBlocks::empty_again(Game& g, const Box& box) {
    constexpr u32 kFlags = kUpdateClients | kUpdateKnownShape | kUpdateSuppressDrops | kUpdateSkipContainer | kUpdateSkipOnPlace;
    const i32 y0 = std::max(box.y0, g.world_.min_y()), y1 = std::min(box.y1, g.world_.max_y());
    for (i32 cz = box.z0 >> 4; cz <= box.z1 >> 4; ++cz)
        for (i32 cx = box.x0 >> 4; cx <= box.x1 >> 4; ++cx)
            for (i32 sy = y0 >> 4; sy <= y1 >> 4; ++sy) {
                // (Section by section: as a rule there is nothing in any.)
                const world::Chunk* const c = g.world_.find(cx, cz);
                if (!c || !(c->filled_sections >> (sy - (g.world_.min_y() >> 4)) & 1)) continue;
                for (i32 y = std::max(y0, sy * 16); y <= std::min(y1, sy * 16 + 15); ++y)
                    for (i32 z = std::max(box.z0, cz * 16); z <= std::min(box.z1, cz * 16 + 15); ++z)
                        for (i32 x = std::max(box.x0, cx * 16); x <= std::min(box.x1, cx * 16 + 15); ++x)
                            if (!world::is_air(g.world_.block(x, y, z))) g.set_block({x, y, z}, world::kAir, kFlags);
            }
    sweep(g, box);
}

// ...what else is in it: ticks and block events that are due there, and whoever is no player.
void Game::TestBlocks::sweep(Game& g, const Box& box) {
    const i32 lo[3] = {box.x0, box.y0, box.z0}, hi[3] = {box.x1, box.y1, box.z1};
    g.world_.clear_ticks(lo, hi);
    g.clear_block_events(lo, hi);
    // "level.getEntitiesOfClass(Entity.class, bounds, mob -> !(mob instanceof Player)).forEach(Entity::discard)"
    std::vector<u32> rows;
    g.entities_in({{static_cast<double>(box.x0), static_cast<double>(box.y0), static_cast<double>(box.z0)},
                   {static_cast<double>(box.x1) + 1.0, static_cast<double>(box.y1) + 1.0, static_cast<double>(box.z1) + 1.0}},
                  rows);
    discard(g, rows);
}

void Game::TestBlocks::discard(Game& g, const std::vector<u32>& rows) {
    std::vector<entity::Handle> all;
    for (const u32 row : rows)
        if (row >= g.players_.size()) all.push_back(g.ents_.handle(row));
    for (const entity::Handle who : all)  // (whoever goes may take somebody along, and rows move)
        if (const u32 row = g.ents_.resolve(who); row != kNone && row >= g.players_.size()) g.remove_entity(g.ents_.slot[row]);
}

// "serverLevel.setChunkForced(pos.x(), pos.z(), true)" - and they stay forced.
void Game::TestBlocks::force_chunks(Game& g, const Box& own) {
    for (i32 cz = own.z0 >> 4; cz <= own.z1 >> 4; ++cz)
        for (i32 cx = own.x0 >> 4; cx <= own.x1 >> 4; ++cx) g.force_chunk(cx, cz, true);
}

void Game::TestBlocks::put_down(Game& g, BlockPos block, const TestBlockData& d, const worldgen::LooseTemplate& structure) {
    Structures::Settings settings;
    settings.rotation = rotation_of(d);
    settings.ignore_entities = d.ignore_entities;
    settings.known_shape = true;
    worldgen::LegacyRandom random(static_cast<i64>(g.random()));  // level.getRandom()
    Structures::place(g, structure, start_corner(block, d), settings, random,
                      kUpdateClients | kUpdateKnownShape | kUpdateSuppressDrops | kUpdateSkipContainer | kUpdateSkipOnPlace);
}

bool Game::TestBlocks::place_structure(Game& g, BlockPos block) {
    TestBlockData d;
    if (!at(g, block, d)) return false;
    const TestInstance* const test = test_of(d);
    const Templates::Ptr structure = test ? g.shared_.templates().get(test->structure) : nullptr;
    const Box room = test_box(block, d);
    if (!structure || blocks_in(room) > kAtOnce) return false;
    force_chunks(g, structure_box(block, d));
    clear_space(
        g, room);  // (removeEntities, which comes behind this, finds nobody: whoever was in the same box went with its blocks)
    put_down(g, block, d, *structure);
    return true;
}

// ---------------------------------------------------------------------------- the test blocks in it

// BlockBasedTestInstance.findTestBlocks goes through every block of the structure; each of these has a block entity, and there
// are few of those.
std::vector<BlockPos> Game::TestBlocks::blocks_of(Game& g, const Box& b, u32 turn, Mode mode) {
    std::vector<BlockPos> out;
    for (i32 cz = b.z0 >> 4; cz <= b.z1 >> 4; ++cz)
        for (i32 cx = b.x0 >> 4; cx <= b.x1 >> 4; ++cx) {
            const world::Chunk* const c = g.world_.find(cx, cz);
            if (!c) continue;
            for (u32 i = 0; i < c->block_entity_count; ++i) {
                const world::BlockEntityRef& r = c->block_entities[i];
                const BlockPos p{cx * 16 + (r.xz >> 4), r.y, cz * 16 + (r.xz & 15)};
                if (r.type != gen::block_entity_type::kTestBlock || !b.contains(p.x, p.y, p.z)) continue;
                const world::BlockInfo& info = world::block_info_of(g.world_.block(p.x, p.y, p.z));
                if (info.kind == block_kind::kTestBlock &&
                    g.world_.block(p.x, p.y, p.z) - info.first_state == static_cast<i32>(mode))
                    out.push_back(p);
            }
        }
    // "forEveryBlockInStructure": by the place in the template - z, y, x -, each turned then to where it stands (absolutePos).
    const auto place = [&](BlockPos p) {
        const i32 dx = p.x - b.x0, dz = p.z - b.z0, wx = b.x1 - b.x0, wz = b.z1 - b.z0;
        i32 x = dx, z = dz;
        if (turn == worldgen::kClockwise90) x = dz, z = wx - dx;
        if (turn == worldgen::kClockwise180) x = wx - dx, z = wz - dz;
        if (turn == worldgen::kCounterclockwise90) x = wz - dz, z = dx;
        return std::tuple(z, p.y, x);
    };
    std::ranges::sort(out, {}, place);
    return out;
}
bool Game::TestBlocks::triggered(Game& g, BlockPos p) {
    const world::BlockEntityRef* const ref = g.world_.block_entity(p.x, p.y, p.z);
    return ref && !(ref->data & kOpaqueBlockEntity) && (g.gadgets_[ref->data].value & kTestTriggered) != 0;
}
std::string Game::TestBlocks::message_of(Game& g, BlockPos p) {
    base::ByteBuf bytes;
    nbt::Doc doc;
    return nbt::to_utf8(str_or(g.game_master_entries(p, bytes, doc), "message", ""));
}

// ---------------------------------------------------------------------------- what its screen asks for

void Game::TestBlocks::reset(Game& g, BlockPos block, const Say& say) {
    remove_barriers(g, block);
    clear_errors(g, block);
    TestBlockData d;
    if (!at(g, block, d)) return;
    if (const i64 blocks = blocks_in(test_box(block, d)); test_of(d) && blocks > kAtOnce)
        say(red(Text::literal("That room is larger than this server empties at once: " + std::to_string(kAtOnce) + " blocks")));
    // (A room of no size at all is the two blocks the block itself is one of: then it is gone, and has said so all the same.)
    if (place_structure(g, block))
        say(std::move(Text::translatable("test_instance_block.reset_success").arg(name_of(d)).color(text::Color::kGreen)));
    d.status = kTestCleared, d.error.clear();  // Data.withStatus
    set(g, block, d);
}

bool Game::TestBlocks::save(Game& g, BlockPos block, const Say& say) {
    TestBlockData d;
    if (!at(g, block, d)) return false;
    // The structure of its test, or - of a test there is not - the test's own name.
    const TestInstance* const test = test_of(d);
    const std::string name = test ? test->structure : d.test;
    if (name.empty()) {
        say(at_block("test_instance_block.error.unable_to_save", block));
        return false;
    }
    // (What comes of it nobody is told: "StructureBlockEntity.saveStructure(...)", and its answer is dropped.)
    const Structures::Area area{structure_pos(block, d), {d.size[0], d.size[1], d.size[2]}, d.ignore_entities, true};
    if (Templates::Ptr made = Structures::make(g, name, area, "")) Structures::to_disk(g, name, std::move(made), kNone);
    return true;
}

// export: "structureManager.testTemplates() == null" on every server but one that was started to run tests and nothing else.
void Game::TestBlocks::export_test(Game& g, BlockPos block, const Say& say) {
    if (save(g, block, say)) say(red(Text::literal("Test structure exporting is disabled")));
}

// runTest: whatever runs is stopped, and its test runs, for the server. (Its structure is set down first, which its run does once
// more: here the run alone does it.)
void Game::TestBlocks::run(Game& g, BlockPos block, const Say& say) {
    TestBlockData d;
    if (!at(g, block, d)) return;
    const TestInstance* const test = test_of(d);
    if (!test) return say(at_block("test_instance_block.error.no_test", block));
    if (!g.shared_.templates().get(test->structure) || !walkable(test_box(block, d)))
        return say(at_block("test_instance_block.error.no_test_structure", block));
    clear_errors(g, block);
    TestRunner::stop(g);
    g.shared_.tests().forget_failed();
    say(Text::translatable("test_instance_block.starting").arg(test->id));
    PlannedTest plan;
    plan.test = test, plan.rotation = d.rotation & 3, plan.dimension = static_cast<u8>(g.dimension_);
    plan.stands = true, plan.at = block;
    if (!TestRunner::start(g, g.console_source(), {plan}, 8)) say(red(Text::literal("Another run of tests has just begun")));
}

}  // namespace server
