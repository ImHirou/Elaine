// SPDX-License-Identifier: GPL-3.0-or-later
// What a dispenser's shears take off whoever stands before it. Ports of (26.3):
//   ShearsDispenseItemBehavior.tryShearEntity   the first of those in the block that is `Shearable` and ready: a sheep, a
//                                               mooshroom, a snow golem, a bogged, a sulfur cube - each shorn by its own
//                                               function, in its class's file -, and a copper golem, which is here
//   CopperGolem.shear, readyForShearing         the flower off its antenna - by a hand too (mob_copper_golem.cpp)
#include <algorithm>

#include "base/among.hpp"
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

}  // namespace server
