# Trading

Who sells is an `AbstractVillager`: a villager, a wandering trader. What both have in common is one engine, and each class says
the rest of itself in one row. Everything was read from the 26.3 jar; the classes are held to it by digest
(`tools/mcgen/gen_trades.py`: `PORTED`).

| Where | What |
|---|---|
| `tools/mcgen/gen_trades.py` -> `gen/trades.hpp` | the registries `villager_trade` and `trade_set`, and who sells which: rows. What a trade does to what it gives are loot functions, compiled as the loot tables' are (`gen_mining.LootCompiler`). Anything it has no word for stops it |
| `src/item/trading.*` | `Cost`, `Offer`, `Offers` (ItemCost, MerchantOffer, MerchantOffers): prices, `offer_for`, their tag, their bytes in `merchant_offers`. No game |
| `src/server/items/trades.*` | `trades::add_offers`: a set drawn from (`addOffersFromTradeSet`, `VillagerTrade.getOffer`). No game: a `loot::Context` |
| `src/server/items/merchant_menu.cpp` | the screen: `Menu::Kind::kMerchant` (MerchantMenu, MerchantContainer, MerchantResultSlot) |
| `src/server/mobs/merchants.*` | `Merchant` (what one keeps, by entity slot: `Game::merchants_`), `MerchantClass` (what a class says of itself), and the functions of `Game` below |

## A class that sells

Its row in `kMerchants` (`merchants.cpp`, `MerchantClass`), each hook a method of `Game`, null for "nothing":

| Hook | Vanilla's | Must |
|---|---|---|
| `update_trades(row)` | `updateTrades`, down to its last `addOffersFromTradeSet` | call `add_offers(row, set)` for each set: `trades::set_of(profession, level)` (`kNoSet`: it sells nothing), `trades::wandering_set(i)` |
| `trades_updated(row)` | what `updateTrades` does behind that | - ; called once, when all those sets are in |
| `reward_trade_xp(row, offer)` | `rewardTradeXp` | levels and orbs. `offer` is a copy: `update_trades` may be called from here |
| `trading_stopped(row)` | what its `stopTrading` does beside `AbstractVillager`'s | - ; called when a trade ends, and only if there was one |
| `level(row)`, `xp(row)` | what `openTradingScreen` is given, `getVillagerXp` | null: 1, and 0 |

## What it calls

- **A click** (`mobInteract`): `offers_ready(pi, row, hand)` first. False: a map has to be looked for and there is nothing to show
  yet - answer as if the screen had opened; the click is done again by itself (`interact_on`) when the offers are there, if the
  same is in the hand still. True: go
  on with `offers_of(row)->empty()`, then `set_trading_player(row, pi)` and `open_trading_screen(pi, row)`, in that order.
- **Its offers**: `offers_of(row)` is `getOffers` - it makes them if there are none, never null, good until anything is made. `set_offers`
  overrides them, `drop_offers` is "offers = null"; of whoever has its screen open neither leaves a result to take that was an
  offer's before (vanilla goes on selling it) - `show_offers` shows them the others. To restock is to walk them: `Offer::update_demand`, `uses = 0`,
  `needs_restock`. A new level is `update_trades(row)`: its sets come behind what is there.
- **Prices**: `Offer::special_price` is set by the class (`special_price = 0`, then `add_special_price(-n)`), of `Offer::a.count`
  and `Offer::price_multiplier`. Then `show_offers(row)`: whoever trades has the result made anew and is sent all of them -
  the end of `Villager.updateSpecialPrices`; nothing where nobody trades, or its screen is not open yet.
- **Who trades**: `trading_player(row)`, `is_trading(row)`. `set_trading_player(row, kNone)` ends it; the screen shuts with the
  next look at it (`stillValid`). It ends too where its merchant dies or is
  teleported (`kHooksAbstractVillager`: `die`, `teleports`), and where a goal or a behaviour of its mind says so
  (`TradeWithPlayerGoal`).
- **What it keeps**: `merchant_inventory(row)` (eight stacks; `item::add_to`, `item::can_add_to`: SimpleContainer's), `unhappy_counter`,
  `set_unhappy_counter`. Its tag: `read_merchant_tag`, `take_merchant_tag`, `write_merchant_tag` - `Offers`, `Inventory`, and
  `DueTrades`: the hooks of `AbstractVillager` read and write it, and those of a class below call them (`above<&ClassHooks::loaded>`). Offers alone, of a zombie villager: `item::offers_from_nbt`, `offers_to_nbt`.

A finished trade: the menu counts the use and says so as an `Effect` (`kTraded`), which is `Game::merchant_traded` - the sound
timer, then `reward_trade_xp`. `kTradeUpdated` is `notifyTradeUpdated`: yes or no, once a second.

## A map among the offers

Vanilla looks for the structure where it draws. Here a worker does (the queue of `/locate`), so a set is drawn dry first, on a copy
of its random sequence: if that comes to a map whose place is not known, nothing is kept, the place is looked for, and the set is
drawn anew. It comes whole, by vanilla's numbers, some ticks late. Until then it is due (`offers_due`), and is saved as due.
How many maps are made is held as those of chests are (`MapThrottle`): by who trades or clicked, else by the dimension.
