// SPDX-License-Identifier: GPL-3.0-or-later
// What is not grown up: AgeableMob's age, for the kinds that can be a baby here - a chicken, which an egg
// hatches, and a turtle and a sniffer, which theirs do (server/eggs.cpp). Ports of (26.3):
//   AgeableMob (setAge, aiStep's count towards nought, isBaby), Chicken (BABY_DIMENSIONS, its variant),
//   Entity.fudgePositionAfterSizeChange, refreshDimensions, CollisionGetter.findFreePosition,
//   ThrownEgg.onHit (the chicks)
//
// A baby's age is a tick: the pass over the entities in which it is grown (entity::Cold::grows_at), and how far
// below nought it is now is counted from there - a thousand chicks cost a tick nothing until one of them grows.
// (Vanilla counts a tick of every one, and only where it ticks: here one in a chunk that is loaded and does not
// tick grows up all the same.)
//
// What is NOT here: a baby of any other kind (its size is another body to the physics, which moves the others:
// a tag that asks for one is refused - a small sniffer is moved as a body half the size, which no recording of
// a vanilla server holds it to), what a small one sounds like where its kind has other sounds for it (a
// turtle), what is fed to grow sooner, what is kept from growing (AgeLocked is kept
// and honoured, nothing sets it), breeding.
#include <algorithm>

#include "item/codec.hpp"
#include "server/game.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;
namespace ed = proto::gen::entity_data;

namespace {

// Chicken.BABY_DIMENSIONS: "EntityDimensions.scalable(0.3f, 0.4f)".
constexpr float kChickWidth = 0.3f, kChickHeight = 0.4f;
constexpr i32 kBabyAge = -24000;  // AgeableMob.BABY_START_AGE

}  // namespace

// Entity.getDimensions of what can be a baby: the size it is now.
PoseSize Game::size_of_ageable(u32 row) const {
    const entity_type::Info& info = entity_type::kInfo[ents_.type[row]];
    const entity::Cold* c = ents_.cold(row);
    if (c && c->age < 0) {
        if (ents_.type[row] == entity_type::kChicken) return {kChickWidth, kChickHeight, 0.28125f};
        // HappyGhast.BABY_DIMENSIONS: "getDimensions().scale(0.2375f).withEyeHeight(0.46875f)".
        if (ents_.type[row] == entity_type::kHappyGhast) return {info.width * 0.2375f, info.height * 0.2375f, 0.46875f};
        // Turtle.BABY_DIMENSIONS: its type's, "scale(0.3f)"; a sniffer's are LivingEntity's: getAgeScale, a half.
        const float scale = ents_.type[row] == entity_type::kTurtle ? 0.3f : 0.5f;
        return {info.width * scale, info.height * scale, info.eye_height * scale};
    }
    return {info.width, info.height, info.eye_height};
}

// AgeableMob.getAge: what a tag said, or - of one that is growing up - how far it still has to go.
i32 Game::age_of(u32 row) const {
    const entity::Cold* c = ents_.cold(row);
    if (!c) return 0;
    if (c->grows_at == entity::kNotGrowing) return c->age;
    // The passes it has had: all there have been, and this one if one is under way (what nothing moves has its
    // turn as the pass begins).
    const u64 had = entity_tick_ + (entities_ticked_ ? 1 : 0);
    return had > c->grows_at ? -1 : -static_cast<i32>(std::min<u64>(c->grows_at + 1 - had, 0x7FFFFFFF));
}

// AgeableMob.setAge: its age, and whether it is a baby - which whoever sees it is told (DATA_BABY_ID). One below
// nought that nothing holds back counts up a tick a pass, from its next one on.
void Game::set_age(u32 row, i32 age) {
    entity::Cold& c = ents_.make_cold(row);
    const bool was = c.age < 0;
    c.age = age;
    c.grows_at = entity::kNotGrowing;
    if (age < 0 && !(c.bits & entity::cold::kAgeLocked)) {
        const u64 first = entity_tick_ + (entities_ticked_ ? 1 : 0);
        c.grows_at = first + static_cast<u64>(-static_cast<i64>(age)) - 1;
        growing_.push_back({c.grows_at, ents_.handle(row)});
        std::push_heap(growing_.begin(), growing_.end(), [](const GrowingUp& a, const GrowingUp& b) { return a.at > b.at; });
    }
    if (was != (age < 0)) ents_.dirty[row] |= 1u << ed::ageable_mob::kBaby;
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
        if (!had || had->grows_at != due.at || dead_or_dying(row)) continue;  // (set again since, or gone; "if (isAlive())")
        const PoseSize small = size_of_ageable(row);
        entity::Cold& c = ents_.make_cold(row);
        c.age = 0;
        c.grows_at = entity::kNotGrowing;
        ents_.dirty[row] |= 1u << ed::ageable_mob::kBaby;
        const PoseSize grown = size_of_ageable(row);
        double pos[3] = {ents_.x[row], ents_.y[row], ents_.z[row]};
        if (fudge_position(pos, small.width, small.height, grown.width, grown.height)) {
            ents_.x[row] = pos[0], ents_.y[row] = pos[1], ents_.z[row] = pos[2];
            move_in_still_grid(ents_.slot[row], pos[0], pos[2]);
        }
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
    if (ents_.size() >= entity::kMaxEntities) return true;  // (EntityType.create gave none: the next is tried)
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
