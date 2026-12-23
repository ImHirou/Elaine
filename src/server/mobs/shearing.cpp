// SPDX-License-Identifier: GPL-3.0-or-later
// What a dispenser's shears take off whoever stands before it, and what is done to two mobs that have no mind here. Ports
// of (26.3):
//   ShearsDispenseItemBehavior.tryShearEntity   the first of those in the block that is `Shearable` and ready: a sheep, a
//                                               mooshroom, a snow golem, a bogged, a sulfur cube - each shorn by its own
//                                               function, in its class's file -, and a copper golem, which is here
//   CopperGolem.shear, readyForShearing         the flower off its antenna - by a hand too (mobInteract)
//   Tadpole, Animal.mobInteract, AgeableMob.setAgeLocked   what the young of those without a mind eat out of a hand,
//                                               and the golden dandelion that keeps them young
//
// A copper golem stands and does nothing here. Of its hand what it holds, its wax and its weather are left out
// (CopperGolem.mobInteract: nothing keeps them).
#include <algorithm>

#include "base/among.hpp"
#include "entity/bucketed.hpp"
#include "server/game.hpp"
#include "server/mobs/sulfur_cube.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;
namespace mobs = proto::gen::mobs;
namespace eq = item::equip;
namespace it = proto::gen::item;

namespace {

constexpr u32 kAntenna = eq::kSaddle;  // CopperGolem.EQUIPMENT_SLOT_ANTENNA

}  // namespace

// Shearable.readyForShearing, of whoever is one. False: no such thing, or nothing to take off it.
bool Game::shears_ready(u32 row) const {
    switch (ents_.type[row]) {
        case entity_type::kSheep: {  // "!isSheared() && !isBaby()"
            const entity::Cold* c = ents_.cold(row);
            return !(c && ((c->wool & 16) || is_small(row, *c)));
        }
        case entity_type::kMooshroom: {  // "!isBaby()"
            const entity::Cold* c = ents_.cold(row);
            return !(c && is_small(row, *c));
        }
        case entity_type::kSnowGolem:  // "hasPumpkin()"
        case entity_type::kBogged:     // "!isSheared()"
            return !ents_.monster(row, entity::cold::kSheared);
        case entity_type::kCopperGolem: {
            const ItemStack& flower = equipment(row, kAntenna);
            return !flower.empty() && base::among(gen::kShearableFromCopperGolem, flower.item());
        }
        case entity_type::kSulfurCube: return SulfurCubeCode::has_block(*this, row);  // "hasBodyItem()"
        default: return false;
    }
}

// ShearsDispenseItemBehavior.tryShearEntity: of those in the block the first that is on a lead, or holds one, is cut off
// (shearOffAllLeashConnections(null): of whatever it is, whether it lives or not) - or, if that comes first, one that is alive
// and ready is shorn, and it is told of where they stand. False: there is none.
bool Game::shear_somebody(BlockPos at, const ItemStack& tool) {
    std::vector<u32> there;
    const bool leads = !ents_.leads.none();
    living_in_block(at, there, leads);
    for (const u32 slot : there) {
        const u32 row = ents_.by_slot(slot);
        if (row == kNone || (row < players_.size() && players_[row].spectator())) continue;
        if (UNLIKELY(leads) && shear_leads(row, kNone)) return true;
        if (dead_or_dying(row) || !shears_ready(row)) continue;
        constexpr u32 kBlocks = cb::Sound::kSourceBlocks;
        switch (ents_.type[row]) {
            case entity_type::kSheep: shear_sheep(row, tool, kBlocks); break;
            case entity_type::kMooshroom: shear_mooshroom(row, tool, kBlocks); break;
            case entity_type::kSnowGolem: shear_snow_golem(row, tool, kBlocks); break;
            case entity_type::kBogged: shear_bogged(row, tool, kBlocks); break;
            case entity_type::kCopperGolem: shear_copper_golem(row, kBlocks); break;
            default: SulfurCubeCode::shear(*this, row); break;
        }
        game_event(events::kShear, at);
        return true;
    }
    return false;
}

// CopperGolem.shear: heard, and the flower lies a block and a half over its feet ("spawnAtLocation(level, itemStack, 1.5f)").
void Game::shear_copper_golem(u32 row, u32 source) {
    entity_sound(ents_.slot[row], gen::sound::kEntityCopperGolemShear, source, 1.0f, 1.0f);
    ItemStack flower = equipment(row, kAntenna);
    const double x = ents_.x[row], y = ents_.y[row] + static_cast<double>(1.5f), z = ents_.z[row];
    equip_in_world(row, kAntenna, {});
    spawn_item(std::move(flower), x, y, z, 10);
}

// Mob.mobInteract of a mob without a mind, of the classes that are here: the shears that take a copper golem's flower, the bucket
// that takes up who goes into one (server/items/mob_buckets.cpp), what a young axolotl and a tadpole eat, and the flower that
// keeps them young. kPass: there is nothing of it here.
Game::Used Game::mindless_interact(u32 pi, u32 row, u32 hand) {
    const Player& p = players_[pi];
    const ItemStack held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];  // (a copy: it changes)
    const u32 type = ents_.type[row], slot = ents_.slot[row];
    if (held.empty()) return Used::kPass;
    const entity::Cold* const c = ents_.cold(row);
    const bool young = c && is_small(row, *c);
    const auto fed = [&] {
        const Used used = feed_young(pi, row, hand, held);
        return used != Used::kPass ? used : lock_age_mindless(pi, row, hand, held);
    };
    switch (type) {
        case entity_type::kCopperGolem: break;
        case entity_type::kTadpole:  // Tadpole.mobInteract: food, the flower, then the bucket
            if (const Used used = fed(); used != Used::kPass) return used;
            return take_into_bucket(pi, row, hand, held);
        case entity_type::kAxolotl:  // Axolotl.mobInteract: the bucket, then Animal's
            if (const Used used = take_into_bucket(pi, row, hand, held); used != Used::kPass) return used;
            return young ? fed() : Used::kPass;
        default: return entity::bucketed_of(type).is_one ? take_into_bucket(pi, row, hand, held) : Used::kPass;
    }
    if (held.item() != it::kShears || !shears_ready(row)) return Used::kPass;
    shear_copper_golem(row, cb::Sound::kSourcePlayers);
    mob_sheared(slot, pi);
    hurt_and_break(pi, hand, 1);
    return Used::kSuccess;
}

// Animal.mobInteract and Tadpole's, of a young one and its food: it is so much nearer to grown
// (getSpeedUpSecondsWhenFeeding: a tenth of what it lacks) - unless it is kept young. An axolotl eats out of a bucket, which is
// one of water then (Axolotl.usePlayerItem). kPass: it is no food of its, or it does not grow.
// (Left out: a grown axolotl, which falls in love in vanilla and has no mind to be in love with - its client foresees nothing of
// that (CONSUME) and the bucket stays; the sparks over one that was fed or kept young, whose timers are behind a mind; a tadpole
// whose tag says that it is old enough stays one: by food alone none gets there.)
Game::Used Game::feed_young(u32 pi, u32 row, u32 hand, const ItemStack& held) {
    const u32 type = ents_.type[row], item = held.item();
    const auto seconds = [](i32 lacks) { return static_cast<i32>(static_cast<float>(lacks / 20) * 0.1f); };
    if (type == entity_type::kTadpole) {
        const entity::Cold* const c = ents_.cold(row);
        if (!base::among(gen::kTadpoleFood, item) || (c && (c->bits & entity::cold::kAgeLocked))) return Used::kPass;
        consume(pi, hand);
        const i32 age = figure(row);  // "Math.max(0, ticksToBeFrog - age)", of 24000
        set_figure(row, java_add(age, seconds(std::max(0, java_sub(24000, age))) * 20));
        return Used::kSuccess;
    }
    if (!base::among(gen::kAxolotlFood, item) || !can_age_up(row)) return Used::kPass;
    if (item == it::kTropicalFishBucket)
        filled_result(pi, hand, ItemStack(it::kWaterBucket, 1));
    else
        consume(pi, hand);
    age_up(row, seconds(java_sub(0, age_of(row))), true);
    return Used::kSuccess;
}

// AgeableMob.mobInteract, and Tadpole's, of a young one that has no mind: a golden dandelion keeps it young, or lets it grow
// again - and none is taken for forty ticks then.
Game::Used Game::lock_age_mindless(u32 pi, u32 row, u32 hand, const ItemStack& held) {
    if (!can_lock_age(ents_.type[row], held.item())) return Used::kPass;
    if (const entity::Cold* c = ents_.cold(row); c && next_pass() < c->age_lock_until) return Used::kPass;
    lock_age(pi, row, hand);
    ents_.make_cold(row).age_lock_until = next_pass() + 40;
    return Used::kSuccess;
}

}  // namespace server
