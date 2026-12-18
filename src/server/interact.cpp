// SPDX-License-Identifier: GPL-3.0-or-later
// The right button on an entity (26.3): ServerGamePacketListenerImpl.handleInteract, Player.interactOn,
// Mob.interact with what comes before a mob's own answer (checkAndHandleImportantInteractions: a name tag, a
// spawn egg), and what an item does to what lives (ItemStack.interactLivingEntity: NameTagItem, DyeItem).
// What the mob itself makes of the hand is its classes' (Game::mob_interact, server/mob_animals.cpp).
//
// What is NOT here:
//   * Entity.interact: a leash put on, taken off or cut, what shears take of what a mob wears;
//   * what is no mob - an armor stand's slots, a boat or a minecart to board, a frame's item, a villager's trades;
//   * a spawn egg on a mob whose class is not ported (its young one is made by getBreedOffspring), or on one
//     that is no AgeableMob but has young (a zombie: EntityType.create, then setBaby), and what else an item
//     does to something that lives (a saddle, a lead);
//   * the advancement of whoever interacted (PLAYER_INTERACTED_WITH_ENTITY), game events.
#include "server/goals.hpp"

#include "item/codec.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;
namespace ed = proto::gen::entity_data;

// handleInteract. The player crouches or not as the packet says; then, of an entity within reach, what the
// hand does to it - and the arm swings where that was something (SUCCESS: the client swung its own, the
// others are shown; SUCCESS_SERVER: it is shown too).
void Game::on_interact(u32 pi, const sb::Interact& i) {
    Player& p = players_[pi];
    if (!client_loaded(p)) return;
    acted(pi);
    const u32 row = ents_.by_net_id(i.id);  // Level.getEntityOrPart
    p.shift = i.secondary;                  // "player.setShiftKeyDown(packet.usingSecondaryAction())"
    ents_.set_shared_flag(pi, entity::shared_flag::kShiftKeyDown, p.shift);
    if (row == kNone || row == pi) return;
    if (!within_entity_reach(pi, row, 3.0)) return;  // isWithinEntityInteractionRange(target.getBoundingBox(), 3.0)
    const Used used = interact_on(pi, row, i.hand);
    if (used == Used::kSuccess || used == Used::kSuccessServer) swing(pi, i.hand, {}, used == Used::kSuccessServer);
}

// Player.interactOn: Entity.interact first - of a mob, Mob.interact - and, where that passes, what the stack in
// the hand does to something that lives. A spectator does nothing to anything.
Game::Used Game::interact_on(u32 pi, u32 row, u32 hand) {
    Player& p = players_[pi];
    if (p.spectator()) return Used::kPass;
    const u32 slot = ents_.slot[row];
    // Mob.interact: "if (!isAlive()) return PASS"; a name tag and a spawn egg come before the mob's own answer.
    if (entity_type::kInfo[ents_.type[row]].mob && row >= players_.size()) {
        if (dead_or_dying(row)) return Used::kPass;
        const ItemStack& held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
        if (!held.empty() && held.item() == gen::item::kNameTag) {
            if (const Used used = name_with_tag(pi, row, hand); used != Used::kPass) return used;
        } else if (!held.empty() && held.info().kind == gen::item_kind::kSpawnEgg) {
            // (SUCCESS_SERVER where one was made; where none was, PASS - and the mob is asked.)
            if (const Used used = egg_on_mob(pi, row, hand); used != Used::kPass) return used;
        }
        if ((row = ents_.by_slot(slot)) == kNone) return Used::kPass;
        if (const Used used = mob_interact(pi, row, hand); used != Used::kPass) return used;
        if ((row = ents_.by_slot(slot)) == kNone) return Used::kPass;
    }
    // "if (!itemStack.isEmpty() && entity instanceof LivingEntity) itemStack.interactLivingEntity(this, entity, hand)"
    const ItemStack& held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
    if (held.empty() || !living(row)) return Used::kPass;
    if (held.item() == gen::item::kNameTag) return name_with_tag(pi, row, hand);
    if (item::default_of(held.item(), item::component::kDye).has) return dye_sheep(pi, row, hand);
    return Used::kPass;
}

// NameTagItem.interactLivingEntity: a tag that has a name gives it to what it is used on - of a type that is
// saved, so no player - and a mob that has a name is kept (setPersistenceRequired). One tag less.
Game::Used Game::name_with_tag(u32 pi, u32 row, u32 hand) {
    Player& p = players_[pi];
    const ItemStack& held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
    const item::Patches::Found name = item::effective(held, item::component::kCustomName);
    if (name.state != item::Patches::State::kSet || name.value.empty() || row < players_.size()) return Used::kPass;
    if (alive(row)) {
        entity::Cold& c = ents_.make_cold(row);
        c.name.assign(name.value.begin(), name.value.end());
        ents_.dirty[row] |= 1u << ed::entity::kCustomName;
        if (entity_type::kInfo[ents_.type[row]].mob) c.bits |= entity::cold::kPersistent;
        consume(pi, hand);  // "itemStack.shrink(1)" - and Player.interactOn gives a creative player its count back
    }
    return Used::kSuccess;
}

// SpawnEggItem.spawnOffspringFromSpawnEgg: the egg of a mob's own kind, used on it, makes a young one of it
// where it stands - what its class makes of itself and itself (getBreedOffspring) - with the egg's name.
Game::Used Game::egg_on_mob(u32 pi, u32 row, u32 hand) {
    Player& p = players_[pi];
    const ItemStack held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
    const EggType egg = egg_type(held);
    if (!egg.ok || egg.type != ents_.type[row]) return Used::kPass;  // spawnsEntity(stack, type)
    const u8 mi = mobs::kMobOf[ents_.type[row]];
    if (mi == mobs::kNoMob || mobs::kMobs[mi].offspring == mobs::kNoOffspring) return Used::kPass;
    if (ents_.size() >= entity::kMaxEntities) return Used::kPass;
    const Offspring young = offspring_of(row, row);
    const u32 slot = spawn_offspring(mobs::kMobs[mi].offspring, ents_.x[row], ents_.y[row], ents_.z[row], young);
    // applyComponentsFromItemStack: the stack's name. (Its custom data and a variant it names: not read here.)
    const item::Patches::Found name = item::effective(held, item::component::kCustomName);
    if (name.state == item::Patches::State::kSet && !name.value.empty()) {
        const u32 baby = ents_.by_slot(slot);
        ents_.make_cold(baby).name.assign(name.value.begin(), name.value.end());
        ents_.dirty[baby] |= 1u << ed::entity::kCustomName;
    }
    consume(pi, hand);
    return Used::kSuccessServer;
}

// DyeItem.interactLivingEntity: a sheep that has its wool takes the colour of the dye - one dye less - and it is
// heard by everybody but the player, whose client made the sound itself.
Game::Used Game::dye_sheep(u32 pi, u32 row, u32 hand) {
    Player& p = players_[pi];
    const ItemStack& held = hand == 0 ? p.menu.inv.selected_item() : p.menu.inv.items[inv::kOffhand];
    if (ents_.type[row] != entity_type::kSheep || !alive(row)) return Used::kPass;
    const item::Patches::Found dye = item::effective(held, item::component::kDye);
    if (dye.state != item::Patches::State::kSet || dye.value.empty() || dye.value[0] > 15) return Used::kPass;
    const entity::Cold* c = ents_.cold(row);
    const u8 wool = c ? c->wool : 0;
    if ((wool & 16) || (wool & 15) == dye.value[0]) return Used::kPass;  // "sheep.isSheared()", "sheep.getColor() == dyeColor"
    entity_sound(ents_.slot[row], gen::sound::kItemDyeUse, cb::Sound::kSourcePlayers, 1.0f, 1.0f, pi);
    set_wool(row, static_cast<u8>((wool & 16) | dye.value[0]));
    consume(pi, hand);
    return Used::kSuccess;
}

}  // namespace server
