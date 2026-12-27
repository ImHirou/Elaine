// SPDX-License-Identifier: GPL-3.0-or-later
// Who sells: AbstractVillager (26.3) - a villager and the wandering trader. What it offers, who trades with it now, the eight
// stacks it carries. docs/conventions/trading.md; server/mobs/merchants.cpp.
#pragma once

#include <memory>
#include <vector>

#include "entity/store.hpp"
#include "item/trading.hpp"
#include "nbt/nbt.hpp"

namespace server {

class Game;
struct MerchantPlaces;  // server/items/loot_level.hpp

// What AbstractVillager keeps, by entity slot (Game::merchants_): of one that was asked for its offers, or carries something.
struct Merchant {
    static constexpr u32 kInventory = 8;  // "new SimpleContainer(8)"

    bool has_offers = false;  // "offers != null": it was asked for them once, or a tag had some
    item::Offers offers;      // ...as far as they are made
    // A trade set that is still to be drawn from. In vanilla its offers are there already: what asks less for them meanwhile is
    // counted, and taken off as they are drawn (Game::miss_due_offers). (Not saved: who is loaded so begins at nought.)
    struct Due {
        u8 set = 0;  // of the jar's: no other is anybody's (gen::trades::kSets)
        i32 missed = 0;
        i64 seed = 0;  // what it is drawn by where a pack's set has no sequence, the same each time; 0: not drawn yet
    };
    std::vector<Due> due;        // ...in their order: the first waits for a map's place
    entity::Handle trading = 0;  // tradingPlayer
    item::ItemStack inventory[kInventory];

    // Who clicked while there was nothing to show it - the first who did: it is as if it clicked again when there is, if by then
    // that is still a click it could make (Game::merchant_asker).
    static constexpr u32 kAsksFor = 200;  // for so many ticks: a screen that opens later is nobody's click any more
    struct Asker {
        entity::Handle who = 0;
        u8 hand = 0;
        item::ItemStack held;  // what was in that hand
        u64 tick = 0;          // when: Game::tick_
        bool stands(u64 now) const { return who != 0 && now - tick <= kAsksFor; }
    } asker;
    bool again = false;        // that click is being done again now (Game::draw_due_offers)
    entity::Handle payer = 0;  // whose the maps are that are looked for, if it is a player who had them asked for (MapThrottle)
    // Where the maps lead that were looked for so far, by the row of gen::loot::kMaps, for as long as sets are due.
    struct Found {
        u32 map = 0;
        bool found = false;
        i32 at[3] = {0, 0, 0};
        std::vector<u8> watery;
    };
    std::vector<Found> maps;
    // ...and of the first of them where data packs say what is sold (Game::Tables::sell), whose maps are no rows: kWritten. Null:
    // none was asked for.
    static constexpr u32 kWritten = ~0u - 1;
    std::shared_ptr<MerchantPlaces> places;
    bool searching = false;   // a worker has one of them, or it is in line
    bool waits = false;       // ...or none could be begun yet: too many were of late
    bool collecting = false;  // its class is naming the sets it is due (Game::update_trades)
};

// What a class says of itself as a merchant, a row of kMerchants (merchants.cpp). A hook that is null does nothing. A hook may
// change the merchant, make entities, and end the trade; the row it was given is its own to find again.
struct MerchantClass {
    u32 type;
    bool shows_progress;  // showProgressBar
    bool restocks;        // canRestock: its client says of what is sold out that it comes again
    u16 yes, no;          // getTradeUpdatedSound(true), (false): sound events
    // updateTrades, down to its last addOffersFromTradeSet: a Game::add_offers for each. And what it does behind them, when what
    // they add is there - at once, but where a map is among it.
    void (Game::*update_trades)(u32 row);
    void (Game::*trades_updated)(u32 row);
    void (Game::*reward_trade_xp)(u32 row, const item::Offer& offer);  // rewardTradeXp; `offer`: a copy, sold once more by now
    i32 (Game::*level)(u32 row) const;                                 // what openTradingScreen is given; null: 1
    i32 (Game::*xp)(u32 row) const;                                    // getVillagerXp; null: 0
};

// What AbstractVillager.readAdditionalSaveData reads: `Offers`, `Inventory` - and `DueTrades`, which is this server's own: the
// sets that were due when it was saved, by name.
struct MerchantTag {
    bool has_offers = false;
    item::Offers offers;
    std::vector<Merchant::Due> due;
    item::ItemStack inventory[Merchant::kInventory];
    bool any() const;
};
void read_merchant_tag(nbt::Tag tag, MerchantTag& out);

}  // namespace server
