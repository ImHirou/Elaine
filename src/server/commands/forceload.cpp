// SPDX-License-Identifier: GPL-3.0-or-later
// /forceload: ForceLoadCommand (26.3). What a chunk that is forced has of it is Game::force_chunk's (server/chunks.cpp).
//
// "if (forced && updated) this.getChunk(chunkX, chunkZ)": a chunk that is forced is there when the line is over, so what stands
// behind it - in a function, in a chain of command blocks - may set blocks in it. Vanilla waits for one after the other; here all
// of them are asked for first, and the workers make them side by side.
#include <algorithm>

#include "server/commands/land.hpp"
#include "text/text.hpp"

namespace server {

using cmd::Invocation;
using proto::BlockPos;
using text::Text;

namespace {

constexpr i64 kMaxChunkLimit = 256;  // ForceLoadCommand.MAX_CHUNK_LIMIT

Text tr(std::string_view key) { return Text::translatable(key); }
// ChunkPos.toString
std::string chunk_text(i32 cx, i32 cz) { return "[" + std::to_string(cx) + ", " + std::to_string(cz) + "]"; }
std::string_view level_name(const Invocation& in) { return kDimensions[in.source.dimension].name; }

// changeForceLoad: "commands.forceload.added", "commands.forceload.removed" and the rest of each. `force(x, z)`: false where it
// changes nothing; `there(x, z)`: whoever was forced is waited for.
template <class Force, class There>
i32 change_force_load(Invocation& in, BlockPos from, BlockPos to, std::string_view key, Force&& force, There&& there) {
    const i32 min_x = std::min(from.x, to.x), min_z = std::min(from.z, to.z);
    const i32 max_x = std::max(from.x, to.x), max_z = std::max(from.z, to.z);
    if (min_x < -30000000 || min_z < -30000000 || max_x >= 30000000 || max_z >= 30000000)
        return in.fail(tr("argument.pos.outofworld"));
    const i32 x0 = min_x >> 4, z0 = min_z >> 4, x1 = max_x >> 4, z1 = max_z >> 4;
    const i64 count = (i64{x1} - x0 + 1) * (i64{z1} - z0 + 1);
    if (count > kMaxChunkLimit)
        return in.fail(tr("commands.forceload.toobig").arg(static_cast<i32>(kMaxChunkLimit)).arg_long(count));
    std::vector<std::pair<i32, i32>> changed;
    for (i32 x = x0; x <= x1; ++x)
        for (i32 z = z0; z <= z1; ++z)
            if (force(x, z)) changed.push_back({x, z});
    for (const auto& [x, z] : changed) there(x, z);
    const std::string words(key);
    if (changed.empty()) return in.fail(tr(words + ".failure"));
    // CommandResponseTracker.sendFeedback, of those that were changed.
    in.success(changed.size() == 1
                   ? tr(words + ".single").arg(chunk_text(changed[0].first, changed[0].second)).arg(level_name(in))
                   : tr(words + ".multiple")
                         .arg(static_cast<u32>(changed.size()))
                         .arg(level_name(in))
                         .arg(chunk_text(x0, z0))
                         .arg(chunk_text(x1, z1)));
    return static_cast<i32>(changed.size());
}

}  // namespace

i32 Game::Land::forceload_add(Invocation& in) {
    Game& g = in.game;
    const BlockPos from = block_named(in, "from"), to = in.value("to") ? block_named(in, "to") : from;
    const i32 count = change_force_load(
        in, from, to, "commands.forceload.added", [&](i32 x, i32 z) { return g.force_chunk(x, z, true); },
        [&](i32 x, i32 z) { g.world_.load(x, z); });
    if (count > 0) g.pump_chunks(0);  // (...with what they hold of the game's: the next line may ask what is in a chest there)
    return count;
}

i32 Game::Land::forceload_remove(Invocation& in) {
    Game& g = in.game;
    const BlockPos from = block_named(in, "from"), to = in.value("to") ? block_named(in, "to") : from;
    return change_force_load(
        in, from, to, "commands.forceload.removed", [&](i32 x, i32 z) { return g.force_chunk(x, z, false); }, [](i32, i32) {});
}

i32 Game::Land::forceload_remove_all(Invocation& in) {
    Game& g = in.game;
    const std::vector<i64> all = g.forced_.all();  // (a copy: each goes out of it)
    for (const i64 key : all) g.force_chunk(ForcedChunks::x_of(key), ForcedChunks::z_of(key), false);
    in.success(tr("commands.forceload.removed.all").arg(level_name(in)));
    return 0;
}

i32 Game::Land::forceload_query(Invocation& in) {
    Game& g = in.game;
    if (in.value("pos")) {  // queryForceLoad
        const BlockPos at = block_named(in, "pos");
        const i32 cx = at.x >> 4, cz = at.z >> 4;
        if (!g.forced_.has(cx, cz))
            return in.fail(tr("commands.forceload.query.failure").arg(chunk_text(cx, cz)).arg(level_name(in)));
        in.success(tr("commands.forceload.query.success").arg(chunk_text(cx, cz)).arg(level_name(in)), false);
        return 1;
    }
    const std::vector<i64>& all = g.forced_.all();  // listForceLoad
    if (all.empty()) {
        // ("source.sendFailure(...)", and no exception: what it returns is how many there are.)
        g.command_failure(in.source, tr("commands.forceload.added.none").arg(level_name(in)));
        return 0;
    }
    std::string list;
    for (const i64 key : all) {
        if (!list.empty()) list += ", ";  // "Joiner.on(", ")"
        list += chunk_text(ForcedChunks::x_of(key), ForcedChunks::z_of(key));
    }
    in.success(all.size() == 1
                   ? tr("commands.forceload.list.single").arg(level_name(in)).arg(list)
                   : tr("commands.forceload.list.multiple").arg(static_cast<u32>(all.size())).arg(level_name(in)).arg(list),
               false);
    return static_cast<i32>(all.size());
}

}  // namespace server
