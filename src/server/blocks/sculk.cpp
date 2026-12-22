// SPDX-License-Identifier: GPL-3.0-or-later
// The sculk catalyst: it blooms where something dies near it, takes what that would have left of
// experience, and spreads it from there as sculk - veins first, the block under a vein next, and now and
// then a sensor or a shrieker on top.
//
// From the 26.3 jar, each function names the method it follows:
//   SculkCatalystBlock.tick, SculkCatalystBlockEntity (serverTick, loadAdditional, saveAdditional) and its
//   CatalystListener (handleGameEvent, bloom); GameEventDispatcher.post and
//   EuclideanGameEventListenerRegistry.getPostableListenerPosition (which catalyst hears a death first)
//   SculkSpreader (createLevelSpreader, addCursors, updateCursors) and its ChargeCursor (update, mergeWith,
//   getValidMovementPos, isMovementUnobstructed, its CODEC)
//   SculkBehaviour and its DEFAULT; SculkBlock (attemptUseCharge, canPlaceGrowth, getDecayPenalty,
//   getRandomGrowthState); SculkVeinBlock (attemptUseCharge, attemptPlaceSculk, onDischarged, regrow,
//   hasSubstrateAccess) and its SculkVeinSpreaderConfig; MultifaceSpreader (spreadAll and its three SpreadTypes)
//
// The patches of sculk in a generated world are made by the same spreader with the generator's numbers and
// its random source (worldgen/cave.cpp); this one is the level's (createLevelSpreader), draws from the
// level's random source, and is seen and heard.
//
// A catalyst's block entity is a Gadget (the cursors of one that has any: Game::spreads_); a chunk keeps
// them (server/save/persist.cpp, record kCatalyst), and `/data get` shows them as vanilla saves them.
//
// What is NOT here:
//   * what grows on sculk does nothing: a sensor and a shrieker are of classes that are not ported
//     (vibrations, the warden). They are set as generation sets them, with a block entity that is kept as no tag;
//   * an armor stand that breaks: vanilla has it die, and a catalyst bloom for it (with nothing to spread);
//   * the advancement of a kill beside a catalyst, and every game event but a death.
#include <algorithm>
#include <cmath>

#include "server/game.hpp"
#include "world/shapes.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace props = proto::gen::props;
using world::shapes::flag;
using world::shapes::with_flag;

namespace {

constexpr u32 kLevelEventSculkCharge = 3006;  // LevelEvent.PARTICLES_SCULK_CHARGE: how much of it, and on which faces
constexpr i32 kMaxCharge = 1000;              // SculkSpreader.MAX_CHARGE
constexpr i32 kListenerRadius = 8;            // CatalystListener.getListenerRadius
constexpr i32 kPulseTicks = 8;                // CatalystListener.PULSE_TICKS

// MultifaceBlock (the vein's): down, east, north, south, up, waterlogged, west - a face that is there is `true`.
constexpr u32 kFaceStride[6] = {props::multiface::kDownStride,  props::multiface::kUpStride,   props::multiface::kNorthStride,
                                props::multiface::kSouthStride, props::multiface::kWestStride, props::multiface::kEastStride};
constexpr std::string_view kDirectionNames[6] = {"down", "up", "north", "south", "west", "east"};  // Direction.CODEC

BlockPos step(BlockPos p, u32 dir) { return {p.x + world::kStepX[dir], p.y + world::kStepY[dir], p.z + world::kStepZ[dir]}; }
bool same(BlockPos a, BlockPos b) { return a.x == b.x && a.y == b.y && a.z == b.z; }
i32 manhattan(BlockPos a, BlockPos b) { return std::abs(a.x - b.x) + std::abs(a.y - b.y) + std::abs(a.z - b.z); }

template <usize N>
bool one_of(const unsigned short (&blocks)[N], BlockState state) {  // (block ids, in order)
    return std::binary_search(std::begin(blocks), std::end(blocks), static_cast<unsigned short>(world::block_of(state)));
}
bool is_block(BlockState state, u32 default_state) {
    return world::block_of(state) == world::block_of(static_cast<BlockState>(default_state));
}

}  // namespace

// One catalyst's charges at work: SculkSpreader.createLevelSpreader and the SculkBehaviour of the blocks its
// cursors pass.
struct Game::Sculk {
    Game& g;
    BlockPos origin;  // the catalyst

    static constexpr i32 kGrowthSpawnCost = 10, kNoGrowthRadius = 4, kChargeDecayRate = 10, kAdditionalDecayRate = 5;
    enum : u32 { kDefault, kSculkBlock, kVein };  // SculkBehaviour: of anything, of sculk, of a vein

    BlockState at(BlockPos p) const { return g.state_for_client(p); }
    static bool is_sculk(BlockState s) { return is_block(s, gen::block::kSculk); }
    static bool is_vein(BlockState s) { return is_block(s, gen::block::kSculkVein); }
    static u32 behaviour(BlockState s) { return is_sculk(s) ? kSculkBlock : is_vein(s) ? u32{kVein} : u32{kDefault}; }
    static const BlockInfo& vein() { return world::block_info_of(static_cast<BlockState>(gen::block::kSculkVein)); }
    static bool has_face(BlockState s, u32 dir) { return is_vein(s) && flag(s, vein(), kFaceStride[dir]); }
    static i8 faces_of(BlockState s) {  // MultifaceBlock.availableFaces: none, of what is no such block
        u32 faces = 0;
        for (u32 dir = 0; dir < 6; ++dir) faces |= static_cast<u32>(has_face(s, dir)) << dir;
        return static_cast<i8>(faces);
    }
    void spread_sound(BlockPos p) {
        g.play_sound(gen::sound::kBlockSculkSpread, cb::Sound::kSourceBlocks, p.x + 0.5, p.y + 0.5, p.z + 0.5, 1.0f, 1.0f);
    }

    // ---- MultifaceSpreader, with SculkVeinSpreaderConfig - of a vein that spreads every way, or (`same_space`)
    // only onto another side of its own block.

    // SpreadConfig.canSpreadInto: SculkVeinSpreaderConfig.stateCanBeReplaced, then MultifaceBlock.isValidStateForPlacement.
    bool can_spread_into(BlockPos source, BlockPos p, u32 face) const {
        const BlockState existing = at(p);
        const BlockState against = at(step(p, face));
        if (is_sculk(against) || is_block(against, gen::block::kSculkCatalyst) ||
            world::block_info_of(against).kind == block_kind::kMovingPiston)
            return false;
        // Round a corner, not through the block that makes it.
        if (manhattan(source, p) == 2 && g.face_sturdy_at(step(source, world::opposite(face)), face)) return false;
        if (world::fluid_of(existing) && !world::holds_water_source(existing)) return false;
        if (const u32 kind = world::block_info_of(existing).kind; kind == block_kind::kFire || kind == block_kind::kSoulFire)
            return false;  // #fire
        if (!world::is_replaceable(existing) && !world::is_air(existing) && !is_vein(existing) &&
            !(is_block(existing, gen::block::kWater) && world::holds_water_source(existing)))
            return false;
        return g.multiface_valid(vein(), existing, p, face);
    }
    // spreadFromFaceTowardDirection: onto the same block's other side, onto the block beside, or round the corner.
    bool spread_from_face_toward(BlockState state, BlockPos p, u32 from_face, u32 direction, bool same_space) {
        if ((direction >> 1) == (from_face >> 1)) return false;  // (one axis)
        const bool other_source = !is_vein(state);               // isOtherBlockValidAsSource
        if (!(other_source || (has_face(state, from_face) && !has_face(state, direction)))) return false;
        const u32 types = same_space ? 1 : 3;
        for (u32 type = 0; type < types; ++type) {
            BlockPos to = p;
            u32 face = direction;
            if (type == 1) to = step(p, direction), face = from_face;
            if (type == 2) to = step(step(p, direction), from_face), face = world::opposite(direction);
            if (!can_spread_into(p, to, face)) continue;
            // spreadToFace, SpreadConfig.placeBlock: "level.setBlock(pos, spreadState, 2)"
            return g.set_block(to, g.multiface_with(vein(), at(to), face), kUpdateClients);
        }
        return false;
    }
    // spreadAll: from every face it may spread from, every way. How many took.
    u32 spread_all(BlockState state, BlockPos p, bool same_space) {
        u32 count = 0;
        const bool other_source = !is_vein(state);
        for (u32 face = 0; face < 6; ++face) {
            if (!(other_source || has_face(state, face))) continue;  // SpreadConfig.canSpreadFrom
            for (u32 direction = 0; direction < 6; ++direction)
                count += spread_from_face_toward(state, p, face, direction, same_space);
        }
        return count;
    }

    // ---- SculkBehaviour

    // SculkVeinBlock.onDischarged: the sides that lie on sculk now go, and the vein with its last side.
    void discharged(u32 kind, BlockState state, BlockPos p) {
        if (kind != kVein) return;
        for (u32 dir = 0; dir < 6; ++dir)
            if (has_face(state, dir) && is_sculk(at(step(p, dir)))) state = with_flag(state, vein(), kFaceStride[dir], false);
        if (faces_of(state) == 0)
            state =
                world::fluid_of(at(p)) ? static_cast<BlockState>(gen::block::kWater) : world::kAir;  // "level.getFluidState(pos)"
        g.set_block(p, state);
    }

    // SculkBehaviour.attemptSpreadVein: sculk and a vein spread veins around them; anything else - what a charge
    // stands in that came from nowhere - grows a vein onto its own sides, or again where one was.
    bool attempt_spread_vein(u32 kind, BlockPos p, BlockState state, i8 facings) {
        if (kind != kDefault) return spread_all(state, p, false) > 0;
        if (facings < 0) return spread_all(at(p), p, true) > 0;
        if (facings == 0) return spread_all(state, p, false) > 0;
        if (!(world::is_air(state) || world::holds_water_source(state))) return false;
        // SculkVeinBlock.regrow
        BlockState made = static_cast<BlockState>(gen::block::kSculkVein);
        bool any = false;
        for (u32 dir = 0; dir < 6; ++dir) {
            if (!(facings >> dir & 1) || !g.vine_attaches(step(p, dir), dir)) continue;
            made = with_flag(made, vein(), kFaceStride[dir], true);
            any = true;
        }
        if (!any) return false;
        if (world::fluid_of(state)) made = with_flag(made, vein(), props::multiface::kWaterloggedStride, true);
        g.set_block(p, made);
        return true;
    }

    // SculkBlock.attemptUseCharge: one time in ten the charge is used - near the catalyst, or where nothing
    // may grow, it wears off (the further out the faster); else it may grow a sensor, a shrieker now and then.
    i32 sculk_use_charge(const SculkCursor& cursor) {
        const i32 charge = cursor.charge;
        if (charge == 0 || g.random_int(kChargeDecayRate) != 0) return charge;
        const BlockPos p{cursor.x, cursor.y, cursor.z};
        const double dx = static_cast<double>(p.x) - static_cast<double>(origin.x),
                     dy = static_cast<double>(p.y) - static_cast<double>(origin.y),
                     dz = static_cast<double>(p.z) - static_cast<double>(origin.z);
        const double dist_sqr = dx * dx + dy * dy + dz * dz;
        const bool close = dist_sqr < static_cast<double>(kNoGrowthRadius) * static_cast<double>(kNoGrowthRadius);
        bool can_grow = false;
        if (!close) {
            // canPlaceGrowth: room above, and no more than two of what keeps growth away in the box around.
            const BlockState above = at({p.x, p.y + 1, p.z});
            if (world::is_air(above) || (is_block(above, gen::block::kWater) && world::holds_water_source(above))) {
                u32 inhibitors = 0;
                for (i32 y = p.y; y <= p.y + 2 && inhibitors < 3; ++y)
                    for (i32 z = p.z - 4; z <= p.z + 4 && inhibitors < 3; ++z)
                        for (i32 x = p.x - 4; x <= p.x + 4 && inhibitors < 3; ++x)
                            inhibitors += one_of(gen::sculk::kGrowthInhibitors, at({x, y, z}));
                can_grow = inhibitors <= 2;
            }
        }
        if (close || !can_grow) {
            if (g.random_int(kAdditionalDecayRate) != 0) return charge;
            if (close) return charge - 1;
            // getDecayPenalty
            const float outer = static_cast<float>(std::sqrt(dist_sqr)) - static_cast<float>(kNoGrowthRadius);
            const float outer_squared = outer * outer;
            const i32 reach = 24 - kNoGrowthRadius;  // MAX_GROWTH_RATE_RADIUS
            const float factor = std::min(1.0f, outer_squared / static_cast<float>(reach * reach));
            return charge - std::max(1, static_cast<i32>(static_cast<float>(charge) * factor * 0.5f));
        }
        if (static_cast<i32>(g.random_int(kGrowthSpawnCost)) < charge) {
            const BlockPos above{p.x, p.y + 1, p.z};
            // getRandomGrowthState: a shrieker that summons nothing one time in eleven, else a sensor - wet in water.
            const bool shrieker = g.random_int(11) == 0;
            const bool wet = world::fluid_of(at(above)) != 0;
            const BlockState growth = static_cast<BlockState>(shrieker ? (wet ? gen::sculk::kShriekerWet : gen::sculk::kShrieker)
                                                                       : (wet ? gen::sculk::kSensorWet : gen::sculk::kSensor));
            g.set_block(above, growth);
            // (Its class is not ported: it has the block entity generation gives it, one that is kept as no tag.)
            if (at(above) == growth && !g.world_.block_entity(above.x, above.y, above.z))
                g.world_.add_block_entity(above.x, above.y, above.z, world::block_info_of(growth).block_entity,
                                          g.keep_opaque({}));
            g.play_sound(world::block_info_of(growth).place_sound, cb::Sound::kSourceBlocks, p.x + 0.5, p.y + 0.5, p.z + 0.5,
                         1.0f, 1.0f);
        }
        return std::max(0, charge - kGrowthSpawnCost);
    }
    // SculkVeinBlock.attemptUseCharge, attemptPlaceSculk: what the vein lies on becomes sculk - and that takes
    // one of the charge; else, one time in ten, half of it is lost.
    i32 vein_use_charge(const SculkCursor& cursor) {
        const BlockPos p{cursor.x, cursor.y, cursor.z};
        const BlockState state = at(p);
        u32 ways[6];  // Direction.allShuffled
        for (u32 i = 0; i < 6; ++i) ways[i] = i;
        for (u32 i = 6; i > 1; --i) std::swap(ways[i - 1], ways[g.random_int(i)]);
        for (const u32 support : ways) {
            if (!has_face(state, support)) continue;
            const BlockPos on = step(p, support);
            const BlockState was = at(on);
            if (!one_of(gen::sculk::kReplaceable, was)) continue;
            g.set_block(on, static_cast<BlockState>(gen::block::kSculk));
            // Block.pushEntitiesUp: of what was lower than a whole block (soul sand, mud).
            bool dynamic = false;
            if (const std::span<const world::Box> boxes = world::collision_boxes(was, dynamic);
                !dynamic && boxes.size() == 1 && boxes[0].max[1] < 1.0)
                g.push_entities_up(on, boxes[0].max[1]);
            spread_sound(on);
            spread_all(static_cast<BlockState>(gen::block::kSculk), on, false);
            for (u32 dir = 0; dir < 6; ++dir) {
                if (dir == world::opposite(support)) continue;
                const BlockPos beside = step(on, dir);
                if (const BlockState possible = at(beside); is_vein(possible)) discharged(kVein, possible, beside);
            }
            return cursor.charge - 1;
        }
        return g.random_int(kChargeDecayRate) == 0 ? floor_int(static_cast<double>(static_cast<float>(cursor.charge) * 0.5f))
                                                   : cursor.charge;
    }
    i32 use_charge(u32 kind, const SculkCursor& cursor) {
        switch (kind) {
            case kSculkBlock: return sculk_use_charge(cursor);
            case kVein: return vein_use_charge(cursor);
            default: return cursor.decay_delay > 0 ? cursor.charge : 0;
        }
    }

    // ---- ChargeCursor

    // isMovementUnobstructed: straight on always; across an edge, if one of the two blocks it passes between
    // leaves the way open.
    bool unobstructed(BlockPos from, u32 direction) const {
        return !g.face_sturdy_at(step(from, direction), world::opposite(direction));
    }
    bool movement_unobstructed(BlockPos from, BlockPos to) const {
        if (manhattan(from, to) == 1) return true;
        const i32 dx = to.x - from.x, dy = to.y - from.y, dz = to.z - from.z;
        const u32 x = dx < 0 ? world::kWest : world::kEast, y = dy < 0 ? world::kDown : world::kUp,
                  z = dz < 0 ? world::kNorth : world::kSouth;
        if (dx == 0) return unobstructed(from, y) || unobstructed(from, z);
        if (dy == 0) return unobstructed(from, x) || unobstructed(from, z);
        return unobstructed(from, x) || unobstructed(from, y);
    }
    // getValidMovementPos: a neighbour - not across a corner - of sculk or vein that the charge can get to; the
    // first, in an order that is drawn, of a vein that still lies on something to turn - else the last found.
    bool valid_movement_pos(BlockPos p, BlockPos& out) {
        BlockPos offsets[18];  // NON_CORNER_NEIGHBOURS
        u32 n = 0;
        for (i32 z = -1; z <= 1; ++z)
            for (i32 y = -1; y <= 1; ++y)
                for (i32 x = -1; x <= 1; ++x)
                    if ((x == 0 || y == 0 || z == 0) && !(x == 0 && y == 0 && z == 0)) offsets[n++] = {x, y, z};
        for (u32 i = 18; i > 1; --i) std::swap(offsets[i - 1], offsets[g.random_int(i)]);  // Util.shuffledCopy
        BlockPos found = p;
        for (const BlockPos& offset : offsets) {
            const BlockPos to{p.x + offset.x, p.y + offset.y, p.z + offset.z};
            const BlockState state = at(to);
            if (behaviour(state) == kDefault || !movement_unobstructed(p, to)) continue;
            found = to;
            // SculkVeinBlock.hasSubstrateAccess
            bool access = false;
            for (u32 dir = 0; dir < 6 && !access; ++dir)
                access = has_face(state, dir) && one_of(gen::sculk::kReplaceable, at(step(to, dir)));
            if (access) break;
        }
        if (same(found, p)) return false;
        out = found;
        return true;
    }

    // ChargeCursor.update (spreadVeins: always, of a catalyst's)
    void update(SculkCursor& cursor) {
        BlockPos p{cursor.x, cursor.y, cursor.z};
        // shouldUpdate: it has charge, and stands where blocks tick.
        if (cursor.charge <= 0) return;
        if (const world::Chunk* chunk = g.world_.find(p.x >> 4, p.z >> 4); !chunk || !chunk->block_ticking()) return;
        if (cursor.update_delay > 0) {
            --cursor.update_delay;
            return;
        }
        BlockState state = at(p);
        u32 kind = behaviour(state);
        if (attempt_spread_vein(kind, p, state, cursor.facings)) {
            if (kind != kSculkBlock) {  // canChangeBlockStateOnSpread
                state = at(p);
                kind = behaviour(state);
            }
            spread_sound(p);
        }
        cursor.charge = use_charge(kind, cursor);
        if (cursor.charge <= 0) return discharged(kind, state, p);
        BlockPos to;
        if (valid_movement_pos(p, to)) {
            discharged(kind, state, p);
            cursor.x = to.x, cursor.y = to.y, cursor.z = to.z;
            state = at(to);
        }
        if (behaviour(state) != kDefault) cursor.facings = faces_of(state);
        cursor.decay_delay = kind == kDefault ? static_cast<u8>(std::max(static_cast<i32>(cursor.decay_delay) - 1, 0)) : u8{1};
        cursor.update_delay = 1;  // getSculkSpreadDelay
    }

    // SculkSpreader.updateCursors: every cursor has its turn; one that is spent is gone, with a last puff; the
    // ones that end up in one block become one, while that is no more than a thousand; and what charge stands
    // where is seen - the more of it, the more.
    void update_cursors(std::vector<SculkCursor>& cursors, std::vector<SculkCursor>& processed) {
        processed.clear();
        struct At {
            BlockPos pos;
            i32 charge;     // chargeMap: all the charge that came to stand here
            u32 mergeable;  // mergeableCursors: the cursor of `processed` another one here goes into
        };
        At seen[SculkSpread::kMaxCursors];
        u32 places = 0;
        for (SculkCursor cursor : cursors) {
            // isPosUnreasonable
            if (std::max({std::abs(cursor.x - origin.x), std::abs(cursor.y - origin.y), std::abs(cursor.z - origin.z)}) > 1024)
                continue;
            update(cursor);
            const BlockPos pos{cursor.x, cursor.y, cursor.z};
            if (cursor.charge <= 0) {
                g.level_event(kLevelEventSculkCharge, pos, 0);
                continue;
            }
            At* here = nullptr;
            for (u32 i = 0; i < places && !here; ++i)
                if (same(seen[i].pos, pos)) here = &seen[i];
            if (!here) {
                seen[places++] = {pos, cursor.charge, static_cast<u32>(processed.size())};
                processed.push_back(cursor);
                continue;
            }
            here->charge += cursor.charge;
            SculkCursor& existing = processed[here->mergeable];
            if (cursor.charge + existing.charge <= kMaxCharge) {  // mergeWith
                existing.charge += cursor.charge;
                existing.update_delay = std::min(existing.update_delay, cursor.update_delay);
                continue;
            }
            if (cursor.charge < existing.charge) here->mergeable = static_cast<u32>(processed.size());
            processed.push_back(cursor);
        }
        for (u32 i = 0; i < places; ++i) {
            const i8 faces = processed[seen[i].mergeable].facings;
            if (seen[i].charge <= 0 || faces < 0) continue;
            const i32 particles = static_cast<i32>(std::log1p(static_cast<double>(seen[i].charge)) / 2.299999952316284) + 1;
            g.level_event(kLevelEventSculkCharge, seen[i].pos, (particles << 6) + faces);  // MultifaceBlock.pack
        }
        cursors.swap(processed);
    }
};

// ---------------------------------------------------------------------------- the catalyst

// SculkCatalystBlock.tick: the bloom is over.
void Game::tick_catalyst(BlockState state, BlockPos pos) {
    if (state == props::sculk_catalyst::kFirst)
        set_block(pos, static_cast<BlockState>(state + props::sculk_catalyst::kBloomStride));
}

// LivingEntity.shouldDropExperience: not a baby - but Hoglin.shouldDropExperience: "return true".
bool Game::should_drop_experience(u32 row) const {
    return row < players_.size() || !(can_be_baby(ents_.type[row]) && age_of(row) < 0) || ents_.type[row] == entity_type::kHoglin;
}

// LivingEntity.getExperienceReward: a mob's by its kind; a player's seven points a level, a hundred at most -
// nothing of a spectator (Player.getBaseExperienceReward). No enchantment of the jar changes it.
i32 Game::death_experience(u32 row) {
    if (row >= players_.size()) return experience_reward(row);
    return players_[row].spectator() ? 0 : xp_death_reward(players_[row].xp.level);
}

// LivingEntity.die -> gameEvent(ENTITY_DIE), as far as a catalyst hears it. Of the catalysts within eight
// blocks (block to block) the nearest to where it died (GameEventDispatcher: BY_DISTANCE) handles it:
// CatalystListener.handleGameEvent - what the dead would have left of experience becomes charges half a block
// over where it lay, it leaves none, and the catalyst blooms. True: one did, and the dead leaves no orbs.
bool Game::catalyst_hears_death(u32 row) {
    if (LIKELY(catalysts_.empty())) return false;
    const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
    const BlockPos died{floor_int(x), floor_int(y), floor_int(z)};
    u32 nearest = kNone;
    double nearest_sqr = 0;
    for (const u32 id : catalysts_) {
        const Gadget& c = gadgets_[id];
        const i64 dx = c.x - died.x, dy = c.y - died.y, dz = c.z - died.z;
        if (dx * dx + dy * dy + dz * dz > kListenerRadius * kListenerRadius) continue;
        const double cx = c.x + 0.5 - x, cy = c.y + 0.5 - y, cz = c.z + 0.5 - z;
        const double sqr = cx * cx + cy * cy + cz * cz;
        if (nearest == kNone || sqr < nearest_sqr) nearest = id, nearest_sqr = sqr;
    }
    if (nearest == kNone) return false;
    const i32 experience = death_experience(row);
    if (should_drop_experience(row) && experience > 0)
        add_sculk_cursors(nearest, {floor_int(x), floor_int(y + 0.5), floor_int(z)}, experience);
    // bloom: lit for eight ticks, a pair of souls over it, and heard.
    const BlockPos pos{gadgets_[nearest].x, gadgets_[nearest].y, gadgets_[nearest].z};
    const BlockState lit = static_cast<BlockState>(props::sculk_catalyst::kFirst);
    set_block(pos, lit);
    schedule_tick(pos, lit, kPulseTicks);
    send_particles(gen::particle::kSculkSoul, pos.x + 0.5, pos.y + 1.15, pos.z + 0.5, 2, 0.2, 0.0, 0.2, 0.0);
    play_sound(gen::sound::kBlockSculkCatalystBloom, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 2.0f,
               0.6f + random_float() * 0.4f);
    return true;
}

// SculkSpreader.addCursors: a thousand to a cursor, thirty-two cursors to a catalyst - what is more is lost.
void Game::add_sculk_cursors(u32 gadget, BlockPos at, i32 charge) {
    Gadget& c = gadgets_[gadget];
    if (c.value == 0) {
        spreads_.push_back({gadget, {}});
        spreads_.back().cursors.reserve(SculkSpread::kMaxCursors);
        c.value = static_cast<i32>(spreads_.size());
    }
    std::vector<SculkCursor>& cursors = spreads_[static_cast<u32>(c.value) - 1].cursors;
    while (charge > 0) {
        const i32 of = std::min(charge, kMaxCharge);
        if (cursors.size() < SculkSpread::kMaxCursors) cursors.push_back({at.x, at.y, at.z, of, 0, 1, -1});
        charge -= of;
    }
    world_.mark_dirty(c.x, c.z);
}

// SculkCatalystBlockEntity.serverTick, of the catalysts that have charges out - where blocks tick
// (Level.tickBlockEntities). One whose charges are all spent, or that is gone, leaves the list.
void Game::tick_catalysts() {
    for (usize i = 0; i < spreads_.size();) {
        const u32 gadget = spreads_[i].gadget;
        if (gadget != kNone) {
            const BlockPos origin{gadgets_[gadget].x, gadgets_[gadget].y, gadgets_[gadget].z};
            if (const world::Chunk* chunk = world_.find(origin.x >> 4, origin.z >> 4); chunk && chunk->block_ticking()) {
                // (A block that is set may do anything - take the catalyst away, light another: the cursors are
                // worked on apart from the list, and put back if it is still theirs.)
                std::vector<SculkCursor> cursors = std::move(spreads_[i].cursors);
                Sculk{*this, origin}.update_cursors(cursors, cursor_scratch_);
                if (spreads_[i].gadget == gadget) spreads_[i].cursors = std::move(cursors);
                world_.mark_dirty(origin.x, origin.z);
            }
        }
        if (spreads_[i].gadget != kNone && !spreads_[i].cursors.empty()) {
            ++i;
            continue;
        }
        if (spreads_[i].gadget != kNone) gadgets_[spreads_[i].gadget].value = 0;
        if (i + 1 != spreads_.size()) {
            spreads_[i] = std::move(spreads_.back());
            if (spreads_[i].gadget != kNone) gadgets_[spreads_[i].gadget].value = static_cast<i32>(i + 1);
        }
        spreads_.pop_back();
    }
}

// The catalyst is gone - broken, or out of the world with its chunk: nobody hears for it, and what spread
// from it ends (the entry is taken out by the next tick_catalysts).
void Game::catalyst_freed(u32 gadget) {
    if (const auto it = std::find(catalysts_.begin(), catalysts_.end(), gadget); it != catalysts_.end()) {
        *it = catalysts_.back();
        catalysts_.pop_back();
    }
    if (const i32 entry = gadgets_[gadget].value; entry > 0 && static_cast<usize>(entry) <= spreads_.size()) {
        spreads_[static_cast<u32>(entry) - 1].gadget = kNone;
        spreads_[static_cast<u32>(entry) - 1].cursors.clear();
    }
}

// ---------------------------------------------------------------------------- kept

// A chunk's record of a catalyst (server/save/persist.cpp, kCatalyst), behind its kept tag: the cursors.
void Game::write_sculk_cursors(const Gadget& g, base::ByteBuf& out) const {
    static const std::vector<SculkCursor> kNoCursors;
    const std::vector<SculkCursor>& cursors = g.value > 0 ? spreads_[static_cast<u32>(g.value) - 1].cursors : kNoCursors;
    u8* p = out.reserve(1 + cursors.size() * 20);
    p = put_u8(p, static_cast<u8>(cursors.size()));
    for (const SculkCursor& c : cursors) {
        p = put_be32(p, static_cast<u32>(c.x));
        p = put_be32(p, static_cast<u32>(c.y));
        p = put_be32(p, static_cast<u32>(c.z));
        p = put_be16(p, static_cast<u16>(c.charge));
        p = put_u8(p, c.decay_delay);
        p = put_be32(p, static_cast<u32>(c.update_delay));
        p = put_u8(p, static_cast<u8>(c.facings));
    }
    out.commit(p);
}

// SculkSpreader.save: "cursors", each as ChargeCursor.CODEC writes it - its place, and what of the rest is not
// what a new one has.
void Game::save_sculk_cursors(const Gadget& g, nbt::Writer& w) const {
    static const std::vector<SculkCursor> kNoCursors;
    const std::vector<SculkCursor>& cursors = g.value > 0 ? spreads_[static_cast<u32>(g.value) - 1].cursors : kNoCursors;
    w.begin_list("cursors", cursors.empty() ? nbt::kEnd : nbt::kCompound, static_cast<u32>(cursors.size()));
    for (const SculkCursor& c : cursors) {
        w.begin_compound();
        const i32 pos[3] = {c.x, c.y, c.z};
        w.put_int_array("pos", pos);
        if (c.charge != 0) w.put_int("charge", c.charge);
        if (c.decay_delay != 1) w.put_int("decay_delay", c.decay_delay);
        if (c.update_delay != 0) w.put_int("update_delay", c.update_delay);
        if (c.facings >= 0) {
            u32 n = 0;
            for (u32 dir = 0; dir < 6; ++dir) n += c.facings >> dir & 1;
            w.begin_list("facings", n ? nbt::kString : nbt::kEnd, n);
            for (u32 dir = 0; dir < 6; ++dir)
                if (c.facings >> dir & 1) w.put_string(kDirectionNames[dir]);
        }
        w.end_compound();
    }
}

// SculkSpreader.load: the cursors a tag names - thirty-two at most, each one ChargeCursor.CODEC takes; a list
// that is longer, or holds one it does not take, is no list. What the catalyst had before is gone.
void Game::load_sculk_cursors(u32 gadget, nbt::Tag list) {
    if (const i32 entry = gadgets_[gadget].value; entry > 0) spreads_[static_cast<u32>(entry) - 1].cursors.clear();
    if (!list.collection() || list.size() == 0 || list.size() > SculkSpread::kMaxCursors) return;
    std::vector<SculkCursor> read;
    for (const nbt::Tag e : list.elements()) {
        if (e.type != nbt::kCompound) return;
        SculkCursor c;
        const nbt::Tag pos = e.get("pos");  // BlockPos.CODEC: three ints
        if (!pos.collection() || pos.size() != 3) return;
        i32 xyz[3], n = 0;
        for (const nbt::Tag v : pos.elements()) {
            if (!v.numeric()) return;
            xyz[n++] = v.as_int();
        }
        c.x = xyz[0], c.y = xyz[1], c.z = xyz[2];
        const auto number = [&](std::string_view name, i32 otherwise, i64 most, i32& out) {
            const nbt::Tag v = e.get(name);
            out = otherwise;
            if (!v) return true;
            if (!v.numeric() || v.as_int() < 0 || v.as_int() > most) return false;
            out = v.as_int();
            return true;
        };
        i32 decay = 1;
        if (!number("charge", 0, kMaxCharge, c.charge) || !number("decay_delay", 1, 1, decay) ||
            !number("update_delay", 0, 0x7FFFFFFF, c.update_delay))
            return;
        c.decay_delay = static_cast<u8>(decay);
        c.facings = -1;
        if (const nbt::Tag faces = e.get("facings"); faces.collection()) {  // (lenient: one that is no list is none)
            i32 mask = 0;
            for (const nbt::Tag f : faces.elements()) {
                u32 dir = 0;
                while (dir < 6 && !(f.type == nbt::kString && f.str() == kDirectionNames[dir])) ++dir;
                if (dir == 6) {
                    mask = -1;
                    break;
                }
                mask |= 1 << dir;
            }
            c.facings = static_cast<i8>(mask);
        }
        read.push_back(c);
    }
    Gadget& g = gadgets_[gadget];
    if (g.value == 0) {
        spreads_.push_back({gadget, {}});
        g.value = static_cast<i32>(spreads_.size());
    }
    spreads_[static_cast<u32>(g.value) - 1].cursors = std::move(read);
}

}  // namespace server
