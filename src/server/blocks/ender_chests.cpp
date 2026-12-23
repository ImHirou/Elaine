// SPDX-License-Identifier: GPL-3.0-or-later
// The ender chest. Ports of (26.3):
//   EnderChestBlock (useWithoutItem, tick), EnderChestBlockEntity (startOpen, stopOpen, recheckOpen and its
//   ContainerOpenersCounter), PlayerEnderChestContainer (setActiveChest, stillValid, startOpen, stopOpen)
//
// The block holds nothing: what its menu shows is its opener's own 27 stacks (Player::ender - kept with the
// player, whichever chest is opened). The block's is the lid: a Chest entry that only counts who has it open
// (chest_opened, chest_closed, recheck_chest: a chest's ways, with this block's sounds).
#include "server/game.hpp"
#include "server/mobs/piglins.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace st = world::state;

// EnderChestBlock.useWithoutItem: the opener's ender items behind a ChestMenu of three rows - unless something
// solid stands on the chest. SUCCESS either way.
Game::Used Game::use_ender_chest(u32 pi, BlockPos pos, u32 hand) {
    Player& p = players_[pi];
    if (hand != cb::SwingAnimation::kMainHand) return Used::kPass;
    const world::BlockEntityRef* be = world_.block_entity(pos.x, pos.y, pos.z);
    if (!be || (be->data & kOpaqueBlockEntity)) return Used::kSuccess;
    if (st::kFlags[world_.block(pos.x, pos.y + 1, pos.z)] & st::kRedstoneConductor) return Used::kSuccess;
    const u32 chest = be->data;
    if (p.menu.kind() != Menu::Kind::kInventory) close_menu(pi, true);
    // "container.setActiveChest(enderChest)", then openMenu: new ChestMenu -> PlayerEnderChestContainer.startOpen ->
    // EnderChestBlockEntity.startOpen comes before the screen opens.
    chest_opened(chest, pi);
    p.open_counted = true;
    open_menu(pi, Menu::Kind::kChest, gen::menu::kGeneric9x3, title_ender_chest_, 3);
    p.open_pos = pos;
    p.open_data[0] = chest;
    p.open_ender = true;
    send_menu(pi);
    award_stat(pi, stat::gen::kOpenEnderchest);
    piglins::anger_nearby(*this, pi, true);
    return Used::kSuccess;
}

}  // namespace server
