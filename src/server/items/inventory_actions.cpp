// SPDX-License-Identifier: GPL-3.0-or-later
// What a player's packets do to its inventory, and what leaves the inventory for the world.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   ServerGamePacketListenerImpl.handleSetCreativeModeSlot / handleContainerClick /
//   handleContainerClose / handlePlayerAction (DROP_ITEM, DROP_ALL_ITEMS, SWAP_ITEM_WITH_OFFHAND) /
//   handlePunch
//   ServerPlayer.tick (the menu), ServerPlayer.drop, LivingEntity.drop / swing / onEquipItem /
//   detectEquipmentUpdates, LivingEntity.SwingState
// The menu itself - what a click does - is server/items/inventory.cpp.
//
// Everyone is in creative mode, which decides two things here: the creative inventory screen
// keeps its own copy and reports slots with set_creative_mode_slot (container_click comes from
// the other screens: a chest, a furnace, a crafting table, a station), and what does not fit an inventory
// vanishes.
#include <cmath>

#include "base/log.hpp"
#include "item/codec.hpp"
#include "phys/mth.hpp"
#include "server/entities/enchantment_effects.hpp"
#include "server/game.hpp"
#include "server/items/loot.hpp"
#include "server/records/criteria.hpp"
#include "server/records/tracks.hpp"

namespace server {

using namespace proto;
namespace equip = item::equip;

namespace {

// ServerGamePacketListenerImpl.dropSpamThrottler = new TickThrottler(20, 1480)
constexpr u32 kDropSpamStep = 20, kDropSpamLimit = 1480;
// LivingEntity.createItemStackToDrop: the item appears this far below the eyes.
constexpr double kDropBelowEyes = 0.30000001192092896;  // (double) 0.3f

// Entity.getEyeHeight of a player: its pose's.
float eye_height(u32 pose) { return pose_size(pose).eyes; }

}  // namespace

// ---------------------------------------------------------------------------- packets

// A TickThrottler of bytes: what was sent is forgiven a little every tick.
bool Game::admit_heavy(Player& p, u32 bytes) {
    const u64 forgiven = (tick_ - p.heavy_inflow_tick) * kHeavyInflowPerTick;
    p.heavy_inflow -= static_cast<u32>(std::min<u64>(p.heavy_inflow, forgiven));
    p.heavy_inflow_tick = tick_;
    if (p.heavy_inflow + static_cast<u64>(bytes) > kHeavyInflowLimit) return false;
    p.heavy_inflow += bytes;
    return true;
}

u64 Game::carried_heavy(const Player& p) {
    u64 bytes = 0;
    for (const ItemStack& s : p.menu.inv.items) bytes += item::heavy_bytes(s);
    return bytes;
}

// The same of the components that what a client did has copied - paid afterwards: a use is done while the last ones are
// within what it may, whatever this one costs, so that none is too large to be done at all.
void Game::pay_copy(Player& p, u64 bytes) {
    p.copied -= std::min(p.copied, (tick_ - p.copied_tick) * kCopiedPerTick);
    p.copied_tick = tick_;
    p.copied += bytes;
}
bool Game::count_copy(Player& p, u64 bytes) {
    pay_copy(p, 0);
    if (p.copied > kCopiedAtOnce) {
        LOG_DEBUG("%s: heavy item stacks are used too fast, one use is passed over", p.name.c_str());
        return false;
    }
    p.copied += bytes;
    return true;
}

// ...of the stack in a player's hand. Where that is not done, the client that has foreseen it is shown what it holds.
bool Game::may_use(u32 pi, const ItemStack& held) {
    Player& p = players_[pi];
    if (LIKELY(admit_copy(p, item::patch_bytes(held)))) return true;
    owe_menu(pi);
    return false;
}

// ...and of what a dispenser uses that is kept with whom it makes: a spawn egg, a bucket with somebody in it. Nobody stands
// behind it who could pay, so the dispensers of a dimension have a purse of their own among them, as large as one player's. Where
// it is empty the item stays in, and the dispenser clicks.
bool Game::dispenser_may_use(const ItemStack& held) {
    const u64 bytes = item::patch_bytes(held);
    return LIKELY(bytes == 0) || dispensers_may(bytes);
}
void Game::dispensers_take_back(const ItemStack& held) {
    dispensed_bytes_ -= std::min<u64>(dispensed_bytes_, item::patch_bytes(held));
}
bool Game::dispensers_may(u64 bytes) {
    dispensed_bytes_ -= std::min(dispensed_bytes_, (tick_ - dispensed_tick_) * kCopiedPerTick);
    dispensed_tick_ = tick_;
    if (dispensed_bytes_ > kCopiedAtOnce) return false;
    dispensed_bytes_ += bytes;
    return true;
}

// ...and of what its client is told of its menus.
bool Game::menu_in_time(Player& p) {
    const u64 forgiven = (tick_ - p.menu_told_tick) * kMenuPerTick;
    p.menu_told_tick = tick_;
    return LIKELY(p.menu.told(forgiven) <= kMenuAtOnce);
}

void Game::owe_menu(u32 pi) {
    players_[pi].menu.owe_all();
    dirty_[pi] |= kMenuDirty;
}

bool Game::tells_menu(u32 pi) {
    Player& p = players_[pi];
    if (LIKELY(!p.menu.owed() && menu_in_time(p))) return true;
    dirty_[pi] |= kMenuDirty;  // (what is not told now still differs from what is known to be: sync_menus finds it)
    return false;
}
// (Whatever its client is told and when: at each of these places vanilla looks at the menu's slots, and what is found in one of
// the player's own is an advancement's to hear of - now, for with the next packet it may be elsewhere.)
void Game::tell_menu(u32 pi) {
    Criteria::look(*this, pi);
    Player& p = players_[pi];
    if (tells_menu(pi)) p.menu.send_changes(out(pi), p.threshold, containers(p));
}
// (Not now: beneath a menu that is open the player's own is looked at where it owes, and only there - sync_menus.)
void Game::tell_own_menu(u32 pi) {
    Criteria::look(*this, pi, true);
    Player& p = players_[pi];
    if (tells_menu(pi))
        p.menu.send_own_changes(out(pi), p.threshold);
    else if (p.menu.kind() != Menu::Kind::kInventory)
        p.menu.owe_all(Menu::kContainerId);
}
void Game::send_menu(u32 pi) {
    // (ServerPlayer.initMenu: "container.addSlotListener(containerListener)", and behind it the synchronizer.)
    Criteria::look(*this, pi);
    Player& p = players_[pi];
    if (LIKELY(menu_in_time(p))) return p.menu.send_all(out(pi), p.threshold, containers(p));
    owe_menu(pi);
}
// Between the first answer of a loop and its end nothing goes out: every packet that comes in that time was sent before its
// client had seen the first. In vanilla it is sent an answer to each, and each puts another state in the place of the one
// before - slots, cursor, state id -, so the last is what it has; and that is the one that is sent here.
void Game::resend_menu(u32 pi) {
    if (LIKELY(!(dirty_[pi] & kMenuTold))) {
        dirty_[pi] |= kMenuTold;
        return send_menu(pi);
    }
    Criteria::look(*this, pi);
    owe_menu(pi);
}

// handleSetCreativeModeSlot. The creative inventory lives on the client; this is how the server
// learns what is in a slot, or that a stack was thrown out of the window (a negative slot).
void Game::on_creative_slot(u32 pi, i32 slot, ItemStack stack, bool unsupported) {
    Player& p = players_[pi];
    if (!p.instabuild()) return;  // hasInfiniteMaterials: of anyone else it is passed over
    const bool valid_slot = slot >= 1 && slot <= menu_slot::kOffhand;
    // More heavy stacks than a player may bring into being: refused like one that is not read. (And one for a crafting grid that
    // makes something heavy too often.)
    if (!unsupported && valid_slot && !may_carry(p, stack)) unsupported = true;
    if (!unsupported && valid_slot && slot < menu_slot::kCraftEnd &&
        (p.menu.own_at_work(slot) || UNLIKELY(p.menu.looks_long())) && !count_copy(p, 0))
        unsupported = true;
    if (unsupported) {
        // A stack with a component the server cannot vouch for (item/components.hpp): it is not
        // taken. The client shows it in the slot already, so the slot is sent back as it is here.
        LOG_DEBUG("%s: an item stack with components that are not supported yet was refused", p.name.c_str());
        if (valid_slot) {
            p.menu.own_remote_is_unknown(slot);
            tell_own_menu(pi);
        }
        return;
    }
    if (!stack.empty() && stack.count() > stack.max_stack()) return;  // "validData"
    if (valid_slot) {
        p.menu.set_creative(slot, std::move(stack), menu_ctx(pi));
        apply_effects(pi);
        tell_own_menu(pi);  // broadcastChanges: nothing, unless something else was pending
        dirty_[pi] |= kEquipDirty;
    } else if (slot < 0) {
        p.drop_spam -= static_cast<u32>(std::min<u64>(p.drop_spam, tick_ - p.drop_spam_tick));  // TickThrottler.tick, caught up
        p.drop_spam_tick = tick_;
        if (p.drop_spam >= kDropSpamLimit) {
            LOG_DEBUG("%s was dropping items too fast in creative mode, ignoring", p.name.c_str());
            return;
        }
        p.drop_spam += kDropSpamStep;
        drop(pi, std::move(stack), true, true);
    }
}

// handleContainerClick
void Game::on_container_click(u32 pi, const sb::ContainerClick& c) {
    acted(pi);
    Player& p = players_[pi];
    Menu& menu = p.menu;
    if (c.container_id != menu.container_id()) return;  // not the menu that is open
    // A spectator's click does nothing, nor one of the dead: the menu is sent as it is.
    if (p.spectator() || p.dead) return resend_menu(pi);
    // containerMenu.stillValid: a click on a chest that is out of reach by now does nothing.
    if (menu.kind() != Menu::Kind::kInventory && !menu_still_valid(pi)) return;
    // AbstractContainerMenu.isValidSlotIndex: -1 and -999 pass by name, the other negatives by oversight.
    const i32 slots = menu.slot_count();
    if (c.slot >= slots) return;
    // What HashedStack.STREAM_CODEC throws on: ids that are in no registry.
    const auto decodable = [](const sb::HashedStack& h) {
        return !h.present || (h.item < world::item_count() && h.highest_type < item::component::kCount);
    };
    bool ok = decodable(c.carried);
    for (u32 i = 0; i < c.changed_count; ++i) ok &= decodable(c.changed[i].stack);
    // (A click that would have something heavy made too often does nothing, and its client is shown that.)
    if (UNLIKELY(ok && !may_work(p, c.slot))) {
        menu.end_drag();
        return resend_menu(pi);
    }
    const bool resync = c.state_id != menu.state_id();  // the client clicked on something older than what it was sent
    if (!ok) return kick_malformed(pi, proto::ids::play::sb::kContainerClick);
    if (!menu.click(c.slot, c.button, c.input, menu_ctx(pi))) {
        // Vanilla's throws (AbstractContainerMenu.clicked: a ReportedException). No screen of a client's makes one.
        effects_.clear();
        return kick_failed(pi);
    }
    apply_effects(pi);
    // Container.setChanged: what a chest or a furnace holds may have changed - their chunks are
    // to be saved again.
    // ...and BlockEntity.setChanged goes on to Level.updateNeighbourForOutputSignal: the comparators that read
    // them look again. (Vanilla says so slot by slot; a comparator that is told twice of one content does
    // nothing the second time, and what a click does to a container fills it or empties it, never both.)
    if (menu.kind() == Menu::Kind::kChest && UNLIKELY(p.open_entity != 0)) {
        hold_changed(ents_.slot[ents_.resolve(p.open_entity)]);
    } else if (menu.kind() == Menu::Kind::kChest && p.open_ender) {
        // (The player's own stacks: no block entity changed, and no chunk.)
    } else if (menu.kind() == Menu::Kind::kChest) {
        for (const u32 chest : p.open_data) {
            if (chest == kNone) continue;
            world_.mark_dirty(chests_[chest].x, chests_[chest].z);
            container_changed({chests_[chest].x, chests_[chest].y, chests_[chest].z});
        }
    } else if (menu.kind() == Menu::Kind::kFurnace || menu.kind() == Menu::Kind::kBrewing) {
        world_.mark_dirty(p.open_pos.x, p.open_pos.z);
        container_changed(p.open_pos);
    }

    // The client says what its own prediction left in the slots it touched: item and count, and of
    // every component a hash (RemoteSlot.Synchronized.receive, then matches: HashedStack.matches).
    // Where that is what the slot holds, nothing has to be sent; everything else the client is told
    // again. (A cursor that is told for nothing is not harmless: set_cursor_item carries no state
    // id, so one that arrives after the client's next click puts back what that click laid down,
    // and nothing afterwards says otherwise.)
    const auto agrees = [&](const sb::HashedStack& h, const ItemStack& now) {
        if (!h.present || now.empty()) return !h.present && now.empty();
        if (h.item != now.item() || h.count != static_cast<i32>(now.count())) return false;
        u32 differs = item::kNoComponent;
        const bool same = item::matches_hashed(now, {h.patch, h.patch_len}, &differs);
        // Types and all agreed, one hash did not: the client mispredicted a value - or this server hashes it wrongly.
        if (differs != item::kNoComponent)
            LOG_DEBUG("%s: its hash of %s is not this server's", p.name.c_str(),
                      std::string(item::component_name(differs)).c_str());
        return same;
    };
    for (u32 i = 0; i < c.changed_count; ++i) {
        const i32 slot = c.changed[i].slot;
        if (slot < 0 || slot >= slots) continue;  // setRemoteSlotUnsafe
        if (agrees(c.changed[i].stack, menu.at(slot)))
            menu.remote_is(slot, menu.at(slot));
        else
            menu.remote_is_unknown(slot);
    }
    if (agrees(c.carried, menu.carried))
        menu.remote_carried_is(menu.carried);
    else
        menu.remote_carried_is_unknown();
    if (resync)
        resend_menu(pi);  // broadcastFullState
    else
        tell_menu(pi);
    dirty_[pi] |= kEquipDirty;
}

// handleContainerClose -> ServerPlayer.doCloseContainer. Whatever menu is open closes (the
// packet's container id is not looked at): what was on the cursor and in a crafting grid goes
// back into the inventory, and the player's own menu is the open one again.
void Game::on_container_close(u32 pi) { close_menu(pi, false); }

// handlePlayerAction DROP_ITEM / DROP_ALL_ITEMS -> ServerPlayer.drop(all): the Q key.
void Game::on_drop_key(u32 pi, bool all) {
    // ServerPlayer.drop(all): "removed = inventory.removeFromSelected(all); ...; if (useItem.isEmpty()) stopUsingItem()" - when
    // the last of what it uses is thrown; of what is left of it, and of what the other hand uses, it goes on.
    Player& p = players_[pi];
    ItemStack thrown = p.menu.take_from_hand(all);
    if (p.use.remaining > 0 && p.use.hand == 0 && p.menu.inv.selected_item().empty()) stop_using(pi, true);
    drop(pi, std::move(thrown), true, true);
    touch_inventory(pi);  // (its client knows: but what is left there is another stack, Criteria::look)
}

// handlePlayerAction SWAP_ITEM_WITH_OFFHAND: the F key. The client waits to be told.
void Game::on_swap_hands(u32 pi) {
    // "player.stopUsingItem()", whatever it was doing. (Vanilla's comes behind the swap, and asks the stack itself.)
    stop_using(pi);
    players_[pi].menu.swap_hands(menu_ctx(pi));
    apply_effects(pi);
    touch_inventory(pi);
}

// ---------------------------------------------------------------------------- per tick

// ServerPlayer.tick: containerMenu.broadcastChanges() - whatever changed in a menu since its
// client was last told (an item picked up, hands swapped) goes out now, ahead of the player's
// own tick. Vanilla compares every slot of every player every tick; here only the menus
// something has touched.
//
// A menu on a chest or a furnace is looked at every tick while it is open - somebody else may
// have a hand in the same chest, and a furnace burns - and closed when its block is gone or
// out of reach (containerMenu.stillValid).
void Game::sync_menus() {
    const u32 n = static_cast<u32>(players_.size());
    for (u32 pi = 0; pi < n; ++pi) {
        // (One that is on its way to another dimension is no player of this level's to tick: where it arrives all
        // of its menu is told anew - sendAllDataToRemote - and its attributes are looked at there.)
        if (UNLIKELY(dirty_[pi] & kLeaving)) continue;
        // (ServerPlayer.tick ends with updatePlayerAttributes: here, where its tick is.)
        if (UNLIKELY(dirty_[pi] & kAttrDirty)) update_player_attributes(pi);
        if (UNLIKELY(dirty_[pi] & (kMenuDirty | kMenuTold))) sync_menu(pi);
        // (One whose death is over is out of the level, and that ticks nobody who is not in it: all this waits for its respawn.)
        if (UNLIKELY(ents_.flags[pi] & entity::flag::kGone)) continue;
        // ServerPlayer.tick: behind its menu whom it looks through (what that sends comes before what the tracker tells of the
        // tick), and behind that "CriteriaTriggers.TICK.trigger(this)".
        if (UNLIKELY(players_[pi].camera != Player::kNoCamera)) tick_camera(pi);
        if (UNLIKELY(Criteria::heard(*this, pi, trigger::kTick))) Criteria::tick(*this, pi);
        Tracks::tick(*this, pi);  // ...then how far it has got in what it is in the middle of
    }
}

void Game::sync_menu(u32 pi) {
    dirty_[pi] &= static_cast<u8>(~kMenuTold);  // (what this loop's packets still owe goes out here)
    if (!(dirty_[pi] & kMenuDirty)) return;
    // (ServerPlayer.tick: "containerMenu.broadcastChanges()" - of who is in the level. Who is out of it will have a new menu.)
    if (LIKELY(!(ents_.flags[pi] & entity::flag::kGone))) Criteria::look(*this, pi);
    Player& p = players_[pi];
    if (LIKELY(menu_in_time(p))) {  // (told more than it may be: in a later loop)
        dirty_[pi] &= static_cast<u8>(~kMenuDirty);
        p.menu.send_changes(out(pi), p.threshold, containers(p));
    }
    if (p.menu.kind() == Menu::Kind::kInventory) return;
    // What a crafter's screen shows was made anew if its nine changed, whoever changed them: paid for as it is made, and not
    // an hour of it at the next click. And beneath the menu that is open the player's own may owe.
    if (const u64 bytes = p.menu.worked(); UNLIKELY(bytes)) pay_copy(p, bytes / kMadeShare);
    if (UNLIKELY(p.menu.owed()) && menu_in_time(p)) p.menu.send_own_changes(out(pi), p.threshold);
    if (menu_still_valid(pi))
        dirty_[pi] |= kMenuDirty;
    else
        close_menu(pi, true);
}

// LivingEntity.detectEquipmentUpdates, for a player: what is in its hands and on its body. `ticks`: in its own tick - else what
// new boots do where it stands waits for that.
void Game::show_equipment(u32 pi, bool ticks) {
    const Inventory& inv = players_[pi].menu.inv;
    ItemStack now[equip::kCount];
    now[equip::kMainhand] = inv.selected_item();  // PlayerEquipment: the main hand is the selected hotbar slot
    now[equip::kOffhand] = inv.items[inv::kOffhand];
    now[equip::kFeet] = inv.items[inv::kFeet];
    now[equip::kLegs] = inv.items[inv::kLegs];
    now[equip::kChest] = inv.items[inv::kChest];
    now[equip::kHead] = inv.items[inv::kHead];
    now[equip::kBody] = inv.items[inv::kBody];
    now[equip::kSaddle] = inv.items[inv::kSaddle];
    // Player.tick: "if (!ItemStack.isSameItem(lastItemInMainHand, mainHand)) resetAttackStrengthTicker()" -
    // another item in the hand, and the arm begins to rest anew. (Asked where the hand was looked at:
    // this runs in the player's tick, after its count.)
    if (const ItemStack* before = tracker_.shown_equipment(pi)) {
        const ItemStack& was = before[equip::kMainhand];
        if (was.empty() != now[equip::kMainhand].empty() || (!was.empty() && was.item() != now[equip::kMainhand].item()))
            players_[pi].attack_reset = players_[pi].ticks;
    }
    // collectEquipmentChanges: what the stacks give its attributes, before anybody is shown them.
    equipment_changed(pi, tracker_.shown_equipment(pi), now);
    if (UNLIKELY(ticks && (movers_[ents_.slot[pi]].boots & Mover::kBootsFresh))) {
        // (Of data packs' only what is put on now, whatever else it wears.)
        if (Enchants::walks(*this))
            Enchants::run(*this, pi, movers_[ents_.slot[pi]].quick);
        else
            run_boots(pi);
        // (They may have worn by it - or, of a data pack's enchantment, any other piece: that is no other with the next tick.
        // What has broken by it is shown as it was, and is gone with the next tick: that is what takes back all it gave.)
        for (u32 slot = 0; slot < equip::kCount; ++slot)
            if (const ItemStack& is = equipment(pi, slot); !is.empty() || now[slot].empty()) now[slot] = is;
    }
    tracker_.show_equipment(pi, now, out_.data());
}

// ---------------------------------------------------------------------------- into the world

void Game::apply_effects(u32 pi) {
    if (const u64 bytes = players_[pi].menu.worked(); UNLIKELY(bytes)) pay_copy(players_[pi], bytes / kMadeShare);
    // The list is taken out while it is done: what is taken from a furnace may be an advancement, whose reward goes into the
    // inventory and has effects of its own - which are done in there, or behind these, and are not to find these.
    Effects doing;
    for (usize i = 0;; ++i) {
        if (i == doing.size()) {
            doing.clear(), i = 0;
            if (effects_.empty()) break;
            doing.swap(effects_);
        }
        Effect& fx = doing[i];
        switch (fx.kind) {
            case Effect::kDrop: drop(pi, std::move(fx.stack), fx.thrown, fx.predicted); break;
            case Effect::kEquipSound:
                play_sound(fx.stack.empty() ? item::Sound::of(fx.value) : item::equip_sound(fx.stack), pi,
                           cb::Sound::kSourcePlayers, ents_.x[pi], ents_.y[pi], ents_.z[pi], 1.0f, 1.0f);
                break;
            case Effect::kEquipped: game_event_of(fx.value ? events::kEquip : events::kUnequip, pi); break;
            case Effect::kInventorySlot:
                if (!tells_menu(pi)) break;  // (it differs from what its client is known to hold: sync_menus says so)
                players_[pi].menu.tell(fx.stack);
                send(pi, cb::SetPlayerInventory{fx.slot, item::view(fx.stack)});
                break;
            case Effect::kSetSlot:
                if (!tells_menu(pi)) {  // (the menu takes it for told, state id and all)
                    players_[pi].menu.owe_all(fx.slot);
                    break;
                }
                players_[pi].menu.tell(fx.stack);
                send(pi, cb::ContainerSetSlot{fx.slot, fx.value, 0, item::view(fx.stack)});
                break;
            // AbstractFurnaceBlockEntity.awardUsedRecipesAndPopExperience (server/records/recipe_book.cpp)
            case Effect::kFurnaceTaken: furnace_taken(pi); break;
            case Effect::kAnvilTaken:  // AnvilMenu.onTake: the levels, and the anvil (server/blocks/anvil.cpp)
                if (players_[pi].menu.kind() == Menu::Kind::kAnvil) anvil_taken(pi, fx.value);
                break;
            case Effect::kTakeSound:
            case Effect::kLevelEvent:
            case Effect::kGrindstoneTaken: station_effect(pi, fx); break;               // server/blocks/stations.cpp
            case Effect::kBundleSound: bundle_sound(pi, fx.value); break;               // server/items/bundles.cpp
            case Effect::kMountGear: mount_gear_changed(pi, fx.slot, fx.value); break;  // server/mobs/mob_horse.cpp
            case Effect::kTradeUpdated: merchant_heard(pi, fx.value != 0); break;       // server/mobs/merchants.cpp
            case Effect::kTraded:  // "merchant.notifyTrade(offer); player.awardStat(Stats.TRADED_WITH_VILLAGER)"
                merchant_traded(pi, fx.value);
                award_stat(pi, stat::gen::kTradedWithVillager);
                break;
            case Effect::kCrafted: award_stat(pi, stat::crafted(fx.value), fx.slot); break;
            case Effect::kRecipeUsed: {  // (server/records/recipe_book.cpp)
                ItemStack items[9];
                const RecipeNumber recipe = fx.value;
                const u32 n = std::min<u32>(fx.slot, static_cast<u32>(std::size(items)));
                for (u32 k = 0; k < n && i + 1 < doing.size(); ++k) items[k] = std::move(doing[++i].stack);
                recipe_used(pi, recipe, {items, n});
                break;
            }
            case Effect::kRecipeItem: break;  // (one behind the other's, which has taken it)
            case Effect::kPotionTaken: Criteria::brewed_potion(*this, pi, static_cast<i32>(fx.value) - 1); break;
        }
    }
    effects_.swap(doing);  // (both are empty: the list keeps its room)
}

// LivingEntity.drop(stack, thrownFromHand, prediction): the arm swings (SwingAnimation.DEFAULT,
// whatever is in the hand) and the stack becomes an item entity. `predicted`: the client swung
// its own arm already and is not told to.
//
// The item is thrown the way the player looks (createItemStackToDrop).
//
// ServerPlayer.drop: what is thrown from the hand is counted, by the item and once more by the throw.
void Game::drop(u32 pi, ItemStack stack, bool thrown, bool predicted) {
    if (stack.empty()) return;
    const u32 item = stack.item(), count = stack.count();
    swing(pi, cb::SwingAnimation::kMainHand, {}, !predicted);
    const double y = ents_.y[pi] + static_cast<double>(eye_height(ents_.pose[pi])) - kDropBelowEyes;
    double v[3];
    throw_velocity(pi, v);
    const u32 slot = spawn_item(std::move(stack), ents_.x[pi], y, ents_.z[pi], v[0], v[1], v[2], 40);
    if (!thrown || slot == kNone) return;
    set_item_thrower(slot, players_[pi].uuid);  // createItemStackToDrop: "setThrower(this)"
    award_stat(pi, stat::dropped(item), static_cast<i32>(count));
    award_stat(pi, stat::gen::kDrop);
}

// Player.dropEquipment, of one that died: what has the curse of vanishing is gone (destroyVanishingCursedItems, before
// anything falls: nothing is drawn for it), and everything else it carried and wore (Inventory.dropAll)
// lies around where it fell - each stack thrown any way (createItemStackToDrop, "randomly":
// up to half a block a tick sideways, a fifth up), to be picked up in two seconds.
void Game::drop_all(u32 pi) {
    Player& p = players_[pi];
    const double y = ents_.y[pi] + static_cast<double>(eye_height(ents_.pose[pi])) - kDropBelowEyes;
    // The items first, then what is worn, in the order of EquipmentSlot (EntityEquipment.dropAll).
    static constexpr u8 kWorn[] = {inv::kOffhand, inv::kFeet, inv::kLegs, inv::kChest, inv::kHead, inv::kBody, inv::kSaddle};
    for (u32 i = 0; i < inv::kSize; ++i) {
        ItemStack& stack = p.menu.inv.items[i < inv::kItems ? i : kWorn[i - inv::kItems]];
        if (stack.empty()) continue;
        if (loot::never_drops(stack)) {
            stack = {};
            continue;
        }
        const float pow = random_float() * 0.5f;
        const float dir = random_float() * 6.2831855f;
        spawn_item(stack.take(), ents_.x[pi], y, ents_.z[pi], static_cast<double>(-phys::mth_sin(static_cast<double>(dir)) * pow),
                   0.20000000298023224, static_cast<double>(phys::mth_cos(static_cast<double>(dir)) * pow), 40);
    }
    touch_inventory(pi);
}

// LivingEntity.createItemStackToDrop, the velocity of what is not dropped "randomly": three
// tenths of a block a tick along the look, a little up, and a little of anything. Vanilla's
// sines here are Mth's table, and the sum is a float.
void Game::throw_velocity(u32 pi, double v[3]) {
    const float sin_x = phys::mth_sin(static_cast<double>(ents_.pitch[pi] * 0.017453292f));
    const float cos_x = phys::mth_cos(static_cast<double>(ents_.pitch[pi] * 0.017453292f));
    const float sin_y = phys::mth_sin(static_cast<double>(ents_.yaw[pi] * 0.017453292f));
    const float cos_y = phys::mth_cos(static_cast<double>(ents_.yaw[pi] * 0.017453292f));
    const float dir = random_float() * 6.2831855f;
    const float spread = 0.02f * random_float();
    const float lift = random_float() - random_float();
    v[0] = static_cast<double>(-sin_y * cos_x * 0.3f) + std::cos(static_cast<double>(dir)) * static_cast<double>(spread);
    v[1] = static_cast<double>(-sin_x * 0.3f + 0.1f + lift * 0.1f);
    v[2] = static_cast<double>(cos_y * cos_x * 0.3f) + std::sin(static_cast<double>(dir)) * static_cast<double>(spread);
}

// Player.createItemStackToDrop + ItemEntity.makeFakeItem: an item that is only there to be
// seen flying into the player (/give) - never picked up, never merged, and at the end of its
// life already ("this.age = 5999", of six thousand: here of however long they last): its first
// tick, later in this one, discards it.
void Game::fake_item(u32 pi, ItemStack stack) {
    const double y = ents_.y[pi] + static_cast<double>(eye_height(ents_.pose[pi])) - kDropBelowEyes;
    double v[3];
    throw_velocity(pi, v);
    spawn_item(std::move(stack), ents_.x[pi], y, ents_.z[pi], v[0], v[1], v[2], kNever, static_cast<u64>(item_life_ - 1));
}

// GiveCommand, of what the inventory had no room for: Player.createItemStackToDrop like any drop -
// nobody's arm swings - setNoPickUpDelay, and "setTarget(player.getUUID())": nobody else may take it up.
void Game::drop_at_feet(u32 pi, ItemStack stack) {
    const double y = ents_.y[pi] + static_cast<double>(eye_height(ents_.pose[pi])) - kDropBelowEyes;
    double v[3];
    throw_velocity(pi, v);
    const u32 slot = spawn_item(std::move(stack), ents_.x[pi], y, ents_.z[pi], v[0], v[1], v[2], 0);
    if (slot == kNone) return;
    entity::Cold& c = ents_.make_cold(ents_.by_slot(slot));
    c.has_taker = true, c.taker = players_[pi].uuid;
}

// handlePunch: the left mouse button, whatever it hit - the air, a block (the block itself is
// player_action's business), an entity (`attack` came first). The client swung its own arm; the
// others are shown the attack animation of what the main hand holds.
//
// ...and the arm begins to rest anew (resetAttackStrengthTicker): a hit is as hard as the arm is
// rested, and `attack` came before this.
void Game::on_punch(u32 pi) {
    acted(pi);
    Player& p = players_[pi];
    swing(pi, cb::SwingAnimation::kMainHand, p.menu.inv.selected_item().attack_swing(), false);
    p.attack_reset = p.ticks;
}

// LivingEntity.swing(hand, animation, sendToSwingingEntity): everyone who sees the entity is
// told that its arm swings - and a player's own client too, when it did not swing by itself.
// False, and nothing sent, while a swing is in its first half (SwingState.startIfAble).
//
// A player's swingState.tick() runs once per player tick, so its counter when a packet is handled is
// the number of ticks since the swing began: 0 for one begun by an earlier packet of the same tick,
// which is begun again (two packets, as in vanilla). Anything else counts the passes over the
// entities since (its baseTick begins with the count): one begun by a command or a block before its
// tick has had one when that tick swings again, one begun in its own tick none. The duration is the
// animation's own, less a tick a level of haste (or conduit power), or two more a level of mining
// fatigue (getModifiedSwingDuration, in Java's int arithmetic) - for the server's count alone: the
// packet names the animation.
//
// A player's client may ask for any number of them in one tick. One that is begun again in the tick it began in is
// the same one to whoever sees it, if hand and animation are (SwingState.start: "ticks = 0", which it is, and nothing
// else): the others are told of it once. (Vanilla tells them each time - of a block that is placed twice for one
// click, handleUseItemOn having that branch twice.) One that is another takes the place of the one before: the first
// kSwingsAtOnce of a tick are told as they come - a client's own tick holds four, a thing thrown away, a click's hit, a
// use and the hit of a button that is held (Minecraft.handleKeybinds) - and of any more the last, when the player's
// tick comes (kSwingOwed). So whoever watches ends up with the arm a vanilla server would show, and hears of it no
// more than five times a tick.
constexpr u8 kSwingsAtOnce = 4;

bool Game::swing(u32 row, u32 hand, proto::Swing how, bool to_self) {
    i32 len = static_cast<i32>(how.ticks);
    if (const u32 slot = ents_.slot[row]; UNLIKELY(ents_.effects.any(slot))) {
        namespace fx = gen::effect;
        const i32 dig = std::max(ents_.effects.amplifier(slot, fx::kHaste), ents_.effects.amplifier(slot, fx::kConduitPower));
        if (dig >= 0)
            len = java_sub(len, 1 + dig);
        else if (const i32 fatigue = ents_.effects.amplifier(slot, fx::kMiningFatigue); fatigue >= 0)
            len = java_add(len, (1 + fatigue) * 2);
    }
    const bool player = row < players_.size();
    bool to_others = true;
    if (player) {
        Player& p = players_[row];
        const i64 since = static_cast<i64>(tick_ - p.swing_tick);
        if (p.swing_tick != kNever && since != 0 && since <= p.swing_len / 2) return false;
        if (p.swing_tick != tick_) p.swings_told = 0;
        if (p.swings_told != 0 && p.swing_hand == hand && p.swing_how == how) {
            to_others = false;  // (they know, or will be told)
        } else if (LIKELY(p.swings_told < kSwingsAtOnce)) {
            ++p.swings_told;
        } else {
            to_others = false;
            dirty_[row] |= kSwingOwed;
        }
        p.swing_hand = static_cast<u8>(hand);
        p.swing_how = how;
        p.swing_tick = tick_;
        p.swing_len = len;
    } else {
        const u32 slot = ents_.slot[row];
        if (slot >= arm_swings_.size()) arm_swings_.resize(slot + 1);
        ArmSwing& s = arm_swings_[slot];
        const entity::Handle who = ents_.handle(row);
        const u64 now = next_pass();
        const i64 ticks = static_cast<i64>(now - s.from);
        if (s.who == who && ticks > 0 && ticks <= s.len / 2) return false;
        s = {who, now, len};
    }
    to_self = to_self && player;
    if (!to_others && !to_self) return true;
    scratch_.clear();
    write_packet(scratch_, s_.compression_threshold, cb::SwingAnimation{ents_.net_id(row), hand, how});
    if (to_others) tracker_.broadcast(row, {scratch_.data, scratch_.len}, out_.data());
    if (to_self) out(row).append(scratch_.data, scratch_.len);
    return true;
}

// "if (swing(hand, animation, sendToSwingingEntity)) resetAttackStrengthTicker()": what a use swings the arm by, a hit right
// behind it is as weak as one behind a hit.
void Game::swing_for_use(u32 pi, u32 hand, proto::Swing how, bool to_self) {
    if (swing(pi, hand, how, to_self)) players_[pi].attack_reset = players_[pi].ticks;
}

// The last swing of a tick that held more of them than are told as they come.
void Game::show_owed_swing(u32 pi) {
    dirty_[pi] &= static_cast<u8>(~kSwingOwed);
    const Player& p = players_[pi];
    scratch_.clear();
    write_packet(scratch_, s_.compression_threshold, cb::SwingAnimation{ents_.net_id(pi), p.swing_hand, p.swing_how});
    tracker_.broadcast(pi, {scratch_.data, scratch_.len}, out_.data());
}

// ServerLevel.playSeededSound(null, x, y, z, sound, PLAYERS, 1, 1, seed) -> PlayerList.broadcast:
// everyone closer than the sound's range, whoever caused it included.
void Game::play_sound(u32 sound, double x, double y, double z) {
    play_sound(sound, cb::Sound::kSourcePlayers, x, y, z, 1.0f, 1.0f);
}

}  // namespace server
