// SPDX-License-Identifier: GPL-3.0-or-later
// /place: PlaceCommand (26.3) - a feature, a jigsaw, a structure, a template, where somebody wants it.
//
// The first three are world generation's, and it is what places them: in a copy of the nine chunks about a chunk, out of which
// every block it set is set in the world (Game::live_run_whole, server/blocks/trees.cpp) - with what follows from a block that is
// set where somebody lives, and with whatever came with it: what is in a chest, who lives in a house. A structure goes chunk by
// chunk, as it does where it generates and as this command has it in vanilla; a jigsaw's piece, which vanilla places in one go,
// does so too. A template is placed block by block in the world itself (server/structures.cpp).
//
// What is not there: a feature that is written out in the line (its codec is a data pack's), and the templates of a data pack or
// of the world's own `generated/`: a name is one of the jar's.
#include <algorithm>

#include "server/commands/land.hpp"
#include "server/live_features.hpp"
#include "server/structures.hpp"
#include "text/text.hpp"
#include "worldgen/place.hpp"
#include "worldgen/structure.hpp"

namespace server {

using cmd::Invocation;
using proto::BlockPos;
using text::Text;

namespace {

Text tr(std::string_view key) { return Text::translatable(key); }
Text told(Text what, BlockPos at) { return std::move(what).arg(at.x).arg(at.y).arg(at.z); }

// The name in the default namespace, without that; nothing of another namespace, in which there is nothing.
std::string_view own_name(std::string_view id) { return id.starts_with("minecraft:") ? id.substr(10) : std::string_view(); }

// ChunkPos.rangeClosed: x by x, and so z by z.
template <class F>
void each_chunk(i32 x0, i32 z0, i32 x1, i32 z1, F&& f) {
    for (i32 cz = z0 >> 4; cz <= z1 >> 4; ++cz)
        for (i32 cx = x0 >> 4; cx <= x1 >> 4; ++cx) f(cx, cz);
}

}  // namespace

// "BlockPosArgument.getLoadedBlockPos(c, "pos")", or "BlockPos.containing(c.getSource().getPosition())".
bool Game::Land::placed_at(Invocation& in, std::string_view name, BlockPos& at) {
    if (in.value(name)) return loaded_block(in, name, at);
    at = source_block(in);
    // (`execute positioned` takes any three numbers: beyond where blocks may be no chunk is there. The height is as it is said,
    // for the answer - to where what lies about it is an int still -, and near for whoever places: `near_world`.)
    constexpr i32 kFarthest = 30'000'000, kHighest = 2'000'000'000;
    if (at.x < -kFarthest || at.x >= kFarthest || at.z < -kFarthest || at.z >= kFarthest)
        return in.fail(tr("argument.pos.unloaded"));
    at.y = std::clamp(at.y, -kHighest, kHighest);
    return true;
}

// The place for what looks for ground from there: SpikeFeature, BlockBlobFeature go down through the air a block at a time, and
// from two thousand million blocks up a dimension stood still for seconds. So far above the world all is air, and a way down as
// good as any other begins at any height of it; so far below nothing is placed.
BlockPos Game::Land::near_world(const Game& g, BlockPos at) {
    constexpr i32 kAbout = 512;
    at.y = std::clamp(at.y, g.world_.min_y() - kAbout, g.world_.max_y() + kAbout);
    return at;
}

i32 Game::Land::place_feature(Invocation& in) {
    Game& g = in.game;
    BlockPos at;
    if (!placed_at(in, "pos", at)) return 0;
    const cmd::Value& feature = *in.value("feature");
    // checkLoaded: the nine chunks about it.
    if (!chunks_there(g, at.x - 16, at.z - 16, at.x + 16, at.z + 16)) return in.fail(tr("argument.pos.unloaded"));
    const BlockPos from = near_world(g, at);
    const bool placed = g.live_run_whole(from, nullptr, [&](LiveWork& with) {
        worldgen::Decorator decorator(with.region, with.work);
        return decorator.place_feature(static_cast<u32>(feature.integer), with.random, {from.x, from.y, from.z});
    });
    if (!placed) return in.fail(tr("commands.place.feature.failed"));
    in.success(told(tr("commands.place.feature.success").arg(feature.text), at));
    return 1;
}

i32 Game::Land::place_jigsaw(Invocation& in) {
    Game& g = in.game;
    const std::string& name = in.value("pool")->text;
    const u32 pool = worldgen::find_pool(own_name(name));
    if (pool == ~0u) return in.fail(tr("commands.place.jigsaw.invalid").arg(name));
    BlockPos at;
    if (!placed_at(in, "position", at)) return 0;
    if (!chunks_there(g, at.x, at.z, at.x, at.z)) return in.fail(tr("argument.pos.unloaded"));
    const BlockPos about = near_world(g, at);
    const worldgen::Pos to{about.x, about.y, about.z};
    std::vector<worldgen::JigsawPart> parts;
    if (!worldgen::jigsaw_parts(g.place_world(), pool, in.string("target"), in.integer("max_depth"), to, parts))
        return in.fail(tr("commands.place.jigsaw.failed"));
    for (const worldgen::JigsawPart& part : parts)
        each_chunk(part.box.x0, part.box.z0, part.box.x1, part.box.z1, [&](i32 cx, i32 cz) {
            g.live_run_whole({cx * 16, about.y, cz * 16}, nullptr, [&](LiveWork& with) {
                worldgen::place_jigsaw_part(with.region, with.work, with.random, part, to);
                return true;
            });
        });
    in.success(told(tr("commands.place.jigsaw.success"), at));
    return 1;
}

i32 Game::Land::place_structure(Invocation& in) {
    Game& g = in.game;
    const std::string& name = in.value("structure")->text;
    const u32 structure = worldgen::find_structure(own_name(name));
    if (structure == ~0u) return in.fail(tr("commands.place.structure.invalid").arg(name));
    BlockPos at;
    if (!placed_at(in, "pos", at)) return 0;
    worldgen::OwnStart start;
    if (!worldgen::start_anywhere(g.place_world(), structure, at.x >> 4, at.z >> 4, start))
        return in.fail(tr("commands.place.structure.failed"));
    // checkLoaded: every chunk its box lies in.
    const worldgen::Box& box = start.box;
    if (!chunks_there(g, box.x0, box.z0, box.x1, box.z1)) return in.fail(tr("argument.pos.unloaded"));
    LiveNotes notes;
    each_chunk(box.x0, box.z0, box.x1, box.z1, [&](i32 cx, i32 cz) {
        g.live_run_whole({cx * 16, at.y, cz * 16}, &notes, [&](LiveWork& with) {
            worldgen::place_start(with.region, with.work, with.random, start.start);
            return true;
        });
    });
    in.success(told(tr("commands.place.structure.success").arg(name), at));
    return 1;
}

i32 Game::Land::place_template(Invocation& in) {
    Game& g = in.game;
    const std::string& name = in.value("template")->text;
    BlockPos at;
    if (!placed_at(in, "pos", at)) return 0;
    const u32 id = worldgen::find_template(own_name(name));
    if (id == ~0u) return in.fail(tr("commands.place.template.invalid").arg(name));
    worldgen::LooseTemplate made;
    worldgen::take_template(id, made);
    // "checkLoaded(level, ChunkPos.containing(pos), ChunkPos.containing(pos.offset(structureTemplate.getSize())))": as if it were
    // not turned.
    if (!chunks_there(g, at.x, at.z, at.x + made.size.x, at.z + made.size.z)) return in.fail(tr("argument.pos.unloaded"));
    Structures::Settings settings;
    if (const cmd::Value* v = in.value("rotation")) settings.rotation = static_cast<u32>(v->integer);
    if (const cmd::Value* v = in.value("mirror")) settings.mirror = static_cast<u32>(v->integer);
    const bool strict = in.has("strict");
    settings.known_shape = strict;
    const i32 seed = in.integer("seed", 0);
    settings.integrity = static_cast<float>(in.number("integrity", 1.0));
    worldgen::LegacyRandom rot = Structures::random_of(seed), loot = Structures::random_of(seed);
    if (settings.integrity < 1.0f) settings.random = &rot;
    const u32 flags =
        kUpdateClients | (strict ? kUpdateKnownShape | kUpdateSuppressDrops | kUpdateSkipContainer | kUpdateSkipOnPlace : 0u);
    if (!Structures::place(g, made, at, settings, loot, flags)) return in.fail(tr("commands.place.template.failed"));
    in.success(told(tr("commands.place.template.success").arg(name), at));
    return 1;
}

}  // namespace server
