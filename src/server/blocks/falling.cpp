// SPDX-License-Identifier: GPL-3.0-or-later
// Falling blocks: sand, gravel and concrete powder with nothing under them - a block that is an
// entity for the length of its fall.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   FallingBlock (tick: isFree below - that is server/blocks/block_updates.cpp), FallingBlockEntity
//   (fall, the constructors, tick, teleport, getAddEntityPacket, addAdditionalSaveData),
//   ConcretePowderBlock.onLand, Entity.spawnAtLocation, FallingBlockEntity.causeFallDamage (setHurtsEntities),
//   SpeleothemBlock.onBrokenAfterFall, AnvilBlock (falling, onLand, onBrokenAfterFall, getFallDamageSource, damage),
//   BrushableBlock.onBrokenAfterFall
// How it moves is phys::falling_move (gravity, Entity.move, the blocks it passes), held to
// vanilla's bits like the rest of src/phys; this file is what it is and where it ends.
//
// A client moves a falling block by itself (MoveSimulationType.SERVER_AND_CLIENT) and takes it
// away when told; the block it becomes is the server's to say - twice: to those who see the
// entity at once (block_update, add_transient_block), to everyone with the chunk's changes.
//
// What is NOT here:
//   * what one that hurts is kept as on disk: a stalactite or an anvil that falls as its chunk is put away - or goes to
//     another dimension - comes back as one that hurts nothing (HurtEntities, FallHurtAmount, FallHurtMax, CancelDrop);
//   * block entity data that falls with the block (FallingBlockEntity.blockData): what falls of itself takes
//     none along (suspicious sand loses what it held), and a tag's is not read;
//   * a falling block's own NBT from /summon: one that is summoned is sand, as in vanilla
//     without a tag.
#include <cmath>

#include "server/game.hpp"

#include PROTO_GEN_PHYSICS_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace block_flag = world::block_flag;
namespace gp = proto::gen::physics;
namespace st = world::state;

namespace {

constexpr u64 kDropPickupDelay = 10;  // Entity.spawnAtLocation -> ItemEntity.setDefaultPickUpDelay
constexpr i32 kOutOfWorldTime = 100;  // FallingBlockEntity.tick: ticks before one outside the build height is given up...
constexpr i32 kMaxTime = 600;         // ...and before any is

}  // namespace

// A FallingBlockEntity with everything about it said: a new one (fall), one that was summoned,
// one that comes back with its chunk. `fell`: it is a block that fell (the private constructor:
// it remembers where from, and nothing is built where it is). Returns its slot.
u32 Game::add_falling(Uuid uuid, BlockState state, double x, double y, double z, i32 time, bool fell) {
    entity::Store::Moves moved;
    const u32 row = tracker_.spawn(entity_type::kFallingBlock, false, uuid, x, y, z, 0, 0, moved);
    const u32 slot = ents_.slot[row];
    ents_.block_state[row] = state;
    if (fell) {
        // setStartPos(blockPosition()): synchronized, and dirty from the start like every value
        // a constructor sets - whoever sees the entity from its first tick is told twice.
        ents_.start_pos[row] = pack_block_pos(floor_int(x), floor_int(y), floor_int(z));
        if (ents_.start_pos[row]) ents_.dirty[row] |= 1u << entity_data::falling_block::kStartPos;
    }
    if (slot >= falling_.size()) falling_.resize(ents_.slot_count());
    falling_[slot] = {time, true, false, fell, true};
    falling_slots_.push_back(slot);
    start_ticking(slot, gp::kMoverFallingBlock);
    return slot;
}

// FallingBlockEntity.fall: the block at `pos` becomes an entity in its place.
u32 Game::fall(BlockPos pos, BlockState state) {
    // The entity table is full (vanilla's has no end): the block stays one, until it is asked again.
    if (ents_.full()) return kNone;
    // A block that holds water falls dry and leaves its water ("state.setValue(WATERLOGGED, false)").
    const world::BlockInfo& info = world::block_info_of(state);
    const BlockState dry = info.wet_stride && world::fluid_of(state) ? static_cast<BlockState>(state + info.wet_stride) : state;
    // Level.setBlockAndUpdate with what the block leaves, then addFreshEntity: what the block's
    // going sets off has happened by the time the entity is anybody's to see.
    set_block(pos, static_cast<BlockState>(st::fluid_legacy_of(state)));
    if (UNLIKELY(ents_.full())) {  // ...and what its going dropped took the last rows
        set_block(pos, state);
        return kNone;
    }
    const Uuid uuid{(random() & ~0xF000ull) | 0x4000ull, (random() & 0x3FFFFFFFFFFFFFFFull) | 0x8000000000000000ull};
    return add_falling(uuid, dry, pos.x + 0.5, pos.y, pos.z + 0.5, 0, true);
}

// FallingBlockEntity.causeFallDamage, as Block.fallOn of the block it came down on calls it (Entity.checkFallDamage,
// in the move): one that hurts (setHurtsEntities) hurts what lives in its box and is no creative player - by the
// blocks it fell, less one, times what it was given, and no more than its most. Of the classes with a fallOn of
// their own: powder snow asks only what lives; a stalagmite's tip adds two and a half blocks; the others end in
// Block's, with what the block takes of the fall (a bed) - whatever they multiply by, which this entity does not read.
void Game::falling_hurts(u32 slot, const double pos[3], BlockState on, double distance) {
    namespace dmg = gen::damage;
    const Falling f = falling_[slot];
    const gp::Material& under = gp::kMaterials[gp::kState[on] >> gp::kMaterialShift];
    if (under.fall == gp::kFallPowderSnow) return;
    if (under.fall == gp::kFallStalagmite)
        distance = distance + 2.5;
    else if (under.fall == gp::kFallPlain || under.fall == gp::kFallFarmland || under.fall == gp::kFallTurtleEgg)
        distance = distance * static_cast<double>(1.0f - under.fall_reduction);
    const i32 whole = java_int(std::ceil(distance - 1.0));  // Mth.ceil(fallDistance - 1)
    if (whole < 0) return;
    const float damage = static_cast<float>(
        std::min(floor_int(static_cast<double>(static_cast<float>(whole) * f.damage_per_distance)), f.damage_max));
    // Fallable.getFallDamageSource - SpeleothemBlock's: a falling stalactite, the entity itself; AnvilBlock's: an anvil.
    const BlockState falls = ents_.block_state[ents_.by_slot(slot)];
    const u32 kind = world::block_info_of(falls).kind;
    DamageSource source = entity::damage_of(kind == block_kind::kSpeleothem ? dmg::kFallingStalactite
                                            : kind == block_kind::kAnvil    ? dmg::kFallingAnvil
                                                                            : dmg::kFallingBlock);
    source.cause = source.direct = slot;
    const float half = phys::kFallingBlock.width / 2.0f;
    const world::Aabb box{{pos[0] - static_cast<double>(half), pos[1], pos[2] - static_cast<double>(half)},
                          {pos[0] + static_cast<double>(half), pos[1] + static_cast<double>(phys::kFallingBlock.height),
                           pos[2] + static_cast<double>(half)}};
    std::vector<entity::Handle> found;
    living_in(box, found);
    for (const entity::Handle h : found) {
        const u32 row = ents_.resolve(h);  // (a hit may drop things: the rows move)
        if (row == kNone || !alive(row)) continue;
        if (row < players_.size() && players_[row].instabuild()) continue;  // EntitySelector.NO_CREATIVE_OR_SPECTATOR
        hurt(row, source, damage);
    }
    // "if (isAnvil && damage > 0 && random.nextFloat() < 0.05f + fallDistanceInt * 0.05f)": the anvil is the worse
    // for it - AnvilBlock.damage: chipped, then damaged, turned as it was - and one that was damaged is no more.
    if (world::is(falls, world::tag::block::kAnvil) && damage > 0.0f &&
        random_float() < 0.05f + static_cast<float>(whole) * 0.05f) {
        const u32 row = ents_.by_slot(slot);
        if (row == kNone) return;
        if (const BlockState worse = damaged_anvil(ents_.block_state[row]); worse != world::Section::kNoState)
            ents_.block_state[row] = worse;
        else
            falling_[slot].cancel_drop = true;
    }
}

// FallingBlockEntity.tick
void Game::tick_falling(u32 slot, u32 row) {
    if (world::is_air(ents_.block_state[row])) return remove_entity(slot);
    const world::BlockInfo& info = world::block_info_of(ents_.block_state[row]);
    falling_[slot].time = java_add(falling_[slot].time, 1);
    phys::Motion m = motion_of(row);
    const double from[3] = {m.pos[0], m.pos[1], m.pos[2]};  // xo, yo, zo
    {
        phys::Body& moved = movers_[slot].body;
        moved.report_landing = falling_[slot].hurts;
        phys::World w = phys_world();
        phys::falling_move(w, m, moved);
        took_fire(row, moved, from, false);  // (lava lights it and nobody sees: it has no base tick, and is gone when it lands)
        if (UNLIKELY(moved.landed)) {
            // What it hurts may drop things: no row, and nothing of a Mover, is held across it.
            moved.landed = false;
            const BlockState on = moved.landed_on;
            const double distance = moved.landed_distance;
            falling_hurts(slot, m.pos, on, distance);
            row = ents_.by_slot(slot);
            if (row == kNone) return;
        }
    }
    if (UNLIKELY(movers_[slot].body.happened | movers_[slot].body.stepped)) {  // (before it lands: it is gone then)
        store_motion(row, m, movers_[slot].body);
        tell_ticked(slot);
        if ((row = ents_.by_slot(slot)) == kNone) return;
    }
    // (By copy: a portal may take it, and what lands then is not among the entities any more.)
    const Falling f = falling_[slot];
    const bool on_ground = movers_[slot].body.on_ground;
    // (What it is set as is what it is by now - an anvil may have chipped as it came down; what it drops as and what
    // its landing does are its block's as the tick found it: "Block block = this.blockState.getBlock()".)
    const BlockState state = ents_.block_state[row];
    const entity::Cold* cold = ents_.cold(row);
    const bool silent = cold && (cold->bits & entity::cold::kSilent);
    // "applyEffectsFromBlocks(); handlePortal()", between its way and its landing: the plate it comes down on has clicked,
    // and a portal has taken it by the time it lands. That is for who is still there - "isAlive() ||
    // forceTickAfterTeleportToDuplicate": or who went into the end or out of it (FallingBlockEntity.teleport: "(oldDimension ==
    // Level.END || newDimension == Level.END) && oldDimension != newDimension"). So sand that touches such a portal in the
    // tick it lands in is a block on this side, and falls on the other as well.
    bool here = true, taken = false;
    if (UNLIKELY(movers_[slot].body.told != 0 || !in_portal_.empty())) {
        const entity::Handle self = ents_.handle(row);
        store_motion(row, m, movers_[slot].body);
        if (movers_[slot].body.told != 0) entities_told(slot);
        if ((row = ents_.resolve(self)) == kNone) return;
        const InPortal* in = in_portal(row);
        const bool end = dimension_ == kEndDimension || (in && in->kind == PortalKind::kEnd);
        taken = by_portal(slot, false);
        here = ents_.resolve(self) != kNone;
        if (!here && !end) return;
    }

    BlockPos pos{floor_int(m.pos[0]), floor_int(m.pos[1]), floor_int(m.pos[2])};  // blockPosition()
    const bool concrete = info.kind == block_kind::kConcretePowder;
    bool in_water = concrete && world::holds_water(state_for_client(pos));
    // Fallable.onBrokenAfterFall: a stalactite and an anvil are heard to break; suspicious sand is seen to, where
    // the middle of the entity is ("BlockPos.containing(entity.getBoundingBox().getCenter())") - and heard, unless the entity is
    // silent (LevelEvent.playParticlesAndSoundDestroyBlock).
    const auto broken_after_fall = [&] {
        if (info.kind == block_kind::kSpeleothem && !silent) level_event(info.alt[2], pos, 0);
        if (info.kind == block_kind::kAnvil && !silent) level_event(1029, pos, 0);
        if (info.kind == block_kind::kBrushable) {
            const double middle = m.pos[1] + static_cast<double>(phys::kFallingBlock.height) / 2.0;
            level_event(silent ? kLevelEventBlockBits : kLevelEventDestroyBlock,
                        {floor_int(m.pos[0]), floor_int(middle), floor_int(m.pos[2])}, static_cast<i32>(state));
            game_event(events::kBlockDestroy, m.pos[0], middle, m.pos[2]);  // (by the entity, which is no more)
        }
    };
    if (concrete && m.vel[0] * m.vel[0] + m.vel[1] * m.vel[1] + m.vel[2] * m.vel[2] > 1.0) {
        // Level.clip(from, to, COLLIDER, SOURCE_ONLY): faster than a block a tick it may have
        // gone through water - a source on its way catches it, where the look along its way is
        // stopped by one before anything it would collide with.
        const world::ClipHit hit = world::clip(world_, from, m.pos, world::ClipBlock::kCollider, world::ClipFluid::kSourceOnly);
        if (hit.hit && world::holds_water(state_for_client({hit.x, hit.y, hit.z}))) {
            pos = {hit.x, hit.y, hit.z};
            in_water = true;
        }
    }
    // discard(), then Entity.spawnAtLocation(level, block) if it drops: what it is, as an item, where it is.
    // ("dropItem && getGameRules().get(ENTITY_DROPS)")
    const bool drops = f.drop_item && entity_drops_ && info.item != 0;
    // (...and between the two, of one that drops: Fallable.onBrokenAfterFall.)
    const auto discard = [&](bool drop, bool broken = true) {
        if (LIKELY(here)) remove_entity(slot);
        if (drop && broken) broken_after_fall();
        if (drop) spawn_item(ItemStack(info.item, 1), m.pos[0], m.pos[1], m.pos[2], kDropPickupDelay);
    };

    if (UNLIKELY(here && taken)) {
        // (A portal of this very dimension: it lands where that puts it, not here.)
    } else if (!on_ground && !in_water) {
        if ((f.time > kOutOfWorldTime && (pos.y <= world_.min_y() || pos.y > world_.max_y())) || f.time > kMaxTime)
            return discard(drops, false);
    } else {
        const BlockState current = state_for_client(pos);
        m.vel[0] = m.vel[0] * 0.7, m.vel[1] = m.vel[1] * -0.5, m.vel[2] = m.vel[2] * 0.7;
        if (world::block_of(current) != world::block_of(gen::block::kMovingPiston)) {
            if (f.cancel_drop) {  // "discard(); callOnBrokenAfterFall(block, pos)"
                discard(false);
                return broken_after_fall();
            }
            // canBeReplaced(new DirectionalPlaceContext(..., ItemStack.EMPTY, ...)): what gives way to a block
            // set into it. (A class with a rule of its own for that: a slab never does, and petals and leaf
            // litter - which make room for more of themselves only - do as any block of theirs would.)
            const bool may_replace = gives_way(current);
            const bool would_go_on =
                (st::kHooks[state_for_client({pos.x, pos.y - 1, pos.z})] & st::kFallThrough) && (!concrete || !in_water);
            if (may_replace && can_survive(state, pos) && !would_go_on) {
                // ("if (blockState.hasProperty(WATERLOGGED) && level.getFluidState(pos).is(Fluids.WATER))": wet again in a
                // source)
                const BlockState lands = info.wet_stride && world::holds_water_source(current)
                                             ? static_cast<BlockState>(state - info.wet_stride)
                                             : state;
                if (set_block(pos, lands)) {
                    // ChunkMap.sendToTrackingPlayers: those who see the entity see the block at once.
                    const BlockState placed = world_.block(pos.x, pos.y, pos.z);
                    scratch_.clear();
                    write_packet(scratch_, s_.compression_threshold, cb::BlockUpdate{pos.x, pos.y, pos.z, placed});
                    write_packet(scratch_, s_.compression_threshold, cb::AddTransientBlock{pos.x, pos.y, pos.z, placed});
                    if (LIKELY(here)) tracker_.broadcast(row, {scratch_.data, scratch_.len}, out_.data());
                    discard(false);
                    // Fallable.onLand - ConcretePowderBlock: in water, or beside it, it is concrete.
                    if (concrete && (world::holds_water(current) || touches_water(pos))) set_block(pos, info.alt[0]);
                    if (info.kind == block_kind::kAnvil && !silent) level_event(1031, pos, 0);  // AnvilBlock.onLand: heard
                    return;
                }
                if (f.drop_item && entity_drops_) return discard(drops);  // it could not be set (above the world): it breaks
            } else {
                return discard(drops);
            }
        }
    }
    if (UNLIKELY(!here)) return;
    phys::Body& body = movers_[slot].body;
    const double drag = static_cast<double>(0.98f);  // Entity.getAirDrag
    m.vel[0] = m.vel[0] * drag, m.vel[1] = m.vel[1] * drag, m.vel[2] = m.vel[2] * drag;
    // setRequiresPrecisePosition(horizontalCollision || verticalCollision), as a primed TNT.
    const bool touching = body.horizontal_collision || body.vertical_collision;
    store_motion(row, m, body);
    ents_.flags[row] =
        static_cast<u16>(touching ? ents_.flags[row] | entity::flag::kPrecise : ents_.flags[row] & ~entity::flag::kPrecise);
}

}  // namespace server
