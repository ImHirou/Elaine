// SPDX-License-Identifier: GPL-3.0-or-later
// A glass bottle that is filled, and a bottle of water that is emptied onto dirt. Ports of (26.3):
//   BottleItem.use: the breath of a dragon from a cloud of it, water from a source the holder looks at
//   PotionItem.useOn: mud - of one that is thrown as well (SplashPotionItem and LingeringPotionItem have it from there)
//   DispenseItemBehavior.bootStrap, of a glass bottle and of a potion: the same by a dispenser
// A bottle that is held to a cauldron or a hive is the block's (server/blocks/cauldrons.cpp, hives.cpp).
#include "server/game.hpp"
#include "server/records/criteria.hpp"

#include "world/fluid.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
using world::BlockState;
namespace entity_type = proto::gen::entity_type;

namespace {

// BlockTags.CONVERTIBLE_TO_MUD
bool becomes_mud(BlockState state) {
    const u32 block = world::block_of(state);
    return block == world::block_of(gen::block::kDirt) || block == world::block_of(gen::block::kCoarseDirt) ||
           block == world::block_of(gen::block::kRootedDirt);
}

bool holds_water(BlockState state) {  // "getFluidState(pos).is(FluidTags.WATER)"
    const world::FluidState f = world::fluid_of(state);
    return f && world::fluid_family(f) == world::fluid::kWaterFamily;
}

}  // namespace

// BottleItem.use: a cloud within two blocks that is a dragon's gives its breath, and is half a block less; else water from where
// its holder looks. ("ItemUtils.createFilledResult": filled_result.)
Game::Used Game::use_bottle(u32 pi, u32 hand) {
    const world::Aabb about = world::inflated(box_of(pi), 2.0, 2.0, 2.0);
    for (Cloud& c : clouds_) {
        const u32 row = ents_.by_slot(c.slot);
        if (!in_search(row, about) || !world::intersects(about, box_of(row))) continue;  // (level.getEntitiesOfClass)
        if (const u32 owner = referred(c.owner); owner == kNone || ents_.type[owner] != entity_type::kEnderDragon) continue;
        ents_.set_cloud_radius(row, std::max(ents_.cloud_radius(row) - 0.5f, 0.0f));  // "setRadius(getRadius() - 0.5f)"
        play_sound(gen::sound::kItemBottleFillDragonbreath, cb::Sound::kSourceNeutral, ents_.x[pi], ents_.y[pi], ents_.z[pi],
                   1.0f, 1.0f);
        game_event_of(events::kFluidPickup, pi);
        Criteria::player_interacted_with_entity(*this, pi,
                                                equipment(pi, hand == 0 ? item::equip::kMainhand : item::equip::kOffhand), row);
        award_stat(pi, stat::used(gen::item::kGlassBottle));  // turnBottleIntoItem
        filled_result(pi, hand, ItemStack(gen::item::kDragonBreath, 1));
        return Used::kSuccess;
    }
    const world::ClipHit hit = pov_hit(pi, world::ClipFluid::kSourceOnly);
    if (!hit.hit || !holds_water(world_.block(hit.x, hit.y, hit.z))) return Used::kPass;
    // (Its own client hears it by itself.)
    play_sound(gen::sound::kItemBottleFill, cb::Sound::kSourceNeutral, ents_.x[pi], ents_.y[pi], ents_.z[pi], 1.0f, 1.0f, pi);
    game_event(events::kFluidPickup, {hit.x, hit.y, hit.z}, pi);
    award_stat(pi, stat::used(gen::item::kGlassBottle));
    filled_result(pi, hand, item::water_bottle());
    return Used::kSuccess;
}

// What a bottle of water does to `ground`: five splashes over `splash_at`, heard there, and it is mud. (PotionItem.useOn has the
// two in one place; a dispenser is splashed at itself: DispenseItemBehavior's "pos" is its own.)
void Game::water_into_mud(BlockPos splash_at, BlockPos ground) {
    for (u32 i = 0; i < 5; ++i) {
        const double x = splash_at.x + random_double(), z = splash_at.z + random_double();
        send_particles(gen::particle::kSplash, x, splash_at.y + 1, z, 1, 0.0, 0.0, 0.0, 1.0);
    }
    play_sound(gen::sound::kItemBottleEmpty, cb::Sound::kSourceBlocks, splash_at.x + 0.5, splash_at.y + 0.5, splash_at.z + 0.5,
               1.0f, 1.0f);
    game_event(events::kFluidPlace, splash_at);
    set_block(ground, static_cast<BlockState>(gen::block::kMud));
}

// PotionItem.useOn: a bottle of water on a block of dirt - but from below - makes mud of it, and is empty.
Game::Used Game::use_potion_on(u32 pi, const sb::UseItemOn& u, const ItemStack& held) {
    if (u.direction == world::kDown || !becomes_mud(world_.block(u.pos.x, u.pos.y, u.pos.z)) ||
        !item::potion_facts(held).is_water())
        return Used::kPass;
    play_sound(gen::sound::kEntityGenericSplash, cb::Sound::kSourceBlocks, u.pos.x + 0.5, u.pos.y + 0.5, u.pos.z + 0.5, 1.0f,
               1.0f);
    filled_result(pi, u.hand, ItemStack(gen::item::kGlassBottle, 1));
    water_into_mud(u.pos, u.pos);
    return Used::kSuccess;
}

// The dispenser's glass bottle (DispenseItemBehavior.bootStrap, an OptionalDispenseItemBehavior): honey out of a hive that is
// full of it, water out of any - running water too -; `filled` is what it is then. False: nothing before it fills one, and it is
// dropped.
bool Game::dispense_bottle(BlockPos front, ItemStack& filled) {
    if (hive_gives_honey(front)) {
        filled = ItemStack(gen::item::kHoneyBottle, 1);
        return true;
    }
    if (!holds_water(world_.block(front.x, front.y, front.z))) return false;
    filled = item::water_bottle();
    return true;
}

// ...and its potion: water, onto dirt. False: it is dropped as anything is.
bool Game::dispense_potion(BlockPos pos, BlockPos front, const ItemStack& stack) {
    if (!item::potion_facts(stack).is_water() || !becomes_mud(world_.block(front.x, front.y, front.z))) return false;
    water_into_mud(pos, front);
    return true;
}

}  // namespace server
