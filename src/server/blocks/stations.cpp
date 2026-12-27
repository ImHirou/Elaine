// SPDX-License-Identifier: GPL-3.0-or-later
// The blocks whose menu keeps nothing: the stonecutter, the loom, the grindstone, the smithing table, the
// cartography table. A click opens the menu; what is in it lies there while it is open and goes back to its
// player when it closes.
//
// Vanilla's (26.3), read in the jar:
//   StonecutterBlock, LoomBlock, GrindstoneBlock, SmithingTableBlock, CartographyTableBlock (useWithoutItem,
//   getMenuProvider, CONTAINER_TITLE)
//   ServerGamePacketListenerImpl.handleContainerButtonClick
//   the result slots' onTake: what the world hears and gets of a result that is taken
// The menus themselves are server/items/inventory.cpp (Menu, "stations"); what they make of their stacks is
// item/stations.hpp; the maps of the cartography table are server/items/maps.cpp.
//
// What a smithing table and a stonecutter unlock is the menu's to say (Menu::award_used).
#include <cmath>

#include "server/game.hpp"
#include "server/packs/packs.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace block_kind = proto::gen::block_kind;

namespace {

struct Station {
    u8 block_kind;
    Menu::Kind menu;
    u32 menu_type;
    const char* title;  // the block's CONTAINER_TITLE
    stat::gen::Custom counted;
};
constexpr Station kStations[] = {
    {block_kind::kStonecutter, Menu::Kind::kStonecutter, gen::menu::kStonecutter, "container.stonecutter",
     stat::gen::kInteractWithStonecutter},
    {block_kind::kLoom, Menu::Kind::kLoom, gen::menu::kLoom, "container.loom", stat::gen::kInteractWithLoom},
    {block_kind::kGrindstone, Menu::Kind::kGrindstone, gen::menu::kGrindstone, "container.grindstone_title",
     stat::gen::kInteractWithGrindstone},
    {block_kind::kSmithingTable, Menu::Kind::kSmithing, gen::menu::kSmithing, "container.upgrade",
     stat::gen::kInteractWithSmithingTable},
    {block_kind::kCartographyTable, Menu::Kind::kCartography, gen::menu::kCartographyTable, "container.cartography_table",
     stat::gen::kInteractWithCartographyTable},
};

}  // namespace

const char* Game::station_title(u32 station) {
    static_assert(std::size(kStations) == kStationCount);
    return kStations[station].title;
}

bool Game::station_kind(u32 block_kind) {
    for (const Station& s : kStations)
        if (s.block_kind == block_kind) return true;
    return false;
}

// The block a station's menu is on (AbstractContainerMenu.stillValid(access, player, block)).
u32 Game::station_block_kind(Menu::Kind menu) {
    for (const Station& s : kStations)
        if (s.menu == menu) return s.block_kind;
    return block_kind::kPlain;
}

// useWithoutItem of the five: "player.openMenu(state.getMenuProvider(level, pos))" - a menu of its own for
// whoever clicks, with nothing in it.
Game::Used Game::use_station(u32 pi, BlockPos pos, u32 kind, u32 hand) {
    if (hand != cb::SwingAnimation::kMainHand) return Used::kPass;
    for (u32 i = 0; i < kStationCount; ++i) {
        if (kStations[i].block_kind != kind) continue;
        open_menu(pi, kStations[i].menu, kStations[i].menu_type, title_stations_[i], 0);
        Player& p = players_[pi];
        p.open_pos = pos;
        p.take_sound_tick = kNever;
        if (!p.spectator()) award_stat(pi, kStations[i].counted);  // (a spectator's click asks the block for its menu alone)
        break;
    }
    return Used::kSuccess;
}

// handleContainerButtonClick: a button of the menu that is open - the recipe a stonecutter cuts, the pattern a
// loom weaves. A menu that took it says at once what changed (broadcastChanges).
void Game::on_container_button(u32 pi, const sb::ContainerButtonClick& c) {
    acted(pi);
    Player& p = players_[pi];
    if (c.container_id != p.menu.container_id() || p.spectator()) return;
    if (p.menu.kind() != Menu::Kind::kInventory && !menu_still_valid(pi)) return;
    if (p.menu.kind() == Menu::Kind::kLectern) return lectern_button(pi, c.button);  // LecternMenu's (server/blocks/lecterns.cpp)
    if (p.menu.kind() == Menu::Kind::kEnchantment) return enchant_button(pi, c.button);  // server/blocks/enchanting.cpp
    if (!may_work(p, -1)) return owe_menu(pi);  // (LoomScreen.mouseClicked: its client has pressed it already)
    // (A client that has not been told of the last `/reload` yet counts what a stonecutter cuts as it was: on_place_recipe.)
    if (UNLIKELY(p.menu.kind() == Menu::Kind::kStonecutter && Packs::told_first(*this, pi))) return owe_menu(pi);
    const bool accepted = p.menu.button(c.button, menu_ctx(pi));
    apply_effects(pi);
    if (accepted) tell_menu(pi);
}

// What a station's result slot does to the world as its result is taken (the lambdas of onTake, run where the
// block is: ContainerLevelAccess.execute).
void Game::station_effect(u32 pi, const Effect& fx) {
    Player& p = players_[pi];
    if (!Menu::station(p.menu.kind())) return;
    const BlockPos pos = p.open_pos;
    switch (fx.kind) {
        case Effect::kTakeSound:  // "if (lastSoundTime != gameTime) level.playSound(null, pos, sound, BLOCKS, 1, 1)"
            if (p.take_sound_tick == tick_) break;
            p.take_sound_tick = tick_;
            play_sound(fx.value, cb::Sound::kSourceBlocks, pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 1.0f, 1.0f);
            break;
        case Effect::kLevelEvent: level_event(fx.value, pos, 0); break;
        case Effect::kGrindstoneTaken: {
            // GrindstoneMenu's result slot, getExperienceAmount: half of what the enchantments cost, rounded up,
            // and up to as much again - "ExperienceOrb.award(level, Vec3.atCenterOf(pos), amount)", then the sound.
            if (fx.value > 0) {
                const i32 half = static_cast<i32>(std::ceil(static_cast<double>(fx.value) / 2.0));
                award_experience(pos.x + 0.5, pos.y + 0.5, pos.z + 0.5,
                                 half + static_cast<i32>(random_int(static_cast<u32>(half))));
            }
            level_event(1042, pos, 0);
            break;
        }
        default: break;
    }
}

}  // namespace server
