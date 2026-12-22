// SPDX-License-Identifier: GPL-3.0-or-later
// The goat (net.minecraft.world.entity.animal.goat.Goat, GoatAi, 26.3): an animal with a Brain that jumps far
// (server/mobs/behaviors_jump.cpp) and rams. Its brain's rows are generated (gen_brains.BRAINS) and most of their kinds
// are every animal's (server/mobs/behaviors_core.cpp); what is its class's own is here, each function named for the
// method it follows:
//   PrepareRamNearestTarget       it finds somebody to ram and a place to start from, goes there, and lowers its head
//   RamTarget                     the charge: whom it hits, the blow, the blocks its horns break on
//   GoatAi.RAM_TARGET_CONDITIONS, initMemories, updateActivity, and what its activities are made with
//   NearestItemSensor             (SensorType.NEAREST_ITEMS: of the brains that are built, only a goat's has it)
//   Goat.finalizeSpawn, getBreedOffspring (Game::offspring_of), ageBoundaryReached, dropHorn, createHorn,
//   playEatingSound, setYHeadRot, and its tag
//
// Whether it screams, and which horns it has lost, are three bits of Cold::state (entity::goat).
//
// What is NOT here:
//   * the lowering of its head (isLoweringHead, lowerHeadTick, getRammingXHeadRot): a client's, which is told when it
//     begins and when it ends - the entity events 58 and 59;
//   * Goat.playStepSound: no mob's footsteps are heard here;
//   * the world's border ("level.getWorldBorder().isWithinBounds(target.getBoundingBox())"): it is not built;
//   * the game rule mob_griefing, which is on: with it, an armor stand is rammed too;
//   * the game events (nothing listens).
#include <algorithm>
#include <cmath>

#include "server/mobs/behaviors.hpp"

#include "ai/control.hpp"
#include "ai/navigation.hpp"
#include "server/items/loot.hpp"
#include "worldgen/random.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace attr = entity::attr;
namespace dmg = proto::gen::damage;
namespace ed = proto::gen::entity_data;
namespace fx = proto::gen::effect;
namespace goat = entity::goat;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr u8 kLowerHead = 58, kRaiseHead = 59;  // Goat.handleEntityEvent

struct Range {  // UniformInt
    i32 least, most;
};
constexpr Range kLongJumps{600, 1200};    // GoatAi.TIME_BETWEEN_LONG_JUMPS
constexpr Range kRams{600, 6000};         // ...TIME_BETWEEN_RAMS
constexpr Range kScreamerRams{100, 300};  // ...TIME_BETWEEN_RAMS_SCREAMER

}  // namespace

// ---------------------------------------------------------------------------- PrepareRamNearestTarget

// GoatAi.RAM_TARGET_CONDITIONS: "TargetingConditions.forCombat().selector(...)" - of no range, so whoever it sees that may
// be attacked, but no goat.
bool Behaviors::ram_would_hit(T& t, u32 target) {
    if (t.g.ents_.type[target] == entity_type::kGoat) return false;
    Game::Targeting how;
    how.combat = true;
    return t.g.can_target(t, target, how);
}

// calculateRammingStartPosition: from the block the target is in - if a goat could stand in it - to the north, the east,
// the south and the west (Direction.Plane.HORIZONTAL), each way as far as it could stand in every block, seven at the
// most; of the ends of those that are four away or more, the nearest to it that it has a path to. False: there is none.
// (isWalkableBlock: "getNavigation().isStableDestination(targetPos) && getPathfindingMalus(getPathTypeStatic(body,
// targetPos)) == 0.0f" - of what walks, what a long jump asks of where it lands.)
bool Behaviors::ram_start_position(T& t, const Row& row, BlockPos target, BlockPos& out) {
    if (!long_jump_lands(t, target)) return false;
    static constexpr i32 kWays[4][2] = {{0, -1}, {1, 0}, {0, 1}, {-1, 0}};
    const i32 at[3] = {floor_int(t.self.x), floor_int(t.self.y), floor_int(t.self.z)};
    struct {
        double distance;  // "Comparator.comparingDouble(body.blockPosition()::distSqr)"
        BlockPos pos;
    } ends[4];
    u32 n = 0;
    for (const auto& way : kWays) {
        BlockPos end = target;
        i32 steps = 0;
        for (; steps < row.n[1]; ++steps) {
            const BlockPos next{end.x + way[0], end.y, end.z + way[1]};
            if (!long_jump_lands(t, next)) break;
            end = next;
        }
        if (steps < row.n[0]) continue;
        const double dx = static_cast<double>(at[0]) - static_cast<double>(end.x);
        const double dy = static_cast<double>(at[1]) - static_cast<double>(end.y);
        const double dz = static_cast<double>(at[2]) - static_cast<double>(end.z);
        const double distance = dx * dx + dy * dy + dz * dz;
        u32 k = n++;  // (a sort that keeps two as near in the order they were found in)
        for (; k > 0 && ends[k - 1].distance > distance; --k) ends[k] = ends[k - 1];
        ends[k] = {distance, end};
    }
    for (u32 i = 0; i < n; ++i) {
        ai::Path* path = ai::nav_create_path(t.mind, t.self, t.env, ends[i].pos, 0);
        const bool reached = path && path->reached;
        if (path && path != t.mind.nav.path) t.env.pool.drop(path);
        if (!reached) continue;
        out = ends[i].pos;
        return true;
    }
    return false;
}

// chooseRamPosition: it is not in its place yet, whatever it was before; and there is somebody to ram, or nobody.
void Behaviors::ram_choose(T& t, const Row& row, PrepareRamState& s, u32 target) {
    const Game& g = t.g;
    s.has_reached = false;
    s.at = {floor_int(g.ents_.x[target]), floor_int(g.ents_.y[target]), floor_int(g.ents_.z[target])};
    s.target = g.ents_.handle(target);
    s.has_candidate = ram_start_position(t, row, s.at, s.from);
}

// start: the nearest of those it sees that it would ram. (With nobody to be seen it keeps whom it had: a preparation that was
// broken off left them there - and goes on for them, if they live.)
void Behaviors::prepare_ram_start(T& t, const Row& row, void* state) {
    const u32 target = visible_closest(t, [&](u32 who) { return ram_would_hit(t, who); });
    if (target != kNone) ram_choose(t, row, *static_cast<PrepareRamState*>(state), target);
}

// canStillUse: "ramCandidate.isPresent() && ramCandidate.get().getTarget().isAlive()"
bool Behaviors::prepare_ram_can_still_use(T& t, const Row&, void* state) {
    const PrepareRamState& s = *static_cast<const PrepareRamState*>(state);
    if (!s.has_candidate) return false;
    const u32 target = t.g.ents_.resolve(s.target);
    return target != kNone && t.g.health(target) > 0.0f;
}

// tick: it goes to where it will start from, and looks at whom it is for. One that is not in its block any more is
// chosen for anew, with the head up; there and with them where they were, its head is down - it says so every tick - and
// twenty ticks later it is off, to the edge of their block that is the further one from it (getEdgeOfBlock).
void Behaviors::prepare_ram_tick(T& t, const Row& row, void* state) {
    PrepareRamState& s = *static_cast<PrepareRamState*>(state);
    if (!s.has_candidate) return;
    Game& g = t.g;
    const u32 target = g.ents_.resolve(s.target);
    if (target == kNone) return;  // (canStillUse was asked just before: it is there)
    set_walk_target(t, block_tracker(s.from), row.f[0], 0);
    set_look_target(t, entity_tracker(g, target, true));
    const BlockPos now{floor_int(g.ents_.x[target]), floor_int(g.ents_.y[target]), floor_int(g.ents_.z[target])};
    if (now != s.at) {
        g.entity_event(t.row, kRaiseHead);
        ai::nav_stop(t.mind.nav, t.env.pool);
        ram_choose(t, row, s, target);
        return;
    }
    const BlockPos here{floor_int(t.self.x), floor_int(t.self.y), floor_int(t.self.z)};
    if (here != s.from) return;
    g.entity_event(t.row, kLowerHead);
    if (!s.has_reached) s.has_reached = true, s.reached_at = t.env.game_time;
    if (t.env.game_time - s.reached_at < static_cast<i64>(row.n[2])) return;
    if (ai::Memory* m = ai::set_memory(*t.brain, *t.def, mobs::kMemoryRamTarget)) {
        // "Vec3.atBottomCenterOf(targetPos).add(0.5 * Mth.sign(targetPos.getX() - startRamPos.getX()), 0.0, ...)"
        const auto edge = [](i32 to, i32 from) {
            return static_cast<double>(to) + 0.5 + 0.5 * static_cast<double>((to > from) - (to < from));
        };
        m->v.place[0] = edge(s.at.x, here.x);
        m->v.place[1] = static_cast<double>(s.at.y);
        m->v.place[2] = edge(s.at.z, here.z);
    }
    // "level.playSound(null, body, getPrepareRamSound.apply(body), SoundSource.NEUTRAL, 1.0f, body.getVoicePitch())"
    const float higher = is_baby(g, t.row) ? 1.5f : 1.0f;
    const float pitch = (t.next_float() - t.next_float()) * 0.2f + higher;
    g.entity_sound(t.slot, g.screams(t.row) ? gen::sound::kEntityGoatScreamingPrepareRam : gen::sound::kEntityGoatPrepareRam,
                   cb::Sound::kSourceNeutral, 1.0f, pitch);
    s.has_candidate = false;
}

// stop: with nothing to charge at, its head is up again, and it is asked again in the least time there is between two
// rams (getCooldownOnFail).
void Behaviors::prepare_ram_stop(T& t, const Row&, void*) {
    if (ai::has_memory(*t.brain, *t.def, mobs::kMemoryRamTarget)) return;
    t.g.entity_event(t.row, kRaiseHead);
    ai::set_number(*t.brain, *t.def, mobs::kMemoryRamCooldownTicks, t.g.screams(t.row) ? kScreamerRams.least : kRams.least);
}

// ---------------------------------------------------------------------------- RamTarget

// checkExtraStartConditions and canStillUse: "body.getBrain().hasMemoryValue(MemoryModuleType.RAM_TARGET)"
bool Behaviors::ram_can_still_use(T& t, const Row&, void*) { return ai::has_memory(*t.brain, *t.def, mobs::kMemoryRamTarget); }

// start: the way it throws whom it hits is from where it goes to where it is - to the corner of the block it stands in
// ("new Vec3(curPos.getX() - ramTargetPos.x(), 0.0, curPos.getZ() - ramTargetPos.z()).normalize()").
void Behaviors::ram_start(T& t, const Row& row, void* state) {
    RamState& s = *static_cast<RamState*>(state);
    const ai::Memory* m = ai::memory_of(*t.brain, *t.def, mobs::kMemoryRamTarget);
    if (!m) return;
    const double to[3] = {m->v.place[0], m->v.place[1], m->v.place[2]};
    const double x = static_cast<double>(floor_int(t.self.x)) - to[0], z = static_cast<double>(floor_int(t.self.z)) - to[2];
    const double length = std::sqrt(x * x + 0.0 * 0.0 + z * z);
    const bool none = length < 9.999999747378752E-6;
    s.direction[0] = none ? 0.0 : x / length, s.direction[1] = none ? 0.0 : z / length;
    // "new WalkTarget(ramTargetPos, speed, 0)": of a Vec3 too, a BlockPosTracker of the block it is in
    set_walk_target(t, block_tracker({floor_int(to[0]), floor_int(to[1]), floor_int(to[2])}), row.f[0], 0);
}

// finishRam: its head is up, and the time to the next one is drawn (getTimeBetweenRams).
void Behaviors::ram_finish(T& t) {
    t.g.entity_event(t.row, kRaiseHead);
    const Range between = t.g.screams(t.row) ? kScreamerRams : kRams;
    ai::set_number(*t.brain, *t.def, mobs::kMemoryRamCooldownTicks, t.g.random_between(between.least, between.most));
    ai::erase_memory(*t.brain, *t.def, mobs::kMemoryRamTarget);
}

// tick, of whom it ran into: its ATTACK_DAMAGE, as a blow nobody is angry about (noAggroMobAttack) - and a throw by how fast
// it goes and by what speeds it up or slows it down, half as far for a shield. The shield is asked twice, as vanilla does:
// once by the blow, and once more here, by the same damage as an ordinary mob's attack - which wears it, and may throw who
// holds it, once more too. Then, the impact is heard.
void Behaviors::ram_hit(T& t, const Row& row, const RamState& s, u32 target) {
    Game& g = t.g;
    const entity::Handle victim = g.ents_.handle(target);
    entity::DamageSource source;
    source.type = dmg::kMobAttackNoAggro;
    source.cause = source.direct = t.slot;
    const item::ItemStack weapon = g.equipment(t.row, item::equip::kMainhand);  // (DamageSource.getWeaponItem: what it holds)
    const float damage = static_cast<float>(g.ents_.attrs.value(t.slot, attr::kAttackDamage));
    if (g.hurt(target, source, damage)) g.post_attack_effects(victim, source, &weapon);
    if (UNLIKELY((t.row = g.ents_.by_slot(t.slot)) == kNone)) return;
    // "0.25f * (float) (movementSpeedLevel - movementSlowdownLevel)" (an amplifier of -1: it has none)
    const i32 faster = g.ents_.effects.amplifier(t.slot, fx::kSpeed) + 1,
              slower = g.ents_.effects.amplifier(t.slot, fx::kSlowness) + 1;
    const float factor = ai::clamp_f(t.mind.steer.speed * 1.65f, 0.2f, 3.0f) + 0.25f * static_cast<float>(faster - slower);
    if ((target = g.ents_.resolve(victim)) != kNone) {
        source.type = dmg::kMobAttack;
        const bool shield = target < g.players_.size() && g.players_[target].use.remaining > 0 &&
                            g.apply_item_blocking(target, source, damage) > 0.0f;
        const float force = is_baby(g, t.row) ? row.f[1] : row.f[2];  // getKnockbackForce
        g.knockback(target, static_cast<double>((shield ? 0.5f : 1.0f) * factor) * static_cast<double>(force), s.direction[0],
                    s.direction[1]);
    }
    ram_finish(t);
    g.entity_sound(t.slot, g.screams(t.row) ? gen::sound::kEntityGoatScreamingRamImpact : gen::sound::kEntityGoatRamImpact,
                   cb::Sound::kSourceNeutral, 1.0f, 1.0f);
}

// hasRammedHornBreakingBlock: the block a block's length on, the way it moves over the ground, or the one above that.
bool Behaviors::ram_at_horn_breaker(const T& t) {
    const Game& g = t.g;
    const double vx = g.ents_.vx[t.row], vz = g.ents_.vz[t.row];
    const double length = std::sqrt(vx * vx + 0.0 * 0.0 + vz * vz);  // "multiply(1.0, 0.0, 1.0).normalize()"
    const bool none = length < 9.999999747378752E-6;
    const i32 x = floor_int(t.self.x + (none ? 0.0 : vx / length)), z = floor_int(t.self.z + (none ? 0.0 : vz / length));
    const i32 y = floor_int(t.self.y);
    const auto snaps = [&](i32 up) {  // "level.getBlockState(pos).is(BlockTags.SNAPS_GOAT_HORN)"
        const auto block = static_cast<unsigned short>(world::block_of(g.world_.block(x, y + up, z)));
        return std::binary_search(std::begin(mobs::kSnapsGoatHorn), std::end(mobs::kSnapsGoatHorn), block);
    };
    return snaps(0) || snaps(1);
}

// tick: whoever touches its box (the first the grids hand out, of several); else a block that breaks a horn off; else it
// ends where it was to go, or when it does not go there any more.
void Behaviors::ram_tick(T& t, const Row& row, void* state) {
    Game& g = t.g;
    const world::Aabb box = world::entity_box(t.self.x, t.self.y, t.self.z, t.self.width, t.self.height);
    u32 hit = kNone;
    const auto look = [&](u32 slot) {
        if (hit != kNone) return;
        const u32 who = g.ents_.by_slot(slot);
        if (who == kNone || who == t.row || !g.living(who) || !world::intersects(box, g.box_of(who))) return;
        if (ram_would_hit(t, who)) hit = who;
    };
    const double reach = static_cast<double>(std::max(g.push_half_width_, g.still_half_width_));
    const i32 x0 = g.push_cell_of(box.min[0] - reach), z0 = g.push_cell_of(box.min[2] - reach);
    const i32 x1 = g.push_cell_of(box.max[0] + reach), z1 = g.push_cell_of(box.max[2] + reach);
    g.push_grid_.for_each(x0, z0, x1, z1, look);
    g.still_grid_.for_each(x0, z0, x1, z1, look);
    if (hit != kNone) return ram_hit(t, row, *static_cast<const RamState*>(state), hit);
    if (ram_at_horn_breaker(t)) {
        g.entity_sound(t.slot, g.screams(t.row) ? gen::sound::kEntityGoatScreamingRamImpact : gen::sound::kEntityGoatRamImpact,
                       cb::Sound::kSourceNeutral, 1.0f, 1.0f);
        const bool dropped = g.goat_drop_horn(t.row);
        if (UNLIKELY((t.row = g.ents_.by_slot(t.slot)) == kNone)) return;
        if (dropped) g.entity_sound(t.slot, gen::sound::kEntityGoatHornBreak, cb::Sound::kSourceNeutral, 1.0f, 1.0f);
        return ram_finish(t);
    }
    // "walkTarget.isEmpty() || ramTarget.isEmpty() || walkTarget.get().getTarget().currentPosition().closerThan(
    // ramTarget.get(), 0.25)" (The middle of a block is never that near to an edge of one's floor: a ram that meets nothing
    // ends when the walk to there does, which takes WALK_TARGET away.)
    ai::Memory* walk = ai::memory_of(*t.brain, *t.def, mobs::kMemoryWalkTarget);
    const ai::Memory* ram = ai::memory_of(*t.brain, *t.def, mobs::kMemoryRamTarget);
    bool over = !walk || !ram;
    if (!over) {
        double at[3];
        current_position(g, walk->v.walk.target, at);
        const double dx = ram->v.place[0] - at[0], dy = ram->v.place[1] - at[1], dz = ram->v.place[2] - at[2];
        over = dx * dx + dy * dy + dz * dz < 0.25 * 0.25;
    }
    if (over) ram_finish(t);
}

// ---------------------------------------------------------------------------- its sensor

// NearestItemSensor.doTick: of the items that touch its box made wider by 32 to its sides and by 16 up and down, the
// nearest it would pick up (Mob.wantsToPickUp: anything), nearer than 32 and in sight. Nothing a goat does asks for that
// memory (NEAREST_VISIBLE_WANTED_ITEM: a piglin's, an allay's and a villager's behaviours do), and it is not kept in its tag:
// who can tell that it is there is an operator who is told of brains - and while nobody is, nobody is looked for.
void Behaviors::sense_items(T& t) {
    Game& g = t.g;
    ai::Brain& b = *t.brain;
    const ai::BrainDef& d = *t.def;
    const bool told = (g.debug_enabled_ >> gen::debug_subscription::kBrains & 1) != 0;
    if (LIKELY(!told)) return ai::erase_memory(b, d, mobs::kMemoryNearestVisibleWantedItem);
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
                              const double dx = t.self.x - g.ents_.x[row], dy = t.self.y - g.ents_.y[row];
                              const double dz = t.self.z - g.ents_.z[row];
                              found.push_back({dx * dx + dy * dy + dz * dz, row});
                          });
    std::stable_sort(found.begin(), found.end(),
                     [](const Game::Sensed& a, const Game::Sensed& c) { return a.distance < c.distance; });
    for (const Game::Sensed& item : found) {
        if (!(item.distance < 32.0 * 32.0)) break;
        if (!g.has_line_of_sight(t, item.row)) continue;
        return ai::set_entity(b, d, mobs::kMemoryNearestVisibleWantedItem, g.ents_.handle(item.row));
    }
    ai::erase_memory(b, d, mobs::kMemoryNearestVisibleWantedItem);
}

// ---------------------------------------------------------------------------- what it is made as

// Goat's constructor: "getNavigation().setCanFloat(true)". (What a path costs it in powder snow, and over it, is its type's:
// gen_mobs.MALUS.)
void Game::goat_made(ai::Mind& m) {
    m.nav.can_float = true;
    m.steer.floats = true;
}

// customServerAiStep, behind "getBrain().tick(level, this)": GoatAi.updateActivity - RAM, else LONG_JUMP, else IDLE.
void Game::goat_step(MobTick& t) {
    ai::set_active_to_first_valid(*t.brain, *t.def, {t.def->type->update, t.def->type->update_count});
}

// setScreamingGoat, and "entityData.set(DATA_HAS_LEFT_HORN, ...)", ...RIGHT_HORN: `what` of entity::goat, and whoever sees it
// is told.
void Game::set_goat(u32 row, u8 what, bool is) {
    const u8 had = ents_.state(row);
    ents_.set_state(row, static_cast<u8>(is ? had | what : had & ~what),
                    what == goat::kScreaming    ? ed::goat::kIsScreamingGoat
                    : what == goat::kNoLeftHorn ? ed::goat::kHasLeftHorn
                                                : ed::goat::kHasRightHorn);
}

// GoatAi.initMemories: what was drawn of its two cooldowns, to its brain. (A cooldown a tag gave it stays: of a spawn egg,
// whose tag vanilla puts over all that finalizeSpawn did, and which is on the goat already here.)
void Game::goat_cooldowns(u32 row, i32 long_jump, i32 ram) {
    ai::Mind* m = mind_of(ents_.slot[row]);
    ai::Brain* b = m ? brain_of(*m) : nullptr;
    if (!b) return;
    const ai::BrainDef& d = brain_def(b->def);
    if (!ai::has_memory(*b, d, mobs::kMemoryLongJumpCooldownTicks))
        ai::set_number(*b, d, mobs::kMemoryLongJumpCooldownTicks, long_jump);
    if (!ai::has_memory(*b, d, mobs::kMemoryRamCooldownTicks)) ai::set_number(*b, d, mobs::kMemoryRamCooldownTicks, ram);
}

// finalizeSpawn, before AgeableMob's: its cooldowns; one in fifty screams; its ATTACK_DAMAGE by its age (ageBoundaryReached:
// an attribute that is asked for is there from then on, and saved); and of the grown ones - which it is asked of: what
// makes it young comes after - one in ten has lost a horn, the left or the right. (An egg's tag, which vanilla reads behind
// this, is on the goat already: one that it made young hits as one. What it says of its horns and its voice is put back:
// take_stack_components.)
void Game::finalize_goat(u32 row) {
    const i32 long_jump = random_between(kLongJumps.least, kLongJumps.most);
    goat_cooldowns(row, long_jump, random_between(kRams.least, kRams.most));
    set_goat(row, goat::kScreaming, random_double() < 0.02);
    goat_aged(row, Behaviors::is_baby(*this, row));
    if (static_cast<double>(random_float()) < 0.10000000149011612)
        set_goat(row, random_int(2) != 0 ? goat::kNoLeftHorn : goat::kNoRightHorn, true);
}

// getBreedOffspring(level, partner), of what it draws: its cooldowns; one of the two, and if that one screams so does it;
// else one in fifty does. (It has both horns: nothing finalizes it.)
void Game::goat_offspring(u32 row, u32 partner, Offspring& young) {
    young.long_jump = random_between(kLongJumps.least, kLongJumps.most);
    young.ram = random_between(kRams.least, kRams.most);
    const u32 like = random_int(2) != 0 ? row : partner;
    if (screams(like) || random_double() < 0.02) young.state = goat::kScreaming;
}

// ageBoundaryReached: "getAttribute(Attributes.ATTACK_DAMAGE).setBaseValue(isBaby() ? 1.0 : 2.0)"
void Game::goat_aged(u32 row, bool baby) {
    change_attribute(row, attr::kAttackDamage,
                     [&](entity::Attributes& at, u32 s) { at.set_base(s, attr::kAttackDamage, baby ? 1.0 : 2.0); });
}

// setYHeadRot, of whatever lives (Entity's own does nothing) - and of a goat, no further from where its body is than it
// turns its head: "yBodyRot + Mth.clamp(Mth.degreesDifference(yBodyRot, yHeadRot), -getMaxHeadYRot(), getMaxHeadYRot())".
// For who turns a mob from outside, a command or a tag: LookControl and BodyRotationControl write the field yHeadRot
// (ai/control.cpp).
void Game::set_head_yaw(u32 row, float yaw) {
    if (!living(row)) return;
    if (UNLIKELY(ents_.type[row] == entity_type::kGoat))
        if (const ai::Mind* m = mind_of(ents_.slot[row])) {
            const float most = static_cast<float>(mobs::kMobs[mobs::kMobOf[m->type]].max_head_y);
            yaw = m->body_yaw + ai::clamp_f(ai::wrap_degrees(yaw - m->body_yaw), -most, most);
        }
    ents_.head_yaw[row] = yaw;
}

// ---------------------------------------------------------------------------- its horns, its voice

// dropHorn: a grown one that has a horn loses one - the one it has, or either - and it flies up from where the goat
// stands, for anybody to pick up at once. False: it has none, or is too young to lose one.
// createHorn: which sound the horn makes is drawn from the instruments of its voice by a source of its own, which begins at
// the hash of the goat's UUID ("RandomSource.createThreadLocalInstance(getUUID().hashCode())",
// "HolderSet.getRandomElement": nextInt of how many the tag has) - so both horns of a goat sound alike.
bool Game::goat_drop_horn(u32 row) {
    const u8 state = ents_.state(row);
    const bool left = !(state & goat::kNoLeftHorn), right = !(state & goat::kNoRightHorn);
    if (Behaviors::is_baby(*this, row) || (!left && !right)) return false;
    const bool lose_left = left && (!right || random_int(2) != 0);
    set_goat(row, lose_left ? goat::kNoLeftHorn : goat::kNoRightHorn, true);
    const std::span<const unsigned char> horns =
        screams(row) ? std::span<const unsigned char>{mobs::kScreamingGoatHorns} : mobs::kRegularGoatHorns;
    worldgen::LegacyRandom of_its_own(static_cast<i64>(java_hash(ents_.uuid[row])));
    const u32 instrument = horns[static_cast<u32>(of_its_own.next_int(static_cast<i32>(horns.size())))];
    // "(double) Mth.randomBetween(random, -0.2f, 0.2f)": "nextFloat() * (max - min) + min"
    const double dx = static_cast<double>(random_float() * (0.2f - -0.2f) + -0.2f);
    const double dy = static_cast<double>(random_float() * (0.7f - 0.3f) + 0.3f);
    const double dz = static_cast<double>(random_float() * (0.2f - -0.2f) + -0.2f);
    spawn_item(loot::goat_horn(instrument), ents_.x[row], ents_.y[row], ents_.z[row], dx, dy, dz, 0);
    return true;
}

// playEatingSound: "level().playSound(null, this, ..., SoundSource.NEUTRAL, 1.0f, Mth.randomBetween(level().getRandom(),
// 0.8f, 1.2f))"
void Game::goat_eats(u32 row) {
    const float pitch = random_float() * (1.2f - 0.8f) + 0.8f;
    entity_sound(ents_.slot[row], screams(row) ? gen::sound::kEntityGoatScreamingEat : gen::sound::kEntityGoatEat,
                 cb::Sound::kSourceNeutral, 1.0f, pitch);
}

// ---------------------------------------------------------------------------- its tag

// Goat.addAdditionalSaveData. `all`: every key, as `/data get` shows them; else what a chunk's bytes need.
void Game::write_goat_tag(u32 row, nbt::Writer& w, bool all) const {
    if (ents_.type[row] != entity_type::kGoat) return;
    const u8 state = ents_.state(row);
    if (all || (state & goat::kScreaming)) w.put_byte("IsScreamingGoat", (state & goat::kScreaming) != 0);
    if (all || (state & goat::kNoLeftHorn)) w.put_byte("HasLeftHorn", !(state & goat::kNoLeftHorn));
    if (all || (state & goat::kNoRightHorn)) w.put_byte("HasRightHorn", !(state & goat::kNoRightHorn));
}

}  // namespace server
