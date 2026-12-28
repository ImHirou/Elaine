// SPDX-License-Identifier: GPL-3.0-or-later
// Carts. Ports of (26.3):
//   AbstractMinecart (tick, push, pushOtherMinecart, getMotionDirection, what it saves), OldMinecartBehavior (its run is
//   phys/minecart.cpp's; pushAndPickupEntities is here), Minecart, AbstractMinecartContainer, MinecartChest, MinecartHopper,
//   MinecartFurnace, MinecartTNT, MinecartCommandBlock, MinecartSpawner, MinecartItem.useOn, MinecartDispenseItemBehavior.
//
// The order of a tick is AbstractMinecart.tick's: what it shows of a hit counts down; under the world it is gone; it runs along
// its rail or falls (phys::cart_run) - and is told what it came down on; an activator rail does what it does to its kind; what
// the blocks it is in do to it, which way it is turned; it pushes the carts beside it, and an empty one that goes takes in who
// stands in its way; the fluids; then what its own class does. No Entity.baseTick: a cart that burns burns on, unseen, and
// nothing is taken of it for that.
//
// Hit, broken, and what one holds behind a screen: server/entities/vehicles.cpp. Who sits in it: server/riding.cpp. The detector
// rail and what a comparator reads off it: server/redstone/rails.cpp. A hopper's way of sucking: server/redstone/hoppers.cpp. A
// command block's and a spawner's: server/blocks/command_blocks.cpp, spawners.cpp - one function for the block and the cart.
//
// What is NOT here:
//   * NewMinecartBehavior and the game rule max_minecart_speed, an experiment's that is off (minecart_improvements);
//   * a cart of TNT whose fuse ends in the tick in which it runs into something explodes twice in vanilla: once here;
//   * a `CustomName` its command block had, once the cart was renamed: the cart's name is what is saved;
//   * the smoke of a fuse and of a fire, which are the client's.
#include "server/entities/minecarts.hpp"

#include <algorithm>
#include <cmath>

#include "base/log.hpp"
#include "item/codec.hpp"
#include "item/food.hpp"
#include "phys/minecart.hpp"
#include "server/game.hpp"
#include "server/mobs/piglins.hpp"
#include "server/redstone/redstone.hpp"
#include "server/save/tag_values.hpp"
#include "world/rail.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using entity::DamageSource;
using world::BlockState;
namespace dmg = proto::gen::damage;
namespace entity_type = proto::gen::entity_type;
namespace gp = proto::gen::physics;
namespace rail = world::rail;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr i32 kFuelOfOne = 3600, kMostFuel = 32000;  // MinecartFurnace.FUEL_TICKS_PER_ITEM, MAX_FUEL_TICKS
constexpr i32 kFuse = 80;                            // MinecartTNT.primeFuse
constexpr u8 kEventPrimed = 70;                      // ...and what its clients are told
constexpr i32 kActivationDelay = 4;                  // MinecartCommandBlock.ACTIVATION_DELAY
constexpr double kBoomSpeed2 = 0.009999999776482582;
constexpr float kMostPower = 128.0f;
// ComponentSerialization of CommonComponents.EMPTY: a string tag of nothing.
constexpr u8 kNoText[3] = {8, 0, 0};

phys::CartSort sort_of(u32 type) {
    return type == entity_type::kFurnaceMinecart                                         ? phys::CartSort::kFurnace
           : type == entity_type::kChestMinecart || type == entity_type::kHopperMinecart ? phys::CartSort::kHolds
                                                                                         : phys::CartSort::kPlain;
}
u8 hold_size(u32 type) {  // getContainerSize; 0: it holds nothing
    return type == entity_type::kChestMinecart ? 27 : type == entity_type::kHopperMinecart ? 5 : 0;
}

// MinecartItem.type: the item's cart. (There is no item of a spawner's.)
u32 cart_of_item(u32 item) {
    switch (item) {
        case gen::item::kChestMinecart: return entity_type::kChestMinecart;
        case gen::item::kFurnaceMinecart: return entity_type::kFurnaceMinecart;
        case gen::item::kTntMinecart: return entity_type::kTntMinecart;
        case gen::item::kHopperMinecart: return entity_type::kHopperMinecart;
        case gen::item::kCommandBlockMinecart: return entity_type::kCommandBlockMinecart;
        default: return entity_type::kMinecart;
    }
}

// Mth.clamp(value, 0.0F, 128.0F): "value < min ? min : Math.min(value, max)" - which leaves no number what it is, and that no
// blast is made of here.
float power_of(float v) { return !(v >= 0.0f) ? 0.0f : std::min(v, kMostPower); }

}  // namespace

// ---------------------------------------------------------------------------- made, and gone

void Game::cart_made(u32 slot) {
    carts_.make(slot);
    movers_[slot].body.report_landing = true;  // (Entity.causeFallDamage: who sits in it is hurt, and TNT goes off)
    const u32 type = ents_.type[ents_.by_slot(slot)];
    if (const u8 size = hold_size(type)) make_hold(slot, size);
    Cart& cart = *carts_.find(slot);
    if (type == entity_type::kCommandBlockMinecart) cart.command = std::make_unique<CommandBlockState>();
    if (type == entity_type::kSpawnerMinecart) {
        cart.spawner = std::make_unique<SpawnerState>();
        cart.spawner->cart = slot;
    }
}

void Game::cart_gone(u32 slot) { carts_.drop(slot); }

// ---------------------------------------------------------------------------- the tick

void Game::tick_minecart(u32 slot, u32 row) {
    const entity::Handle self = ents_.handle(row);
    const u32 type = ents_.type[row];
    const bool shaken = ents_.hull(row).hurt > 0 || ents_.hull(row).damage > 0.0f;
    if (UNLIKELY(shaken)) {
        if (const i32 hurt = ents_.hull(row).hurt; hurt > 0) ents_.set_hurt_time(row, hurt - 1);
        if (const float damage = ents_.hull(row).damage; damage > 0.0f) ents_.set_damage(row, damage - 1.0f);
    }
    phys::Motion m = motion_of(row);
    phys::World w = phys_world(slot);
    if (UNLIKELY(phys::cart_begin(w, m) == phys::Fate::kGone)) return remove_entity(slot);  // Entity.onBelowWorld
    {
        Cart& cart = *carts_.find(slot);  // "computeSpeed()"
        for (u32 a = 0; a < 3; ++a) {
            cart.went[a] = LIKELY(cart.was_somewhere) ? m.pos[a] - cart.was_at[a] : 0.0;
            cart.was_at[a] = m.pos[a];
        }
        cart.was_somewhere = true;
    }

    // Does it stand, or as good as? Then what it was is kept, to see whether this tick changes any of it. (On a plain rail
    // nothing ever stops a cart: it has 0.96 of its speed left a tick, for as long as a double can say so - long after that is
    // too little to take it anywhere, which is some nine hundred ticks - eight times as many of an empty chest's. No place there
    // is is told apart by less than kCrawl.)
    constexpr double kCrawl = 1.0e-8;
    const bool still = std::fabs(m.vel[0]) < kCrawl && std::fabs(m.vel[2]) < kCrawl && !shaken;
    const phys::Motion motion_before = m;
    phys::Body body_before;
    if (still) body_before = movers_[slot].body;
    float yaw_before = ents_.yaw[row];                // yRotO...
    double from[3] = {m.pos[0], m.pos[1], m.pos[2]};  // ...xo, yo, zo
    const bool flipped_before = carts_.find(slot)->flipped;

    phys::CartRun run;
    run.sort = sort_of(type);
    run.ridden = is_vehicle(row);
    if (UNLIKELY(run.ridden))
        if (const u32 rider = first_passenger(row); rider < players_.size())
            phys::move_intent(players_[rider].input, ents_.yaw[rider], run.intent);
    if (run.sort == phys::CartSort::kHolds) {
        if (const Hold* hold = holds_.find(slot)) {
            const ItemStack* const items = hold->items;
            run.keep = phys::hold_keep(hold->keep != kNone, container_signal(&items, 1, hold->size));
        }
    }
    {
        Cart& cart = *carts_.find(slot);
        for (u32 a = 0; a < 3; ++a) run.push[a] = cart.push[a];
        phys::cart_run(w, m, movers_[slot].body, run);
        for (u32 a = 0; a < 3; ++a) cart.push[a] = run.push[a];
        cart.on_rails = run.on_rails;
    }
    store_motion(row, m, movers_[slot].body);
    move_in_push_grid(slot, m.pos[0], m.pos[2]);

    // (What follows may hurt it, move it, remove it, and move the rows and the records: everything is asked for anew.)
    const auto here = [&] { return (row = ents_.resolve(self)) != kNone; };
    if (phys::Body& body = movers_[slot].body; UNLIKELY(body.landed)) {
        // (As a rule twice: from as high as it had fallen before this tick, and from as high as this tick took it - phys::Body::
        // landed_before.)
        const world::BlockState on = body.landed_on;
        const BlockPos at{body.landed_at[0], body.landed_at[1], body.landed_at[2]};
        const double fell = body.landed_distance, before = std::exchange(body.landed_before, 0.0);
        body.landed = false;
        if (before > 0.0) {
            fall_on(row, on, at, before, false);
            if (!here()) return;
        }
        fall_on(row, on, at, fell, false);
        if (!here()) return;
    }
    bool acted = false;  // an activator rail did something to it, or may at any time
    if (UNLIKELY(movers_[slot].body.heard)) play_step(row, movers_[slot].body);  // (what listens hears it, and nobody else)
    if (run.on_rails && world::block_of(run.state) == world::block_of(static_cast<BlockState>(gen::block::kActivatorRail))) {
        const bool powered = rail::powered(run.state, world::block_info_of(run.state));
        activate_cart(slot, powered);
        if (!here()) return;
        acted = powered;
        // One that its own command has put somewhere else is there as if it always had been, and is not turned the way it went
        // (Entity.teleportSetPosition: "setOldPosAndRot()").
        if (UNLIKELY(ents_.x[row] != m.pos[0] || ents_.y[row] != m.pos[1] || ents_.z[row] != m.pos[2] ||
                     std::bit_cast<u32>(ents_.yaw[row]) != std::bit_cast<u32>(yaw_before))) {
            from[0] = ents_.x[row], from[1] = ents_.y[row], from[2] = ents_.z[row];
            yaw_before = ents_.yaw[row];
        }
    }
    m = motion_of(row);
    {
        float yaw = ents_.yaw[row];
        Cart& cart = *carts_.find(slot);
        phys::cart_settle(w, m, movers_[slot].body, run, from, yaw_before, yaw, cart.flipped);
        ents_.yaw[row] = yaw;
        ents_.pitch[row] = 0.0f;  // setXRot(0.0F)
    }
    store_motion(row, m, movers_[slot].body);
    cart_takes_in(slot, m.pos[0] != motion_before.pos[0] || m.pos[2] != motion_before.pos[2]);
    if (!here()) return;
    m = motion_of(row);
    phys::cart_end(w, m, movers_[slot].body);
    store_motion(row, m, movers_[slot].body);
    const bool burnt = cart_took(slot, motion_before.pos, run.pricks);
    if (!here()) return;

    // ---- what its class does behind AbstractMinecart.tick
    bool busy = burnt || acted;
    Cart& cart = *carts_.find(slot);
    switch (type) {
        case entity_type::kFurnaceMinecart:
            if (cart.fuel > 0) --cart.fuel;
            if (cart.fuel <= 0) cart.push[0] = cart.push[1] = cart.push[2] = 0.0;
            ents_.set_cart_fuel(row, cart.fuel > 0);
            busy |= cart.fuel > 0;
            break;
        case entity_type::kTntMinecart: {
            busy |= cart.fuse >= 0;
            const double speed2 = ents_.vx[row] * ents_.vx[row] + ents_.vz[row] * ents_.vz[row];
            const bool ran_into = movers_[slot].body.horizontal_collision && speed2 >= kBoomSpeed2;
            if (cart.fuse > 0)
                --cart.fuse;
            else if (cart.fuse == 0)
                return explode_cart(row, speed2, lit_by(cart));
            if (ran_into) return explode_cart(row, speed2, lit_by(cart));
            break;
        }
        case entity_type::kHopperMinecart:
            busy |= cart.enabled;
            if (cart.enabled) cart_sucks(slot, row);
            break;
        case entity_type::kSpawnerMinecart:
            busy = true;
            spawner_tick(*cart.spawner, {floor_int(ents_.x[row]), floor_int(ents_.y[row]), floor_int(ents_.z[row])});
            break;
        default: break;
    }
    // A tick that left every bit of it as it was, and nothing of it to count down: the next will too. (A cart that comes near
    // wakes it - cart_takes_in -, a hit does, a block as it changes, who stands in it as they push it.) But for its velocity,
    // where that no longer takes it anywhere: less and less of it would be left for hours. It keeps what it has as it comes to
    // rest - of all that is seen of it only `Motion` says so, in the place of a smaller number.
    if (!still || busy || !here() || UNLIKELY(ents_.mounted(row)) || portal_counts(slot)) return;
    // (Somebody who is a wall to it may go, and nothing says so to who leans on them: on a slope, or on what is no rail. On a
    // level rail it leans on nobody, and carts that have run up behind each other all rest.)
    if (w.walled && !(run.on_rails && !rail::is_slope(rail::shape_of(run.state, world::block_info_of(run.state))))) return;
    if (movers_[slot].body.fire_ticks > 0 || std::bit_cast<u32>(ents_.yaw[row]) != std::bit_cast<u32>(yaw_before) ||
        carts_.find(slot)->flipped != flipped_before)
        return;
    m = motion_of(row);
    phys::Motion slower = motion_before;
    if (std::fabs(m.vel[0]) + std::fabs(m.vel[2]) <= std::fabs(slower.vel[0]) + std::fabs(slower.vel[2]))
        slower.vel[0] = m.vel[0], slower.vel[2] = m.vel[2];
    if (phys::same_state(slower, body_before, m, movers_[slot].body)) sleep(slot);
}

// What the blocks and the fluids it was in take of it: every look at a cactus is a prick, every block of fire burns it, and lava
// (Entity.lavaHurt: "if (hurtServer(level, damageSources().lava(), 4.0F) && shouldPlayLavaHurtSound() && !isSilent())
// playSound(GENERIC_BURN, 0.4F, 2.0F + random.nextFloat() * 0.4F)"). True: something did.
bool Game::cart_took(u32 slot, const double before[3], u32 pricks) {
    u32 row = ents_.by_slot(slot);
    const entity::Handle self = ents_.handle(row);
    phys::Body& body = movers_[slot].body;
    const Burnt burnt = took_fire(row, body, before, false);
    const bool frosted = UNLIKELY(body.freezes || body.ignited) && frost_of(row, body);
    if (UNLIKELY(body.melted)) melt_all(body, row);
    if (LIKELY(pricks == 0 && !burnt.any())) return frosted;
    const auto here = [&] { return (row = ents_.resolve(self)) != kNone; };
    for (u32 i = 0; i < pricks && here(); ++i) hurt(row, entity::damage_of(dmg::kCactus), 1.0f);
    for (u32 i = 0; i < burnt.fire && here(); ++i) hurt(row, entity::damage_of(dmg::kInFire), burnt.fire_damage(i));
    if (burnt.lava == 0 || !here()) return true;
    // (What is gone is still told that it burns, as often as it was found in lava: VehicleEntity.hurtServer, "if (isRemoved())
    // return true".)
    const double x = ents_.x[row], y = ents_.y[row], z = ents_.z[row];
    const bool quiet = silent(row);
    for (u32 i = 0; i < burnt.lava; ++i)
        if ((!here() || hurt(row, entity::damage_of(dmg::kLava), 4.0f)) && !quiet)
            play_sound(gen::sound::kEntityGenericBurn, gp::kEntity[entity_type::kMinecart].sound_source, x, y, z, 0.4f,
                       2.0f + random_float() * 0.4f);
    return true;
}

// OldMinecartBehavior.pushAndPickupEntities: a plain cart that goes pushes whoever it is that it does not take in - a player, an
// iron golem, another cart, one that sits on something, anybody once somebody sits in it -, and takes in the rest; any other
// pushes the carts beside it. `moved`: it is not where it was as its tick began. Then a cart it has come near has its own tick
// again, for it is that one's to push as well (AbstractMinecart.push does nothing to two that do not stand in the way the pushed
// one looks: one at rest across the rails is pushed by nobody, but pushes). Else two that rest side by side would keep each other
// awake.
void Game::cart_takes_in(u32 slot, bool moved) {
    u32 row = ents_.by_slot(slot);
    const entity::Handle self = ents_.handle(row);
    constexpr double kBeside = 0.20000000298023224;
    const world::Aabb box = world::inflated(box_of(row), kBeside, 0.0, kBeside);
    std::vector<u32>& met = cart_scratch_;
    met.clear();
    const bool takes =
        ents_.type[row] == entity_type::kMinecart && ents_.vx[row] * ents_.vx[row] + ents_.vz[row] * ents_.vz[row] >= 0.01;
    // "getEntities(minecart, hitbox, EntitySelector.pushableBy(minecart))" - and of one that takes nobody in every cart beside
    // it, whatever their teams ("getEntities(minecart, hitbox)").
    takes ? pushables_by(slot, box, met) : pushables_in(box, slot, met);
    if (LIKELY(met.empty())) return;
    std::vector<u32> all = std::exchange(met, {});  // (who gets in may be a vehicle itself, whose ride asks for this list)
    for (const u32 other : all) {
        const u32 who = ents_.by_slot(other);
        if (who == kNone || (row = ents_.resolve(self)) == kNone) continue;
        const u32 type = ents_.type[who];
        if (moved && entity::is_cart(type)) wake(other);
        if (!takes) {
            if (entity::is_cart(type) && !same_vehicle(who, row)) push_by(who, row);
        } else if (type == entity_type::kPlayer || type == entity_type::kIronGolem || entity::is_cart(type) || is_vehicle(row) ||
                   is_passenger(who)) {
            push_by(who, row);
        } else {
            start_riding(who, row);
        }
    }
    met = std::move(all);
}

// AbstractMinecart.activateMinecart, of its class: an activator rail it runs on, with a signal or without.
void Game::activate_cart(u32 slot, bool powered) {
    u32 row = ents_.by_slot(slot);
    Cart& cart = *carts_.find(slot);
    switch (ents_.type[row]) {
        case entity_type::kMinecart: {  // everybody out, and it rocks
            if (!powered) return;
            const entity::Handle self = ents_.handle(row);
            if (is_vehicle(row)) eject_passengers(row);
            if ((row = ents_.resolve(self)) == kNone || ents_.hull(row).hurt != 0) return;
            ents_.set_hurt_dir(row, java_sub(0, ents_.hull(row).hurt_dir));
            ents_.set_hurt_time(row, 10);
            ents_.set_damage(row, 50.0f);
            mark_hurt(row);
            return;
        }
        case entity_type::kHopperMinecart: cart.enabled = !powered; return;
        case entity_type::kTntMinecart:
            if (powered && cart.fuse < 0) light_cart(row, nullptr);
            return;
        case entity_type::kCommandBlockMinecart: {
            if (!powered || java_sub(tick_count(row), cart.activated) < kActivationDelay) return;
            const entity::Handle self = ents_.handle(row);
            command_cart_perform(slot);
            if ((row = ents_.resolve(self)) != kNone) carts_.find(slot)->activated = tick_count(row);
            return;
        }
        default: return;
    }
}

// ---------------------------------------------------------------------------- one that is pushed

// AbstractMinecart.push(Entity): apart, a cart a quarter as hard as it is itself pushed - and two carts, one behind the other, go
// on as one (pushOtherMinecart).
void Game::cart_pushed(u32 row, u32 by) {
    const u32 slot = ents_.slot[row], other = ents_.slot[by];
    if (movers_[slot].body.no_physics || (other < movers_.size() && movers_[other].body.no_physics)) return;
    const auto as = [&](u32 r) {
        return phys::CartPush{{ents_.x[r], ents_.y[r], ents_.z[r]},
                              {ents_.vx[r], ents_.vy[r], ents_.vz[r]},
                              ents_.yaw[r],
                              ents_.type[r] == entity_type::kFurnaceMinecart};
    };
    phys::CartPush a = as(row), b = as(by);
    if (!entity::is_cart(ents_.type[by])) {
        double xa, za;
        if (!phys::cart_push(a.pos, b.pos, xa, za)) return;
        push(row, -xa, 0.0, -za);
        push(by, xa / 4.0, 0.0, za / 4.0);
        return;
    }
    if (!phys::cart_push_cart(a, b)) return;
    const auto put = [&](u32 r, const phys::CartPush& p, bool pushed) {
        wake(ents_.slot[r]);
        ents_.vx[r] = p.vel[0], ents_.vy[r] = p.vel[1], ents_.vz[r] = p.vel[2];
        if (pushed) ents_.flags[r] |= entity::flag::kNeedsSync;  // (Entity.push: "needsSync = true")
    };
    put(row, a, b.furnace || !a.furnace);
    put(by, b, a.furnace || !b.furnace);
}

// getMotionDirection: "flipped ? getDirection().getOpposite().getClockWise() : getDirection().getClockWise()".
u32 Game::cart_direction(u32 row) const {
    const u32 looks = horizontal_direction(ents_.yaw[row]);
    const Cart* cart = carts_.find(ents_.slot[row]);
    return redstone::clockwise(cart && cart->flipped ? world::opposite(looks) : looks);
}

// ---------------------------------------------------------------------------- a click

Game::Used Game::cart_interact(u32 pi, u32 row, u32 hand) {
    switch (ents_.type[row]) {
        case entity_type::kMinecart:
            // Minecart.interact: "if (!player.isSecondaryUseActive() && !isVehicle() && ...) return player.startRiding(this) ?
            // SUCCESS_SERVER : CONSUME"
            if (players_[pi].shift || is_vehicle(row)) return Used::kPass;
            return start_riding(pi, row) ? Used::kSuccessServer : Used::kConsume;
        case entity_type::kChestMinecart: {
            const bool opened = open_hold(pi, row);
            game_event_of(events::kContainerOpen, row, pi);  // (whether it opened or not: interactWithContainerVehicle)
            piglins::anger_nearby(*this, pi, true);
            return opened ? Used::kSuccess : Used::kConsume;
        }
        case entity_type::kHopperMinecart: return open_hold(pi, row) ? Used::kSuccess : Used::kConsume;
        case entity_type::kFurnaceMinecart: {  // MinecartFurnace.interact, addFuel: away from who stokes it
            Cart& cart = *carts_.find(ents_.slot[row]);
            const Player& p = players_[pi];
            const ItemStack& held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
            if (!held.empty() && item::is_cart_fuel(held.item()) && java_add(cart.fuel, kFuelOfOne) <= kMostFuel) {
                cart.fuel = java_add(cart.fuel, kFuelOfOne);
                if (cart.fuel > 0) {
                    cart.push[0] = ents_.x[row] - ents_.x[pi], cart.push[1] = 0.0;
                    cart.push[2] = ents_.z[row] - ents_.z[pi];
                }
                wake(ents_.slot[row]);
                consume(pi, hand);
            }
            return Used::kSuccess;
        }
        case entity_type::kCommandBlockMinecart:
            // (Its client opens the screen, of what it was shown: MinecartCommandBlock.interact, "if (level().isClientSide())".)
            return game_master(pi) ? Used::kSuccess : Used::kPass;
        default: return Used::kPass;
    }
}

// getPickResult, of its class: what the middle click gives - which is not what is left of it, of one that runs commands.
u32 Game::cart_pick(u32 type) {
    switch (type) {
        case entity_type::kChestMinecart: return gen::item::kChestMinecart;
        case entity_type::kFurnaceMinecart: return gen::item::kFurnaceMinecart;
        case entity_type::kTntMinecart: return gen::item::kTntMinecart;
        case entity_type::kHopperMinecart: return gen::item::kHopperMinecart;
        case entity_type::kCommandBlockMinecart: return gen::item::kCommandBlockMinecart;
        default: return gen::item::kMinecart;  // (a spawner's too)
    }
}

// ---------------------------------------------------------------------------- a cart of TNT

// MinecartTNT.damageSourceIgnitesTnt: what flies does, burning; else a fire, an explosion.
bool Game::lights_tnt(const DamageSource& source) const {
    const u32 direct = source.direct == entity::kNoEntity ? kNone : ents_.by_slot(source.direct);
    if (direct != kNone && is_shot(source.direct)) return on_fire(direct);
    return source.is(dmg::kTagIsFire) || source.is(dmg::kTagIsExplosion);
}

bool Game::cart_breaks_of(u32 row, const DamageSource& source) {
    return ents_.type[row] == entity_type::kTntMinecart && lights_tnt(source);
}

// MinecartTNT.destroy(level, source): lit instead - it goes, or what broke it would light it - with a fuse that is drawn.
bool Game::cart_destroyed(u32 row, const DamageSource& source) {
    if (ents_.type[row] != entity_type::kTntMinecart) return false;
    const double speed2 = ents_.vx[row] * ents_.vx[row] + ents_.vz[row] * ents_.vz[row];
    if (!lights_tnt(source) && !(speed2 >= kBoomSpeed2)) return false;
    const u32 slot = ents_.slot[row];
    if (carts_.find(slot)->fuse < 0) {
        light_cart(row, &source);
        const i32 first = static_cast<i32>(random_int(20));
        carts_.find(slot)->fuse = first + static_cast<i32>(random_int(20));
    }
    return true;
}

// MinecartTNT.primeFuse. Who is behind it - of what somebody lit first - is behind what it blows up (ignitionSource).
void Game::light_cart(u32 row, const DamageSource* source) {
    if (!tnt_explodes_) return;
    Cart& cart = *carts_.find(ents_.slot[row]);
    cart.fuse = kFuse;
    if (source && !cart.lit) {
        const u32 by = source->cause == entity::kNoEntity ? kNone : ents_.by_slot(source->cause);
        cart.lit = true;
        cart.lit_by = by == kNone ? 0 : ents_.handle(by);
    }
    wake(ents_.slot[row]);
    entity_event(row, kEventPrimed);
    if (!silent(row))
        play_sound(gen::sound::kEntityTntPrimed, cb::Sound::kSourceBlocks, ents_.x[row], ents_.y[row], ents_.z[row], 1.0f, 1.0f);
}

// ...by slot; kNone: nobody, or one that is gone.
u32 Game::lit_by(const Cart& cart) const {
    const u32 row = cart.lit_by ? ents_.resolve(cart.lit_by) : kNone;
    return row == kNone ? kNone : ents_.slot[row];
}

// MinecartTNT.explode: as hard as its tag says, and more by how fast it went (`speed2`: the square of that) - a draw of it. It is
// there while it goes off, and what it hurts is told that it was this cart; then it is gone, and who sat in it out of it.
void Game::explode_cart(u32 row, double speed2, u32 cause) {
    const entity::Handle self = ents_.handle(row);
    const u32 slot = ents_.slot[row];
    Cart& cart = *carts_.find(slot);
    if (cart.exploding) return;
    if (!tnt_explodes_) {  // "else if (isPrimed()) discard()"
        if (cart.fuse > -1) remove_entity(slot);
        return;
    }
    cart.exploding = true;
    const double speed = std::min(std::sqrt(speed2), 5.0);
    const float power = static_cast<float>(static_cast<double>(cart.power) +
                                           static_cast<double>(cart.speed_factor) * random_double() * 1.5 * speed);
    Blast blast = tnt_blast();
    blast.cause = cause;
    blast.spares_rails = cart.fuse > -1;  // isPrimed
    explode(ents_.x[row], ents_.y[row], ents_.z[row], power, slot, &blast);
    if (ents_.resolve(self) != kNone) remove_entity(slot);
}

// MinecartTNT.hurtServer, before VehicleEntity's: an arrow that burns sets it off, as hard as it came. True: it is gone, or on
// its way (VehicleEntity.hurtServer: "if (isRemoved()) return true").
bool Game::tnt_cart_shot(u32 row, const DamageSource& source) {
    if (carts_.find(ents_.slot[row])->exploding) return true;
    const u32 direct = source.direct == entity::kNoEntity ? kNone : ents_.by_slot(source.direct);
    if (direct == kNone || !is_shot(source.direct)) return false;
    const u8 kind = shots_[source.direct].kind;
    if (!(arrow_kind(kind) || kind == kShotTrident) || !on_fire(direct)) return false;
    const double vx = ents_.vx[direct], vy = ents_.vy[direct], vz = ents_.vz[direct];
    const entity::Handle self = ents_.handle(row);
    explode_cart(row, vx * vx + vy * vy + vz * vz, source.cause == entity::kNoEntity ? kNone : source.cause);
    return ents_.resolve(self) == kNone;  // (with tnt_explodes off one that is not primed is there still: a hit like any other)
}

// MinecartTNT.causeFallDamage: of three blocks and more it goes off, harder the further it fell. True: it is gone.
bool Game::tnt_cart_fell(u32 row, double distance) {
    if (!(distance >= 3.0)) return false;
    const double power = distance / 10.0;
    const entity::Handle self = ents_.handle(row);
    explode_cart(row, power * power, lit_by(*carts_.find(ents_.slot[row])));
    return ents_.resolve(self) == kNone;
}

// ---------------------------------------------------------------------------- a cart with a hopper

// MinecartHopper.tryConsumeItems, suckInItems: as a hopper that stands where it is - and else what lies beside it.
void Game::cart_sucks(u32 slot, u32 row) {
    const Sucker self{slot, {}, ents_.x[row], ents_.y[row] + 0.5, ents_.z[row]};
    if (!hopper_suck(self) && !hopper_suck_items(self, world::inflated(box_of(row), 0.25, 0.0, 0.25))) return;
    hold_changed(slot);
}

// ---------------------------------------------------------------------------- a cart with a command block

// MinecartCommandBase.onUpdated: its viewers are shown what it runs and what it said - which its editor reads. (Either value
// that is another by now comes back to it: MinecartCommandBlock.onSyncedDataUpdated, on the server too. So a command that is new
// has no successes, and an output that is gone is the empty text from then on.)
void Game::show_cart_command(u32 row) {
    if (row == kNone) return;
    Cart* const cart = carts_.find(ents_.slot[row]);
    if (!cart || !cart->command) return;
    CommandBlockState& c = *cart->command;
    const auto bytes = [](std::string_view s) { return std::vector<u8>(s.begin(), s.end()); };
    if (const std::vector<u8> now = bytes(c.command); now != ents_.hull(row).command) {
        ents_.set_cart_command(row, now);
        c.success = 0;
    }
    const bool none = c.last_output.empty() || std::ranges::equal(c.last_output, kNoText);
    if (none && !ents_.hull(row).last_output.empty()) c.last_output.assign(std::begin(kNoText), std::end(kNoText));
    ents_.set_cart_output(row, none ? std::vector<u8>{} : c.last_output);
}

i32 Game::cart_successes(u32 slot) const {
    const Cart* cart = carts_.find(slot);
    return cart && cart->command ? cart->command->success : 0;
}

// ---------------------------------------------------------------------------- on a detector rail

// DetectorRailBlock.getInteractingMinecartOfType: "level.getEntitiesOfClass(type, getSearchBB(pos), containerEntitySelector)" -
// the box is a fifth of a block within the rail's. The first of them, which here is the one that ticks first. kNone: none.
u32 Game::cart_on_rail(BlockPos pos, CartKind kind) const {
    if (carts_.none()) return kNone;
    const world::Aabb box{{pos.x + 0.2, static_cast<double>(pos.y), pos.z + 0.2},
                          {java_add(pos.x, 1) - 0.2, java_add(pos.y, 1) - 0.2, java_add(pos.z, 1) - 0.2}};
    const double reach = static_cast<double>(push_half_width_);
    u32 first = kNone;
    push_grid_.for_each(push_cell_of(box.min[0] - reach), push_cell_of(box.min[2] - reach), push_cell_of(box.max[0] + reach),
                        push_cell_of(box.max[2] + reach), [&](u32 slot) {
                            const u32 row = ents_.by_slot(slot);
                            if (!entity::is_cart(ents_.type[row])) return;
                            if (kind == CartKind::kCommand && ents_.type[row] != entity_type::kCommandBlockMinecart) return;
                            if (kind == CartKind::kHolds && !holds_.find(slot)) return;
                            if (!world::intersects(box, box_of(row))) return;
                            if (first == kNone || movers_[slot].order < movers_[ents_.slot[first]].order) first = row;
                        });
    return first;
}

// ---------------------------------------------------------------------------- put down

// AbstractMinecart.createMinecart (setInitialPos, EntityType.createDefaultStackConfig) and addFreshEntity: what the stack is
// called is its, and what its ENTITY_DATA says of a cart of its type - of one that runs commands, by an operator alone
// (onlyOpCanSetNbt; `by`: whose hand it is, kNone: a dispenser's). False: that asks for what this server cannot do.
bool Game::put_cart(double x, double y, double z, const ItemStack& stack, u32 by) {
    if (ents_.full()) return false;
    const u32 type = cart_of_item(stack.item());
    const u32 slot = summon(type, x, y, z, 0.0f);
    if (slot == kNone) return false;
    take_stack_components(ents_.by_slot(slot), stack);
    const item::Patches::Found data = item::effective(stack, item::component::kEntityData);
    if (data.state != item::Patches::State::kSet) return true;
    Reader r(data.value);
    const u32 of = r.varint();
    const std::span<const u8> rest = r.bytes(r.remaining());
    if (!r.ok || of != type || (entity_type::kInfo[type].op_only_data && !(by != kNone && players_[by].level > 0))) return true;
    nbt::Doc doc;
    if (doc.parse(rest, nbt::Form::kNameless, nbt::kTrusted) != nbt::Error::kNone || doc.root().type != nbt::kCompound)
        return true;
    std::string why;
    if (load_over(slot, doc.root(), why)) return true;
    LOG_DEBUG("a cart whose item asks for what this server cannot do: %s", why.c_str());
    remove_entity(slot);
    return false;
}

// MinecartItem.useOn: on a rail, a sixteenth of a block over its foot, half a block higher on a slope.
Game::Used Game::use_minecart_on(u32 pi, const sb::UseItemOn& u, const ItemStack& held) {
    const BlockState state = world_.block(u.pos.x, u.pos.y, u.pos.z);
    if (!rail::is_rail(state)) return Used::kFail;
    if (!may_use(pi, held)) return Used::kFail;  // (a name, its data: all of it becomes the cart's)
    const bool slope = rail::is_slope(rail::shape_of(state, world::block_info_of(state)));
    const double y = static_cast<double>(u.pos.y) + 0.0625 + (slope ? 0.5 : 0.0);
    if (!put_cart(u.pos.x + 0.5, y, u.pos.z + 0.5, held, pi)) return Used::kFail;
    game_event(events::kEntityPlace, u.pos, pi, world_.block(u.pos.x, u.pos.y - 1, u.pos.z));
    return Used::kSuccess;
}

// MinecartDispenseItemBehavior.execute: onto the rail before it, or over an edge onto the one below that.
bool Game::dispense_minecart(BlockPos pos, u32 facing, const ItemStack& stack) {
    const double x = pos.x + 0.5 + static_cast<double>(world::kStepX[facing]) * 1.125;
    const double y = static_cast<double>(pos.y) + static_cast<double>(world::kStepY[facing]);  // "Math.floor(center.y()) + stepY"
    const double z = pos.z + 0.5 + static_cast<double>(world::kStepZ[facing]) * 1.125;
    const BlockPos front = redstone::step(pos, facing);
    const auto slope = [](BlockState s) { return rail::is_slope(rail::shape_of(s, world::block_info_of(s))); };
    const BlockState state = world_.block(front.x, front.y, front.z);
    double over;
    if (rail::is_rail(state)) {
        over = slope(state) ? 0.6 : 0.1;
    } else {
        if (!world::is_air(state)) return false;
        const BlockState below = world_.block(front.x, front.y - 1, front.z);
        if (!rail::is_rail(below)) return false;
        over = facing == world::kDown || !slope(below) ? -0.9 : -0.4;
    }
    return put_cart(x, y + over, z, stack, kNone);
}

// ---------------------------------------------------------------------------- what it keeps

// readAdditionalSaveData, of AbstractMinecart and the classes below it.
void Game::read_cart_tag(u32 type, nbt::Tag tag, EntityTag& out) {
    CartTag& t = out.cart;
    if (BlockState shown; block_state_of(tag.get("DisplayState"), shown)) t.display = shown;
    t.has_offset = tag.get("DisplayOffset").numeric();
    t.display_offset = int_or(tag, "DisplayOffset", 0);
    t.flipped = bool_or(tag, "FlippedRotation", false);
    t.first_tick = bool_or(tag, "HasTicked", false);
    if (const u8 size = hold_size(type)) read_hold_tag(tag, size, t.hold);
    switch (type) {
        case entity_type::kHopperMinecart: t.enabled = bool_or(tag, "Enabled", true); break;
        case entity_type::kFurnaceMinecart: {
            // (One that is no number, or without end, gives vanilla's cart no velocity that it takes - Entity.setDeltaMovement -:
            // here it is no push.)
            const auto finite = [](double v) { return std::isfinite(v) ? v : 0.0; };
            t.push[0] = finite(double_or(tag, "PushX", 0.0)), t.push[1] = finite(double_or(tag, "PushZ", 0.0));
            t.fuel = short_or(tag, "Fuel", 0);
            break;
        }
        case entity_type::kTntMinecart:
            t.fuse = int_or(tag, "fuse", -1);
            t.power = power_of(float_or(tag, "explosion_power", 4.0f));
            t.speed_factor = power_of(float_or(tag, "explosion_speed_factor", 1.0f));
            break;
        case entity_type::kCommandBlockMinecart: {
            std::string why;
            t.command.emplace();
            if (!read_command_block_tag(tag, *t.command, why)) LOG_DEBUG("a cart's command block: %s", why.c_str());
            break;
        }
        case entity_type::kSpawnerMinecart:
            t.spawner.emplace();
            load_spawner(tag, *t.spawner);
            break;
        default: break;
    }
}

void Game::take_cart_tag(u32 slot, CartTag&& t) {
    const u32 row = ents_.by_slot(slot), type = ents_.type[row];
    Cart& cart = *carts_.find(slot);
    movers_[slot].body.first_tick = t.first_tick;
    cart.flipped = t.flipped;
    ents_.set_display_block(row, t.display);
    // "getIntOr("DisplayOffset", getDefaultDisplayOffset())"
    const entity::Hull& hull = ents_.hull(row);
    const i32 shown = hull.offset_set ? hull.display_offset : entity::cart_offset(type);
    if (const i32 offset = t.has_offset ? t.display_offset : entity::cart_offset(type); offset != shown)
        ents_.set_display_offset(row, offset);
    if (hold_size(type)) take_hold_tag(slot, std::move(t.hold));
    cart.enabled = t.enabled;
    cart.push[0] = t.push[0], cart.push[1] = 0.0, cart.push[2] = t.push[1];
    cart.fuel = t.fuel;
    cart.fuse = t.fuse, cart.power = t.power, cart.speed_factor = t.speed_factor;
    if (cart.command && t.command) {
        *cart.command = std::move(*t.command);
        show_cart_command(row);
    }
    if (cart.spawner && t.spawner) {
        *cart.spawner = std::move(*t.spawner);
        cart.spawner->cart = slot;
    }
    wake(slot);
}

// addAdditionalSaveData. Not `all`: what is as a tag without the key is read.
void Game::write_cart_tag(u32 row, nbt::Writer& w, bool all) const {
    const u32 slot = ents_.slot[row], type = ents_.type[row];
    const Cart* cart = carts_.find(slot);
    if (!cart) return;
    const entity::Hull& hull = ents_.hull(row);
    if (hull.display_block) put_block_state(w, "DisplayState", static_cast<BlockState>(hull.display_block));
    if (hull.offset_set && hull.display_offset != entity::cart_offset(type)) w.put_int("DisplayOffset", hull.display_offset);
    if (all || cart->flipped) w.put_byte("FlippedRotation", cart->flipped);
    const bool first_tick = movers_[slot].body.first_tick;
    if (all || first_tick) w.put_byte("HasTicked", first_tick);
    if (hold_size(type)) write_hold_tag(slot, w);
    switch (type) {
        case entity_type::kHopperMinecart:
            if (all || !cart->enabled) w.put_byte("Enabled", cart->enabled);
            break;
        case entity_type::kFurnaceMinecart:
            if (all || cart->push[0] != 0 || cart->push[2] != 0)
                w.put_double("PushX", cart->push[0]), w.put_double("PushZ", cart->push[2]);
            if (all || cart->fuel) w.put_short("Fuel", static_cast<i16>(cart->fuel));
            break;
        case entity_type::kTntMinecart:
            if (all || cart->fuse != -1) w.put_int("fuse", cart->fuse);
            if (cart->power != 4.0f) w.put_float("explosion_power", cart->power);
            if (cart->speed_factor != 1.0f) w.put_float("explosion_speed_factor", cart->speed_factor);
            break;
        case entity_type::kCommandBlockMinecart: write_base_command_block(*cart->command, w); break;
        case entity_type::kSpawnerMinecart: write_spawner(*cart->spawner, w, false); break;
        default: break;
    }
}

}  // namespace server
