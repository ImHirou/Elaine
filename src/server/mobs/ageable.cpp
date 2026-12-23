// SPDX-License-Identifier: GPL-3.0-or-later
// What is not grown up: AgeableMob's age, for the kinds that can be a baby here - whatever thinks and has young
// (gen::mobs: a `baby` size), a turtle and a happy ghast, which hatch (server/blocks/eggs.cpp), a
// villager, which a village has children of, and an axolotl and a sulfur cube, which a bucket may hold young. Ports of (26.3):
//   AgeableMob (setAge, ageUp, aiStep's count towards nought, isBaby, getSpeedUpSecondsWhenFeeding), the
//   BABY_DIMENSIONS of each class, Entity.fudgePositionAfterSizeChange, refreshDimensions,
//   CollisionGetter.findFreePosition, ThrownEgg.onHit (the chicks)
//
// An age is a tick: the pass over the entities in which it is nought (entity::Cold::grows_at), and how far from
// nought it is now is counted from there - a thousand chicks cost a tick nothing until one of them grows, and
// neither do the two that were bred and are not to be again for five minutes (an age above nought).
// Vanilla counts a tick of every one, and only where it ticks. So in a chunk that is loaded and does not tick that
// pass goes along by one with each that goes by (Game::passed_by; of what the passes do not come by, ages_apart_wait), and
// who is due while it waits there is looked at again with the next (grow_up_due).
//
// What is NOT here: a baby of any other kind (its size is another body to the physics, which moves the others:
// a tag that asks for one is refused), what a small one sounds like where its kind has other sounds for it (a
// turtle). What is fed to one to grow sooner, what keeps one from growing, and breeding are an animal's
// (server/mobs/mob_animals.cpp).
#include <algorithm>
#include <utility>

#include "entity/bucketed.hpp"
#include "item/codec.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/mobs/goals.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;
namespace ed = proto::gen::entity_data;
namespace gp = proto::gen::physics;

namespace {

// Chicken.BABY_DIMENSIONS: "EntityDimensions.scalable(0.3f, 0.4f)".
constexpr float kChickWidth = 0.3f, kChickHeight = 0.4f;
constexpr i32 kBabyAge = -24000;  // AgeableMob.BABY_START_AGE

}  // namespace

// The kinds whose young there are: every animal that thinks - its class says how large one is -, what an
// egg hatches, and what a village's templates have.
bool Game::can_be_baby(u32 type) {
    if (!entity_type::kInfo[type].ageable) return false;
    if (const u8 mob = mobs::kMobOf[type]; mob != mobs::kNoMob) return mobs::kMobs[mob].baby[0] != 0.0f;
    return type == entity_type::kTurtle || type == entity_type::kHappyGhast || type == entity_type::kVillager ||
           type == entity_type::kAxolotl || type == entity_type::kSulfurCube;
}

// Whether its age is counted up while it is young (AgeableMob.canAgeUp, but for its age and what locks it): of a skeleton horse
// and a zombie horse "return false".
bool Game::grows_up(u32 type) {
    return can_be_baby(type) && type != entity_type::kSkeletonHorse && type != entity_type::kZombieHorse;
}

// Entity.getDimensions of anything: a player's are its pose's, a young one's its class's.
PoseSize Game::size_of(u32 row) const {
    if (row < players_.size()) return pose_size(ents_.pose[row]);
    const entity_type::Info& info = entity_type::kInfo[ents_.type[row]];
    if (UNLIKELY(ents_.type[row] == entity_type::kShulker)) return shulker_size(row);
    if (const entity::Cold* c = ents_.cold(row); UNLIKELY(c != nullptr) && has_own_size(row, *c)) return size_of_ageable(row);
    return {info.width, info.height, info.eye_height};
}

// Entity.getDimensions(Pose.LONG_JUMPING): Goat.getDefaultDimensions has its own - a young one's too - "scale(0.7f)" in
// that pose; to anything else that jumps far (a frog) it is a pose like any other.
PoseSize Game::long_jump_size(u32 row) const {
    if (ents_.type[row] != entity_type::kGoat) return size_of(row);
    const PoseSize its = size_by_age(row);
    return {its.width * 0.7f, its.height * 0.7f, its.eyes * 0.7f};
}

// Entity.getDimensions of what can be a baby: the size it is now.
PoseSize Game::size_of_ageable(u32 row) const {
    // LivingEntity.getDimensions: "pose == Pose.SLEEPING ? SLEEPING_DIMENSIONS : ..." - whatever it is, and at any age.
    if (UNLIKELY(ents_.pose[row] == gen::pose::kSleeping)) return pose_size(gen::pose::kSleeping);
    if (const auto fn = hooks_of(ents_.type[row]).size; UNLIKELY(fn != nullptr)) return fn(*this, row);
    if (UNLIKELY(ents_.type[row] == entity_type::kAreaEffectCloud)) {
        // AreaEffectCloud.getDimensions: "EntityDimensions.scalable(getRadius() * 2.0f, 0.5f)" - whose eyes are at 0.85 of that.
        return {ents_.cloud_radius(row) * 2.0f, 0.5f, 0.5f * 0.85f};
    }
    if (UNLIKELY(entity::is_camel(ents_.type[row]))) return camel_size(row);  // (its pose's too: server/mobs/mob_camel.cpp)
    return jumps_small(row) ? long_jump_size(row) : size_by_age(row);
}

// ...as large as it is for its age, whatever its pose - and, of a sniffer, for what it is at.
PoseSize Game::size_by_age(u32 row) const {
    const entity_type::Info& info = entity_type::kInfo[ents_.type[row]];
    const entity::Cold* c = ents_.cold(row);
    // Sniffer.DIGGING_DIMENSIONS: "scalable(SNIFFER.getWidth(), SNIFFER.getHeight() - 0.4f).withEyeHeight(0.81f)" - and
    // of a young one (none digs by itself) "scale(getAgeScale())", a half.
    if (UNLIKELY(ents_.type[row] == entity_type::kSniffer) && c && c->state == entity::sniffer::kDigging) {
        const float scale = is_small(row, *c) ? 0.5f : 1.0f;
        return {info.width * scale, (info.height - 0.4f) * scale, 0.81f * scale};
    }
    if (c && is_small(row, *c)) return young_size(ents_.type[row]);
    // (Of a salmon and of a pufferfish by what it is: "getDefaultDimensions(pose).scale(...)".)
    const float scale = UNLIKELY(sized_by_figure(ents_.type[row])) ? entity::body_scale(ents_.type[row], figure(row)) : 1.0f;
    return {info.width * scale, info.height * scale, info.eye_height * scale};
}

// ...and as large as a young one of a type is.
PoseSize Game::young_size(u32 type) {
    const entity_type::Info& info = entity_type::kInfo[type];
    // The BABY_DIMENSIONS of its class (Cow, Pig, Sheep, Chicken, MushroomCow.getDefaultDimensions; Zombie's).
    if (const u8 mob = mobs::kMobOf[type]; mob != mobs::kNoMob && mobs::kMobs[mob].baby[0] != 0.0f)
        return {mobs::kMobs[mob].baby[0], mobs::kMobs[mob].baby[1], mobs::kMobs[mob].baby[2]};
    // HappyGhast.BABY_DIMENSIONS: "getDimensions().scale(0.2375f).withEyeHeight(0.46875f)".
    if (type == entity_type::kHappyGhast) return {info.width * 0.2375f, info.height * 0.2375f, 0.46875f};
    // Villager.BABY_DIMENSIONS: "EntityDimensions.scalable(0.49f, 0.98f).withEyeHeight(0.63f)".
    if (type == entity_type::kVillager) return {0.49f, 0.98f, 0.63f};
    // ZombieVillager.BABY_DIMENSIONS: "EntityDimensions.scalable(0.49f, 0.98f).withEyeHeight(0.67f)".
    if (type == entity_type::kZombieVillager) return {0.49f, 0.98f, 0.67f};
    // Drowned.BABY_DIMENSIONS: "EntityDimensions.scalable(0.49f, 0.98f).withEyeHeight(0.775f)".
    if (type == entity_type::kDrowned) return {0.49f, 0.98f, 0.775f};
    // Axolotl.BABY_DIMENSIONS: "EntityDimensions.scalable(0.375f, 0.21f).withEyeHeight(0.09375f)".
    if (type == entity_type::kAxolotl) return {0.375f, 0.21f, 0.09375f};
    // (A sulfur cube's is by its size alone, and a young one is of size one - as every cube is here: gen_attributes.py.)
    if (type == entity_type::kSulfurCube) return {info.width, info.height, info.eye_height};
    // Turtle.BABY_DIMENSIONS: its type's, "scale(0.3f)"; anything else's are LivingEntity's: getAgeScale, a half.
    const float scale = type == entity_type::kTurtle ? 0.3f : 0.5f;
    return {info.width * scale, info.height * scale, info.eye_height * scale};
}

// Entity.getDimensions of what a tag describes and is no entity yet (a spawner looks whether there is room for it): as large as
// its type is, or as a young one where the tag says it is one (an AgeableMob's `Age`, a zombie's `IsBaby`), and a camel whose
// `LastPoseTick` is below nought lies.
PoseSize Game::size_to_be(u32 type, const entity::Cold& cold) {
    const entity_type::Info& info = entity_type::kInfo[type];
    const bool young = (cold.age < 0 && info.ageable) || (cold.monster & entity::cold::kBabyZombie);
    if (entity::is_camel(type)) return camel_size_in(cold.last_pose_tick < 0, young);
    if (young) return young_size(type);
    const float scale = entity::body_scale(type, java_add(cold.figure, entity::bucketed_of(type).standard));
    return {info.width * scale, info.height * scale, info.eye_height * scale};
}

// AgeableMob.getAge: what a tag said, or - of one that is growing up, or is counting down from having been bred -
// how far from nought it still is.
i32 Game::age_of(u32 row) const {
    const entity::Cold* c = ents_.cold(row);
    if (!c) return 0;
    if (c->grows_at == entity::kNotGrowing) return c->age;
    // The passes it has had: all there have been, and this one if one is under way (what nothing moves has its
    // turn as the pass begins).
    const u64 had = next_pass();
    if (c->age > 0) return had >= c->grows_at ? 0 : static_cast<i32>(std::min<u64>(c->grows_at - had, 0x7FFFFFFF));
    // (As far below nought as an int goes: a tag's `Age` may be the least there is.)
    return had > c->grows_at ? -1 : static_cast<i32>(-static_cast<i64>(std::min<u64>(c->grows_at + 1 - had, 1ull << 31)));
}

// AgeableMob.setAge: its age, and whether it is a baby - which whoever sees it is told (DATA_BABY_ID). One below
// nought that nothing holds back counts up a tick a pass, from its next one on (aiStep: "if (canAgeUp())" - of one that
// can be a baby: a frog's stays what it is); one above nought counts down.
// One that is a baby no more is as large as its kind is, where that fits (Entity.refreshDimensions).
// `loaded`: by a tag, before it had its first tick ("if (... !firstTick ...) fudgePositionAfterSizeChange(oldDim)") - one that
// was made a baby, and whose spawn egg says that it is grown, stands where it was made.
void Game::set_age(u32 row, i32 age, bool loaded) {
    const PoseSize before = size_of_ageable(row);
    entity::Cold& c = ents_.make_cold(row);
    const bool was = c.age < 0;
    c.age = age;
    c.grows_at = entity::kNotGrowing;
    const u64 first = next_pass();
    if (age < 0 && !(c.bits & entity::cold::kAgeLocked) && grows_up(ents_.type[row])) {
        c.grows_at = c.grows_entered = first + static_cast<u64>(-static_cast<i64>(age)) - 1;
        growing_.push_back({c.grows_at, ents_.handle(row)});
        std::push_heap(growing_.begin(), growing_.end(), [](const GrowingUp& a, const GrowingUp& b) { return a.at > b.at; });
    } else if (age > 0) {
        c.grows_at = first + static_cast<u64>(age);
    }
    if (c.grows_at != entity::kNotGrowing) count_apart(row);
    if (was == (age < 0)) return;
    ents_.dirty[row] |= 1u << ed::ageable_mob::kBaby;
    if (was && !loaded) grown(row, before);
    wake(ents_.slot[row]);
    age_changed(row, was);
}

// What follows a baby's being one no more (AgeableMob.onSyncedDataUpdated: refreshDimensions): it is as large as
// its kind is - and moved to where that fits, if it does not where it is (fudgePositionAfterSizeChange).
void Game::grown(u32 row, PoseSize small) {
    const PoseSize large = size_of_ageable(row);
    double pos[3] = {ents_.x[row], ents_.y[row], ents_.z[row]};
    if (!fudge_position(pos, small.width, small.height, large.width, large.height)) return;
    ents_.x[row] = pos[0], ents_.y[row] = pos[1], ents_.z[row] = pos[2];
    const u32 slot = ents_.slot[row];
    if (slot < movers_.size() && movers_[slot].in_grid)
        move_in_push_grid(slot, pos[0], pos[2]);
    else
        move_in_still_grid(slot, pos[0], pos[2]);
}

// AgeableMob.ageUp(seconds, forced): so much nearer to grown - a young one that eats - and, forced, counted
// (forcedAge) and shown for forty ticks (forcedAgeTimer); one that is grown by it is as old as it was forced to be.
void Game::age_up(u32 row, i32 seconds, bool forced) {
    i32 age = age_of(row);
    const i32 old = age;
    age = java_add(age, java_mul(seconds, 20));  // (ints that wrap: a tag's `Age` and `ForcedAge` are any)
    if (age > 0) age = 0;
    const i32 delta = java_sub(age, old);
    set_age(row, age);
    if (forced) {
        entity::Cold& c = ents_.make_cold(row);
        c.forced_age = java_add(c.forced_age, delta);
        if (ai::Mind* m = mind_of(ents_.slot[row]); m && is_a(*m, mobs::kClassAgeableMob)) {
            AgeableOwn& a = own<AgeableOwn>(*m, mobs::kClassAgeableMob);
            if (a.forced_age_timer == 0) a.forced_age_timer = 40;
            m->bits |= ai::kOwnStep;
            wake(ents_.slot[row]);
        }
    }
    if (age_of(row) == 0) set_age(row, ents_.make_cold(row).forced_age);
}

// The ages that count and that no pass comes by: of what nothing moves (a turtle, a happy ghast). Few, nearly always none:
// whatever moves is not among them - where its chunk does not tick a pass comes by it, and it waits as that finds it
// (passed_by) -, nor is anybody whose age is nought.
void Game::count_apart(u32 row) {
    const u32 slot = ents_.slot[row];
    if (slot >= movers_.size() || movers_[slot].kind != gp::kMoverNone || std::exchange(movers_[slot].ages_apart, true)) return;
    ages_apart_.push_back(ents_.handle(row));
}

// ...and they wait like the others' where their chunk does not tick.
void Game::ages_apart_wait() {
    usize kept = 0;
    for (usize i = 0; i < ages_apart_.size(); ++i) {
        const entity::Handle who = ages_apart_[i];
        const u32 row = ents_.resolve(who);
        if (row == kNone) continue;
        const u32 slot = ents_.slot[row];
        const entity::Cold* c = ents_.cold(row);
        if (!c || ((c->grows_at == entity::kNotGrowing || c->grows_at < entity_tick_) && c->love_until <= entity_tick_)) {
            movers_[slot].ages_apart = false;  // (it is over)
            continue;
        }
        if (UNLIKELY(!ticks_where_it_is(row))) cold_waits(row);
        ages_apart_[kept++] = who;
    }
    ages_apart_.resize(kept);
}

// The babies whose time has come, as a pass over the entities begins: grown (AgeableMob.aiStep: "setAge(age + 1)"
// reaching nought), each as large as its kind is - and moved to where that fits, if it does not where it is
// (Entity.refreshDimensions: fudgePositionAfterSizeChange).
void Game::grow_up_due() {
    const auto later = [](const GrowingUp& a, const GrowingUp& b) { return a.at > b.at; };
    while (!growing_.empty() && growing_.front().at <= entity_tick_) {
        const GrowingUp due = growing_.front();
        std::pop_heap(growing_.begin(), growing_.end(), later);
        growing_.pop_back();
        const u32 row = ents_.resolve(due.who);
        if (row == kNone) continue;
        const entity::Cold* had = ents_.cold(row);
        // (Grown since, or held back, or entered anew with another age - one that was fed; "if (isAlive())".)
        if (!had || had->age >= 0 || had->grows_at == entity::kNotGrowing || had->grows_entered != due.at || dead_or_dying(row))
            continue;
        // It has waited where its chunk did not tick, or waits there now (passed_by): not yet.
        if (had->grows_at > entity_tick_ || !ticks_where_it_is(row)) {
            entity::Cold& c = ents_.make_cold(row);
            c.grows_entered = std::max(c.grows_at, entity_tick_ + 1);
            growing_.push_back({c.grows_entered, due.who});
            std::push_heap(growing_.begin(), growing_.end(), later);
            continue;
        }
        set_age(row, 0);
    }
}

// Entity.fudgePositionAfterSizeChange(previousDimensions), of something at `pos` that was `old_*` in size and is
// `new_*` now: the place nearest to its old middle where the new box is in no block - looked for as far as it has
// grown, each way - or, where it grew both ways and none is free, such a place for a box as low as the old one.
// False: there is none, and `pos` is as it was.
bool Game::fudge_position(double pos[3], float old_width, float old_height, float new_width, float new_height) {
    const double centre[3] = {pos[0], pos[1] + static_cast<double>(old_height) / 2.0, pos[2]};
    const double width_delta = static_cast<double>(std::max(0.0f, new_width - old_width)) + 1.0E-6;
    const double height_delta = static_cast<double>(std::max(0.0f, new_height - old_height)) + 1.0E-6;
    double free[3];
    {
        const double reach[3] = {width_delta / 2.0, height_delta / 2.0, width_delta / 2.0};  // AABB.ofSize
        const double size[3] = {static_cast<double>(new_width), static_cast<double>(new_height), static_cast<double>(new_width)};
        if (find_free_position(centre, reach, size, free)) {
            pos[0] = free[0], pos[1] = free[1] + static_cast<double>(-new_height) / 2.0, pos[2] = free[2];
            return true;
        }
    }
    if (new_width > old_width && new_height > old_height) {
        const double reach[3] = {width_delta / 2.0, 1.0E-6 / 2.0, width_delta / 2.0};
        const double size[3] = {static_cast<double>(new_width), static_cast<double>(old_height), static_cast<double>(new_width)};
        if (find_free_position(centre, reach, size, free)) {
            pos[0] = free[0], pos[1] = free[1] + (static_cast<double>(-old_height) / 2.0 + 1.0E-6), pos[2] = free[2];
            return true;
        }
    }
    return false;
}

// ThrownEgg.onHit, a chick: a chicken a day from grown (setAge(-24000)) where the egg broke, turned as the egg
// was, of the variant the egg is of (its chicken/variant: an egg's own, or what a stack says) - if it fits there
// (fudgePositionAfterSizeChange from no size at all). False: it does not, and none was made.
bool Game::hatch_chick(double x, double y, double z, float yaw, const ItemStack& egg) {
    double pos[3] = {x, y, z};
    if (ents_.full()) return true;  // (EntityType.create gave none: the next is tried)
    if (!fudge_position(pos, 0.0f, 0.0f, kChickWidth, kChickHeight)) return false;
    const u32 slot = summon(entity_type::kChicken, pos[0], pos[1], pos[2], yaw);
    const u32 row = ents_.by_slot(slot);
    if (const item::Patches::Found f = item::effective(egg, gen::component::kChickenVariant);
        f.state == item::Patches::State::kSet) {
        Reader r(f.value.data(), f.value.size());
        if (const u32 variant = r.varint(); r.ok && variant < reg::chicken_variant::kCount) {
            ents_.make_cold(row).variant = static_cast<u8>(variant + 1);
            // (SynchedEntityData.set: told where it is another than the one a chicken is made with.)
            if (variant != reg::chicken_variant::kTemperate) ents_.dirty[row] |= 1u << ed::chicken::kVariant;
        }
    }
    set_age(row, kBabyAge);
    return true;
}

}  // namespace server
