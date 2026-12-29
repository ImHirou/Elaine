// SPDX-License-Identifier: GPL-3.0-or-later
// What is ridden and is no horse with a mind of its own (26.4), each function named for the method it follows:
//   Pig, Strider: mobInteract, as far as it is of getting on; tickRidden; ItemBasedSteering (boost, tickBoost,
//     save, load)
//   FoodOnAStickItem.use                       a carrot, or a warped fungus, on a stick: the one it is for runs, and it wears
//   Camel, CamelHusk: tickRidden, getRiddenRotation, canJump, handleStartJump, setDashing, tick's dash and its cooldown,
//     onSyncedDataUpdated(DASH), getDashingSound, getDashReadySound
// (Camel.mobInteract and AbstractHorse.doPlayerRide, whole: Game::camel_interact, mob_camel.cpp. Who may get on, who steers, the
// seats and where one gets off: server/riding.cpp, over gen_riding's rows. A strider's own: mob_strider.cpp.)
//
// What moves one that a player steers is that player's client (LivingEntity.canSimulateMovement is false here: travelRidden ends
// in "setDeltaMovement(Vec3.ZERO)", and handleMoveVehicle puts it where the client says). So these are not here, for they are the
// client's alone: getRiddenInput, getRiddenSpeed and boostFactor; a camel's onPlayerJump, executeRidersJump, getJumpCooldown and
// canSprint. What the server says of it is how long it runs (`boost_time`), that it dashes (`dash`), and where it looks.
//
// Camel.tickRidden goes on "if (controller.zza > 0 && isCamelSitting() && !isInPoseTransition()) standUp()" - and nothing sets a
// ServerPlayer's zza: handlePlayerInput keeps the keys (setLastClientInput), and the field is LivingEntity's, Mob's and
// LocalPlayer's to write. The client has its own camel get up by it; here it lies until its mind has it up, as there.
#include "server/mobs/mounts.hpp"

#include "item/codec.hpp"
#include "item/components.hpp"
#include "server/mobs/class_hooks.hpp"
#include "server/mobs/goals.hpp"
#include "server/save/tag_values.hpp"
#include "world/fluid.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;
namespace mount = entity::mount;
using entity::kNone;

// ---------------------------------------------------------------------------- getting on

// Pig.mobInteract, Strider.mobInteract: "if (!isFood(player.getItemInHand(hand)) && isSaddled() && !isVehicle() &&
// !player.isSecondaryUseActive()) { player.startRiding(this); return SUCCESS; }" - whether that had it on or not. What comes
// behind it - its food, and a saddle that is put on ("itemStack.interactLivingEntity", which Player.interactOn asks as well) - is
// mob_interact's and interact_on's. Of a camel and a camel husk all of it is here.
Game::Used Game::mount_interact(u32 pi, u32 row, u32 hand) {
    const ItemStack& held = equipment(pi, hand == 0 ? item::equip::kMainhand : item::equip::kOffhand);
    if (entity::is_camel(ents_.type[row])) return camel_interact(pi, row, hand);
    if (!held.empty() && is_food(mobs::kMobs[mobs::kMobOf[ents_.type[row]]], held.item())) return Used::kPass;
    if (!saddled(row) || is_vehicle(row) || players_[pi].shift) return Used::kPass;
    start_riding(pi, row);
    return Used::kSuccess;
}

// ---------------------------------------------------------------------------- steered

// Pig.tickRidden, Strider.tickRidden: "setRot(controller.getYRot(), controller.getXRot() * 0.5f); yRotO = yBodyRot = yHeadRot =
// getYRot(); steering.tickBoost()". Camel's is AbstractHorse's, "setRot(rotation.y, rotation.x)" of getRiddenRotation: the same
// of its rider's - but while it lies, gets down or up, its own.
void Game::mount_ridden(u32 row, u32 driver) {
    if (const auto fn = hooks_of(ents_.type[row]).ridden; UNLIKELY(fn != nullptr)) return fn(*this, row, driver);
    if (entity::is_camel(ents_.type[row])) {
        if (camel_holds_still(row)) return turn_ridden(row, ents_.yaw[row], ents_.pitch[row]);
        return turn_ridden(row, ents_.yaw[driver], ents_.pitch[driver] * 0.5f);
    }
    turn_ridden(row, ents_.yaw[driver], ents_.pitch[driver] * 0.5f);
    const u32 slot = ents_.slot[row];
    Steering* s = steering_.find(slot);
    if (LIKELY(!s)) return;
    const entity::Cold* c = ents_.cold(row);
    if (s->tick(c ? c->boost_time : 0)) ents_.set_boost_time(row, 0);
}

// Pig and Strider.addAdditionalSaveData, readAdditionalSaveData: "steering.save(output)", "steering.load(input)" - a compound of
// its own, `item_based_steering`, which is always written (`all`), and of a chunk's bytes where it says anything.
struct ItemBasedSteering;
template <>
struct ClassCode<ItemBasedSteering> {
    static constexpr const char* kTag = "item_based_steering";
    static void write(const Game& g, u32 row, const ai::Mind& m, nbt::Writer& w, bool all) {
        const Steering* const s = g.steering_.find(m.slot);
        const Steering now = s ? *s : Steering{};
        if (!all && !now.boosting && now.boost_ticks == 0) return;
        const entity::Cold* const c = g.ents_.cold(row);
        w.begin_compound(kTag);
        w.put_byte("boosting", now.boosting);
        w.put_int("boost_time", now.boost_ticks);
        w.put_int("boost_time_total", c ? c->boost_time : 0);
        w.end_compound();
    }
    // load: "setBoostTimeTotal(boosting ? data.getIntOr("boost_time_total", 0) : 0)"
    static void loaded(Game& g, u32 row, ai::Mind& m, const nbt::Tag& tag) {
        const nbt::Tag data = tag.get(kTag);
        Steering now;
        if (data.type == nbt::kCompound) now = {bool_or(data, "boosting", false), int_or(data, "boost_time", 0)};
        if (now.boosting || now.boost_ticks != 0)
            g.steering_.make(m.slot) = now;
        else
            g.steering_.drop(m.slot);
        g.ents_.set_boost_time(row, now.boosting ? int_or(data, "boost_time_total", 0) : 0);
    }
};
constinit const ClassHooks kHooksPig = {.loaded = ClassCode<ItemBasedSteering>::loaded,
                                        .write = ClassCode<ItemBasedSteering>::write};
constinit const ClassHooks kHooksStrider = {.loaded = ClassCode<ItemBasedSteering>::loaded,
                                            .write = ClassCode<ItemBasedSteering>::write};

void Game::mount_gone(u32 slot) { steering_.drop(slot), dashes_.drop(slot); }

// Entity.isEyeInFluid(FluidTags.LAVA), of a strider (canAddPassenger: "!isVehicle() && !isEyeInFluid(FluidTags.LAVA)"), by where
// its eyes are now. EntityFluidInteraction.update: "eyeY >= fluidBottom && eyeY <= fluidBottom +
// fluidState.getHeightForCamera(level, pos)" - which is the whole cell of a source under what closes it from above.
bool Game::mount_eyes_in_lava(u32 row) const {
    const double eyes = ents_.y[row] + static_cast<double>(size_of(row).eyes);
    const BlockPos at{floor_int(ents_.x[row]), floor_int(eyes), floor_int(ents_.z[row])};
    const world::BlockState s = world_.block(at.x, at.y, at.z);
    if (LIKELY(!world::holds_lava(s))) return false;
    const world::FluidState f = world::fluid_of(s);
    const float camera = world::fluid_source(f) && world::face_sturdy(world_.block(at.x, at.y + 1, at.z), world::kDown)
                             ? 1.0f
                             : world::fluid_height(world_, f, at.x, at.y, at.z);
    return !(eyes > static_cast<double>(at.y) + static_cast<double>(camera));
}

// ---------------------------------------------------------------------------- what is on a stick

// FoodOnAStickItem.use: "Entity vehicle = player.getControlledVehicle(); if (player.isPassenger() && vehicle instanceof
// ItemSteerable steerable && vehicle.is(canInteractWith) && steerable.boost()) { ItemStack result =
// itemStack.hurtAndConvertOnBreak( consumeItemDamage, Items.FISHING_ROD, player, slot); return
// SUCCESS_SERVER.heldItemTransformedTo(result) } return PASS". One that runs already runs on, and nothing wears. (PASS too for
// whoever only sits on it: who steers has the stick in either hand, and it need not be the hand this one is used with.)
Game::Used Game::use_food_on_stick(u32 pi, const ItemStack& held, u32 hand) {
    // "new FoodOnAStickItem(EntityTypes.PIG, 7, p)", "new FoodOnAStickItem(EntityTypes.STRIDER, 1, p)" (Items)
    const bool carrot = held.item() == gen::item::kCarrotOnAStick;
    const u32 vehicle = controlled_vehicle(pi);
    const Steering* const s = vehicle == kNone ? nullptr : steering_.find(ents_.slot[vehicle]);
    if (vehicle == kNone || ents_.type[vehicle] != (carrot ? entity_type::kPig : entity_type::kStrider) ||
        (s && s->boosting)) {  // ItemBasedSteering.boost
        // Vanilla's way round: it is counted where it did nothing - "player.awardStat(ITEM_USED); return PASS" -, and not where
        // it spurred whom it is for.
        award_stat(pi, stat::used(held.item()));
        return Used::kPass;
    }
    steering_.make(ents_.slot[vehicle]) = {true, 0};
    ents_.set_boost_time(vehicle, Steering::kLeast + static_cast<i32>(random_int(Steering::kMost - Steering::kLeast + 1)));

    const ItemStack before = held;  // (`held` may be the hand itself)
    hurt_and_break(pi, hand, carrot ? 7 : 1);
    Inventory& inv = players_[pi].menu.inv;
    ItemStack& now = hand == 0 ? inv.selected_item() : inv.items[inv::kOffhand];
    if (now.empty()) {
        // hurtAndConvertOnBreak: "transmuteCopyIgnoreEmpty(newItem, 1)" - its components on a fishing rod, which is not worn.
        item::PatchBuilder patch(before.patch());
        patch.erase(item::component::kDamage);
        item::PatchId id = 0;
        if (patch.build(id) != item::Verdict::kOk) id = 0;
        now = ItemStack(gen::item::kFishingRod, 1, item::sanitized(gen::item::kFishingRod, id));
        touch_inventory(pi);
    }
    return Used::kSuccessServer;  // (the menu is told anew by who asked: on_use_item, block_actions.cpp)
}

// ---------------------------------------------------------------------------- a camel's dash

// Camel.setDashing: "entityData.set(DASH, dashing)" - which tells of another value alone (SynchedEntityData.set), and of that
// onSyncedDataUpdated: "if (!firstTick && DASH.equals(accessor)) dashCooldown = dashCooldown == 0 ? 55 : dashCooldown", as the
// dash begins and as it ends.
void Game::set_dashing(u32 row, bool on) {
    if (ents_.mount_bit(row, mount::kDash) == on) return;
    ents_.set_mount_bit(row, mount::kDash, on);
    const u32 slot = ents_.slot[row];
    if (!movers_[slot].body.first_tick) dashes_.make(slot).changed();
    wake(slot);
}

// Camel.canJump: "!refuseToMove() && super.canJump()" - AbstractHorse's, "isSaddled()".
bool Game::mount_jumps(u32 row) const { return entity::is_camel(ents_.type[row]) && !camel_holds_still(row) && saddled(row); }

// Camel.handleStartJump, however far: "makeSound(getDashingSound()); gameEvent(ENTITY_ACTION); setDashing(true)". (That it may
// not dash again before its cooldown is over is its client's to mind: the server asks nothing of it.)
void Game::mount_jump(u32 row, i32) {
    make_sound(row, ents_.type[row] == entity_type::kCamelHusk ? gen::sound::kEntityCamelHuskDash : gen::sound::kEntityCamelDash);
    game_event_of(events::kEntityAction, row);
    set_dashing(row, true);
}

void Game::mount_jump_ends(u32) {}  // Camel.handleStopJump: nothing

// Camel.tick, behind super's: a dash of five ticks or more ends where it comes down on something ("onGround() || isInLiquid() ||
// isPassenger()"), and what it has to wait for the next is counted down. True: it counts, and does not rest.
bool Game::mount_step(u32 slot, u32 row) {
    Dash* d = dashes_.find(slot);
    const bool dashing = ents_.mount_bit(row, mount::kDash);
    if (LIKELY(!d && !dashing)) return false;
    const phys::Body& body = movers_[slot].body;
    if (dashing && (!d || d->may_end()) && (body.on_ground || body.in_water || phys::is_in_lava(body) || is_passenger(row))) {
        set_dashing(row, false);
        d = dashes_.find(slot);
    }
    if (!d) return true;
    if (d->tick())  // "playSound(getDashReadySound())"
        mob_play_sound(row,
                       ents_.type[row] == entity_type::kCamelHusk ? gen::sound::kEntityCamelHuskDashReady
                                                                  : gen::sound::kEntityCamelDashReady,
                       1.0f, 1.0f);
    if (d->cooldown == 0 && !ents_.mount_bit(row, mount::kDash)) dashes_.drop(slot);
    return true;
}

}  // namespace server
