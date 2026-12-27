// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/structures.hpp"

#include <algorithm>
#include <cmath>
#include <optional>

#include "base/clock.hpp"
#include "base/log.hpp"
#include "nbt/snbt.hpp"
#include "server/commands/data_access.hpp"
#include "server/commands/land.hpp"
#include "server/live_features.hpp"
#include "server/save/tag_values.hpp"
#include "text/text.hpp"
#include "worldgen/java_hash.hpp"
#include "worldgen/place.hpp"
#include "worldgen/shape.hpp"

namespace server {

using proto::BlockPos;
using world::BlockState;
using worldgen::LooseTemplate;
using worldgen::Pos;
namespace gen = proto::gen;
namespace entity_type = proto::gen::entity_type;

worldgen::LegacyRandom Game::Structures::random_of(i64 seed) {
    // "seed == 0L ? RandomSource.create(Util.getMillis()) : RandomSource.create(seed)"
    return worldgen::LegacyRandom(seed != 0 ? seed : static_cast<i64>(base::now_ns() / base::kNsPerMs));
}

namespace {

// Where a block may be at all (Level.isInValidBounds asks a chunk more of each side; nobody gets there).
bool in_the_world(i32 x, i32 z) { return x >= -30'000'000 && x < 30'000'000 && z >= -30'000'000 && z < 30'000'000; }

// The chunks some places are in, each once.
class ChunksOf {
  public:
    void add(i32 x, i32 z) {
        const u64 key = static_cast<u64>(static_cast<u32>(x >> 4)) << 32 | static_cast<u32>(z >> 4);
        if (LIKELY(!all_.empty() && (key == last_[0] || key == last_[1]))) return;
        last_[1] = last_[0], last_[0] = key;
        all_.push_back(key);
    }
    template <class F>
    void each(F&& fn) {
        std::ranges::sort(all_);
        all_.erase(std::ranges::unique(all_).begin(), all_.end());
        for (const u64 key : all_) fn(static_cast<i32>(key >> 32), static_cast<i32>(key));
    }

  private:
    std::vector<u64> all_;
    u64 last_[2] = {~0ull, ~0ull};
};

// "blockEntity instanceof RandomizableContainer": RandomizableContainerBlockEntity's classes, and DecoratedPotBlockEntity.
bool draws_loot(u32 type) {
    namespace of = gen::block_entity_type;
    return type == of::kChest || type == of::kTrappedChest || type == of::kBarrel || type == of::kDispenser ||
           type == of::kDropper || type == of::kHopper || type == of::kShulkerBox || type == of::kCrafter ||
           type == of::kDecoratedPot;
}

bool vertical(u32 dir) { return dir == world::kUp || dir == world::kDown; }
// Rotation.rotate(Direction)
u32 turned_direction(u32 dir, u32 rotation) {
    static constexpr u8 kClockwise[6] = {world::kDown, world::kUp, world::kEast, world::kWest, world::kNorth, world::kSouth};
    for (; rotation != 0 && !vertical(dir); --rotation) dir = kClockwise[dir];
    return dir;
}

}  // namespace

// ---------------------------------------------------------------------------- into the world

// "blockEntity.loadWithComponents(TagValueInput.create(reporter, registryAccess, blockInfo.nbt))".
void Game::Structures::load_block_entity(Game& g, BlockPos at, std::span<const u8> tag, i64 seed) {
    nbt::Doc doc;
    if (doc.parse(tag, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return;
    base::ByteBuf seeded;
    if (seed != 0 && doc.root().get("LootTable")) {  // "blockInfo.nbt.putLong("LootTableSeed", random.nextLong())"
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
    const Pos pivot{0, 0, 0};
    for (const LooseTemplate::Block& made : palette) {
        const Pos local = worldgen::transform(made.at, s.mirror, s.rotation, pivot);
        const Pos to{java_add(at.x, local.x), java_add(at.y, local.y), java_add(at.z, local.z)};
        if (s.random && s.random->next_float() > s.integrity) continue;  // BlockRotProcessor.processBlock
        if (in_the_world(to.x, to.z)) blocks.push_back({to, made.state, made.tag});
    }
    // Every chunk it reaches into is there and open to changes, and so is one beside it where a block of it is told of its
    // neighbour. (In vanilla each is waited for as a block of it is set.)
    if (s.bring) {
        ChunksOf chunks;
        for (const LooseTemplate::Block& b : blocks) {
            const i32 x = b.at.x, z = b.at.z;
            chunks.add(x, z);
            if ((x & 15) == 0 || (x & 15) == 15) chunks.add((x & 15) == 0 ? x - 1 : x + 1, z);
            if ((z & 15) == 0 || (z & 15) == 15) chunks.add(x, (z & 15) == 0 ? z - 1 : z + 1);
        }
        bool brought = false;
        chunks.each([&](i32 cx, i32 cz) {
            const world::Chunk* c = g.world_.find(cx, cz);
            if (LIKELY(c && c->ticking)) return;
            brought = true;  // (it, or one of those about it)
            g.world_.ticking(cx, cz);
        });
        if (UNLIKELY(brought)) g.pump_chunks(0);  // (what they hold of the game's is made before anything takes its place)
    } else {
        std::erase_if(blocks, [&](const LooseTemplate::Block& b) {
            const world::Chunk* c = g.world_.find(b.at.x >> 4, b.at.z >> 4);
            return !c || !c->ticking;
        });
    }

    const auto block = [&](const Pos& p) { return g.world_.block(p.x, p.y, p.z); };
    const auto pos = [](const Pos& p) { return BlockPos{p.x, p.y, p.z}; };
    const auto source = [](world::FluidState f) { return world::fluid_source(f); };  // FluidState.isSource
    std::vector<Pos> to_fill;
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
        const Pos& p = b.at;
        if (placed.empty()) {
            box = {p.x, p.y, p.z, p.x, p.y, p.z};
        } else {
            box.x0 = std::min(box.x0, p.x), box.x1 = std::max(box.x1, p.x);
            box.y0 = std::min(box.y0, p.y), box.y1 = std::max(box.y1, p.y);
            box.z0 = std::min(box.z0, p.z), box.z1 = std::max(box.z1, p.z);
        }
        placed.push_back(&b);
        if (b.tag >= 0 && g.world_.block_entity(p.x, p.y, p.z)) {
            const i64 seed = draws_loot(world::block_info_of(state).block_entity) ? loot.next_long() : 0;
            load_block_entity(g, pos(p), t.tags[static_cast<usize>(b.tag)], seed);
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
    // (Those that take it go out of the list as it is gone through, the others keep their order: vanilla takes each out by
    // itself, and for a structure of slabs in the sea stands still over that. And however large one is, this comes to an end.)
    u64 looked = 0;
    for (bool filled = true; filled && looked < (u64{1} << 26);) {
        filled = false;
        looked += to_fill.size();
        usize kept = 0;
        for (usize i = 0; i < to_fill.size(); ++i) {
            const Pos p = to_fill[i];
            world::FluidState held = world::fluid_of(block(p));
            for (u32 d = 0; d < 5 && !source(held); ++d) {
                const Pos n{p.x + world::kStepX[kFrom[d]], p.y + world::kStepY[kFrom[d]], p.z + world::kStepZ[kFrom[d]]};
                if (const world::FluidState beside = world::fluid_of(block(n)); source(beside) && !locked.contains(n.x, n.y, n.z))
                    held = beside;
            }
            if (const BlockState state = block(p);
                source(held) && worldgen::in_state_set(worldgen::ft::kSetLiquidContainer, state)) {
                g.place_liquid(pos(p), state, held);
                filled = true;
            } else {
                to_fill[kept++] = p;
            }
        }
        to_fill.resize(kept);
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

    if (!s.ignore_entities)
        for (const LooseTemplate::Entity& e : t.entities) place_entity(g, e, at, s);
    return true;
}

// placeEntities, one of them: made of its tag, turned with the template. (finalizeEntities is not asked for: what the tag says.)
void Game::Structures::place_entity(Game& g, const LooseTemplate::Entity& e, BlockPos at, const Settings& s) {
    base::ByteBuf tag;
    Pos in{0, 0, 0};
    double stands[3];
    if (!worldgen::template_entity_tag(e, {at.x, at.y, at.z}, s.mirror, s.rotation, {0, 0, 0}, tag, in, stands)) return;
    const i32 x = proto::floor_int(stands[0]), y = proto::floor_int(stands[1]), z = proto::floor_int(stands[2]);
    if (!in_spawnable_bounds(x, y, z)) return;
    if (!g.world_.find(x >> 4, z >> 4)) {  // (one beside the blocks)
        if (!s.bring) return;
        g.world_.load(x >> 4, z >> 4);
        g.pump_chunks(0);
    }
    nbt::Doc doc;
    if (doc.parse({tag.data, tag.len}, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone) return;
    if (u32 slot = kNone; g.make_generated_entity(doc.root(), &slot)) {
        const u32 row = slot != kNone ? g.ents_.by_slot(slot) : kNone;
        if (row == kNone) return;
        if (entity::hangs(g.ents_.type[row])) return turn_hung(g, slot, s.rotation, s.mirror, stands);
        // "entity.snapTo(pos.x, pos.y, pos.z, yRot, entity.getXRot())" sets the angle that comes of its turns as it is - 420, say
        // -, where what is loaded from a tag is brought into a circle. (Who asks `/data` for it sees that.)
        double turned[2] = {};
        if (doubles_of(doc.root().get("Rotation"), turned) && std::isfinite(turned[0]))
            g.ents_.yaw[row] = static_cast<float>(turned[0]);
        return;
    }
    // (What no structure of the jar's has, and somebody's own may: an item, a boat.)
    const u32 type = entity_type_of(doc.root().get("id"));
    std::string why;
    if (type != world::kNoId && world::summonable(type) && g.can_spawn(type))
        g.summon(type, stands[0], stands[1], stands[2], doc.root(), why, 0.0f, true);
}

// What hangs is turned by the way it faces and not by its angle (HangingEntity.rotate, mirror), and it is put where the template
// has it, which is the block that holds the middle of its box ("entity.snapTo(pos.x, pos.y, pos.z, yRot, entity.getXRot())":
// BlockAttachedEntity.setPos, "this.pos = BlockPos.containing(x, y, z)"). Of a painting two blocks wide or high that is the block
// beside its own, where it faces the one way or the other: vanilla's paintings wander so, and these with them.
void Game::Structures::turn_hung(Game& g, u32 slot, u32 rotation, u32 mirror, const double at[3]) {
    const u32 row = g.ents_.by_slot(slot);
    u32 dir = g.ents_.hung_dir(row);
    const auto yaw_of = [](u32 d) { return vertical(d) ? 0.0f : static_cast<float>(hanging::quarter(d) * 90); };
    // HangingEntity.rotate: "setDirection(direction)", which turns it; then its angle once more, by the same.
    const auto rotate = [&](u32 by) {
        static constexpr float kMore[4] = {0.0f, 270.0f, 180.0f,
                                           90.0f};  // of a quarter: the other way about than Entity.rotate has it
        dir = turned_direction(dir, by);
        const float now = yaw_of(dir);
        return (now >= 180.0f ? now - 360.0f : now) + kMore[by];  // Mth.wrapDegrees
    };
    float yaw = rotate(rotation);
    // Mirror.getRotation: half a turn of what faces the way it mirrors
    const bool x_axis = dir == world::kWest || dir == world::kEast, z_axis = dir == world::kNorth || dir == world::kSouth;
    const bool half = (mirror == worldgen::kMirrorLeftRight && z_axis) || (mirror == worldgen::kMirrorFrontBack && x_axis);
    const float mirrored = rotate(half ? worldgen::kClockwise180 : worldgen::kRotationNone);
    yaw += mirrored - yaw_of(dir);
    g.face(slot, dir);
    g.set_hung_pos(slot, {proto::floor_int(at[0]), proto::floor_int(at[1]), proto::floor_int(at[2])});
    if (entity::is_frame(g.ents_.type[row])) g.ents_.yaw[row] = yaw;  // (Painting.snapTo: "this.setPos(x, y, z)", and no angle)
    g.tracker_.created_as_it_is(row);
}

// ---------------------------------------------------------------------------- out of the world

bool Game::Structures::fill(Game& g, const Area& of, LooseTemplate& out) {
    out = {};
    out.size = {of.size[0], of.size[1], of.size[2]};
    // (Each side ahead of the three together, which a stranger's are more than sixty-four bits of.)
    if (std::ranges::any_of(of.size, [](i32 v) { return v < 1 || v > template_limits::kSide; })) return false;
    const BlockPos lo = of.at;
    const BlockPos hi{java_add(lo.x, of.size[0] - 1), java_add(lo.y, of.size[1] - 1), java_add(lo.z, of.size[2] - 1)};
    const i64 cells = i64{of.size[0]} * of.size[1] * of.size[2];
    if (cells > static_cast<i64>(template_limits::kBlocks) || !in_the_world(lo.x, lo.z) || !in_the_world(hi.x, hi.z))
        return false;
    bool brought = false;
    for (i32 cz = lo.z >> 4; cz <= hi.z >> 4; ++cz)
        for (i32 cx = lo.x >> 4; cx <= hi.x >> 4; ++cx)
            if (!g.world_.find(cx, cz)) g.world_.load(cx, cz), brought = true;
    if (UNLIKELY(brought)) g.pump_chunks(0);

    // "level.findBlocksIn(minCorner, maxCorner).filterState(state -> !ignoreBlocks.contains(state.getBlock()))": above the world
    // and below it all is air. Read in the order a template keeps its blocks in.
    usize weighs = 0;
    const auto carry = [&](nbt::Tag tag) {  // "blockEntity.saveWithId(output)": what it saves with its place, but for that
        base::ByteBuf bytes;
        nbt::Writer w(bytes);
        w.root(nbt::kCompound);
        for (const nbt::Tag e : tag.entries())
            if (const std::string_view name = e.name(); name != "x" && name != "y" && name != "z")
                w.put_raw(name, e.type, e.bytes());
        w.end_compound();
        weighs += bytes.len;
        out.tags.push_back({bytes.data, bytes.data + bytes.len});
    };
    const u32 nothing = world::block_of(static_cast<BlockState>(gen::block::kStructureVoid)), air = world::block_of(world::kAir);
    std::vector<LooseTemplate::Block>& blocks = out.palettes.emplace_back();
    blocks.reserve(static_cast<usize>(cells));
    for (i32 y = lo.y; y <= hi.y; ++y) {
        for (i32 x = lo.x; x <= hi.x; ++x) {
            for (i32 z = lo.z; z <= hi.z; ++z) {
                const BlockState state = g.world_.block(x, y, z);
                if (const u32 is = world::block_of(state); is == nothing || (is == air && of.no_air)) continue;
                i32 tag = -1;
                if (UNLIKELY(world::flags_of(state) & world::state::kBlockEntity) && g.world_.block_entity(x, y, z)) {
                    DataWhole saved;
                    text::Text why;
                    tag = static_cast<i32>(out.tags.size());
                    DataTarget there;
                    there.kind = DataTarget::kBlock, there.pos = {x, y, z};
                    if (DataAccess::whole(g, there, saved, why))
                        carry(saved.root);
                    else  // (nobody knows what it holds: a new one of its kind)
                        out.tags.push_back({nbt::kCompound, nbt::kEnd});
                    if (weighs > template_limits::kBytes) return false;
                }
                blocks.push_back({{x - lo.x, y - lo.y, z - lo.z}, state, tag});
            }
        }
    }
    order_blocks(blocks);
    if (of.ignore_entities) return true;

    // fillEntityList: everybody but players in "AABB.encapsulatingFullBlocks(minCorner, maxCorner)", section by section
    // (EntitySectionStorage.forEachAccessibleNonEmptySection: by x, then as SectionPos.asLong counts), and in each as they came
    // (here by their numbers, of which one is given again when nobody has it any more).
    const world::Aabb box{{static_cast<double>(lo.x), static_cast<double>(lo.y), static_cast<double>(lo.z)},
                          {static_cast<double>(hi.x) + 1.0, static_cast<double>(hi.y) + 1.0, static_cast<double>(hi.z) + 1.0}};
    std::vector<u32> rows;
    g.entities_in(box, rows);
    std::erase_if(rows, [&](u32 row) { return row < g.players_.size(); });
    const auto section = [&](u32 row) {
        const auto of_block = [](double v) { return proto::floor_int(v) >> 4; };
        return std::tuple(of_block(g.ents_.x[row]), static_cast<u32>(of_block(g.ents_.z[row])) & 0x3FFFFF,
                          static_cast<u32>(of_block(g.ents_.y[row])) & 0xFFFFF, g.ents_.slot[row]);
    };
    std::ranges::sort(rows, {}, section);
    for (const u32 row : rows) {
        if (out.entities.size() == template_limits::kEntities) return false;
        LooseTemplate::Entity e;
        e.x = g.ents_.x[row] - static_cast<double>(lo.x), e.y = g.ents_.y[row] - static_cast<double>(lo.y);
        e.z = g.ents_.z[row] - static_cast<double>(lo.z);
        e.block = {proto::floor_int(e.x), proto::floor_int(e.y), proto::floor_int(e.z)};
        const u32 type = g.ents_.type[row];
        if (type == entity_type::kPainting) {  // "painting.getPos().subtract(minCorner)"
            const BlockPos hung = g.hung_[g.hung_of_slot_[g.ents_.slot[row]]].pos;
            e.block = {hung.x - lo.x, hung.y - lo.y, hung.z - lo.z};
        }
        // Entity.save: nothing of who rides ("if (this.isPassenger()) return false") - it is in its vehicle's tag -, nor of a
        // type that is never saved (getEncodeId is null).
        base::ByteBuf bytes;
        nbt::Writer w(bytes);
        w.root(nbt::kCompound);
        if (g.vehicle_of(row) == kNone && type != entity_type::kLeashKnot && type != entity_type::kLightningBolt &&
            type != entity_type::kFishingBobber) {
            w.put_string("id", world::entity_type_name(type));
            g.write_saved(row, w, 0);
        }
        w.end_compound();
        weighs += bytes.len;
        if (weighs > template_limits::kBytes) return false;
        e.tag.assign(bytes.data, bytes.data + bytes.len);
        out.entities.push_back(std::move(e));
        // "if (e instanceof EnderDragon enderDragon) for (EnderDragonPart subEntity : enderDragon.getSubEntities())": its parts
        // stand behind it, wherever they are, and save nothing.
        if (UNLIKELY(type == entity_type::kEnderDragon))
            for (const auto& part : g.dragon_of(row).body.part) {
                LooseTemplate::Entity p;
                p.x = part[0] - static_cast<double>(lo.x), p.y = part[1] - static_cast<double>(lo.y);
                p.z = part[2] - static_cast<double>(lo.z);
                p.block = {proto::floor_int(p.x), proto::floor_int(p.y), proto::floor_int(p.z)};
                p.tag = {nbt::kCompound, nbt::kEnd};
                out.entities.push_back(std::move(p));
            }
    }
    return true;
}

Templates::Ptr Game::Structures::make(Game& g, std::string_view name, const Area& of, std::string_view author) {
    auto made = std::make_shared<LooseTemplate>();
    if (std::ranges::all_of(of.size, [](i32 v) { return v >= 1; })) {
        if (!fill(g, of, *made)) {
            LOG_WARN("The structure %.*s is not saved: it is more than this server keeps in one", static_cast<int>(name.size()),
                     name.data());
            return nullptr;
        }
    } else if (const Templates::Ptr was = g.shared_.templates().get(name)) {
        *made = *was;  // "if (size.getX() >= 1 && ...)": of nothing nothing is taken, and the template stays what it was
    }
    made->author = author;
    return made;
}

void Game::Structures::remember(Game& g, const std::string& name, Templates::Ptr what) {
    if (what && !g.shared_.templates().put(name, std::move(what)))
        LOG_WARN("The structure %s is not remembered: signals have saved more than this server keeps in memory", name.c_str());
}

// ---------------------------------------------------------------------------- to the disk

struct Game::Structures::Writing {
    Game* game;
    std::string name;
    u64 number;
    bool good = false;
    std::string why;
    std::optional<cmd::Source> source;  // who is told
};

void Game::Structures::write_work(base::Task& t) {
    auto& w = *static_cast<Writing*>(t.data);
    w.good = w.game->shared_.templates().save(w.name, w.number, w.why);
}

// "this.player.sendSystemMessage(Component.translatable("structure_block.save_success", actualStructureName))" - wherever the
// player is by now.
void Game::Structures::write_done(base::Task& t) {
    const std::unique_ptr<Writing> w(static_cast<Writing*>(t.data));
    Game& g = *w->game;
    --g.structures_out_;
    if (!w->good) LOG_WARN("Failed to save structure file %s: %s", w->name.c_str(), w->why.c_str());
    if (!w->source) return;
    g.command_message(
        *w->source,
        text::Text::translatable(w->good ? "structure_block.save_success" : "structure_block.save_failure").arg(w->name));
}

void Game::Structures::to_disk(Game& g, const std::string& name, Templates::Ptr what, u32 who) {
    auto* w = new Writing{&g, name, g.shared_.templates().begin_save(name, std::move(what)), false, {}, {}};
    if (who != kNone) w->source = g.source_of(who);
    ++g.structures_out_;
    g.workers_.submit_long({&write_work, &write_done, &g, w, 0, 0, 0, 0}, 8);
    g.workers_.kick();
}

void Game::Structures::finish(Game& g) {
    while (g.structures_out_ != 0) g.workers_.drain();
}

// ---------------------------------------------------------------------------- a jigsaw

bool Game::Structures::jigsaw(Game& g, u32 pool, std::string_view target, i32 levels, BlockPos at, bool keep_jigsaws) {
    const BlockPos about = Land::near_world(g, at);
    const Pos to{about.x, about.y, about.z};
    std::vector<worldgen::JigsawPart> parts;
    if (!worldgen::jigsaw_parts(g.place_world(), pool, target, levels, to, parts)) return false;
    for (const worldgen::JigsawPart& part : parts)
        for (i32 cz = part.box.z0 >> 4; cz <= part.box.z1 >> 4; ++cz)
            for (i32 cx = part.box.x0 >> 4; cx <= part.box.x1 >> 4; ++cx)
                g.live_run_whole({cx * 16, about.y, cz * 16}, nullptr, [&](LiveWork& with) {
                    worldgen::place_jigsaw_part(with.region, with.work, with.random, part, to, keep_jigsaws);
                    return true;
                });
    return true;
}

}  // namespace server
