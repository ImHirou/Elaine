// SPDX-License-Identifier: GPL-3.0-or-later
// /fillbiome: FillBiomeCommand (26.4), ChunkAccess.fillBiomes, ChunkMap.resendBiomesForChunks.
//
// A biome is a block's. The chunks the box lies in have theirs set anew - those within it to the biome that was asked for, if the
// filter lets them, the others to what they are -, and whoever has been sent one is told its biomes: a client then draws its
// grass and its water anew. What goes by a biome here goes by the chunk's own, and by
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

// What of it goes into one packet: no client takes more than two megabytes in one. (Vanilla sends all in one: under the limit it
// begins with that is a tenth of this. What somebody makes of the limit with a rule is told in several.)
constexpr usize kMostAPacket = 1u << 20;
// How many lists of chunks are framed each as one packet, for whoever has just those.
constexpr usize kListsAsOne = 8;

}  // namespace

i32 Game::Land::fillbiome(Invocation& in) {
    Game& g = in.game;
    BlockPos a, b;
    if (!loaded_block(in, "from", a) || !loaded_block(in, "to", b)) return 0;
    const u16 to_fill = static_cast<u16>(in.value("biome")->integer);
    const cmd::Value* const named = in.value("filter");
    const std::vector<u64> filter = named ? biomes_named(*named) : std::vector<u64>((world::biome_count() + 63) / 64, ~u64{0});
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
            // makeResolver: "if (region.isInside(blockX, blockY, blockZ) && filter.test(currentBiome)) { if
            // (!currentBiome.is(toFill)) count.increment(); return toFill; }", and what it was otherwise.
            const auto filled = [&](i32 x, i32 y, i32 z, u16 now) {
                return x >= lo.x && x <= hi.x && y >= lo.y && y <= hi.y && z >= lo.z && z <= hi.z &&
                       (filter[now >> 6] >> (now & 63) & 1);
            };
            i32 changed = 0;
            const i32 x0 = std::max(lo.x, cx * 16), x1 = std::min(hi.x, cx * 16 + 15);
            const i32 z0 = std::max(lo.z, cz * 16), z1 = std::min(hi.z, cz * 16 + 15);
            const i32 y0 = std::max(lo.y, g.world_.min_y()), y1 = std::min(hi.y, g.world_.max_y());
            for (i32 y = y0; y <= y1; ++y)
                for (i32 z = z0; z <= z1; ++z)
                    for (i32 x = x0; x <= x1; ++x) {
                        const u32 up = static_cast<u32>(y - g.world_.min_y());
                        const u16 now =
                            c.biome_at(up >> 4, (up & 15) << 8 | (static_cast<u32>(z) & 15) << 4 | (static_cast<u32>(x) & 15));
                        changed += now != to_fill && filled(x, y, z, now);
                    }
            if (changed == 0) continue;  // (one that has them all is not told, and not written)
            count += changed;
            g.world_.refill_biomes(c, y0, y1, [&](i32 x, i32 y, i32 z, u16 now) { return filled(x, y, z, now) ? to_fill : now; });
            g.look_at_new_chunk(c);  // (is it cold somewhere now?)
            g.spawn_categories_ |= natural_categories(c);
            chunks.push_back(&c);
        }
    if (count == 0) return in.fail(tr("commands.fillbiome.no_changes"));
    g.resend_biomes(chunks);
    in.success(tr("commands.fillbiome.success.count").arg(count).arg(lo.x).arg(lo.y).arg(lo.z).arg(hi.x).arg(hi.y).arg(hi.z));
    return count;
}

// ChunkMap.resendBiomesForChunks: to each player those of the chunks it has been sent, in one packet. Those who have the same of
// them - nearly always everybody who has any - are sent the same bytes, framed once. Of so many lists that differ (a crowd that
// stands about the edge of a large box) a packet each would be deflated for each player: past the first few every chunk goes by
// itself, framed once for all who have it.
void Game::resend_biomes(const std::vector<world::Chunk*>& chunks) {
    base::ByteBuf bytes;  // the biomes of each
    struct Written {
        i32 x, z;
        usize from, size;
        base::ByteBuf alone;  // framed, by itself
    };
    std::vector<Written> written;
    written.reserve(chunks.size());
    for (const world::Chunk* c : chunks) {
        const usize size = world::biomes_wire_size(*c);
        written.push_back({c->x, c->z, bytes.len, size, {}});
        bytes.commit(world::put_chunk_biomes(bytes.reserve(size), *c));
    }
    std::vector<cb::ChunksBiomes::Chunk> told;
    const auto frame = [&](const std::vector<u32>& which, base::ByteBuf& out) {
        usize size = 0;
        told.clear();
        for (const u32 i : which) {
            const Written& w = written[i];
            if (size + w.size > kMostAPacket && !told.empty()) {
                proto::write_packet(out, s_.compression_threshold, cb::ChunksBiomes{told});
                told.clear();
                size = 0;
            }
            told.push_back({w.x, w.z, {bytes.data + w.from, w.size}});
            size += w.size;
        }
        if (!told.empty()) proto::write_packet(out, s_.compression_threshold, cb::ChunksBiomes{told});
    };
    struct List {
        std::vector<u32> which;
        base::ByteBuf frames;
    };
    std::vector<List> lists;
    lists.reserve(kListsAsOne);
    std::vector<u32> which;
    for (u32 pi = 0; pi < players_.size(); ++pi) {
        if (!senders_[pi].has_view) continue;
        which.clear();
        for (u32 i = 0; i < written.size(); ++i)
            if (chunk_tracked(pi, written[i].x, written[i].z)) which.push_back(i);  // ChunkMap.getPlayers(pos, false)
        if (which.empty()) continue;
        auto same =
            std::find_if(lists.begin(), lists.end(), [&](const List& l) { return l.which == which; });  // (eight at the most)
        if (same == lists.end() && lists.size() < kListsAsOne) {
            lists.emplace_back().which = which;
            same = lists.end() - 1;
            frame(which, same->frames);
        }
        if (LIKELY(same != lists.end())) {
            out(pi).append(same->frames.data, same->frames.len);
            continue;
        }
        for (const u32 i : which) {
            base::ByteBuf& alone = written[i].alone;
            if (alone.len == 0) frame({i}, alone);
            out(pi).append(alone.data, alone.len);
        }
    }
}

}  // namespace server
