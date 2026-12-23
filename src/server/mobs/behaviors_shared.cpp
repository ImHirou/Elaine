// SPDX-License-Identifier: GPL-3.0-or-later
// What more than one of the Brains has (net.minecraft.world.entity.ai.behavior and .sensing, 26.3), each read from the jar:
//   InteractWithDoor                 it opens the doors its path leads through, and shuts them behind it
//   GoToWantedItem                   it goes to the item it wants (NEAREST_VISIBLE_WANTED_ITEM)
//   InteractWith                     it goes to one of a kind that it is to deal with
//   SetLookAndInteract               ...or looks at one that is near
//   GoToTargetLocation               it goes to about where a memory says something is
//   StopBeingAngryIfTargetDead       it forgets whom it was angry at, once that one is dead
//   StrollToPoi, StrollAroundPoi     it keeps coming back to a place it remembers, and walks about near it
//   StrollToPoiList                  ...and to one of several
//   UpdateActivityFromSchedule       it does what the time of day has for it
//   NearestItemSensor                the nearest item it sees and would pick up
// and what they, and whoever comes next, ask of a mob: who a UUID is, whether it would pick something up. TriggerGate and
// BehaviorBuilder.sequence are shapes of the engine's (ai/brain.hpp). docs/conventions/mob-brains.md, "What brains share", says
// how each is entered.
//
// What is NOT here:
//   * the world border (GoToWantedItem: "getWorldBorder().isWithinBounds(item.blockPosition())"): there is none;
//   * the game rule forgive_dead_players (StopBeingAngryIfTargetDead): as it is made, on.
#include <algorithm>
#include <cmath>

#include "server/mobs/behaviors.hpp"

#include "base/among.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/mobs/pickup.hpp"
#include "world/shapes.hpp"

#include PROTO_GEN_SPAWNING_HPP

namespace server {

using namespace proto;

namespace {

constexpr u32 kNone = entity::kNone;

// Entity.distanceToSqr(entity)
ALWAYS_INLINE double distance_sqr(const Game::MobTick& t, const entity::Store& ents, u32 row) {
    const double dx = t.self.x - ents.x[row], dy = t.self.y - ents.y[row], dz = t.self.z - ents.z[row];
    return dx * dx + dy * dy + dz * dz;
}

ALWAYS_INLINE BlockPos block_of(const ai::PathNode& n) { return {n.x, n.y, n.z}; }
ALWAYS_INLINE BlockPos block_of(const ai::Place& p) { return {p.pos[0], p.pos[1], p.pos[2]}; }

}  // namespace

// ---------------------------------------------------------------------------- what they ask

// Level.getEntity(uuid), of a memory that is one: its row in this level, kNone where nobody here has it. (By the handle it was
// last found by, and by its UUID once that is gone: its chunk may have come since, or the player be back - Game::referred.)
u32 Behaviors::named(Game& g, ai::Named& who) {
    entity::Ref ref{who.id(), who.entity, true};
    const u32 row = g.referred(ref);
    who.entity = ref.at;
    return row;
}
// BehaviorUtils.getLivingEntityFromUUIDMemory(body, memory)
u32 Behaviors::living_named(T& t, u32 memory) {
    ai::Memory* m = ai::memory_of(*t.brain, *t.def, memory);
    const u32 row = m ? named(t.g, m->v.named) : kNone;
    return row != kNone && t.g.living(row) ? row : kNone;
}

// BehaviorUtils.setWalkAndLookTargetMemories(walker, tracker, speedModifier, closeEnoughDistance). (Of an entity that is
// "new EntityTracker(targetEntity, true)": its eyes are looked at, and walked to is the block it stands in.)
void Behaviors::walk_and_look_at(T& t, const ai::Tracker& tracker, float speed, i32 close_enough) {
    set_look_target(t, tracker);
    set_walk_target(t, tracker, speed, close_enough);
}

// Vec3i.closerToCenterThan(position, distance)
bool Behaviors::near_center(const i32 (&pos)[3], double x, double y, double z, double distance) {
    const double dx = (static_cast<double>(pos[0]) + 0.5) - x, dy = (static_cast<double>(pos[1]) + 0.5) - y;
    const double dz = (static_cast<double>(pos[2]) + 0.5) - z;
    return dx * dx + dy * dy + dz * dz < distance * distance;
}
bool Behaviors::near_center(BlockPos pos, const T& t, double distance) {
    return near_center({pos.x, pos.y, pos.z}, t.self.x, t.self.y, t.self.z, distance);
}

// AgeableMob.canBreed: "return false" - of everybody but a villager (Villager.canBreed: whoever ports it answers here).
bool Behaviors::can_breed(const Game& g, u32 row) {
    const auto fn = hooks_of(g.ents_.type[row]).can_breed;
    return fn != nullptr && fn(g, row);
}

// Mob.wantsToPickUp(level, stack), of what an item that lies there is of. (Of a class that asks more than the stack - an
// allay, a piglin, a villager: what it holds, what it remembers, the room it has - the class's own is asked here.)
bool Behaviors::wants_to_pick_up(T& t, u32 item) {
    const item::ItemStack& stack = t.g.ents_.item[item];
    if (stack.empty()) return false;
    const auto fn = hooks_of(t.mind.type).wants;
    const Answer says = fn ? fn(t.g, t.row, stack) : Answer::kSuper;
    return says == Answer::kSuper ? pickup::wants(t.type.classes, stack) : says == Answer::kYes;
}

// Mob.canPickUpLoot: "return canPickUpLoot" - and what is a class's own.
bool Behaviors::can_pick_up_loot(const T& t) {
    if (const auto fn = hooks_of(t.mind.type).picks_up) return fn(t.g, t.row);
    const entity::Cold* cold = t.g.ents_.cold(t.row);
    return cold && (cold->bits & entity::cold::kPickUpLoot);
}

// BehaviorUtils.throwItem(thrower, stack, targetPos, [throwVelocity, handYDistanceFromEye]): out of its hand, the way of the
// place - and down, where that is the place it stands at. It is an item it has thrown (setThrower). (Rows move.)
void Behaviors::throw_item(Game& g, u32 slot, item::ItemStack stack, const double (&at)[3], const double (&speed)[3],
                           float below_eyes) {
    const u32 row = g.ents_.by_slot(slot);
    const double from[3] = {g.ents_.x[row], g.ents_.y[row], g.ents_.z[row]};
    double v[3];
    pickup::throw_velocity(from, at, speed, v);
    const double hand = from[1] + static_cast<double>(g.size_of(row).eyes) - static_cast<double>(below_eyes);
    const Uuid thrower = g.ents_.uuid[row];
    const u32 item = g.spawn_item(std::move(stack), from[0], hand, from[2], v[0], v[1], v[2], 10);  // setDefaultPickUpDelay
    if (item != kNone) g.set_item_thrower(item, thrower);
}

// ---------------------------------------------------------------------------- NearestItemSensor

// doTick: of the items that touch its box made wider by 32 to its sides and by 16 up and down, the nearest it would pick up
// (Mob.wantsToPickUp), nearer than 32 and in sight. Of a brain in which nothing asks for that memory
// (gen::mobs::Brain::seeks_items: a goat's) who can tell that it is there is an operator who is told of brains - it is in no tag
// - and while nobody is, nobody is looked for.
void Behaviors::sense_items(T& t) {
    Game& g = t.g;
    ai::Brain& b = *t.brain;
    const ai::BrainDef& d = *t.def;
    const bool told = (g.debug_enabled_ >> gen::debug_subscription::kBrains & 1) != 0;
    if (LIKELY(g.item_slot_.empty()) || (!d.type->seeks_items && !told))
        return ai::erase_memory(b, d, mobs::kMemoryNearestVisibleWantedItem);
    world::Aabb box = world::entity_box(t.self.x, t.self.y, t.self.z, t.self.width, t.self.height);
    box.min[0] -= 32.0, box.min[1] -= 16.0, box.min[2] -= 32.0, box.max[0] += 32.0, box.max[1] += 16.0, box.max[2] += 32.0;
    std::vector<Game::Sensed>& found = g.sensed_;
    found.clear();
    // (The cells are by where an item stands; its box reaches half its width further.)
    constexpr double kHalf = 0.125;
    g.item_grid_.for_each(g.item_cell_of(box.min[0] - kHalf), g.item_cell_of(box.min[2] - kHalf),
                          g.item_cell_of(box.max[0] + kHalf), g.item_cell_of(box.max[2] + kHalf), [&](u32 slot) {
                              const u32 row = g.ents_.by_slot(slot);
                              if (row == kNone || !world::intersects(box, g.box_of(row))) return;
                              const double distance = distance_sqr(t, g.ents_, row);
                              // ("filter(wantsToPickUp).filter(closerThan(body, 32.0))", before the sort and not behind it: the
                              // first that is left is the same one.)
                              if (distance < 32.0 * 32.0 && wants_to_pick_up(t, row)) found.push_back({distance, row});
                          });
    std::stable_sort(found.begin(), found.end(),
                     [](const Game::Sensed& a, const Game::Sensed& c) { return a.distance < c.distance; });
    for (const Game::Sensed& item : found)
        if (g.has_line_of_sight(t, item.row))
            return ai::set_entity(b, d, mobs::kMemoryNearestVisibleWantedItem, g.ents_.handle(item.row));
    ai::erase_memory(b, d, mobs::kMemoryNearestVisibleWantedItem);
}

// ---------------------------------------------------------------------------- InteractWithDoor

// "state.is(BlockTags.MOB_INTERACTABLE_DOORS, s -> s.getBlock() instanceof DoorBlock)"; `open`: DoorBlock.isOpen(state).
bool Behaviors::interactable_door(const Game& g, BlockPos pos, bool& open) {
    const world::BlockState state = g.state_for_client(pos);
    const world::BlockInfo& info = world::block_info_of(state);
    if (LIKELY(info.kind != gen::block_kind::kDoor) ||
        !base::among(mobs::kMobInteractableDoors, static_cast<unsigned short>(world::block_of(state))))
        return false;
    open = world::shapes::flag(state, info, gen::props::door::kOpenStride);
    return true;
}

// areOtherMobsComingThroughDoor: another of its type within two blocks of the door, whose path leads through it now
// (isMobComingThroughDoor: the node it comes from or the one it goes to is the door).
bool Behaviors::comes_through(T& t, BlockPos door) {
    Game& g = t.g;
    const ai::Memory* near = ai::memory_of(*t.brain, *t.def, mobs::kMemoryNearestLivingEntities);
    if (!near) return false;
    for (u32 i = 0; i < near->v.list.count; ++i) {
        const u32 row = g.ents_.resolve(near->v.list.items[i]);
        if (row == kNone || g.ents_.type[row] != t.mind.type) continue;
        if (!near_center({door.x, door.y, door.z}, g.ents_.x[row], g.ents_.y[row], g.ents_.z[row], 2.0)) continue;
        ai::Mind* mind = g.mind_of(g.ents_.slot[row]);
        const ai::Brain* b = mind ? brain_of(*mind) : nullptr;
        if (!b || !ai::has_memory(*b, brain_def(b->def), mobs::kMemoryPath)) continue;
        const ai::Path* path = mind->nav.path;  // (that memory is the path its navigation follows)
        if (!path || path->done() || path->next == 0) continue;
        if (door == block_of(path->nodes()[path->next - 1]) || door == block_of(path->nodes()[path->next])) return true;
    }
    return false;
}

// closeDoorsThatIHaveOpenedOrPassedThrough(level, body, movingFromNode, movingToNode, doors, nearestEntities): every door it
// has opened, or come through, and is not in or at now is forgotten - and shut, if it is still a door and open, not three
// blocks off or more, and nobody of its type comes through behind it. `from`, `to`: null where there is no such node (one that
// lies down in its bed: SleepInBed.start). The set stays when nothing is left in it.
void Behaviors::close_doors(T& t, const BlockPos* from, const BlockPos* to) {
    Game& g = t.g;
    for (u32 i = 0;;) {
        ai::Memory* m = ai::memory_of(*t.brain, *t.def, mobs::kMemoryDoorsToClose);
        if (!m || i >= m->v.places.count) return;
        const ai::Place place = m->v.places.items[i];
        const BlockPos door = block_of(place);
        if ((from && *from == door) || (to && *to == door)) {
            ++i;
            continue;
        }
        ai::remove_place(m->v.places, i);
        // isDoorTooFarAway
        if (place.dimension != g.dimension_ || !near_center(door, t, 3.0)) continue;
        bool open = false;
        if (!interactable_door(g, door, open) || !open || comes_through(t, door)) continue;
        g.set_door_open(t.row, door, false);
    }
}

// Its trigger, of a mob on a path that it has begun and not ended: the doors of the node it comes from and of the one it goes
// to are opened, and remembered to be shut; and those it is past are shut. While it goes to the node it was asked at last it
// does so every tick; to another it may have gone for up to twenty ticks before it is asked again.
bool Behaviors::door_trigger(T& t, const Row&, void* state) {
    DoorState& s = *static_cast<DoorState*>(state);
    Game& g = t.g;
    const ai::Path* path = t.way().nav.path;
    if (!path || path->next == 0 || path->done()) return false;  // "path.notStarted() || path.isDone()"
    const BlockPos to = block_of(path->nodes()[path->next]), from = block_of(path->nodes()[path->next - 1]);
    // "if (Objects.equals(lastCheckedNode.get(), path.getNextNode())) remainingCooldown.setValue(20);
    //  else if (remainingCooldown.decrementAndGet() > 0) return false;"
    if (s.has_last && s.last[0] == to.x && s.last[1] == to.y && s.last[2] == to.z)
        s.cooldown = 20;
    else if (--s.cooldown > 0)
        return false;
    s.last[0] = to.x, s.last[1] = to.y, s.last[2] = to.z, s.has_last = true;
    const auto remember = [&](BlockPos door) {
        ai::add_place(*t.brain, *t.def, mobs::kMemoryDoorsToClose, {{door.x, door.y, door.z}, g.dimension_});
    };
    bool open = false;
    if (interactable_door(g, from, open)) {
        if (!open) g.set_door_open(t.row, from, true);
        remember(from);
    }
    if (interactable_door(g, to, open) && !open) {  // (one that stood open it did not open: it leaves it)
        g.set_door_open(t.row, to, true);
        remember(to);
    }
    if (ai::has_memory(*t.brain, *t.def, mobs::kMemoryDoorsToClose)) close_doors(t, &from, &to);
    return true;
}

// ---------------------------------------------------------------------------- GoToWantedItem

// Its trigger, of one that remembers an item it wants: "cooldown.isEmpty() && predicate.test(body) && item.closerThan(body,
// maxDistToWalk) && ... && body.canPickUpLoot()" - it looks at it and walks to it. (The predicate is the row's `pre`: whether
// it is asked before or behind the cooldown nobody can tell, it draws nothing.)
bool Behaviors::wanted_item_trigger(T& t, const Row& row, void*) {
    Game& g = t.g;
    const ai::Memory* m = ai::memory_of(*t.brain, *t.def, mobs::kMemoryNearestVisibleWantedItem);
    const u32 item = m ? g.ents_.resolve(m->v.entity) : kNone;
    // (Gone since the sensor looked: vanilla's walks to where it was until the sensor's next turn.)
    if (item == kNone || ai::has_memory(*t.brain, *t.def, mobs::kMemoryItemPickupCooldownTicks)) return false;
    const double far = static_cast<double>(row.n[0]);
    if (!(distance_sqr(t, g.ents_, item) < far * far) || !can_pick_up_loot(t)) return false;
    set_look_target(t, entity_tracker(g, item, true));
    set_walk_target(t, entity_tracker(g, item, false), row.f[0], 0);
    return true;
}

// ---------------------------------------------------------------------------- InteractWith, SetLookAndInteract

// InteractWith.of(type, interactionRange, [selfFilter, targetFilter,] interactionTarget, speedModifier, stopDistance), its
// trigger: does it see one of them at all, however far - then the nearest within the range is whom it is to deal with (its
// row's memory), looked at and walked to. It has triggered also when none is within the range.
bool Behaviors::interact_with_trigger(T& t, const Row& row, void*) {
    Game& g = t.g;
    const bool breeds = row.n[2] == mobs::kMeetsCanBreed;  // "AgeableMob::canBreed", of both
    if (breeds && !can_breed(g, t.row)) return false;
    const auto valid = [&](u32 who) { return g.ents_.type[who] == row.type && (!breeds || can_breed(g, who)); };
    if (visible_closest(t, valid) == kNone) return false;  // "entities.contains(isTargetValid)"
    const double far = static_cast<double>(row.n[0] * row.n[0]);
    const u32 who = visible_closest(t, [&](u32 other) { return distance_sqr(t, g.ents_, other) <= far && valid(other); });
    if (who == kNone) return true;
    ai::set_entity(*t.brain, *t.def, row.memory, g.ents_.handle(who));
    set_look_target(t, entity_tracker(g, who, true));
    set_walk_target(t, entity_tracker(g, who, false), row.f[0], row.n[1]);
    return true;
}

// SetLookAndInteract.create(type, interactionRange), its trigger
bool Behaviors::look_and_interact_trigger(T& t, const Row& row, void*) {
    Game& g = t.g;
    const double far = static_cast<double>(row.n[0] * row.n[0]);
    const u32 who =
        visible_closest(t, [&](u32 other) { return distance_sqr(t, g.ents_, other) <= far && g.ents_.type[other] == row.type; });
    if (who == kNone) return false;
    ai::set_entity(*t.brain, *t.def, mobs::kMemoryInteractionTarget, g.ents_.handle(who));
    set_look_target(t, entity_tracker(g, who, true));
    return true;
}

// ---------------------------------------------------------------------------- places

// GoToTargetLocation.create(locationMemory, closeEnoughDist, speedModifier), its trigger: further from the place than that -
// block to block - it walks to one of the nine blocks about it, and looks there.
bool Behaviors::target_location_trigger(T& t, const Row& row, void*) {
    const ai::Memory* m = ai::memory_of(*t.brain, *t.def, row.memory);
    if (!m) return false;
    const BlockPos at = m->v.pos, me{floor_int(t.self.x), floor_int(t.self.y), floor_int(t.self.z)};
    // "celebrateLocation.closerThan(body.blockPosition(), (double) closeEnoughDist)"
    const double dx = static_cast<double>(at.x) - static_cast<double>(me.x),
                 dy = static_cast<double>(at.y) - static_cast<double>(me.y);
    const double dz = static_cast<double>(at.z) - static_cast<double>(me.z), near = static_cast<double>(row.n[0]);
    if (dx * dx + dy * dy + dz * dz < near * near) return true;
    // getNearbyPos: "pos.offset(random.nextInt(3) - 1, 0, random.nextInt(3) - 1)"
    const i32 x = static_cast<i32>(t.next_int(3)) - 1, z = static_cast<i32>(t.next_int(3)) - 1;
    walk_and_look_at(t, block_tracker({java_add(at.x, x), at.y, java_add(at.z, z)}), row.f[0], row.n[0]);
    return true;
}

// StopBeingAngryIfTargetDead.create(), its trigger: whom it is angry at, if that one lives, is here, and is dead or dying -
// "filter(target -> !target.is(EntityTypes.PLAYER) || gameRules.get(FORGIVE_DEAD_PLAYERS))", which is on.
bool Behaviors::stop_being_angry_trigger(T& t, const Row&, void*) {
    const u32 who = living_named(t, mobs::kMemoryAngryAt);
    if (who != kNone && t.g.dead_or_dying(who)) ai::erase_memory(*t.brain, *t.def, mobs::kMemoryAngryAt);
    return true;
}

// StrollToPoi.create(memoryType, speedModifier, closeEnoughDist, maxDistanceFromPoi), its trigger: nearer to the place than
// that, and in its dimension, it goes there - once in eighty ticks.
bool Behaviors::stroll_to_poi_trigger(T& t, const Row& row, void* state) {
    StrollPoiState& s = *static_cast<StrollPoiState*>(state);
    const ai::Memory* m = ai::memory_of(*t.brain, *t.def, row.memory);
    if (!m) return false;
    const BlockPos at = block_of(m->v.global);
    if (m->v.global.dimension != t.g.dimension_ || !near_center(at, t, static_cast<double>(row.n[1]))) return false;
    if (t.env.game_time <= s.next_ok) return true;
    set_walk_target(t, block_tracker(at), row.f[0], row.n[0]);
    s.next_ok = t.env.game_time + 80;
    return true;
}

// StrollAroundPoi.create(memoryType, speedModifier, maxDistanceFromPoi), its trigger: as near as that to the place it walks
// somewhere on land (LandRandomPos.getPos(body, 8, 6)), once in 180 ticks - or, with nowhere to go, no more to where it did.
bool Behaviors::stroll_around_poi_trigger(T& t, const Row& row, void* state) {
    StrollPoiState& s = *static_cast<StrollPoiState*>(state);
    const ai::Memory* m = ai::memory_of(*t.brain, *t.def, row.memory);
    if (!m) return false;
    if (m->v.global.dimension != t.g.dimension_ || !near_center(block_of(m->v.global), t, static_cast<double>(row.n[0])))
        return false;
    if (t.env.game_time <= s.next_ok) return true;
    double pos[3];
    if (ai::land_random_pos(Goals::pos_ask(t), 8, 6, pos))  // "new WalkTarget(p, speedModifier, 1)": the block it is in
        set_walk_target(t, block_tracker({floor_int(pos[0]), floor_int(pos[1]), floor_int(pos[2])}), row.f[0], 1);
    else
        ai::erase_memory(*t.brain, *t.def, mobs::kMemoryWalkTarget);
    s.next_ok = t.env.game_time + 180;
    return true;
}

// StrollToPoiList.create(strollToMemoryType, speedModifier, closeEnoughDist, maxDistanceFromPoi, mustBeCloseToMemoryType), its
// trigger: one of the places, drawn - before anything else is asked -, while it is near enough to the one it keeps near.
bool Behaviors::stroll_to_poi_list_trigger(T& t, const Row& row, void* state) {
    StrollPoiState& s = *static_cast<StrollPoiState*>(state);
    const std::span<const ai::Place> places = ai::places_of(*t.brain, *t.def, row.memory);
    const ai::Memory* near = ai::memory_of(*t.brain, *t.def, row.memory2);
    if (places.empty() || !near) return false;
    const ai::Place to = places[t.next_int(static_cast<u32>(places.size()))];
    if (to.dimension != t.g.dimension_ || !near_center(block_of(near->v.global), t, static_cast<double>(row.n[1]))) return false;
    if (t.env.game_time > s.next_ok) {
        set_walk_target(t, block_tracker(block_of(to)), row.f[0], row.n[0]);
        s.next_ok = t.env.game_time + 100;
    }
    return true;
}

// UpdateActivityFromSchedule.create(), its trigger: "body.getBrain().updateActivityFromSchedule(level.environmentAttributes(),
// level.getGameTime(), body.position())".
bool Behaviors::schedule_trigger(T& t, const Row&, void*) {
    ai::update_activity_from_schedule(*t.brain, *t.def, t.env.game_time,
                                      [&] { return t.g.scheduled_activity(t.def->type->schedule); });
    return true;
}

}  // namespace server
