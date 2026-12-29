// SPDX-License-Identifier: GPL-3.0-or-later
// The camel (net.minecraft.world.entity.animal.camel.Camel, CamelAi, 26.3), but for what it is for being a horse: that is
// mob_horse.cpp's (AbstractHorse: it mends, grazes, may be a parent). Its brain's rows are generated (gen_brains.BRAINS); what is
// its classes' own is here, each function named for the method it follows:
//   Camel.sitDown, standUp, standUpInstantly, getPoseTime, isInPoseTransition, refuseToMove   lying down and getting up
//   Camel.getDefaultDimensions, canCamelChangePose                          the body of a pose, and whether it fits
//   Camel.CamelMoveControl, CamelBodyRotationControl, tick's tail           what a pose does to its controls
//   CamelAi.CamelPanic, CamelAi.RandomSitting, CamelAi.updateActivity       its brain
//   Camel.mobInteract, handleEating; AbstractHorse.fedFood, doPlayerRide   a hand, its food, its rider
//   AbstractHorse.causeFallDamage                                           a horse of any kind is heard to land
//   finalizeSpawn and the tag of both
//
// A camel husk (CamelHusk extends Camel) is one in all of it: its brain is the same rows, and what is of the body - its pose's
// size, that it holds still, that a blow and water have it stand, its fall, its tag -, a hand, its rider and its dash
// (mounts.cpp) are asked by type (entity::is_camel) and are both's. Its sounds, and that no panic takes it while a mob sits on
// it, stand beside the camel's here; the rest of what it has otherwise is in mob_camel_husk.cpp, or said there.
//
// What is NOT here:
//   * AbstractHorse.followMommy: of a young one whose tag says Bred - nothing else does - it makes a path to its mother,
//     and nobody follows it; the owner, whom a camel's class never asks for;
//   * who comes on a camel husk: Husk.finalizeSpawn (jockeys.cpp);
//   * what is a client's: the tail, the mouth, the animations.
#include "server/mobs/class_hooks.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace attr = proto::gen::attribute;
namespace entity_type = proto::gen::entity_type;
namespace it = proto::gen::item;
namespace pose = proto::gen::pose;

namespace {

constexpr i64 kSitdownTicks = 40, kStandupTicks = 52;  // SITDOWN_DURATION_TICKS, STANDUP_DURATION_TICKS

// CamelHusk extends Camel: what it sounds like, and what it eats, is another's.
constexpr bool husk(u32 type) { return type == entity_type::kCamelHusk; }

// Camel.getDefaultDimensions, of a camel that lies or stands. ADULT_SITTING_DIMENSIONS: "EntityDimensions.scalable(
// EntityTypes.CAMEL.getWidth(), EntityTypes.CAMEL.getHeight() - 1.43f).withEyeHeight(0.845f)"; BABY_SITTING_DIMENSIONS:
// "scalable(0.95f, 0.425f).withEyeHeight(0.41f)"; BABY_STANDING_DIMENSIONS are its row's (gen::mobs).
constexpr PoseSize size_in(bool sitting, bool baby) {
    constexpr const entity_type::Info& kKind = entity_type::kInfo[entity_type::kCamel];
    constexpr const float (&kBaby)[3] = mobs::kMobs[mobs::kMobOf[entity_type::kCamel]].baby;
    if (sitting) return baby ? PoseSize{0.95f, 0.425f, 0.41f} : PoseSize{kKind.width, kKind.height - 1.43f, 0.845f};
    return baby ? PoseSize{kBaby[0], kBaby[1], kBaby[2]} : PoseSize{kKind.width, kKind.height, kKind.eye_height};
}
// (A camel husk's type is as large as a camel's: one function is both's.)
static_assert(entity_type::kInfo[entity_type::kCamelHusk].width == entity_type::kInfo[entity_type::kCamel].width &&
              entity_type::kInfo[entity_type::kCamelHusk].height == entity_type::kInfo[entity_type::kCamel].height &&
              entity_type::kInfo[entity_type::kCamelHusk].eye_height == entity_type::kInfo[entity_type::kCamel].eye_height);

// "gameTime - Math.abs(LAST_POSE_CHANGE_TICK)", in Java's longs: a tag may say any, and Math.abs(Long.MIN_VALUE) is that.
constexpr i64 pose_time(i64 now, i64 last) { return java_sub(now, last < 0 ? java_sub(i64{0}, last) : last); }
static_assert(pose_time(100, 60) == 40 && pose_time(100, -60) == 40 && pose_time(100, 0) == 100 && pose_time(5, 9) == -4);
static_assert(pose_time(0, INT64_MIN) == INT64_MIN && pose_time(1, INT64_MIN) == INT64_MIN + 1);

}  // namespace

// ---------------------------------------------------------------------------- its pose

// Entity.getDimensions of a camel: by the pose it has (setPose), which its clock (LAST_POSE_CHANGE_TICK) goes along with.
PoseSize Game::camel_size(u32 row) const {
    const entity::Cold* c = ents_.cold(row);
    return size_in(ents_.pose[row] == pose::kSitting, c && is_small(row, *c));
}
PoseSize Game::camel_size_in(bool lies, bool young) { return size_in(lies, young); }

// Camel.getPoseTime
i64 Game::camel_pose_time(u32 row) const { return pose_time(static_cast<i64>(time_), ents_.last_pose_tick(row)); }

// Camel.isInPoseTransition: "getPoseTime() < (isCamelSitting() ? 40 : 52)" - and isCamelSitting is "LAST_POSE_CHANGE_TICK < 0".
bool Game::camel_in_transition(u32 row) const {
    return camel_pose_time(row) < (ents_.last_pose_tick(row) < 0 ? kSitdownTicks : kStandupTicks);
}

// Camel.refuseToMove: "isCamelSitting() || isInPoseTransition()"
bool Game::camel_holds_still(u32 row) const { return ents_.last_pose_tick(row) < 0 || camel_in_transition(row); }

// Entity.setPose, and the size that goes with it (onSyncedDataUpdated: refreshDimensions): one that gets up where it does
// not fit is moved to where it does (fudgePositionAfterSizeChange - not before its first tick).
void Game::set_camel_pose(u32 row, u32 now) {
    if (ents_.pose[row] == now) return;
    const PoseSize before = camel_size(row);
    ents_.set_pose(row, static_cast<u8>(now));
    const u32 slot = ents_.slot[row];
    wake(slot);
    if (camel_size(row).height > before.height && !movers_[slot].body.first_tick) grown(row, before);
}

// Camel.sitDown
void Game::camel_sit_down(u32 row) {
    if (ents_.last_pose_tick(row) < 0) return;
    make_sound(row, husk(ents_.type[row]) ? gen::sound::kEntityCamelHuskSit : gen::sound::kEntityCamelSit);
    set_camel_pose(row, pose::kSitting);
    game_event_of(events::kEntityAction, row);
    ents_.set_last_pose_tick(row, -static_cast<i64>(time_));
}

// Camel.standUp
void Game::camel_stand_up(u32 row) {
    if (ents_.last_pose_tick(row) >= 0) return;
    make_sound(row, husk(ents_.type[row]) ? gen::sound::kEntityCamelHuskStand : gen::sound::kEntityCamelStand);
    set_camel_pose(row, pose::kStanding);
    game_event_of(events::kEntityAction, row);
    ents_.set_last_pose_tick(row, static_cast<i64>(time_));
}

// Camel.standUpInstantly: on its feet, and as if it had been for just longer than getting up takes
// (resetLastPoseChangeTickToFullStand: "Math.max(0L, currentTime - 52L - 1L)") - whether it lay or not, and unheard.
void Game::camel_stand_up_instantly(u32 row) {
    set_camel_pose(row, pose::kStanding);
    game_event_of(events::kEntityAction, row);
    ents_.set_last_pose_tick(row, std::max<i64>(0, static_cast<i64>(time_) - kStandupTicks - 1));
}

// Camel.finalizeSpawn: "resetLastPoseChangeTickToFullStand(level.getLevel().getGameTime())".
void Game::camel_finalized(u32 row) {
    ents_.set_last_pose_tick(row, std::max<i64>(0, static_cast<i64>(time_) - kStandupTicks - 1));
}

// ---------------------------------------------------------------------------- its mind and its body

// Camel's constructor: "navigation.setCanFloat(true); navigation.setCanWalkOverFences(true)".
void Game::camel_made(ai::Mind& m) {
    m.nav.can_float = true;
    m.steer.floats = true;
    m.nav.can_walk_over_fences = true;
}

// What a change of its pose in the middle of its thought is to the rest of that thought: another height, other eyes, and
// another place if it did not fit.
void Game::camel_size_changed(MobTick& t) {
    const PoseSize size = camel_size(t.row);
    t.self.width = size.width, t.self.height = size.height, t.self.eye_height = size.eyes;
    t.self.x = ents_.x[t.row], t.self.y = ents_.y[t.row], t.self.z = ents_.z[t.row];
    t.self.who.bottom = t.self.y;
}

// Camel.canCamelChangePose: "wouldNotSuffocateAtTargetPose(isCamelSitting() ? Pose.STANDING : Pose.SITTING)" -
// LivingEntity's: "level().noBlockCollision(this, getDimensions(pose).makeBoundingBox(position()))".
bool Game::camel_can_change_pose(const MobTick& t) const {
    const entity::Cold* c = ents_.cold(t.row);
    const PoseSize size = size_in(ents_.last_pose_tick(t.row) >= 0, c && is_small(t.row, *c));
    return world::no_collision(world_, world::entity_box(t.self.x, t.self.y, t.self.z, size.width, size.height),
                               world::kAskSections, t.self.who);
}

// Camel.CamelMoveControl.tick, before MoveControl's: one that lies and is to go somewhere gets up first - if it has lain
// down altogether ("operation == MOVE_TO && !isLeashed() && isCamelSitting() && !isInPoseTransition() &&
// canCamelChangePose()").
void Game::camel_gets_up_to_go(MobTick& t) {
    if (t.mind.move_op != ai::kMoveTo || ents_.last_pose_tick(t.row) >= 0 || leashed(t.row)) return;
    if (camel_in_transition(t.row) || !camel_can_change_pose(t)) return;
    camel_stand_up(t.row);
    camel_size_changed(t);
}

// customServerAiStep, behind "getBrain().tick(level, this)": CamelAi.updateActivity.
void Game::camel_step(MobTick& t) {
    ai::set_active_to_first_valid(*t.brain, *t.def, {t.def->type->update, t.def->type->update_count});
}

// Camel.tick, behind LivingEntity's: while it holds still its body does not turn (CamelBodyRotationControl.clientTick does
// nothing), and its head stays within reach of that: Mob.clampHeadRotationToBody. True: its body's rotation is done.
bool Game::camel_tail(u32 row, const ai::Mind& m, ai::Self& self) {
    if (!camel_holds_still(row)) return false;
    const float most = static_cast<float>(self.max_head_y);
    const float delta = ai::wrap_degrees(m.body_yaw - self.head_yaw);
    self.head_yaw = self.head_yaw + delta - ai::clamp_f(delta, -most, most);
    return true;
}

// ---------------------------------------------------------------------------- CamelAi's own behaviours

bool Behaviors::refuses_to_move(T& t) { return t.g.camel_holds_still(t.row); }

// CamelAi.CamelPanic.checkExtraStartConditions: "super.checkExtraStartConditions(level, body) && !body.isMobControlled()" - which
// is a camel husk's to be ("getFirstPassenger() instanceof Mob"), and never a camel's (AbstractHorse: "return false").
bool Behaviors::camel_panic_can_start(T& t, const Row& row, void* state) {
    if (!panic_can_start(t, row, state)) return false;
    return LIKELY(!husk(t.mind.type)) || !t.g.carries_mob(t.row);
}

// ...start: "camel.standUpInstantly(); super.start(...)".
void Behaviors::camel_panic_start(T& t, const Row& row, void* state) {
    t.g.camel_stand_up_instantly(t.row);
    t.g.camel_size_changed(t);
    panic_start(t, row, state);
}

// CamelAi.RandomSitting.checkExtraStartConditions: "!body.isInWater() && body.getPoseTime() >= minimalPoseTicks &&
// !body.isLeashed() && body.onGround() && !body.hasControllingPassenger() && body.canCamelChangePose()".
bool Behaviors::random_sitting_can_start(T& t, const Row& row, void*) {
    if (t.self.in_water || t.g.camel_pose_time(t.row) < static_cast<i64>(row.n[0]) * 20) return false;
    if (UNLIKELY(t.g.ents_.mounted(t.row)) && t.g.controlling_passenger(t.row) != entity::kNone) return false;
    return t.self.on_ground && !t.g.leashed(t.row) && t.g.camel_can_change_pose(t);
}

// ...start: "if (body.isCamelSitting()) body.standUp(); else if (!body.isPanicking()) body.sitDown();"
void Behaviors::random_sitting_start(T& t, const Row&, void*) {
    Game& g = t.g;
    if (g.ents_.last_pose_tick(t.row) < 0)
        g.camel_stand_up(t.row);
    else if (!g.panicking(t.row))
        g.camel_sit_down(t.row);
    g.camel_size_changed(t);
}

// ---------------------------------------------------------------------------- a hand

// Camel.mobInteract, of a camel and a camel husk. Who sneaks sees a grown one's inventory (openCustomInventoryScreen); then
// "itemStack.interactLivingEntity(player, this, hand)" - a saddle is put on -; its food is fedFood; anybody else gets on a grown
// one, while there are less than two on it; and a young one takes nothing, but where either hand has a golden dandelion - kPass:
// AgeableMob's.
Game::Used Game::camel_interact(u32 pi, u32 row, u32 hand) {
    const entity::Cold* c = ents_.cold(row);
    const bool baby = c && is_small(row, *c);  // isBaby
    if (players_[pi].shift && !baby) {         // isSecondaryUseActive
        open_horse_inventory(pi, row);
        return Used::kSuccess;
    }
    const u32 slot = ents_.slot[row];
    if (const Used used = equip_on_target(pi, row, hand); used != Used::kPass) return used;
    if ((row = ents_.by_slot(slot)) == entity::kNone) return Used::kPass;
    const ItemStack& held = equipment(pi, hand == 0 ? item::equip::kMainhand : item::equip::kOffhand);
    const bool is_husk = husk(ents_.type[row]);
    // isFood: #camel_food, #camel_husk_food
    const bool food = !held.empty() && is_food(mobs::kMobs[mobs::kMobOf[ents_.type[row]]], held.item());
    if (food) {
        // handleEating: it mends by two points, falls in love if it may, grows by ten seconds if it is young - each on its
        // own - and is heard to eat if any of the three was to be had.
        const bool heals = health(row) < max_health(row);
        if (heals) heal(row, 2.0f);
        // "isTamed() && getAge() == 0 && canFallInLove()" - CamelHusk's: "return false" (mob_camel_husk.cpp)
        const auto may_love = hooks_of(ents_.type[row]).may_love;
        const bool loves = age_of(row) == 0 && (!may_love || may_love(*this, row)) && love_time(row) <= 0;
        if (loves) set_in_love(row, pi);
        const bool grows = can_age_up(row);
        if (grows) age_up(row, 10, false);
        if (!heals && !loves && !grows) return Used::kPass;
        const float pitch = 1.0f + (random_float() - random_float()) * 0.2f;
        mob_play_sound(row, is_husk ? gen::sound::kEntityCamelHuskEat : gen::sound::kEntityCamelEat, 1.0f, pitch);
        game_event_of(events::kEat, row);
        consume(pi, hand);  // AbstractHorse.fedFood
        return Used::kSuccessServer;
    }
    if (!baby && passenger_count(row) < 2) {
        // AbstractHorse.doPlayerRide: "setEating(false); clearStanding(); player.setYRot(getYRot()); player.setXRot(getXRot());
        // player.startRiding(this)"
        ents_.set_horse_flag(row, entity::horse::kEating, false);
        clear_standing(row);
        ents_.yaw[pi] = ents_.yaw[row], ents_.pitch[pi] = ents_.pitch[row];
        start_riding(pi, row);
        return Used::kConsume;
    }
    if (baby)
        for (const u32 of : {item::equip::kMainhand, item::equip::kOffhand})  // "player.isHolding(Items.GOLDEN_DANDELION)"
            if (const ItemStack& in = equipment(pi, of); !in.empty() && in.item() == it::kGoldenDandelion) return Used::kPass;
    return Used::kFail;
}

// ---------------------------------------------------------------------------- its fall - and that of every horse

// AbstractHorse.causeFallDamage: it is heard to land from over a block, whatever that does to it, and - behind the hurt -
// so is the block. LivingEntity's own two thuds are not.
bool Game::horse_fell(u32 row, double distance, float modifier, u32 type) {
    const entity::Cold* cold = ents_.cold(row);
    const bool llama = entity::is_llama(ents_.type[row]);  // Llama.causeFallDamage: it is not, and a fall of six blocks hurts it
    if (distance > 1.0 && !llama) {
        const bool baby = cold && is_small(row, *cold);
        mob_play_sound(row, baby ? gen::sound::kEntityBabyHorseLand : gen::sound::kEntityHorseLand, 0.4f, 1.0f);
    }
    const u32 slot = ents_.slot[row];
    const i32 damage = entity::fall_damage(distance, modifier, ents_.attrs.value(slot, attr::kSafeFallDistance),
                                           ents_.attrs.value(slot, attr::kFallDamageMultiplier));
    if (damage <= 0) return false;
    if (!llama || distance >= 6.0) {
        const entity::Handle self = ents_.handle(row);
        hurt(row, entity::damage_of(type), static_cast<float>(damage));
        if ((row = ents_.resolve(self)) == kNone) return true;
        fall_to_passengers(row, distance, modifier, type);  // (behind its own hurt, and of a fall that hurts it alone)
        if ((row = ents_.resolve(self)) == kNone) return true;
    }
    cold = ents_.cold(row);
    if (!(cold && (cold->bits & entity::cold::kSilent))) play_block_fall_sound(row, kNone);
    return true;
}

// ---------------------------------------------------------------------------- its tag

// AbstractHorse.addAdditionalSaveData: "EatingHaystack", "Bred", "Temper", "Tame" - "isTamed()", which a camel always says
// yes to: one that was saved shows the flag from then on, and one that was not does not - and Camel's "LastPoseTick".
// `all`: every key, as `/data get` shows them; else what a chunk's bytes need.
void Game::write_camel_tag(u32 row, nbt::Writer& w, bool all) const {
    if (!entity::is_camel(ents_.type[row])) return;
    const entity::Cold* c = ents_.cold(row);
    const u8 flags = c ? c->horse : 0;
    const i32 temper = c ? c->temper : 0;
    const i64 last = c ? c->last_pose_tick : 0;
    if (all || (flags & entity::horse::kEating)) w.put_byte("EatingHaystack", (flags & entity::horse::kEating) != 0);
    if (all || (flags & entity::horse::kBred)) w.put_byte("Bred", (flags & entity::horse::kBred) != 0);
    if (all || temper) w.put_int("Temper", temper);
    w.put_byte("Tame", 1);
    if (all || last) w.put_long("LastPoseTick", last);
}

}  // namespace server
