// SPDX-License-Identifier: GPL-3.0-or-later
// What moves by itself: the entities' own tick, in the order vanilla ticks them, and what
// living things do to each other.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   ServerLevel.tick (the entity loop: EntityTickList, inEntityTickingRange), tickNonPassenger
//   LivingEntity.tick / aiStep / pushEntities / doPush / isPushable, Entity.push, ArmorStand
// The physics itself - where an entity is after a tick - is src/phys/physics.cpp, a set of pure
// functions that is tested against recordings of a vanilla server; this file is what holds the
// state between ticks and carries it to and from the entity table.
//
// One list for everything that ticks (items, primed TNT, the living), in the order of
// creation: vanilla ticks entities in that order, and what one does to another within a tick
// - an explosion that throws an item about, two items that merge, two mobs that push each
// other - comes out differently in another. What is created while the list is walked ticks from
// the next tick on, what is removed is skipped; both as in EntityTickList.
//
// At rest. Nearly everything in a world lies still, and what lies still is not ticked: a
// living entity whose tick changed nothing is skipped until something wakes it, an item that
// phys::item_rests() says is at rest has its tick done on three numbers (phys::item_rest_tick).
// Both are exactly what the full tick would have done - as long as what that tick reads stays
// as it is. So whatever changes it wakes the entity: a block set within reach (Game::set_block
// -> wake_near), a push or a teleport, another entity put where it stands, a player in its box.
// A chunk that stops ticking wakes the items in it (Game::tend_chunks): at rest or not, nothing
// is ticked where chunks do not tick.
// A mob at rest goes on thinking, and that is most of what it costs: by the options one that is
// far from every player dozes instead, and is passed by like the rest (server/mobs/mobs.cpp, "who dozes").
//
// What is NOT here (docs/architecture.md has the reasons):
//   * a mind: a mob whose type thinks is moved by what its mind wants (server/mobs/mobs.cpp: the thought is
//     taken in the middle of its tick, here), any other living entity as LivingEntity.travel moves one
//     that wants nothing - it falls, slides, is pushed and steps up, and that is all. Types that fly,
//     swim, climb or hang (gen_physics.OWN_MOVEMENT) stay where they are put;
//   * players: a player's own client moves it, and what the server's copy of its body does is phys::player_tick's. A player
//     pushes what it walks into and is pushed by it, but not by another player (Game::push_entities says why);
//   * cramming, vehicles, fluids, health (see phys/physics.hpp).
#include <algorithm>
#include <cmath>

#include "server/game.hpp"

#include "ai/control.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/mobs/cubes.hpp"
#include "server/mobs/goals.hpp"
#include "server/records/teams.hpp"

#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace flag = entity::flag;
namespace gp = proto::gen::physics;

namespace {

float player_width(u32 pose_now) { return pose_size(pose_now).width; }
float player_height(u32 pose_now) { return pose_size(pose_now).height; }

}  // namespace

// ---------------------------------------------------------------------------- the list

// Level.addFreshEntity, for what ticks: its place at the end of the list, and its Body.
void Game::start_ticking(u32 slot, u8 mover) {
    if (slot >= movers_.size()) movers_.resize(std::max<usize>(ents_.slot_count(), slot + 1));
    if (slot >= item_sleep_.size()) item_sleep_.resize(movers_.size());
    Mover& mv = movers_[slot];
    mv = {};
    mv.kind = mover;
    mv.born = next_pass();
    mv.awake_until = static_cast<u32>(mv.born) + kStaysAwake;
    mv.order = static_cast<u32>(tick_order_.size());
    tick_order_.push_back(slot);
    // Entity.fireImmune: its type's - and, of an item, its stack's (ItemEntity.fireImmune).
    const u32 row = ents_.by_slot(slot);
    // (A creaking that is bound to a heart is, from when it is: Game::set_transient, apply_entity_tag.)
    mv.body.fire_immune = gp::kEntity[ents_.type[row]].fire_immune ||
                          (mover == gp::kMoverItem && ents_.item[row].resists(world::item_flag::kFireProof));
    if (UNLIKELY(mover == gp::kMoverDragon)) dragon_made(slot);  // (server/end/dragon.cpp)
    // Mob's constructor, of a type that thinks: its mind.
    if (mover == gp::kMoverLiving && mobs::kMobOf[ents_.type[row]] != mobs::kNoMob) make_mind(slot);
}

// What a tick of physics reads beside the blocks: the dimension's. `mover`: who moves, by slot - who is a wall itself, and so
// has to be told from the others.
phys::World Game::phys_world(u32 mover) {
    phys::World w{world_, phys_scratch_};
    // Level.getEntityCollisions: in a world without a shulker or a boat no move asks - but a boat's and a cart's own.
    if (UNLIKELY(wall_grid_.size() != 0) || UNLIKELY(collides_with_all(mover))) {
        w.mover = mover;
        w.walls_in = [](void* game, const world::Aabb& area, u32 but, std::vector<world::Aabb>& out) {
            static_cast<const Game*>(game)->walls_in(area, but, &out);
        };
    }
    if (UNLIKELY(world_.fast_lava())) w.lava_flow_scale = 0.007;  // Entity.updateFluidInteraction: LAVA_FAST_FLOW_SCALE
    // ...and who sits in a boat is in no water that stands lower than its rim.
    if (UNLIKELY(!ents_.riding.none()) && mover != kNone)
        if (const u32 row = ents_.by_slot(mover); row != kNone)
            if (const u32 on = vehicle_of(row); on != kNone) w.fluid_from = dry_below(on);
    w.level = this;
    if (UNLIKELY(portal_delay_ == 0)) w.falls_through = world::FallsThrough::kNone;
    w.random_int = [](void* game, u32 bound) { return static_cast<Game*>(game)->random_int(bound); };
    w.climbs_at = [](void* game, i32 x, i32 y, i32 z) { return static_cast<const Game*>(game)->climbable({x, y, z}); };
    // Level.isRainingAt answers no everywhere while it does not rain: then nobody is asked.
    if (UNLIKELY(raining()))
        w.rains_at = [](void* game, i32 x, i32 y, i32 z) { return static_cast<const Game*>(game)->raining_at({x, y, z}); };
    return w;
}

// What a tick said of fire and of the fluids it was in, taken. Its viewers see it burn as its
// base tick says (Entity.setSharedFlagOnFire), and hear it: the splash as it went into water
// (Entity.doWaterSplashEffect: where it was at that moment - `before` the tick's move, or where
// it is now), the hiss of a fire going out in a block (Game::hiss).
// What the fire and the lava took of its health is returned: nothing here has health but an
// item, so that is whose business it is (Game::tick_item).
//
// The order is the tick's: what lives looks at the fluids again inside its move, before the
// blocks' effects, an item after them. The hiss of what lives is left where it is (Body::extinguished), as its step is
// (Body::heard): both come behind what hurt it, which is dealt after this - Game::tick_health plays them there, and who
// has nothing to deal plays them itself. (A splash inside its move belongs there too, and is still heard ahead of it.)
Game::Burnt Game::took_fire(u32 row, phys::Body& b, const double before[3], bool living) {
    const Burnt burnt{b.burned, b.lava_hurts, b.fire_hurts, b.soul_fire};
    if (UNLIKELY(b.splashed || (b.extinguished && !living))) {
        b.splash_volume = loud_as_steered(row, b.splash_volume, 0.9f);
        const auto now = [&] { splash(row, ents_.x[row], ents_.y[row], ents_.z[row], b.splash_volume); };
        if (b.splashed == phys::kSplashedBefore) splash(row, before[0], before[1], before[2], b.splash_volume);
        if (b.splashed == phys::kSplashedAfter && living) now();
        if (b.extinguished && !living) hiss(row, b);
        if (b.splashed == phys::kSplashedAfter && !living) now();
    }
    b.burned = false, b.splashed = 0, b.splash_volume = 0, b.lava_hurts = 0;
    b.fire_hurts = 0, b.soul_fire = 0;
    ents_.set_shared_flag(row, entity::shared_flag::kOnFire, b.shows_fire);
    return burnt;
}

// Entity.remainingFireTicks: of what ticks, its body's; of what does not, what its tag said.
i32 Game::fire_of(u32 row) const {
    const u32 slot = ents_.slot[row];
    if (slot < movers_.size() &&
        ((movers_[slot].kind != gp::kMoverNone && movers_[slot].kind != kMoverEmptyItem) || row < players_.size()))
        return movers_[slot].body.fire_ticks;  // (a player's body is ticked by its connection: tick_player_body)
    const entity::Cold* c = ents_.cold(row);
    return c ? c->fire : 0;
}

// Entity.discard: out of the list at once. Its place stays (a hole) until the list is next packed.
void Game::stop_ticking(u32 slot) {
    if (slot >= movers_.size()) return;
    if (movers_[slot].kind == gp::kMoverNone) {
        // A knot has a place there and no Mover's kind. (A player's `order` is no place of its own: the entry says whose it is.)
        u32& at = movers_[slot].order;
        if (at < tick_order_.size() && UNLIKELY(tick_order_[at] == (slot | kAsleep | kAsleepKnot)))
            tick_order_[at] = kNone, at = kNone, ++tick_holes_;
        return;
    }
    end_mind(slot);
    if (UNLIKELY(movers_[slot].kind == gp::kMoverDragon)) dragon_gone(slot);
    wake(slot);
    Mover& mv = movers_[slot];
    tick_order_[mv.order] = kNone;
    ++tick_holes_;
    mv.kind = gp::kMoverNone;
    mv.order = kNone;
}

// Behind an entity's tick, if it is there still: what its move did that is told of (tell_move), and the block it stands on.
void Game::tell_ticked(u32 slot) {
    phys::Body& body = movers_[slot].body;
    const u32 row = movers_[slot].kind != gp::kMoverNone ? ents_.by_slot(slot) : kNone;
    const bool stepped = body.stepped;
    const BlockPos at{body.stepped_at[0], body.stepped_at[1], body.stepped_at[2]};
    body.stepped = false;
    if (row == kNone) {
        body.happened = 0;
        return;
    }
    if (body.happened) tell_move(row, body);
    if (stepped) stepped_on(row, at, false);
}

// Entity.tick, of one that has its turn: by what moves it. (Every kind by its name: one that is forgotten here has no tick, and a
// build that checks stops at it - it is not taken for something that lives.)
void Game::tick_by_kind(u32 slot, u32 row, u8 kind) {
    switch (kind) {
        case gp::kMoverLiving:
        case gp::kMoverArmorStand: return tick_living(slot, row);
        case gp::kMoverItem: return tick_item(slot, row);
        case gp::kMoverOrb: return tick_orb(slot, row);
        case gp::kMoverShot:
            speed_asked(slot, row);
            ticking_shot_ = slot;
            tick_shot(slot, row);
            ticking_shot_ = kNone;
            if (UNLIKELY(shot_cells_kept_)) move_in_shot_cells(slot);
            return;
        case gp::kMoverTnt: return tick_tnt(slot, row);
        case gp::kMoverFallingBlock: return tick_falling(slot, row);
        case gp::kMoverDragon: speed_asked(slot, row); return tick_dragon(slot, row);
        case gp::kMoverBoat: speed_asked(slot, row); return tick_boat(slot, row);  // server/entities/boats.cpp
        case gp::kMoverMinecart:                                                   // server/entities/minecarts.cpp
            tick_minecart(slot, row);
            return stands_push(slot);
        case gp::kMoverCloud: return tick_cloud(slot, row);               // server/entities/clouds.cpp
        case gp::kMoverItemSpawner: return tick_item_spawner(slot, row);  // server/entities/item_spawners.cpp
        case gp::kMoverBolt: return tick_lightning(slot, row);            // server/lightning.cpp
        case kMoverCrystal: return tick_crystal(slot, row);               // server/end/crystals.cpp
        case kMoverFangs: return tick_fangs(slot, row);                   // server/mobs/evoker_fangs.cpp
        case kMoverEmptyItem: return remove_entity(slot);                 // ItemEntity.tick: "if (getItem().isEmpty()) discard()"
        default: DCHECK(!"a kind of entity that nothing ticks");
    }
}

// ServerLevel.tick: every entity, in the order it was created.
void Game::tick_entities() {
    const u32 n = static_cast<u32>(tick_order_.size());  // what is created during the pass ticks from the next one on
    entities_ticked_ = true;
    ticked_ = 0;
    if (UNLIKELY(shot_cells_kept_) && tick_ - shots_asked_ > kShotCellsKept) keep_shot_cells(false);
    if (UNLIKELY(!growing_.empty())) grow_up_due();
    if (UNLIKELY(!laying_.empty())) lay_eggs_due();
    refresh_pending_attributes();
    tick_untickable_vitals();
    tick_untickable_effects();
    if (UNLIKELY(!worn_pending_.empty())) show_worn();
    if (UNLIKELY(!ents_.leads.none())) tick_still_leads();
    if (UNLIKELY(!hung_.empty())) tick_hung();
    if (UNLIKELY(asleep_living_ != 0) && LIKELY(has_.push)) wake_at_players();
    if (UNLIKELY(!dozing_.empty())) tend_dozing();
    const bool exits = !locals_.empty();  // (whoever is put there within this pass has had its turn in it)
    for (u32 i = 0; i < n; ++i) {
        const u32 entry = tick_order_[i];
        bool thinks = false;
        if (entry & kAsleep) {
            // A hole; or a living entity at rest, whose tick changes nothing; or an item at rest.
            if (entry == kNone || !(entry & (kAsleepItem | kAsleepThinks | kAsleepBoat | kAsleepKnot))) continue;
            if (entry & kAsleepItem) {
                rest_item(entry & kSlotMask);
                continue;
            }
            if (entry & kAsleepKnot) {  // ...or a lead's knot: who is older than it is still held in the tick that takes it down
                tick_knot(entry & kSlotMask);
                continue;
            }
            if (entry & kAsleepBoat) {  // ...or a boat at rest: is there anybody to get in, or to be pushed off?
                if (LIKELY(!boat_stirs(entry & kSlotMask))) continue;
                wake(entry & kSlotMask);
            } else {
                thinks = true;  // ...or a mob at rest that has a mind: its tick is its thought
            }
        }
        const u32 slot = entry & kSlotMask;
        const u32 row = ents_.by_slot(slot);
        // What a portal moves within this dimension is where that leads by now, in vanilla: here it waits for its exit
        // (arrive_here), is passed by like what stands where nothing ticks, and nobody asks whether it is too far from all.
        const bool waits = UNLIKELY(exits) && waits_for_exit(row);
        // Mob.checkDespawn: before the chunk is asked whether it ticks (ServerLevel.tick).
        ai::Mind* const mind = slot < mind_of_slot_.size() ? mind_of_slot_[slot] : nullptr;
        if (UNLIKELY(mind != nullptr) && !waits && !despawn_check(slot, row, *mind)) continue;
        // "if (vehicle != null) { if (!vehicle.isRemoved() && vehicle.hasPassenger(entity)) return; entity.stopRiding(); }": who
        // rides has its tick behind its vehicle's (tick_passengers) and none here - this place of it takes one off for that.
        // (Asked of each, and not once for the pass: a boat may take somebody in within it.)
        if (UNLIKELY(!ents_.riding.none()) && is_passenger(row)) {
            ++movers_[slot].born;
            ticked_ = i + 1;
            continue;
        }
        // inEntityTickingRange: not in a chunk that is not loaded with its neighbours - there
        // would be nothing to stand on. (Vanilla draws that line at the simulation distance of
        // the nearest player; here a chunk ticks while every chunk around it is loaded and lit,
        // which is so within a view and for a while after the last player has gone - and not where it is there for something
        // else alone: Chunk::still.)
        const world::Chunk* chunk = world_.find(chunk_of(ents_.x[row]), chunk_of(ents_.z[row]));
        const u8 kind = movers_[slot].kind;
        if (UNLIKELY(!chunk || !chunk->entity_ticking() || waits)) {
            // ...and what is passed by is no older for it: Entity.tickCount goes up in commonTick, behind that question
            // (ServerLevel.tickNonPassenger), and what counts by it waits - the seed a sniffer digs for, a bow that is
            // drawn, an effect that lasts for ever -, and so does what its aiStep counts. (Nobody has gone by above that is in
            // such a chunk: whoever rested there was woken as it stopped - tend_chunks -, and nothing comes to rest there.)
            if (kind == gp::kMoverItem)
                freeze_item(slot);
            else
                passed_by(slot, row);
            if (UNLIKELY(!ents_.riding.none())) riders_wait(slot);
            // Thrown past everything that is loaded: the chunk it is over is brought in, so that
            // there is a chunk to keep it - an entity is saved with the chunk it stands in.
            if (UNLIKELY(!chunk)) world_.request(chunk_of(ents_.x[row]), chunk_of(ents_.z[row]));
            continue;
        }
        ticked_ = i + 1;  // Entity.commonTick: "tickCount++", before anything of its tick
        if (thinks) {
            if (UNLIKELY(awake_chunks_ != 0) && may_doze(slot, row, *mind)) {
                idle_for(row, *mind, 1);  // (this tick, in which it could have been gone already)
                doze(slot);
                continue;
            }
            // (What it does of itself is no reason to stay awake: who strolls now and then would never doze.)
            const u32 until = movers_[slot].awake_until;
            const bool moves = think_at_rest(slot);
            movers_[slot].awake_until = until;
            if (LIKELY(!moves)) continue;
            rouse(slot);  // the mind moves its body: the rest of this tick is a tick in full
            // (By its slot again: what it hit in its thought may have made or removed entities.)
            if (const u32 now = ents_.by_slot(slot); now != kNone) tick_living(slot, now, true);
        } else {
            tick_by_kind(slot, row, kind);
        }
        // What it did that is a game event; Block.stepOn, of what does not live (of what does: tick_health).
        if (UNLIKELY(movers_[slot].body.happened | movers_[slot].body.stepped)) tell_ticked(slot);
        // BlockBehaviour.entityInside of the blocks that do something about it (a plate, string).
        if (UNLIKELY(movers_[slot].body.told)) {
            if (movers_[slot].kind != gp::kMoverNone)
                entities_told(slot);
            else
                movers_[slot].body.told = 0;
        }
        // ...and who sits on it, behind it (server/riding.cpp) - if it is there still: its slot may be another's by now.
        if (UNLIKELY(!ents_.riding.none()) && tick_order_[i] != kNone) tick_passengers(slot);
    }
    ticked_ = kNone;  // (all of them have had it, whatever their places are from here on)
    if (UNLIKELY(!still_mounts_.empty())) tick_still_mounts();
    // Pack the list when a quarter of it is holes: the order stays.
    if (UNLIKELY(tick_holes_ > 64 && tick_holes_ * 4 > tick_order_.size())) {
        // (The players' places are between the entries: each stays behind those it was behind.)
        std::vector<u32> seats(ents_.slot, ents_.slot + players_.size());
        std::sort(seats.begin(), seats.end(), [&](u32 a, u32 b) { return movers_[a].order > movers_[b].order; });
        u32 kept = 0;
        for (u32 i = 0; i < tick_order_.size(); ++i) {
            for (; !seats.empty() && movers_[seats.back()].order <= i; seats.pop_back()) movers_[seats.back()].order = kept;
            const u32 entry = tick_order_[i];
            if (entry == kNone) continue;
            movers_[entry & kSlotMask].order = kept;
            tick_order_[kept++] = entry;
        }
        for (const u32 seat : seats) movers_[seat].order = kept;
        tick_order_.resize(kept);
        tick_holes_ = 0;
    }
}

// ---------------------------------------------------------------------------- room for a box

// CollisionGetter.findFreePosition(entity, allowedCenters, preferredCenter, sizeX, sizeY, sizeZ): of the places
// the middle of a box of `size` may be - within `reach` of `centre`, each way - the one nearest to `centre` where
// the box is in no block's collision shape. False: there is none.
//
// Vanilla cuts the box of those places by every collision box about, each grown by half the size, and asks the
// shape that is left for its nearest point (VoxelShape.closestPointTo). Here the same box is cut along the same
// planes into cells, and the nearest point of the free ones taken - the same place, but where two are as near:
// then it is the first in x, y, z.
bool Game::find_free_position(const double centre[3], const double reach[3], const double size[3], double to[3]) {
    double lo[3], hi[3];
    for (u32 a = 0; a < 3; ++a) lo[a] = centre[a] - reach[a], hi[a] = centre[a] + reach[a];
    // The collision boxes within reach of them ("allowedCenters.bounds().inflate(sizeX, sizeY, sizeZ)"), each grown
    // by half the box: a middle inside one of these is a box inside the block.
    struct Grown {
        double min[3], max[3];
    };
    std::vector<Grown> solid;
    std::vector<double> cuts[3];
    for (u32 a = 0; a < 3; ++a) cuts[a] = {lo[a], hi[a]};
    const double half[3] = {size[0] / 2.0, size[1] / 2.0, size[2] / 2.0};
    for (i32 bx = floor_int(lo[0] - size[0]) - 1; bx <= floor_int(hi[0] + size[0]) + 1; ++bx) {
        for (i32 by = floor_int(lo[1] - size[1]) - 1; by <= floor_int(hi[1] + size[1]) + 1; ++by) {
            for (i32 bz = floor_int(lo[2] - size[2]) - 1; bz <= floor_int(hi[2] + size[2]) + 1; ++bz) {
                const world::BlockState s = world_.block(bx, by, bz);
                if (LIKELY(world::is_air(s))) continue;
                bool dynamic = false;
                const double origin[3] = {static_cast<double>(bx), static_cast<double>(by), static_cast<double>(bz)};
                // ("filter(shape -> getWorldBorder() == null || getWorldBorder().isWithinBounds(shape.bounds()))")
                if (UNLIKELY(!world_.border().within_box(origin[0], origin[2], origin[0] + 1.0, origin[2] + 1.0))) {
                    double x0 = 1.0, z0 = 1.0, x1 = 0.0, z1 = 0.0;
                    for (const world::Box& box : world::collision_boxes(s, dynamic)) {
                        x0 = std::min(x0, double{box.min[0]}), z0 = std::min(z0, double{box.min[2]});
                        x1 = std::max(x1, double{box.max[0]}), z1 = std::max(z1, double{box.max[2]});
                    }
                    if (!world_.border().within_box(origin[0] + x0, origin[2] + z0, origin[0] + x1, origin[2] + z1)) continue;
                }
                for (const world::Box& box : world::collision_boxes(s, dynamic)) {
                    Grown g;
                    bool near = true;
                    for (u32 a = 0; a < 3; ++a) {
                        g.min[a] = origin[a] + box.min[a] - half[a];
                        g.max[a] = origin[a] + box.max[a] + half[a];
                        near &= g.min[a] < hi[a] && g.max[a] > lo[a];
                    }
                    if (!near) continue;
                    solid.push_back(g);
                    for (u32 a = 0; a < 3; ++a) {
                        if (g.min[a] > lo[a] && g.min[a] < hi[a]) cuts[a].push_back(g.min[a]);
                        if (g.max[a] > lo[a] && g.max[a] < hi[a]) cuts[a].push_back(g.max[a]);
                    }
                }
            }
        }
    }
    for (std::vector<double>& c : cuts) {
        std::sort(c.begin(), c.end());
        c.erase(std::unique(c.begin(), c.end()), c.end());
    }
    bool found = false;
    double best = 0;
    for (usize i = 0; i + 1 < cuts[0].size(); ++i) {
        for (usize j = 0; j + 1 < cuts[1].size(); ++j) {
            for (usize k = 0; k + 1 < cuts[2].size(); ++k) {
                const double cell_lo[3] = {cuts[0][i], cuts[1][j], cuts[2][k]};
                const double cell_hi[3] = {cuts[0][i + 1], cuts[1][j + 1], cuts[2][k + 1]};
                const double mid[3] = {(cell_lo[0] + cell_hi[0]) / 2.0, (cell_lo[1] + cell_hi[1]) / 2.0,
                                       (cell_lo[2] + cell_hi[2]) / 2.0};
                bool free = true;
                for (const Grown& g : solid)
                    free &= !(mid[0] > g.min[0] && mid[0] < g.max[0] && mid[1] > g.min[1] && mid[1] < g.max[1] &&
                              mid[2] > g.min[2] && mid[2] < g.max[2]);
                if (!free) continue;
                double at[3], d2 = 0;  // "Mth.clamp(point, min, max)" on each axis
                for (u32 a = 0; a < 3; ++a) {
                    at[a] = std::clamp(centre[a], cell_lo[a], cell_hi[a]);
                    d2 += (at[a] - centre[a]) * (at[a] - centre[a]);
                }
                if (found && !(d2 < best)) continue;
                found = true, best = d2;
                to[0] = at[0], to[1] = at[1], to[2] = at[2];
            }
        }
    }
    return found;
}

// ---------------------------------------------------------------------------- to and from the entity table

phys::Motion Game::motion_of(u32 row) const {
    return {{ents_.x[row], ents_.y[row], ents_.z[row]}, {ents_.vx[row], ents_.vy[row], ents_.vz[row]}};
}

// What a tick of physics left: where the entity is, and what the tracker reads off its flags.
void Game::store_motion(u32 row, const phys::Motion& m, phys::Body& b) {
    ents_.x[row] = m.pos[0], ents_.y[row] = m.pos[1], ents_.z[row] = m.pos[2];
    ents_.vx[row] = m.vel[0], ents_.vy[row] = m.vel[1], ents_.vz[row] = m.vel[2];
    u16 f = static_cast<u16>(ents_.flags[row] & ~(flag::kOnGround | flag::kHorizontalCollision | flag::kVerticalCollision));
    if (b.on_ground) f |= flag::kOnGround;
    if (b.horizontal_collision) f |= flag::kHorizontalCollision;
    if (b.vertical_collision) f |= flag::kVerticalCollision;
    if (b.needs_sync) f |= flag::kNeedsSync;
    if (b.sync_position) f |= flag::kSyncPosition;
    b.needs_sync = b.sync_position = false;
    ents_.flags[row] = f;
}

// Whether nothing here moves it (gen::physics::kMoverNone: a mannequin). A velocity it was given would stay with it for
// good - no tick takes it where that leads, or slows it -, be told, saved, and be there on the day something does move it: it is
// given none, whatever throws it. Nor is a crystal of the end, or an evoker's fangs, whose tick takes them nowhere.
bool Game::stays_put(u32 row) const {
    const u32 slot = ents_.slot[row];
    return row >= players_.size() && (slot >= movers_.size() || movers_[slot].kind == gp::kMoverNone ||
                                      movers_[slot].kind == kMoverCrystal || movers_[slot].kind == kMoverFangs);
}

// Entity.push(x, y, z): an impulse from outside - an explosion, another entity.
void Game::push(u32 row, double x, double y, double z) {
    if (UNLIKELY(row >= players_.size() && attached(row))) {  // BlockAttachedEntity.push: "xa * xa + ya * ya + za * za > 0.0"
        if (x * x + y * y + z * z > 0.0) knock_off(row);
        return;
    }
    if (!(std::isfinite(x) && std::isfinite(y) && std::isfinite(z)) || UNLIKELY(stays_put(row))) return;
    if (UNLIKELY(creaking_frozen(row))) return;  // Creaking.push: "if (!canMove()) return"
    // (Shulker.setDeltaMovement: nothing. "needsSync = true" is all that is left of a push.)
    if (UNLIKELY(ents_.type[row] == entity_type::kShulker)) {
        ents_.flags[row] |= flag::kNeedsSync;
        return;
    }
    // (AbstractWindCharge.push: nothing at all.)
    if (UNLIKELY(ents_.type[row] == entity_type::kWindCharge || ents_.type[row] == entity_type::kBreezeWindCharge)) return;
    wake(ents_.slot[row]);
    ents_.vx[row] = ents_.vx[row] + x;
    ents_.vy[row] = ents_.vy[row] + y;
    ents_.vz[row] = ents_.vz[row] + z;
    ents_.flags[row] |= flag::kNeedsSync;
}

// "setDeltaMovement(getDeltaMovement().add(x, y, z))" of another entity: a push without its "needsSync = true" -
// viewers hear of it when its tracker would anyway (a hit that came through has marked it hurt). (setDeltaMovement takes no
// vector that is not finite: who calls this has none. Shulker.setDeltaMovement: nothing.)
void Game::add_delta_movement(u32 row, double x, double y, double z) {
    if (UNLIKELY(ents_.type[row] == entity_type::kShulker || stays_put(row))) return;
    wake(ents_.slot[row]);
    ents_.vx[row] = ents_.vx[row] + x;
    ents_.vy[row] = ents_.vy[row] + y;
    ents_.vz[row] = ents_.vz[row] + z;
}

// ---------------------------------------------------------------------------- the living

// What its effects say of how it moves (levitation, slow falling...): as this tick's turn at
// the effects - which comes after the move here, before it in vanilla - will leave them. `ticked`: it
// is over, they are as they are.
void Game::moving_effects(u32 slot, phys::Body& b, bool ticked) const {
    if (LIKELY(!(ents_.effects.mask(slot) & entity::kMovingEffects) && !b.levitation && !b.slow_falling && !b.dolphins_grace &&
               !b.weaving && !b.jump_boost))
        return;
    const entity::Moving moving = entity::moving_after_tick(ents_.effects.list(slot), ticked);
    b.levitation = moving.levitation, b.slow_falling = moving.slow_falling;
    b.dolphins_grace = moving.dolphins_grace, b.weaving = moving.weaving;
    b.jump_boost = moving.jump_boost;
}

// LivingEntity.tick: aiStep - with what its mind wants, if it has one (Mob.serverAiStep: Game::think) - then
// pushEntities. `thought`: the mind has had its turn in this tick already (a mob at rest that its mind
// moves: think_at_rest) - what is left is the body's.
void Game::tick_living(u32 slot, u32 row, bool thought) {
    if (!thought && UNLIKELY(laid_.slot == slot)) laid_.slot = kNone;  // (its tick begins here)
    if (UNLIKELY(movers_[slot].boots)) {  // LivingEntity.baseTick, of enchanted boots (server/entities/boots.cpp)
        tick_boots(row);
        if ((row = ents_.by_slot(slot)) == kNone) return;
    }
    speed_asked(slot, row);
    // (By the option mobs.think it has none: then all that is a mind's is passed over, as if it had had its thought and wanted
    // nothing.)
    const bool thinks = !thought && LIKELY(has_.think);
    if (!thought && UNLIKELY(ents_.sleeping(row))) {  // (server/blocks/beds.cpp)
        tick_lying(slot, movers_[slot].body.first_tick);
        if ((row = ents_.by_slot(slot)) == kNone) return;
    }
    // (By pointer: a thought may make entities - an arrow, a calf, what a kill drops - and with one the Movers move.)
    Mover* mvp = &movers_[slot];
    ai::Mind* const mind = mind_of(slot);
    // What its attributes say of how it moves: its type's, for nearly every entity - a Kind that
    // was made once - or its own.
    phys::Kind own;
    if (UNLIKELY(mvp->own_physics)) own = phys::living_kind(ents_.type[row], physics_values(slot));
    const entity::Cold* const cold = ents_.cold(row);
    const ClassHooks& own_code = hooks_of(ents_.type[row]);
    // Mob.canPickUpLoot: the flag - or its class says, when it is asked (pick_up_loot).
    const bool picks =
        UNLIKELY(own_code.picks_up != nullptr) || (UNLIKELY(cold != nullptr) && (cold->bits & entity::cold::kPickUpLoot));
    // One that is not grown up is the body of its size (LivingEntity.getDefaultDimensions) - and a sniffer, a goat and whoever's
    // class says how large it is that of what they do: its thought may have the first lie down to dig, or get up, the second
    // begin a long jump or end one, and the rest of this tick is that body's (Entity.refreshDimensions), below. (And a villager's
    // has it lie down in its bed.)
    const bool resizes = UNLIKELY(ents_.type[row] == entity_type::kSniffer || ents_.type[row] == entity_type::kGoat ||
                                  ents_.type[row] == entity_type::kVillager || own_code.size != nullptr);
    const bool small = resizes || (UNLIKELY(cold != nullptr) && has_own_size(row, *cold));
    if (UNLIKELY(small)) {
        if (!mvp->own_physics) own = phys::living_kind(ents_.type[row]);
        resize_body(row, own);
    }
    // A shulker is the body of how far it is open (Shulker.getDefaultDimensions), and has no velocity: whatever gave
    // it one gave it none ("getDeltaMovement() { return Vec3.ZERO; }").
    const bool shulker = UNLIKELY(ents_.type[row] == entity_type::kShulker);
    if (shulker) {
        if (!mvp->own_physics && !small) own = phys::living_kind(ents_.type[row]);
        const PoseSize size = size_of(row);
        phys::resize(own, size.width, size.height, size.eyes);
        ents_.vx[row] = ents_.vy[row] = ents_.vz[row] = 0.0;
    }
    // A camel, and a camel husk, is the body of its pose, and holds still while it lies, or gets down or up
    // (Camel.getDefaultDimensions, refuseToMove): both as they are now, and again behind a thought, which may change them.
    const bool camel = UNLIKELY(entity::is_camel(ents_.type[row]));
    const auto as_it_lies = [&] {
        const PoseSize size = LIKELY(!ents_.sleeping(row)) ? camel_size(row) : size_of(row);
        phys::resize(own, size.width, size.height, size.eyes);
        mvp->body.holds_still = camel_holds_still(row);
    };
    if (camel) {
        if (!mvp->own_physics && !small) own = phys::living_kind(ents_.type[row]);
        as_it_lies();
    }
    // Who rides is not heard to walk (Entity.move: "emission.emitsAnything() && !isPassenger()"), and what a player steers is
    // moved by that player's client, not here (Entity.isClientAuthoritative): it has no thought, and no velocity.
    const bool mounted = UNLIKELY(ents_.mounted(row));
    const bool rides = mounted && is_passenger(row);
    const u32 driver = mounted ? driver_of(row) : kNone;
    // LivingEntity.floatInLiquidWhileRidden: "isVehicle() && is(EntityTypeTags.CAN_FLOAT_WHILE_RIDDEN)" - a horse, a camel.
    const bool floats = mounted && is_vehicle(row) && (gen::riding::kRows[ents_.type[row]].flags & gen::riding::kFloatsRidden);
    if (rides || floats) {
        if (!mvp->own_physics && !small && !shulker && !camel) own = phys::living_kind(ents_.type[row]);
        if (rides) own.steps = false;
        own.floats_ridden = floats;
    }
    // Whether it stalks or sprints, of a class that does (class_hooks.hpp): as its last thought left it, and again behind this
    // one's.
    const auto goes = hooks_of(ents_.type[row]).goes;
    if (UNLIKELY(goes != nullptr)) {
        if (!mvp->own_physics && !small && !shulker && !camel && !rides && !floats) own = phys::living_kind(ents_.type[row]);
        goes(*this, row, own);
    }
    const phys::Kind& kind = UNLIKELY(mvp->own_physics || small || shulker || camel || rides || floats || goes != nullptr)
                                 ? own
                                 : phys::living_kind(ents_.type[row]);
    const bool first_tick = mvp->body.first_tick;
    moving_effects(slot, mvp->body);
    const gp::Flight& flight = gp::kFlight[ents_.type[row]];
    if (UNLIKELY(flight.flies)) before_flight(slot, row);  // (server/mobs/flying.cpp)
    const auto acts = own_code.acts;
    // PowderSnowBlock.canEntityWalkOnPowderSnow: "getItemBySlot(FEET).is(Items.LEATHER_BOOTS)".
    if (UNLIKELY(cold != nullptr)) mvp->body.leather_boots = cold->worn[item::equip::kFeet].item() == gen::item::kLeatherBoots;
    // A Mob whose tag says NoAI is not moved (LivingEntity.aiStep travels what "isEffectiveAi"): it stays where
    // it is put - in the air too - and the blocks it is in still do to it what they do.
    // ...and so is what never moves at all (gen::physics: a shulker), and an armor stand without physics, whatever velocity it
    // was given (ArmorStand.isEffectiveAi, travel: "if (hasPhysics())" - Game::take_gravity).
    const bool put = (UNLIKELY(cold != nullptr) && (cold->bits & entity::cold::kNoAi) && mvp->kind == gp::kMoverLiving) ||
                     UNLIKELY(kind.never_moves || mvp->body.no_physics);
    phys::Motion m = motion_of(row);
    phys::World w = phys_world(slot);
    double before[3] = {m.pos[0], m.pos[1], m.pos[2]};
    // Standing still already? Then what it was is kept, to see whether this tick changes any of it.
    bool still = false;
    phys::Motion motion_before;
    phys::Body body_before;
    const auto as_it_was = [&] {
        still = (mvp->body.on_ground || put || UNLIKELY(mvp->body.hangs)) && m.vel[0] == 0 && m.vel[2] == 0;
        if (still) motion_before = m, body_before = mvp->body;
    };
    as_it_was();
    // Its mind steers it, or is about to, or it is on a lead: it does not rest.
    const bool led = UNLIKELY(!ents_.leads.none()) && ents_.leads.find(slot) != nullptr;
    bool wants = led;
    phys::Fate fate;
    // phys::living_begin - and of who is on a lead what that does to it, where Entity.baseTick ends
    // (server/entities/leashes.cpp). (It may make a knot, drop a lead: rows and Movers move.) And of a class whose aiStep moves
    // it before super's has its turn (a wither's), that, in the same place.
    const auto begin = [&] {
        if (LIKELY(!led && !flight.acts_first && !acts)) return phys::living_begin(w, kind, m, mvp->body);
        if (UNLIKELY(phys::living_base(w, kind, m, mvp->body) == phys::Fate::kGone)) return phys::Fate::kGone;
        if (led) {
            tick_leash(slot, w, kind, m);
            mvp = &movers_[slot], row = ents_.by_slot(slot);
            // (One that was found to be on a lead as it sat on something has got off, and is beside it: Leashable.setLeashedTo.)
            if (UNLIKELY(ents_.x[row] != m.pos[0] || ents_.y[row] != m.pos[1] || ents_.z[row] != m.pos[2])) {
                m.pos[0] = before[0] = ents_.x[row], m.pos[1] = before[1] = ents_.y[row];
                m.pos[2] = before[2] = ents_.z[row];
            }
            if (camel) as_it_lies();
        }
        if (UNLIKELY(flight.acts_first)) acts_first(row, m);
        if (UNLIKELY(acts != nullptr)) acts(*this, row, m, mvp->body);  // (a fish that lies on land flops)
        phys::living_settle(w, kind, m, mvp->body);
        return phys::Fate::kStays;
    };
    // LivingEntity.travelRidden, of what a player steers: tickRidden, of its class - and then "setDeltaMovement(Vec3.ZERO)", for
    // it is not the server's to move. What the blocks do to it on the way its client took it they do (on_move_vehicle).
    const auto steered = [&] {
        if (UNLIKELY(!alive(row))) {  // (one that is dying nobody steers, and nothing moves: "getDeltaMovement().scale(0.98)")
            for (double& v : m.vel) v = v * 0.98;
        } else {
            if (entity::is_horse(ents_.type[row]) && !camel)
                horse_ridden(row, driver);
            else
                mount_ridden(row, driver);
            mvp = &movers_[slot];
            m.vel[0] = m.vel[1] = m.vel[2] = 0.0;
            w.known = players_[driver].known;
        }
        phys::living_stay(w, kind, m, mvp->body);
    };
    if (mind) {
        // Nobody asks it what it wants: it is idle for that, and what of it has to come to its end goes on.
        if (UNLIKELY(!has_.think) && !thought) {
            idle_for(row, *mind, 1);
            if (under_way(row, *mind)) {
                MobTick t = tick_of(slot, row, *mind, kind);
                go_on(t);
                if ((row = t.row) == kNone) return;
                mvp = &movers_[slot];
                m = motion_of(row);
                std::copy_n(m.pos, 3, before);
                as_it_was();
                if (resizes) resize_body(row, own);
                wants = true;
            }
        }
        // What its class does before anything else of its tick (Creeper.tick: the fuse) - it may be gone of it.
        if (thinks && UNLIKELY((mobs::kMobs[mobs::kMobOf[ents_.type[row]]].classes &
                                (mobs::kClassMonster | mobs::kClassSniffer | mobs::kClassStrider)) ||
                               own_code.before)) {
            if (!mob_before(slot, row, *mind)) return;
            mvp = &movers_[slot];
            // (What a class of its own did there - it moves another way, it is of another size - is so from here on.)
            if (UNLIKELY(own_code.before != nullptr)) {
                m = motion_of(row);
                std::copy_n(m.pos, 3, before);
                as_it_was();
                if (resizes) resize_body(row, own);
            }
        }
        // (Of one that has thought it was asked before it did: think_at_rest.)
        if (UNLIKELY(kind.water_travel == gp::kWaterSwims) && thinks) mvp->body.wants_to_swim = !put && wants_to_swim(row, *mind);
        fate = begin();
        if (UNLIKELY(kind.water_travel == gp::kWaterSwims || goes != nullptr)) {
            if (goes != nullptr && rides) mvp->body.swimming = false;  // updateSwimming: "&& !isPassenger()"
            ents_.set_shared_flag(row, entity::shared_flag::kSwimming, mvp->body.swimming);
        }
        if (LIKELY(fate == phys::Fate::kStays) && UNLIKELY(driver != kNone)) {
            if (thinks) ambient_sound(row, *mind);
            steered();
        } else if (LIKELY(fate == phys::Fate::kStays)) {
            float yaw = ents_.yaw[row];
            if (thinks) {
                ambient_sound(row, *mind);
                // What a thought does to its mob's velocity - a leap, a blow that throws it back - it does to the
                // entity's: which is, for the length of the thought, what its base tick left of it.
                ents_.vx[row] = m.vel[0], ents_.vy[row] = m.vel[1], ents_.vz[row] = m.vel[2];
                // LivingEntity.updatingUsingItem, behind baseTick and before aiStep: what it uses in a hand has a tick of it.
                if (UNLIKELY(mob_uses(row)) && !mob_use_tick(row, *mind)) return;
                MobTick t = tick_of(slot, row, *mind, kind);
                think(t);
                if (UNLIKELY((row = t.row) == kNone)) return;
                mvp = &movers_[slot];
                m.vel[0] = ents_.vx[row], m.vel[1] = ents_.vy[row], m.vel[2] = ents_.vz[row];
                // (...and a thought that put it elsewhere - an enderman's - did so for good: it moves on from there,
                // and there is where it was, too: Entity.snapTo, "setOldPosAndRot()".)
                // (One that a goal moved - Game::stroke - only moves on: where its tick began stays where it was.)
                if (UNLIKELY(ents_.x[row] != m.pos[0] || ents_.y[row] != m.pos[1] || ents_.z[row] != m.pos[2])) {
                    m.pos[0] = ents_.x[row], m.pos[1] = ents_.y[row], m.pos[2] = ents_.z[row];
                    if (!mvp->body.stroked) std::copy_n(m.pos, 3, before);
                }
                if (resizes) resize_body(row, own);
                store_self(row, t.self);
                wants |= std::bit_cast<u32>(t.self.yaw) != std::bit_cast<u32>(yaw);
                yaw = t.self.yaw;
                if (camel) as_it_lies();
                if (UNLIKELY(goes != nullptr)) goes(*this, row, own);
            }
            if (UNLIKELY(kind.water_travel != gp::kWaterDefault)) swims_on(row, *mind, kind, mvp->body);  // (mobs/swimming.cpp)
            if (UNLIKELY(put)) {
                phys::living_stay(w, kind, m, mvp->body);
                if (UNLIKELY(kind.never_moves)) m.vel[0] = m.vel[1] = m.vel[2] = 0.0;
            } else {
                phys::living_move(w, kind, m, mvp->body, mind->steer, yaw);
                // (jumpFromGround ran in this tick: what is left of the ten it waits is all of them.)
                if (UNLIKELY(mind->steer.no_jump_delay == 10))
                    if (const auto fn = hooks_of(mind->type).jumped; UNLIKELY(fn != nullptr)) fn(*this, row);
                wants |=
                    mind->steer.moves() || mind->steer.jumping || mind->steer.no_jump_delay != 0 ||
                    (!ai::move_control_idle(*mind, mobs::kMobs[mobs::kMobOf[mind->type]].move_control) && !creaking_frozen(row));
            }
        }
    } else if (UNLIKELY(driver != kNone)) {
        fate = begin();
        if (LIKELY(fate == phys::Fate::kStays)) steered();
    } else if (put) {
        fate = begin();
        if (LIKELY(fate == phys::Fate::kStays)) phys::living_stay(w, kind, m, mvp->body);
    } else if (UNLIKELY(led)) {
        fate = begin();
        if (LIKELY(fate == phys::Fate::kStays)) phys::living_drift(w, kind, m, mvp->body);
    } else {
        fate = phys::living_tick(w, kind, m, mvp->body);
    }
    if (UNLIKELY(fate == phys::Fate::kGone)) {
        remove_entity(slot);
        return;
    }
    const bool same = still && phys::same_state(motion_before, body_before, m, mvp->body);
    wants |= mvp->body.charged;  // (a blaze in a cauldron: a level a tick)
    store_motion(row, m, mvp->body);
    // BodyRotationControl (Mob.tickHeadTurn, at the tail of LivingEntity.tick): the body follows where it walks.
    if (mind) {
        ai::Self self{};
        self.x = m.pos[0], self.z = m.pos[2];
        self.yaw = ents_.yaw[row], self.head_yaw = ents_.head_yaw[row];
        self.max_head_y = mobs::kMobs[mobs::kMobOf[ents_.type[row]]].max_head_y;
        // (`before` goes along with who is put elsewhere for good, an enderman; who lay down or got up in this tick was there:
        // Laid.)
        const bool laid = UNLIKELY(laid_.slot == slot);
        const double began_x = laid ? laid_.x : before[0], began_z = laid ? laid_.z : before[2];
        // (Shulker.ShulkerBodyRotationControl.clientTick: nothing - its body is turned as it was made.)
        const auto turns = own_code.turn_body;
        if (!(UNLIKELY(turns != nullptr) && turns(*this, row, *mind, self, began_x, began_z)) &&
            !(UNLIKELY(mind->bits & ai::kHasBrain) && turn_body(row, *mind, self)) && LIKELY(!kind.never_moves))
            ai::body_rotation(*mind, self, began_x, began_z, UNLIKELY(ents_.mounted(row)) && carries_mob(row));
        ents_.head_yaw[row] = self.head_yaw;
    }
    // LivingEntity.tick: "if (isSleeping()) setXRot(0.0f)". (Without a mind a tag alone has one asleep.)
    // (Asked of who looks up or down alone: to anybody else it says nothing.)
    if (std::bit_cast<u32>(ents_.pitch[row]) != 0 && UNLIKELY(mind ? sleeping(row) : ents_.sleeping(row)))
        ents_.pitch[row] = 0.0f;
    // LivingEntity.aiStep, of its first tick: removeFrost asks for the speed, and an attribute
    // that is asked for is there from then on - told to whom it is told, and saved.
    if (UNLIKELY(first_tick))
        change_attribute(row, entity::attr::kMovementSpeed,
                         [](entity::Attributes& at, u32 s) { at.touch(s, entity::attr::kMovementSpeed); });
    const Burnt burnt = took_fire(row, mvp->body, before, true);
    move_in_push_grid(slot, m.pos[0], m.pos[2]);
    // Its health: what the tick took of it, the hits it counts down, its breath, its death. One
    // that all of this leaves alone - nearly every one, nearly always - is asked no more than this.
    bool hurting = false;
    if (UNLIKELY(burnt.any() || mvp->body.hurts || mvp->body.landed || mvp->body.freezes || mvp->body.melted ||
                 mvp->body.stepped || !mvp->vitals.at_rest() || ents_.cold(row) != nullptr || ents_.effects.any(slot))) {
        // (What keeps its air - an iron golem - and has all of it loses none: nothing to do.)
        const bool holds_breath = (mvp->body.hurts & phys::kEyesInWater) &&
                                  !(gen::damage::kEntity[ents_.type[row]].flags & gen::damage::kKeepsAir) && !breathes_water(row);
        // (A fish on land gasps in every tick - and an axolotl or a nautilus, but not one whose tag says NoAI: Game::gasp.)
        const bool gasps = (mvp->body.hurts & phys::kDry) && (kind.gills == gen::damage::kGillsWater || !no_ai(row));
        hurting = burnt.any() || (mvp->body.hurts & ~(phys::kEyesInWater | phys::kDry)) || mvp->body.landed ||
                  !mvp->vitals.at_rest() || holds_breath || gasps || ents_.air(row) != ents_.max_air(row) || dead_or_dying(row) ||
                  mvp->body.freezes || mvp->body.melted || mvp->body.stepped || ents_.frozen(row) != 0 || ents_.effects.any(slot);
        if (hurting && !tick_health(row, mvp->body, burnt, m.pos[1] + static_cast<double>(kind.eye_height), false)) return;
        movers_[slot].body.hurts = 0;
    }
    // (An axolotl out of water that the rain keeps wet: the rain wakes nobody as it ends, so it does not rest.)
    if (UNLIKELY(kind.gills == gen::damage::kGillsRain) && !movers_[slot].body.in_water) wants = true;
    // The step that its move ended with, then its fire that went out in a block: behind what hurt it (tick_health plays
    // them in their places among that) - and here, where nothing did.
    if (!hurting) {
        if (UNLIKELY(mvp->body.heard)) play_step(row, mvp->body);
        if (UNLIKELY(mvp->body.extinguished)) hiss(row, mvp->body);
    }
    // (A hit may have made entities - what it dropped - and moved the Movers: `mv` is not used from here on.)
    // ArmorStand.pushEntities: minecarts only.
    const bool pushed = movers_[slot].kind == gp::kMoverLiving && push_entities(row, kind.width, kind.height);
    // (Whom it touched its class may have hurt - a hot sulfur cube a boat, which is gone with that -, and the rows have moved.)
    if ((row = ents_.by_slot(slot)) == kNone) return;
    // LivingEntity.tick ends with refreshDirtyAttributes: what rests on an attribute that changed.
    if (UNLIKELY(movers_[slot].attr_update)) refresh_attributes(row);
    // The aiStep of its classes, behind LivingEntity's: what one of them counts down tick by tick.
    if (UNLIKELY(mind != nullptr) && UNLIKELY(mind->bits & ai::kOwnStep)) {
        if ((row = ents_.by_slot(slot)) == kNone) return;
        own_step(row, *mind);
        wants = true;
    }
    // ...and Mob's own, of a monster: the sun on what burns in it; then what its class does behind its tick (a
    // spider is at a wall or is not; a husk under water counts towards a zombie - and may be one now, and gone; a
    // snow golem, which is no monster, melts and leaves snow; an iron golem's anger runs out; a camel mends and grazes; lava
    // bears a strider).
    // And of any mob that may: it takes up what lies by it.
    if (UNLIKELY(mind != nullptr) && LIKELY(has_.think) &&
        UNLIKELY(picks || own_code.after || mobs::kMobs[mobs::kMobOf[mind->type]].burns ||
                 (mobs::kMobs[mobs::kMobOf[mind->type]].classes &
                  (mobs::kClassMonster | mobs::kClassSnowGolem | mobs::kClassIronGolem | mobs::kClassAbstractHorse |
                   mobs::kClassStrider)))) {
        if ((row = ents_.by_slot(slot)) == kNone) return;
        wants |= mob_after(slot, row, *mind, picks);
        if (UNLIKELY(ents_.by_slot(slot) == kNone)) return;
    }
    // ...and the tail of Shulker.tick: where it can stay, and how far it is open by now.
    if (UNLIKELY(mind != nullptr) && UNLIKELY(kind.never_moves)) {
        if ((row = ents_.by_slot(slot)) == kNone) return;
        wants |= shulker_step(slot, row, *mind);
        if (UNLIKELY(ents_.by_slot(slot) == kNone)) return;
    }
    // ...and of Camel.tick: its dash and what it waits for the next (mounts.cpp), then "if (isCamelSitting() && isInWater())
    // standUpInstantly()".
    if (camel) {
        if ((row = ents_.by_slot(slot)) == kNone) return;
        wants |= mount_step(slot, row);
        if (UNLIKELY(movers_[slot].body.in_water) && ents_.last_pose_tick(row) < 0) camel_stand_up_instantly(row);
    }
    // ...and of Mob.tick, of one that carries or is carried: what its goals may do - until, on its own feet again, they may do
    // all of it.
    if (UNLIKELY(mind != nullptr) && UNLIKELY(mind->disabled != 0 || !ents_.riding.none())) {
        if ((row = ents_.by_slot(slot)) == kNone) return;
        if (mind->disabled != 0 || ents_.mounted(row)) update_control_flags(row, *mind);
        wants |= mind->disabled != 0;
    }
    // A tick that left every bit of it as it was, nobody pushing, nothing hurting and nothing wanted: the next
    // will too. (But not on a wall that lives, which may go or draw its lid in: phys::World::walled. Nor in a portal:
    // portal_counts.)
    if (same && !pushed && !hurting && !wants && LIKELY(!w.walled) && !portal_counts(slot)) sleep(slot);
}

// At rest from now on: tick_entities() passes it by (a living entity), or gives it rest_item() or boat_stirs(). (Not who rides,
// nor what is ridden: the one is taken along, the other has the ticks of who sits on it behind its own.)
void Game::sleep(u32 slot) {
    if (UNLIKELY(!ents_.riding.none()) && ents_.mounted(ents_.by_slot(slot))) return;
    Mover& mv = movers_[slot];
    DCHECK(!mv.asleep && mv.order != kNone);
    mv.asleep = true;
    const bool item = mv.kind == gp::kMoverItem;
    // (A mob goes on thinking: tick_entities gives it think_at_rest. A boat goes on looking for who is about it. An armor stand
    // does neither.)
    const u32 still = item ? kAsleepItem : mv.kind == gp::kMoverBoat ? kAsleepBoat : mind_of(slot) ? kAsleepThinks : 0;
    tick_order_[mv.order] = slot | kAsleep | still;
    ++asleep_;
    asleep_living_ += !item;
    if (UNLIKELY(!has_.think) && still == kAsleepThinks) doze(slot);
}

// Something about it or around it changed: it is ticked in full again, from the state it has -
// which is, to the bit, the one the full ticks would have left it in.
void Game::wake(u32 slot) {
    if (slot >= movers_.size() || !movers_[slot].asleep) return;
    rouse(slot);
    movers_[slot].awake_until = static_cast<u32>(entity_tick_) + kStaysAwake;
}
void Game::rouse(u32 slot) {
    Mover& mv = movers_[slot];
    if (!mv.asleep) return;
    if (UNLIKELY(mv.dozes != kNone)) doze_over(slot);
    mv.asleep = false;
    mv.patience = 0;
    mv.retry = 0;
    tick_order_[mv.order] = slot;
    --asleep_;
    asleep_living_ -= mv.kind != gp::kMoverItem;
}

// A block changed (Game::set_block): whatever is at rest within reach of it - and of its
// neighbours, which may have changed shape with it - is ticked in full again.
void Game::wake_near(BlockPos pos) {
    if (LIKELY(asleep_ == 0)) return;
    const auto in_reach = [&](u32 slot, float width, float height) {
        const u32 row = ents_.by_slot(slot);
        const phys::Motion m{{ents_.x[row], ents_.y[row], ents_.z[row]}, {0, 0, 0}};
        return phys::block_in_reach(m, width, height, pos.x, pos.y, pos.z);
    };
    if (asleep_ != asleep_living_) {
        item_grid_.for_each(item_cell_of(pos.x - 4.0), item_cell_of(pos.z - 4.0), item_cell_of(pos.x + 5.0),
                            item_cell_of(pos.z + 5.0), [&](u32 slot) {
                                if (movers_[slot].asleep && in_reach(slot, phys::kItem.width, phys::kItem.height)) wake(slot);
                            });
    }
    if (asleep_living_ != 0) {
        const double reach = static_cast<double>(push_half_width_) + 4.0;
        push_grid_.for_each(push_cell_of(pos.x - reach), push_cell_of(pos.z - reach), push_cell_of(pos.x + 1.0 + reach),
                            push_cell_of(pos.z + 1.0 + reach), [&](u32 slot) {
                                if (slot >= movers_.size() || !movers_[slot].asleep) return;
                                const u32 row = ents_.by_slot(slot);
                                const entity_type::Info& info = entity_type::kInfo[ents_.type[row]];
                                PoseSize size{info.width, info.height, info.eye_height};
                                if (UNLIKELY(sized_by_class(ents_.type[row]))) size = size_of(row);  // (it may be larger)
                                if (in_reach(slot, size.width, size.height)) wake(slot);
                            });
    }
}

// Something that can be pushed was put here by other means than its own tick (a teleport, a
// summon, a piston): the living at rest that it touches have their own tick again, which pushes.
void Game::wake_touching(const world::Aabb& box, u32 but) {
    if (LIKELY(asleep_living_ == 0)) return;
    const double reach = static_cast<double>(push_half_width_);
    push_grid_.for_each(push_cell_of(box.min[0] - reach), push_cell_of(box.min[2] - reach), push_cell_of(box.max[0] + reach),
                        push_cell_of(box.max[2] + reach), [&](u32 slot) {
                            if (slot == but || slot >= movers_.size() || !movers_[slot].asleep) return;
                            if (world::intersects(box, box_of(ents_.by_slot(slot)))) wake(slot);
                        });
}

// A player moves when its packets say so, not in a tick of its own: before the entities tick,
// the living at rest that a player stands in are woken (LivingEntity.pushEntities finds it).
void Game::wake_at_players() {
    const u32 np = static_cast<u32>(players_.size());
    for (u32 pi = 0; pi < np; ++pi)
        if (!players_[pi].spectator())  // (it pushes nothing: Player.aiStep)
            wake_touching(world::entity_box(ents_.x[pi], ents_.y[pi], ents_.z[pi], player_width(ents_.pose[pi]),
                                            player_height(ents_.pose[pi])),
                          kNone);
}

// LivingEntity.pushEntities: whatever can be pushed and touches this entity's box pushes it,
// and is pushed by it (doPush(e) is e.push(this)). `row` is the pusher: a mob, or a player.
//
// Vanilla takes the others in the order its entity sections hand them out; here they come in
// the order of the grid's cells. With one neighbour that is the same thing; with several the
// impulses are added up in another order and may differ in their last bit.
//
// What a player is pushed by goes to its velocity on the server, which it is told by when it is hit (its client pushes it
// about by itself). Left out: players that push each other. Vanilla has them do so, every tick, and tells whoever sees them
// each new velocity: a crowd that stands in itself would cost a look at the grid, a travel and a packet a viewer for every
// one of it, and each tick.
bool Game::push_entities(u32 row, float width, float height) {
    // (Of what flies a bat pushes nobody - "pushEntities() {}" -, a parrot no player, and a vex nothing: it has no physics while
    // it ticks, which Entity.push asks of both. But a crowd it is in crams it.)
    // (And by the option entities.push nobody pushes anybody: no grid is walked.)
    const u8 pushes = gp::kFlight[ents_.type[row]].pushes;
    if (UNLIKELY(pushes == gp::kPushesNobody || !has_.push)) return false;
    // (A player from where its own travel has just taken it: it is put back behind this.)
    double at[3] = {ents_.x[row], ents_.y[row], ents_.z[row]};
    if (row < players_.size()) std::copy_n(players_[row].own.at, 3, at);
    const world::Aabb box =
        row < players_.size() ? world::entity_box(at[0], at[1], at[2], width, height) : box_of(row, {width, height, 0.0f});
    const double reach = static_cast<double>(push_half_width_);
    push_scratch_.clear();
    // (Nobody's box reaches further to its side than that, so who is not even so near touches nothing: a cell is four blocks
    // wide, and in a herd most of those in it are asked no more than where they are. A hair more, for how a sum is rounded.)
    const double near_x0 = box.min[0] - reach - 1.0E-3, near_x1 = box.max[0] + reach + 1.0E-3;
    const double near_z0 = box.min[2] - reach - 1.0E-3, near_z1 = box.max[2] + reach + 1.0E-3;
    push_grid_.for_each(push_cell_of(box.min[0] - reach), push_cell_of(box.min[2] - reach), push_cell_of(box.max[0] + reach),
                        push_cell_of(box.max[2] + reach), [&](u32 slot) {
                            const u32 other = ents_.by_slot(slot);
                            const double x = ents_.x[other], z = ents_.z[other];
                            if ((x > near_x0) & (x < near_x1) & (z > near_z0) & (z < near_z1)) push_scratch_.push_back(slot);
                        });
    const u32 np = static_cast<u32>(players_.size());
    const u32 self = ents_.slot[row];
    // (Nobody but itself - or not even that: a player is in the cell its client is in, and a throw may have taken it to
    // the next.)
    if (LIKELY(push_scratch_.empty() || (push_scratch_.size() == 1 && push_scratch_[0] == self))) return false;
    // LivingEntity.isPushable: "if (!isAlwaysTicking() && !level.isPositionEntityTicking(blockPosition())) return false" -
    // whoever stands where nothing ticks is pushed by nobody: it would gather what it is given, and be off with all of it
    // the day its chunk ticks. (A player always ticks.) Asked once a chunk: a crowd is as a rule in one.
    i32 asked_x = 0, asked_z = 0;
    bool asked = false, ticks = false;
    const auto ticks_there = [&](u32 who) {
        const i32 cx = chunk_of(ents_.x[who]), cz = chunk_of(ents_.z[who]);
        if (UNLIKELY(!asked || cx != asked_x || cz != asked_z)) {
            const world::Chunk* chunk = world_.find(cx, cz);
            asked = true, asked_x = cx, asked_z = cz;
            ticks = chunk != nullptr && chunk->entity_ticking();
        }
        return ticks;
    };
    // (AbstractHorse.isPushable is "!isVehicle()": it asks neither that, nor whether the horse lives.)
    const auto anyhow = [&](u32 who) { return gp::kEntity[ents_.type[who]].pushed_anyhow; };
    // Level.getPushableEntities: who touches its box and can be pushed (EntitySelector.pushableBy) - by it, as far as their teams
    // go: asked last, and only where a team has a rule of its own (Team.CollisionRule).
    u32 own_team = 0;
    if (UNLIKELY(teams_hold_)) {
        own_team = team_of(row);
        if (teams_.view->teams[own_team].collision == Team::kPushNever) return false;
    }
    usize touching = 0;
    for (const u32 slot : push_scratch_) {
        const u32 other = ents_.by_slot(slot);
        if (other == row) continue;
        // LivingEntity.isPushable: "... && !onClimbable()": a spider at a wall, a player on a ladder
        // (- but a parrot, whose own asks nothing) - and "isPushable() { return false; }": a bat
        if (UNLIKELY(movers_[slot].body.climbs) && !anyhow(other)) continue;
        if (UNLIKELY(gp::kFlight[ents_.type[other]].never_pushed)) continue;
        if (other < np) {
            if (players_[other].spectator()) continue;  // NO_SPECTATORS
        } else {
            // LivingEntity.isPushable; an armor stand is not. (A dragon can be, and is one of so many that touch it.) And a
            // boat's and a cart's: always.
            const u8 kind = movers_[slot].kind;
            if (kind != gp::kMoverLiving && kind != gp::kMoverBoat && kind != gp::kMoverMinecart &&
                (LIKELY(kind != gp::kMoverDragon) || out_of_sections(other, box)))
                continue;
        }
        // (A young one is the box it is now, a shulker the one its lid makes of it.)
        if (!world::intersects(box, box_of(other))) continue;
        if (UNLIKELY(sized_by_class(ents_.type[other])) && !in_search(other, box)) continue;  // (as wide as a dragon, some)
        const auto its = hooks_of(ents_.type[other]).pushable;
        const Answer says = LIKELY(its == nullptr) ? Answer::kSuper : its(*this, other);
        if (UNLIKELY(says == Answer::kNo)) continue;
        // isPushable: "isAlive() && ..."
        if (UNLIKELY(dead_or_dying(other)) && says == Answer::kSuper && !anyhow(other)) continue;
        if (UNLIKELY(creaking_frozen(other))) continue;  // Creaking.isPushable: "super.isPushable() && canMove()"
        if (other >= np && UNLIKELY(!ticks_there(other)) && !anyhow(other)) continue;
        if (UNLIKELY(teams_hold_)) {
            const u32 its_team = team_of(other);
            if (!rules_let_push(teams_.view->teams[own_team].collision, teams_.view->teams[its_team].collision,
                                own_team != 0 && own_team == its_team))
                continue;
        }
        push_scratch_[touching++] = slot;
    }
    if (touching == 0) return false;
    // Cramming: with as many of them as the rule max_entity_cramming says or more - 0: never -, one time in four, it is hurt.
    const bool crams = max_entity_cramming_ > 0;
    const usize most = static_cast<usize>(max_entity_cramming_) - 1;
    // ("int count = 0; for (Entity entity : pushableEntities) if (!entity.isPassenger()) ++count": who rides crams nobody.)
    const auto on_foot = [&] {
        if (LIKELY(ents_.riding.none())) return touching;
        return static_cast<usize>(std::count_if(push_scratch_.begin(),
                                                push_scratch_.begin() + static_cast<std::ptrdiff_t>(touching),
                                                [&](u32 slot) { return !is_passenger(ents_.by_slot(slot)); }));
    };
    // (Each of them draws for that in every tick, and so none of them rests - though they stand in the very same place, too close
    // for an impulse, and nothing moves any of them.)
    const bool crowded = UNLIKELY(crams && touching > most);
    if (UNLIKELY(crowded))
        for (usize i = 0; i < touching; ++i) wake(push_scratch_[i]);
    if (UNLIKELY(crowded) && random_int(4) == 0 && on_foot() > most) {
        cram_scratch_.assign(push_scratch_.begin(), push_scratch_.begin() + static_cast<std::ptrdiff_t>(touching));
        hurt(row, entity::damage_of(gen::damage::kCramming), 6.0f);  // (which may drop things, and tick nothing)
        if ((row = ents_.by_slot(self)) == kNone) return true;
        push_scratch_.assign(cram_scratch_.begin(), cram_scratch_.end());
    }
    bool pushed = crowded;
    // (Its own tick may have taken it over the border.)
    const ClassHooks& own_code = hooks_of(ents_.type[row]);
    const Answer moves = LIKELY(own_code.pushable == nullptr) ? Answer::kSuper : own_code.pushable(*this, row);
    const bool pushable =
        moves == Answer::kSuper
            ? (!dead_or_dying(row) && !movers_[self].body.climbs && (row < np || LIKELY(ticks_there(row)))) || anyhow(row)
            : moves == Answer::kYes;
    // What a class does of whom it touches, or of who touches it, it does with every tick: neither rests, though they be in the
    // very same place, and too close for an impulse.
    if (UNLIKELY(own_code.push != nullptr || own_code.pushes != nullptr)) pushed = true;
    // ...and behind each push, what its class does of whom it pushed. False: it is gone.
    const auto was_pushed = [&](u32 slot) {
        const u32 other = ents_.by_slot(slot);
        if (const auto fn = other == kNone ? nullptr : hooks_of(ents_.type[other]).pushed; UNLIKELY(fn != nullptr)) {
            pushed = true;
            fn(*this, other, row);
            if ((row = ents_.by_slot(self)) == kNone) return false;
        }
        if (UNLIKELY(own_code.pushes != nullptr) && ents_.by_slot(slot) != kNone) {
            own_code.pushes(*this, row, ents_.by_slot(slot));
            if ((row = ents_.by_slot(self)) == kNone) return false;
        }
        return true;
    };
    for (usize i = 0; i < touching; ++i) {
        const u32 slot = push_scratch_[i];
        const u32 other = ents_.by_slot(slot);
        if (other == kNone) continue;
        if (UNLIKELY(pushes != gp::kPushesEverybody) && (pushes == gp::kPushesNothing || other < np)) continue;
        if (UNLIKELY(own_code.push != nullptr)) {
            const bool on = own_code.push(*this, row, other);
            if ((row = ents_.by_slot(self)) == kNone) return true;
            if (!on || ents_.by_slot(slot) != other) continue;
        }
        // AbstractBoat.push, AbstractMinecart.push: in ways of their own.
        if (UNLIKELY(movers_[slot].kind == gp::kMoverBoat || movers_[slot].kind == gp::kMoverMinecart)) {
            push_by(other, row);
            pushed = true;
            if (!was_pushed(slot)) return true;
            continue;
        }
        // IronGolem.doPush, before Entity's: it may take what it pushes for its target (mob_iron_golem.cpp).
        // (Setting a target makes and removes nothing: the rows stay.)
        if (UNLIKELY(ents_.type[row] == entity_type::kIronGolem)) iron_golem_pushes(row, other);
        // Entity.push(Entity), as other.push(this) - and Shulker.push(Entity) is nothing, nor is LivingEntity's of who
        // sleeps: neither is pushed. A shulker pushes who is in it in its own tick, though, and has one every tick: one that
        // rests has it again, whoever came in by itself. (Not for another shulker: between two there is nothing to push, and
        // two that touch would keep each other from ever resting.)
        const bool shulker = UNLIKELY(ents_.type[other] == entity_type::kShulker);
        if (shulker && ents_.type[row] != entity_type::kShulker) wake(slot);
        // Entity.push(Entity): "if (!isPassengerOfSameVehicle(entity) && !entity.noPhysics && !this.noPhysics)" - nobody pushes a
        // dragon, nor it anybody -, and LivingEntity's, "if (!isSleeping())". (And no player is pushed by another: see above.)
        const bool apart = shulker || UNLIKELY(movers_[slot].kind == gp::kMoverDragon) || (row < np && other < np) ||
                           UNLIKELY(sleeping(other)) || (UNLIKELY(ents_.mounted(other)) && same_vehicle(other, row));
        const double from[3] = {ents_.x[other], ents_.y[other], ents_.z[other]};
        double xa, za;
        if (LIKELY(!apart) && phys::push_impulse(from, at, xa, za)) {
            // "if (!isVehicle() && isPushable()) push(...)", of either
            if (LIKELY(!is_vehicle(other))) push(other, -xa, 0.0, -za);
            if (pushable && LIKELY(!is_vehicle(row))) push(row, xa, 0.0, za);
            pushed = true;
        }
        // (Whatever came of that: a method that goes on behind "super.push(..)", "super.doPush(..)" does so of who sleeps, too,
        // of who sits on what it sits on, and of who is too close for an impulse.)
        if (!was_pushed(slot)) return true;
    }
    return pushed;
}

// ---------------------------------------------------------------------------- where the pushable are

// How far to its side anything of a type may reach from where it is: half its width - and a shulker, open at a wall, a block
// out of its own (shulker_box).
// - as a painting may be four blocks wide, and a frame with a map in it is one. And a large salmon is half as large again as its
// type.
float Game::side_of(u32 type, float width) {
    if (UNLIKELY(entity::hangs(type))) return entity::is_frame(type) ? 0.5f : static_cast<float>(gen::painting::kWidest) / 2.0f;
    if (UNLIKELY(type == entity_type::kShulker)) return 1.5f;
    // (...and a slime that comes by itself is up to four times as wide as its type, which is as wide as the smallest.)
    if (UNLIKELY(CubeCode::is_cube(type))) return width * 2.0f;
    return UNLIKELY(type == entity_type::kSalmon) ? width * 0.75f : width / 2.0f;
}

// One of this type left a grid, whose searches reach as far as the widest in it does (`widest`). If it was the last of a type
// as wide as any, they reach no further from here on than who is left - else one shulker, or one giant, would have every
// search look further for as long as the server runs. (All the types there are, looked through once.) `still`: which grid.
void Game::left_grid(u32 type, float& widest, bool still) {
    count_type(type, -1);
    if (LIKELY(type_count(type) != 0 || side_of(type, entity_type::kInfo[type].width) < widest)) return;
    look_as_far(widest, still);
}

// ...as the widest of those that are left in it does.
void Game::look_as_far(float& widest, bool still) const {
    widest = still ? 0.0f : 0.3f;  // (a player's side)
    for (u32 left = 0; left < type_counts_.size(); ++left) {
        if (type_counts_[left] == 0) continue;
        const u8 mover = gp::kEntity[left].mover;
        const bool pushed = left == entity_type::kPlayer || mover == gp::kMoverLiving || mover == gp::kMoverArmorStand ||
                            mover == gp::kMoverDragon || mover == gp::kMoverBoat || mover == gp::kMoverMinecart;
        if (pushed == still) continue;
        widest = std::max(widest, side_of(left, entity_type::kInfo[left].width));
    }
    if (UNLIKELY(!still && !wide_.empty()))
        for (const u32 slot : wide_) widest = std::max(widest, size_of(ents_.by_slot(slot)).width / 2.0f);
}

// One that something moves, and whose class says how large it is (ClassHooks::size), is said to be another size: whoever looks
// for it by its box looks as far as it reaches by now. One that is wider than anything of its type is by itself - a slime that a
// command made of size a hundred - has every search look so far for as long as it is there, and so large.
void Game::grew_wider(u32 row) {
    const u32 slot = ents_.slot[row], type = ents_.type[row];
    if (slot >= movers_.size() || !movers_[slot].in_grid) return;
    const bool wide = size_of(row).width / 2.0f > side_of(type, entity_type::kInfo[type].width);
    const auto at = std::find(wide_.begin(), wide_.end(), slot);
    if (at != wide_.end()) {
        if (!wide) wide_.erase(at);
        look_as_far(push_half_width_, false);
    } else if (UNLIKELY(wide)) {
        wide_.push_back(slot);
        look_as_far(push_half_width_, false);
    }
}

// Mobs and players, and boats and carts, by 4-block cell: who could be touching whom.
void Game::enter_push_grid(u32 slot, double x, double z, float width) {
    if (slot >= movers_.size()) movers_.resize(std::max<usize>(ents_.slot_count(), slot + 1));
    Mover& mv = movers_[slot];
    mv.gx = push_cell_of(x), mv.gz = push_cell_of(z);
    mv.cell = push_grid_.add(mv.gx, mv.gz, slot);
    mv.in_grid = true;
    const u32 type = ents_.type[ents_.by_slot(slot)];
    count_type(type, 1);
    push_half_width_ = std::max(push_half_width_, side_of(type, width));
    if (UNLIKELY(entity_type::kInfo[type].solid)) enter_wall_grid(slot), wake_at_wall(ents_.by_slot(slot));
    if (UNLIKELY(hooks_of(type).ear != nullptr)) enter_mob_ears(slot, mob_listener(type));  // (one that listens: game_events.cpp)
}

void Game::leave_push_grid(u32 slot) {
    if (slot >= movers_.size() || !movers_[slot].in_grid) return;
    Mover& mv = movers_[slot];
    if (UNLIKELY(mv.wall != kNone)) leave_wall_grid(slot);
    if (UNLIKELY(mv.ear != kNone)) leave_mob_ears(slot, mob_listener(ents_.type[ents_.by_slot(slot)]));
    const u32 filler = push_grid_.remove(mv.gx, mv.gz, mv.cell);
    if (filler != ~0u) movers_[filler].cell = mv.cell;
    mv.in_grid = false;
    const bool wide = UNLIKELY(!wide_.empty()) && std::erase(wide_, slot) != 0;
    if (const u32 row = ents_.by_slot(slot); row != kNone) left_grid(ents_.type[row], push_half_width_, false);
    if (UNLIKELY(wide)) look_as_far(push_half_width_, false);
}

void Game::move_in_push_grid(u32 slot, double x, double z) {
    Mover& mv = movers_[slot];
    const i32 gx = push_cell_of(x), gz = push_cell_of(z);
    if (LIKELY(gx == mv.gx && gz == mv.gz) || !mv.in_grid) return;
    const bool wall = mv.wall != kNone;
    if (UNLIKELY(wall)) leave_wall_grid(slot);
    // (Who listens is listed by its column of chunks: four cells of this grid.)
    const bool listens = mv.ear != kNone && ((gx ^ mv.gx) >> 2 | (gz ^ mv.gz) >> 2) != 0;
    const Listeners::Kind kind = UNLIKELY(listens) ? mob_listener(ents_.type[ents_.by_slot(slot)]) : Listeners::kKinds;
    if (UNLIKELY(listens)) leave_mob_ears(slot, kind);
    const u32 filler = push_grid_.remove(mv.gx, mv.gz, mv.cell);
    if (filler != ~0u) movers_[filler].cell = mv.cell;
    mv.gx = gx, mv.gz = gz;
    mv.cell = push_grid_.add(gx, gz, slot);
    if (UNLIKELY(wall)) enter_wall_grid(slot);
    if (UNLIKELY(listens)) enter_mob_ears(slot, kind);
}

// ---------------------------------------------------------------------------- who is a wall

// Who is a wall to whatever moves (Entity.canBeCollidedWith: a shulker, a boat - gen::entity_type::Info::solid -, and whoever is
// one at times: be_wall) is in a grid of its own beside the one it is found in for everything else, in the same cell of either:
// every move asks for these, and for nobody else.
void Game::enter_wall_grid(u32 slot) {
    Mover& mv = movers_[slot];
    mv.wall = wall_grid_.add(mv.gx, mv.gz, slot);
}

void Game::leave_wall_grid(u32 slot) {
    Mover& mv = movers_[slot];
    const u32 filler = wall_grid_.remove(mv.gx, mv.gz, mv.wall);
    if (filler != ~0u) movers_[filler].wall = mv.wall;
    mv.wall = kNone;
}

// One that is a wall now and not then (ClassHooks::solid, which says to whom) may be one to somebody from now on, or is one to
// nobody. Its class says so wherever that changes: whoever is among the walls costs every move about it.
void Game::be_wall(u32 row, bool on) {
    DCHECK(!on || static_cast<double>(size_of(row).width) / 2.0 <= kWallReach);  // (else nobody finds it by its rim: wall_boxes)
    const u32 slot = ents_.slot[row];
    if (slot >= movers_.size() || !(movers_[slot].in_grid || movers_[slot].in_still_grid) || (movers_[slot].wall != kNone) == on)
        return;
    if (!on) return leave_wall_grid(slot);
    enter_wall_grid(slot);
    wake_at_wall(row);
}

// EntityGetter.getEntityCollisions(source, area): is anybody who is a wall in `area` - but the one in the slot `but` -, and
// where (`boxes`, if they are wanted)? "getEntities(source, area.inflate(1.0E-7), NO_SPECTATORS.and(source == null ?
// CAN_BE_COLLIDED_WITH : source::canCollideWith))", each box as it is now. (Entity.canCollideWith: "canBeCollidedWith(this) &&
// !isPassengerOfSameVehicle(entity)".)
// A boat and a cart are stopped by whoever can be pushed, too, but by nobody who sits on them (AbstractBoat.canVehicleCollide:
// "(entity.canBeCollidedWith(vehicle) || entity.isPushable()) && !vehicle.isPassengerOfSameVehicle(entity)") - who for his part
// is not stopped by them (Entity.canCollideWith).
bool Game::walls_in(const world::Aabb& area, u32 but, std::vector<world::Aabb>* boxes) const {
    if (UNLIKELY(collides_with_all(but))) {
        std::vector<u32>& met = wall_scratch_;
        met.clear();
        pushables_in(world::inflated(area, 1.0E-7, 1.0E-7, 1.0E-7), but, met);
        bool any = false;
        for (const u32 slot : met) {
            const u32 row = ents_.by_slot(slot);
            if (ents_.riding.same_vehicle(but, slot) || entity_type::kInfo[ents_.type[row]].solid) continue;  // (a wall: below)
            any = true;
            if (boxes) boxes->push_back(box_of(row));
        }
        if (any && !boxes) return true;
        return wall_boxes(area, but, boxes) || any;
    }
    return wall_boxes(area, but, boxes);
}

bool Game::collides_with_all(u32 slot) const {
    const u32 row = ents_.by_slot(slot);
    return row != kNone && entity::is_hull(ents_.type[row]);
}

bool Game::wall_boxes(const world::Aabb& area, u32 but, std::vector<world::Aabb>* boxes) const {
    if (LIKELY(wall_grid_.size() == 0)) return false;
    // How far a box of theirs may reach from where its entity is (side_of) - of a type that is one always; who is one at times
    // is asked by be_wall. (A shulker's, open at a wall: a block and a half.)
    constexpr double kReach = kWallReach;
    static_assert([] {
        for (const entity_type::Info& info : entity_type::kInfo)
            if (info.solid && static_cast<double>(info.width / 2.0f) > kWallReach) return false;
        return true;
    }());
    const world::Aabb wide = world::inflated(area, 1.0E-7, 1.0E-7, 1.0E-7);
    bool found = false;
    wall_grid_.for_each(push_cell_of(wide.min[0] - kReach), push_cell_of(wide.min[2] - kReach),
                        push_cell_of(wide.max[0] + kReach), push_cell_of(wide.max[2] + kReach), [&](u32 slot) {
                            if (slot == but) return;
                            const u32 row = ents_.by_slot(slot);
                            if (UNLIKELY(ents_.mounted(row)) && ents_.riding.same_vehicle(slot, but)) return;
                            if (out_of_search(ents_.y[row], wide.max[1])) return;
                            // Shulker.canBeCollidedWith: "isAlive()"; AbstractBoat's: always.
                            if (entity_type::kInfo[ents_.type[row]].living && !alive(row)) return;
                            const world::Aabb box = box_of(row);
                            if (!world::intersects(wide, box)) return;
                            if (const auto fn = hooks_of(ents_.type[row]).solid;
                                UNLIKELY(fn != nullptr) && !fn(*this, row, ents_.by_slot(but)))
                                return;
                            found = true;
                            if (boxes) boxes->push_back(box);
                        });
    return found;
}

// CollisionGetter.noCollision(entity, box): no block's collision shape reaches into the box, and nobody who is a wall (`but`:
// the slot of the entity that asks) - and, of an entity that asks, the world border does not, where it is near that one
// (noBorderCollision: of nobody in particular, "if (entity == null) return true").
bool Game::no_collision(const world::Aabb& box, u32 but, world::Who who) const {
    if (!world::no_collision(world_, box, world::kAskSections, who) || walls_in(box, but)) return false;
    const u32 row = but == kNone ? kNone : ents_.by_slot(but);
    return row == kNone || LIKELY(!world::border_meets(world_.border(), ents_.x[row], ents_.z[row], box));
}

// Somebody who is a wall is where it was not: an item at rest that it is in now has its own tick again, and looks for a way out
// (ItemEntity.tick: noPhysics). When it goes nobody has to be told: what it holds up or stops is never at rest.
void Game::wake_at_wall(u32 row) {
    const PoseSize size = size_of(row);
    if (LIKELY(size.width <= 3.0f)) return wake_near({floor_int(ents_.x[row]), floor_int(ents_.y[row]), floor_int(ents_.z[row])});
    // (One that is wider than what lies about a block: every item in its box - unless it is a wall to its own kind alone.)
    if (LIKELY(asleep_ == asleep_living_)) return;
    if (const auto fn = hooks_of(ents_.type[row]).solid; UNLIKELY(fn != nullptr) && !fn(*this, row, kNone)) return;
    const world::Aabb box = box_of(row, size);
    const double side = static_cast<double>(phys::kItem.width) / 2.0;
    item_grid_.for_each(item_cell_of(box.min[0] - side), item_cell_of(box.min[2] - side), item_cell_of(box.max[0] + side),
                        item_cell_of(box.max[2] + side), [&](u32 slot) {
                            if (movers_[slot].asleep && world::intersects(box, box_of(ents_.by_slot(slot)))) wake(slot);
                        });
}

}  // namespace server
