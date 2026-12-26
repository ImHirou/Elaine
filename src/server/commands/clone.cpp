// SPDX-License-Identifier: GPL-3.0-or-later
// /clone: CloneCommands (26.3), step for step.
//
// The blocks of a box are read, with what their block entities hold and with what stands where each is going; of a `move` they
// make room for air; then all of them are set - whole blocks first, then those with a block entity, then the rest, each list z by
// y by x -, a barrier in the place of each before the first is; then every block entity is filled, the neighbours of every block
// are told, and the scheduled ticks of the box come along.
//
// The box and the place it goes to may be in two dimensions, which are two games (docs/conventions/dimensions.md): each step is a
// function that works on one of them, and `Land::in_game` has it done by the game whose blocks it is about. What goes over is
// states, tags and ticks: no game reads another's world.
#include <algorithm>
#include <vector>

#include "server/commands/land.hpp"
#include "text/text.hpp"
#include "world/ticks.hpp"
#include "worldgen/feature.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using cmd::Invocation;
using proto::BlockPos;
using text::Text;
using world::BlockState;

namespace {

Text tr(std::string_view key) { return Text::translatable(key); }

struct Box {  // BoundingBox: both ends are in it
    i32 lo[3], hi[3];

    static Box between(BlockPos a, BlockPos b) {  // fromCorners
        return {{std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)},
                {std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)}};
    }
    i64 blocks() const { return (i64{hi[0]} - lo[0] + 1) * (i64{hi[1]} - lo[1] + 1) * (i64{hi[2]} - lo[2] + 1); }
    bool intersects(const Box& o) const {
        for (u32 a = 0; a < 3; ++a)
            if (hi[a] < o.lo[a] || lo[a] > o.hi[a]) return false;
        return true;
    }
};

// CloneCommands.CloneBlockInfo: where a block is, what it is, what stands where it goes (`previous`) - and of one with a block
// entity the tag of that: Clones::tags[tag .. tag + tag_len), nothing of one nobody here knows the tag of.
struct Clone {
    BlockPos from;
    BlockState state = 0, previous = 0;
    bool entity = false;
    u32 tag = 0, tag_len = 0;
};
struct Clones {
    // solidList, blockEntitiesList, otherBlocksList, one behind the other: the order they are set in.
    std::vector<Clone> all;
    usize entities = 0, others = 0;  // where the second begins, and the third
    std::vector<u8> tags;
    std::vector<BlockPos> clear;  // clearBlocksList
    std::vector<world::LevelTicks::Copied> ticks;
};

}  // namespace

// The first loop, as far as it reads what is cloned: in the game it comes from.
struct CloneFilter {
    enum : u8 { kAll, kMasked, kFiltered } what = kAll;
    const cmd::BlockArg* filter = nullptr;
};

i32 Game::Land::clone(Invocation& in) {
    Game& g = in.game;
    // DimensionArgument.getDimension, or the source's level.
    const auto dimension = [&](std::string_view name, u32& out) {
        out = in.source.dimension;
        const cmd::Value* named = in.value(name);
        if (!named) return true;
        out = in.game.there_.named(named->text);
        if (out != kDimensionCount) return true;
        in.fail(tr("argument.dimension.invalid").arg(named->text));
        return false;
    };
    const auto unreachable = [&](u32 where) {
        return in.fail(Text::literal("The blocks of " + std::string(kDimensions[where].name) + " cannot be reached now"));
    };
    // "beginPos.apply(c), endPos.apply(c), destinationPos.apply(c)": each of a dimension, and of a chunk that is there.
    u32 from = 0, to = 0;
    const BlockPos begin = block_named(in, "begin"), end = block_named(in, "end"), at = block_named(in, "destination");
    const char* wrong = nullptr;
    if (!dimension("sourceDimension", from)) return 0;
    if (!in_game(g, from, [&](Game& there) {
            wrong = not_loaded(there, begin);
            if (!wrong) wrong = not_loaded(there, end);
        }))
        return unreachable(from);
    if (wrong) return in.fail(tr(wrong));
    if (!dimension("targetDimension", to)) return 0;
    if (!in_game(g, to, [&](Game& there) { wrong = not_loaded(there, at); })) return unreachable(to);
    if (wrong) return in.fail(tr(wrong));

    const bool strict = in.has("strict"), move = in.has("move");
    CloneFilter filter;
    if (in.has("masked")) filter.what = CloneFilter::kMasked;
    if (const cmd::Value* named = in.value("filter")) filter = {CloneFilter::kFiltered, &named->block};

    const Box source = Box::between(begin, end);
    const BlockPos far{at.x + (source.hi[0] - source.lo[0]), at.y + (source.hi[1] - source.lo[1]),
                       at.z + (source.hi[2] - source.lo[2])};
    const Box target = Box::between(at, far);
    // Mode.canOverlap: force and move may.
    if (!move && !in.has("force") && from == to && target.intersects(source)) return in.fail(tr("commands.clone.overlap"));
    const i64 area = source.blocks();
    if (area > g.max_block_modifications_)
        return in.fail(tr("commands.clone.toobig").arg(g.max_block_modifications_).arg_long(area));
    // hasChunksAt of the one and of the other. (Of two corners in the wrong order vanilla looks at no chunk at all, and waits for
    // each it then comes to: here that is as if they were in the right one.) "y1 < getMinY() || y0 > getMaxY()": never of these.
    bool there_from = false, there_to = false;
    if (!in_game(g, from,
                 [&](Game& there) { there_from = chunks_there(there, source.lo[0], source.lo[2], source.hi[0], source.hi[2]); }))
        return unreachable(from);
    if (!in_game(g, to,
                 [&](Game& there) { there_to = chunks_there(there, target.lo[0], target.lo[2], target.hi[0], target.hi[2]); }))
        return unreachable(to);
    if (!there_from || !there_to) return in.fail(tr("argument.pos.unloaded"));

    const i32 dx = target.lo[0] - source.lo[0], dy = target.lo[1] - source.lo[1], dz = target.lo[2] - source.lo[2];
    const auto moved = [&](BlockPos p) { return BlockPos{p.x + dx, p.y + dy, p.z + dz}; };
    // (From here on a game that is another's may be gone at every step - it stops, or stands -, and what it was to do is not
    // done: so nothing is taken away before its clone stands.)
    Clones clones;
    const bool read = in_game(g, from, [&](Game& there) {
        open_chunks(there, source.lo[0], source.lo[2], source.hi[0], source.hi[2]);
        std::vector<Clone> entities, others;
        std::vector<BlockPos> first;  // clearBlocksList.addFirst: from the last to the first
        base::ByteBuf saved;
        for (i32 z = source.lo[2]; z <= source.hi[2]; ++z)
            for (i32 y = source.lo[1]; y <= source.hi[1]; ++y)
                for (i32 x = source.lo[0]; x <= source.hi[0]; ++x) {
                    const BlockPos p{x, y, z};
                    Clone c;
                    c.from = p;
                    c.state = there.world_.block(x, y, z);
                    if (filter.what == CloneFilter::kMasked && world::is_air(c.state)) continue;  // FILTER_AIR
                    if (filter.what == CloneFilter::kFiltered && !matches(there, *filter.filter, p, c.state)) continue;
                    if (there.world_.block_entity(x, y, z)) {
                        c.entity = true;
                        saved.clear();
                        if (there.save_block_entity(x, y, z, saved) == Saved::kOk) {
                            c.tag = static_cast<u32>(clones.tags.size());
                            c.tag_len = static_cast<u32>(saved.len);
                            clones.tags.insert(clones.tags.end(), saved.data, saved.data + saved.len);
                        }
                        entities.push_back(c);
                        clones.clear.push_back(p);
                    } else if (worldgen::in_state_set(worldgen::ft::kSetSolidRender, c.state) ||
                               worldgen::in_state_set(worldgen::ft::kSetCollisionFull, c.state)) {
                        clones.all.push_back(c);
                        clones.clear.push_back(p);
                    } else {
                        others.push_back(c);
                        first.push_back(p);
                    }
                }
        clones.entities = clones.all.size();
        clones.all.insert(clones.all.end(), entities.begin(), entities.end());
        clones.others = clones.all.size();
        clones.all.insert(clones.all.end(), others.begin(), others.end());
        clones.clear.insert(clones.clear.begin(), first.rbegin(), first.rend());
    });
    if (!read) return unreachable(from);
    const bool seen = in_game(g, to, [&](Game& there) {
        open_chunks(there, target.lo[0], target.lo[2], target.hi[0], target.hi[2]);
        for (Clone& c : clones.all) {
            const BlockPos p = moved(c.from);
            c.previous = there.world_.block(p.x, p.y, p.z);
        }
    });
    if (!seen) return unreachable(to);

    // 2, and 2 | 816 of `strict`; a barrier with 2 | 816 whatever it is.
    constexpr u32 kQuiet = kUpdateKnownShape | kUpdateSuppressDrops | kUpdateSkipContainer | kUpdateSkipOnPlace;
    const u32 flags = kUpdateClients | (strict ? kQuiet : 0u);
    const BlockState barrier = static_cast<BlockState>(proto::gen::block::kBarrier);
    const auto make_room = [&] {
        return in_game(g, from, [&](Game& there) {
            for (const BlockPos& p : clones.clear) there.set_block(p, barrier, flags | kQuiet);
            for (const BlockPos& p : clones.clear) there.set_block(p, world::kAir, strict ? flags : kUpdateAll);
        });
    };
    // Vanilla makes room first. Within one dimension that shows - the two may overlap -, between two it does not, and is done
    // last.
    if (move && from == to) make_room();
    i32 count = 0;
    const bool set = in_game(g, to, [&](Game& there) {
        for (usize i = clones.all.size(); i-- > 0;) there.set_block(moved(clones.all[i].from), barrier, flags | kQuiet);
        for (const Clone& c : clones.all) count += there.set_block(moved(c.from), c.state, flags);
        for (usize i = clones.entities; i < clones.others; ++i) {
            const Clone& c = clones.all[i];
            const BlockPos p = moved(c.from);
            there.fill_clone(p, c.state, {clones.tags.data() + c.tag, c.tag_len});
            there.set_block(p, c.state, flags);
        }
        if (strict) return;
        for (usize i = clones.all.size(); i-- > 0;)
            there.update_neighbours_on_block_set(moved(clones.all[i].from), clones.all[i].previous);
    });
    if (!set) return unreachable(to);
    if (move && from != to && !make_room()) return unreachable(from);  // (they stand in both)
    // LevelTicks.copyAreaFrom - of what is scheduled by now, whatever the above has added.
    in_game(g, from, [&](Game& there) { there.world_.copy_ticks(source.lo, source.hi, clones.ticks); });
    if (!clones.ticks.empty()) in_game(g, to, [&](Game& there) { there.world_.paste_ticks(clones.ticks, dx, dy, dz); });

    if (count == 0) return in.fail(tr("commands.clone.failed"));
    in.success(tr("commands.clone.success").arg(count));
    return count;
}

// "newBlockEntity.loadCustomOnly(tag); setComponents(components); setChanged()": the block entity that was made with the block at
// `at` is as the one the tag is of. One that is kept as its tag, for nobody here knows what it is, is kept so there too.
void Game::fill_clone(BlockPos at, BlockState state, std::span<const u8> tag) {
    const world::BlockInfo& info = world::block_info_of(state);
    if (world_.block(at.x, at.y, at.z) != state || !(world::flags_of(state) & world::state::kBlockEntity)) return;
    const world::BlockEntityRef* ref = world_.block_entity(at.x, at.y, at.z);
    nbt::Doc doc;
    const bool read = !tag.empty() && doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted) == nbt::Error::kNone;
    if (!ref) {
        // (MovingPistonBlock.newBlockEntity is null: what is on its way is so by its piston's doing, and the clone of it is not.)
        if (info.kind == proto::gen::block_kind::kMovingPiston || info.block_entity >= proto::gen::block_entity_type::kCount)
            return;
        base::ByteBuf placed;  // (its tag names its place)
        if (read) {
            nbt::Writer w(placed);
            w.root(nbt::kCompound);
            for (const nbt::Tag e : doc.root().entries())
                if (e.name() != "x" && e.name() != "y" && e.name() != "z") w.put_raw(e.name(), e.type, e.bytes());
            w.put_int("x", at.x);
            w.put_int("y", at.y);
            w.put_int("z", at.z);
            w.end_compound();
        }
        world_.add_block_entity(at.x, at.y, at.z, info.block_entity, keep_opaque({placed.data, placed.len}));
        world_.mark_dirty(at.x, at.z);
        return;
    }
    if (read) {
        bool changed = false;
        std::string why;
        load_block_entity(at, doc.root(), true, changed, why);
    }
    container_changed(at);
}

}  // namespace server
