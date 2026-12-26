// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/structures.hpp"

#include <algorithm>

#include "base/clock.hpp"
#include "nbt/nbt.hpp"
#include "worldgen/java_hash.hpp"
#include "worldgen/shape.hpp"

namespace server {

using proto::BlockPos;
using world::BlockState;
using worldgen::LooseTemplate;
namespace gen = proto::gen;

worldgen::LegacyRandom Game::Structures::random_of(i64 seed) {
    // "seed == 0L ? RandomSource.create(Util.getMillis()) : RandomSource.create(seed)"
    return worldgen::LegacyRandom(seed != 0 ? seed : static_cast<i64>(base::now_ns() / base::kNsPerMs));
}

// "blockEntity.loadWithComponents(TagValueInput.create(reporter, registryAccess, blockInfo.nbt))".
void Game::Structures::load_block_entity(Game& g, BlockPos at, const LooseTemplate::Tag& tag, i64 seed) {
    nbt::Doc doc;
    if (doc.parse(tag.bytes, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return;
    base::ByteBuf seeded;
    if (tag.draws && doc.root().get("LootTable")) {  // "blockInfo.nbt.putLong("LootTableSeed", random.nextLong())"
        nbt::Writer w(seeded);
        w.root(nbt::kCompound);
        for (const nbt::Tag e : doc.root().entries())
            if (e.name() != "LootTableSeed") w.put_raw(e.name(), e.type, e.bytes());
        w.put_long("LootTableSeed", seed);
        w.end_compound();
        if (doc.parse({seeded.data, seeded.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return;
    }
    bool changed = false;
    std::string why;
    g.load_block_entity(at, doc.root(), true, changed, why);
    if (changed) g.world_.block_changed(at.x, at.y, at.z);
}

bool Game::Structures::place(Game& g, const LooseTemplate& t, BlockPos at, const Settings& s, worldgen::LegacyRandom& loot,
                             u32 flags) {
    if (t.palettes.empty()) return false;
    const i32 palettes = static_cast<i32>(t.palettes.size());
    // StructurePlaceSettings.getRandomPalette: by the settings' source, or one made of the template's place.
    const i32 pick = s.random ? s.random->next_int(palettes)
                              : worldgen::LegacyRandom(worldgen::position_seed(at.x, at.y, at.z)).next_int(palettes);
    const std::vector<LooseTemplate::Block>& palette = t.palettes[static_cast<usize>(pick)];
    if ((palette.empty() && (s.ignore_entities || t.entities.empty())) || t.size.x < 1 || t.size.y < 1 || t.size.z < 1)
        return false;

    // processBlockInfos: every block through the processors, before one is set.
    std::vector<LooseTemplate::Block> blocks;
    blocks.reserve(palette.size());
    const worldgen::Pos pivot{0, 0, 0};
    for (const LooseTemplate::Block& made : palette) {
        const worldgen::Pos local = worldgen::transform(made.at, s.mirror, s.rotation, pivot);
        const worldgen::Pos to{at.x + local.x, at.y + local.y, at.z + local.z};
        if (s.random && s.random->next_float() > s.integrity) continue;  // BlockRotProcessor.processBlock
        blocks.push_back({to, made.state, made.tag});
    }
    // Every chunk it reaches into is there and open to changes. (In vanilla each is waited for as a block of it is set: what is
    // asked ahead of all this are those between its corner and the far end of its size, as if it were not turned.)
    if (!blocks.empty()) {
        i32 x0 = blocks[0].at.x, x1 = x0, z0 = blocks[0].at.z, z1 = z0;
        for (const LooseTemplate::Block& b : blocks) {
            x0 = std::min(x0, b.at.x), x1 = std::max(x1, b.at.x);
            z0 = std::min(z0, b.at.z), z1 = std::max(z1, b.at.z);
        }
        for (i32 cz = (z0 - 1) >> 4; cz <= (z1 + 1) >> 4; ++cz)
            for (i32 cx = (x0 - 1) >> 4; cx <= (x1 + 1) >> 4; ++cx) g.world_.ticking(cx, cz);
    }

    const auto block = [&](const worldgen::Pos& p) { return g.world_.block(p.x, p.y, p.z); };
    const auto pos = [](const worldgen::Pos& p) { return BlockPos{p.x, p.y, p.z}; };
    const auto source = [](world::FluidState f) { return world::fluid_source(f); };  // FluidState.isSource
    std::vector<worldgen::Pos> to_fill;
    worldgen::JavaHashSet locked;  // (asked whether it holds a place, and no more)
    std::vector<const LooseTemplate::Block*> placed;
    placed.reserve(blocks.size());
    worldgen::ShapeBox box{0, 0, 0, 0, 0, 0};
    for (const LooseTemplate::Block& b : blocks) {
        const world::FluidState before = world::fluid_of(block(b.at));
        const BlockState state = worldgen::turned_state(b.state, s.mirror, s.rotation);
        // A block with a tag takes the place of a barrier: whatever block entity was there is gone.
        if (b.tag >= 0)
            g.set_block(pos(b.at), static_cast<BlockState>(gen::block::kBarrier),
                        kUpdateUnseen | kUpdateKnownShape | kUpdateSuppressDrops | kUpdateSkipContainer | kUpdateSkipOnPlace);
        if (!g.set_block(pos(b.at), state, flags)) continue;
        const worldgen::Pos& p = b.at;
        if (placed.empty()) {
            box = {p.x, p.y, p.z, p.x, p.y, p.z};
        } else {
            box.x0 = std::min(box.x0, p.x), box.x1 = std::max(box.x1, p.x);
            box.y0 = std::min(box.y0, p.y), box.y1 = std::max(box.y1, p.y);
            box.z0 = std::min(box.z0, p.z), box.z1 = std::max(box.z1, p.z);
        }
        placed.push_back(&b);
        if (b.tag >= 0 && g.world_.block_entity(p.x, p.y, p.z)) {
            const LooseTemplate::Tag& tag = t.tags[static_cast<usize>(b.tag)];
            load_block_entity(g, pos(p), tag, tag.draws ? loot.next_long() : 0);
        }
        // Water stays in what is put into it (LiquidSettings.APPLY_WATERLOGGING).
        if (source(world::fluid_of(state))) {
            locked.add(p.x, p.y, p.z);
        } else if (worldgen::in_state_set(worldgen::ft::kSetLiquidContainer, state)) {
            g.place_liquid(pos(p), state, before);
            if (!source(before)) to_fill.push_back(p);
        }
    }
    // What took no water takes it from a source above or beside it that the template did not bring.
    constexpr u32 kFrom[5] = {world::kUp, world::kNorth, world::kEast, world::kSouth, world::kWest};
    for (bool filled = true; filled && !to_fill.empty();) {
        filled = false;
        for (usize i = 0; i < to_fill.size();) {
            const worldgen::Pos p = to_fill[i];
            world::FluidState held = world::fluid_of(block(p));
            for (u32 d = 0; d < 5 && !source(held); ++d) {
                const worldgen::Pos n{p.x + world::kStepX[kFrom[d]], p.y + world::kStepY[kFrom[d]],
                                      p.z + world::kStepZ[kFrom[d]]};
                if (const world::FluidState beside = world::fluid_of(block(n)); source(beside) && !locked.contains(n.x, n.y, n.z))
                    held = beside;
            }
            if (const BlockState state = block(p);
                source(held) && worldgen::in_state_set(worldgen::ft::kSetLiquidContainer, state)) {
                g.place_liquid(pos(p), state, held);
                filled = true;
                to_fill.erase(to_fill.begin() + static_cast<std::ptrdiff_t>(i));
                continue;
            }
            ++i;
        }
    }

    if (!placed.empty() && !s.known_shape) {
        // updateShapeAtEdge: every face between a block of the template and one that is not - the one inside is asked its shape,
        // then the one outside.
        std::vector<u64> bits((box.cells() + 63) / 64, 0);
        worldgen::ShapeBits shape{bits, box};
        for (const LooseTemplate::Block* b : placed) shape.fill(b->at.x, b->at.y, b->at.z);
        worldgen::for_all_faces(shape, [&](i32 x, i32 y, i32 z, u32 dir) {
            const BlockPos in{x, y, z}, out{x + world::kStepX[dir], y + world::kStepY[dir], z + world::kStepZ[dir]};
            const BlockState state = g.world_.block(in.x, in.y, in.z), beside = g.world_.block(out.x, out.y, out.z);
            const BlockState made = g.update_shape(state, in, dir, out, beside);
            if (made != state) g.set_block(in, made, flags & ~kUpdateNeighbors);
            const BlockState made_beside = g.update_shape(beside, out, world::opposite(dir), in, made);
            if (made_beside != beside) g.set_block(out, made_beside, flags & ~kUpdateNeighbors);
        });
    }
    for (const LooseTemplate::Block* b : placed) {
        if (!s.known_shape) {
            const BlockState state = block(b->at);
            const BlockState made = g.update_from_neighbour_shapes(state, pos(b->at));
            if (made != state) g.set_block(pos(b->at), made, (flags & ~kUpdateNeighbors) | kUpdateKnownShape);
            g.update_neighbors_at(pos(b->at), world::block_of(made));
        }
        if (b->tag >= 0 && g.world_.block_entity(b->at.x, b->at.y, b->at.z)) g.container_changed(pos(b->at));  // setChanged
    }

    if (s.ignore_entities) return true;
    // placeEntities: each made of its tag, turned with the template. (finalizeEntities is not asked for: what the tag says.)
    for (const LooseTemplate::Entity& e : t.entities) {
        base::ByteBuf tag;
        worldgen::Pos in{0, 0, 0};
        double stands[3];
        worldgen::template_entity_tag(e, {at.x, at.y, at.z}, s.mirror, s.rotation, pivot, tag, in, stands);
        nbt::Doc doc;
        if (doc.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) continue;
        if (g.make_generated_entity(doc.root())) continue;
        // (What no structure of the jar's has, and somebody's own may: an item, a boat.)
        const nbt::Tag id = doc.root().get("id");
        const u32 type = id.type == nbt::kString ? world::find_entity_type(nbt::to_utf8(id.str())) : world::kNoId;
        std::string why;
        if (type != world::kNoId && world::summonable(type))
            g.summon_with_riders(type, stands[0], stands[1], stands[2], doc.root(), why);
    }
    return true;
}

}  // namespace server
