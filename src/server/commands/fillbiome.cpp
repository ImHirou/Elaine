// SPDX-License-Identifier: GPL-3.0-or-later
// /fillbiome: FillBiomeCommand (26.3), LevelChunkSection.fillBiomesFromNoise, ChunkMap.resendBiomesForChunks.
//
// A biome is a cell's of four blocks each way (QuartPos). The chunks the box lies in have all their cells set anew - those within
// it to the biome that was asked for, if the filter lets them, the others to what they are -, and whoever has been sent one is
// told its biomes: a client then draws its grass and its water anew. What goes by a biome here goes by the chunk's own, and by
// the new one from then on; what was found out about the chunk as it came is found out again.
#include <algorithm>
#include <vector>

#include "server/commands/land.hpp"
#include "server/mobs/spawning.hpp"
#include "text/text.hpp"
#include "world/chunk_codec.hpp"

namespace server {

using cmd::Invocation;
using proto::BlockPos;
using text::Text;
namespace cb = proto::cb;

namespace {

Text tr(std::string_view key) { return Text::translatable(key); }

// "QuartPos.toBlock(QuartPos.fromBlock(blockCoord))"
i32 quantize(i32 v) { return v >> 2 << 2; }

// What of it goes into one packet: no client takes more than two megabytes in one. (Vanilla sends all in one: under the limit it
// begins with that is a tenth of this. What somebody makes of the limit with a rule is told in several.)
constexpr usize kMostAPacket = 1u << 20;

}  // namespace

i32 Game::Land::fillbiome(Invocation& in) {
    Game& g = in.game;
    BlockPos a, b;
    if (!loaded_block(in, "from", a) || !loaded_block(in, "to", b)) return 0;
    const u16 to_fill = static_cast<u16>(in.value("biome")->integer);
    u64 filter[2] = {~u64{0}, ~u64{0}};
    if (const cmd::Value* named = in.value("filter")) biomes_named(*named, filter);
    a = {quantize(a.x), quantize(a.y), quantize(a.z)};
    b = {quantize(b.x), quantize(b.y), quantize(b.z)};
    const BlockPos lo{std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)};
    const BlockPos hi{std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)};
    const i64 volume = (i64{hi.x} - lo.x + 1) * (i64{hi.y} - lo.y + 1) * (i64{hi.z} - lo.z + 1);
    if (volume > g.max_block_modifications_)
        return in.fail(tr("commands.fillbiome.toobig").arg(g.max_block_modifications_).arg_long(volume));
    if (!chunks_there(g, lo.x, lo.z, hi.x, hi.z)) return in.fail(tr("argument.pos.unloaded"));

    i32 count = 0;
    std::vector<world::Chunk*> chunks;
    for (i32 cz = lo.z >> 4; cz <= hi.z >> 4; ++cz)
        for (i32 cx = lo.x >> 4; cx <= hi.x >> 4; ++cx) {
            world::Chunk& c = *g.world_.find(cx, cz);
            // makeResolver: "region.isInside(blockX, blockY, blockZ) && filter.test(currentBiome)"
            const auto becomes = [&](i32 qx, i32 qy, i32 qz, u16 now) {
                const i32 x = qx * 4, y = qy * 4, z = qz * 4;
                if (x < lo.x || x > hi.x || y < lo.y || y > hi.y || z < lo.z || z > hi.z || !(filter[now >> 6] >> (now & 63) & 1))
                    return now;
                return to_fill;
            };
            i32 changed = 0;
            const i32 x0 = std::max(lo.x >> 2, cx * 4), x1 = std::min(hi.x >> 2, cx * 4 + 3);
            const i32 z0 = std::max(lo.z >> 2, cz * 4), z1 = std::min(hi.z >> 2, cz * 4 + 3);
            for (i32 qy = lo.y >> 2; qy <= hi.y >> 2; ++qy)
                for (i32 qz = z0; qz <= z1; ++qz)
                    for (i32 qx = x0; qx <= x1; ++qx) {
                        const u16 now = g.noise_biome_at(qx * 4, qy * 4, qz * 4);
                        changed += now != to_fill && becomes(qx, qy, qz, now) == to_fill;
                    }
            if (changed == 0) continue;  // (one that has them all is not told, and not written)
            count += changed;
            g.world_.refill_biomes(c, becomes);
            g.look_at_new_chunk(c);  // (is it cold somewhere now?)
            g.spawn_categories_ |= natural_categories(c);
            chunks.push_back(&c);
        }
    if (count == 0) return in.fail(tr("commands.fillbiome.no_changes"));
    g.resend_biomes(chunks);
    in.success(tr("commands.fillbiome.success.count").arg(count).arg(lo.x).arg(lo.y).arg(lo.z).arg(hi.x).arg(hi.y).arg(hi.z));
    return count;
}

// ChunkMap.resendBiomesForChunks: to each player those of the chunks it has been sent, in one packet.
void Game::resend_biomes(const std::vector<world::Chunk*>& chunks) {
    struct Written {
        i32 x, z;
        usize from, size;
    };
    std::vector<Written> written;
    base::ByteBuf bytes;  // (each chunk's once, whoever is sent it)
    for (const world::Chunk* c : chunks) {
        const usize size = world::biomes_wire_size(*c);
        written.push_back({c->x, c->z, bytes.len, size});
        bytes.commit(world::put_chunk_biomes(bytes.reserve(size), *c));
    }
    std::vector<cb::ChunksBiomes::Chunk> told;
    for (u32 pi = 0; pi < players_.size(); ++pi) {
        if (!senders_[pi].has_view) continue;
        told.clear();
        usize size = 0;
        for (const Written& w : written) {
            if (!chunk_tracked(pi, w.x, w.z)) continue;  // ChunkMap.getPlayers(pos, false)
            if (size + w.size > kMostAPacket) {
                send(pi, cb::ChunksBiomes{told});
                told.clear();
                size = 0;
            }
            told.push_back({w.x, w.z, {bytes.data + w.from, w.size}});
            size += w.size;
        }
        if (!told.empty()) send(pi, cb::ChunksBiomes{told});
    }
}

}  // namespace server
