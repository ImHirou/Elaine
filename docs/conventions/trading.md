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
  `DueTrades`: the hooks of `AbstractVillager` read and write it, and those of a class below call them
  (`above<&ClassHooks::loaded>`). Offers alone, of a zombie villager: `item::offers_from_nbt`, `offers_to_nbt`.

A finished trade: the menu counts the use and says so as an `Effect` (`kTraded`), which is `Game::merchant_traded` - the sound
timer, then `reward_trade_xp`. `kTradeUpdated` is `notifyTradeUpdated`: yes or no, once a second.

## The villager

`server/mobs/villager.hpp` says who calls what of it, `mob_villager.cpp` has it (tables: `tools/mcgen/mobs/villager.py`); its row's hooks
are the `Game::villager_*`, which hand on to `Villagers`. Its Brain is another file's (`mob-brains.md`), and calls the same functions.

- **It sells what its trade has for its level** (`update_trades`), two offers a level, made as it is first asked for them: one that a tag
  makes a master of begins with the fifth level's alone. When it changes its trade they are gone (`Villagers::set_profession`). One with
  no trade, a nitwit and a child show nobody anything: they shake their head (`set_unhappy`).
- **It rises with the trade itself** (`reward_trade_xp`): what the offer says is its experience, and with 10, 70, 150 and 250 of it it is
  of the next level - one level a trade, whatever it has -, with that level's offers behind those it has and regeneration for ten seconds.
- **What it asks is of who looks** (`update_special_prices`): all it has heard of them times the offer's multiplier, floored, off the
  price; and a hero of its village is let off three tenths of it and a sixteenth more a level, one at the least. Set as its screen opens,
  as it comes to have more offers, as it restocks, and as it thinks otherwise of who trades - and left so when the screen shuts.
- **It restocks where it works**: `should_restock` is `WorkAtPoi`'s to ask and nobody else's, for it counts the day it is asked on; then
  `restock`. Twice a day, the second time two minutes after the first at the earliest, and only if something was bought. What was bought
  is asked for more (`Offer::update_demand`), what nobody bought less; and what it did not restock of a day is made up for on the next
  (`catch_up_demand`: at once, for a tag may say that a great many were missed).
- **What it thinks of whom** (`server/mobs/gossips.hpp`): five kinds, each with a weight, a most, what a day takes of it and what is lost of
  it as it is told on. The one way to say something of somebody is `Villagers::on_reputation_event`; how somebody stands with it,
  `Villagers::reputation` - its prices, and an iron golem beside it (`DefendVillageTargetGoal`). They come of blows (`hurt_by`), of a
  killing it saw (`tell_witnesses`), of a trade (a tick later: `step`), of a cure, and of others by `gossip`, its Brain's to call.

## The wandering trader

`server/mobs/mob_wandering_trader.cpp` (tables: `tools/mcgen/mobs/trader.py`; `AbstractVillager`'s own: `mobs/merchant.py`, its hooks in
`merchants.cpp`). It sells three sets, made as it is first asked; a trade is worth three to six points of experience, and it neither
levels nor restocks. What it does beside selling:

- **It stands and looks at who trades** (`TradeWithPlayerGoal`, `LookAtTradingPlayerGoal`): the first runs while it is on the ground, out
  of water, not hurt within ten ticks and its customer within four blocks - and when it stops, the trade is over. It is a goal of any
  `AbstractVillager` without a Brain, as `InteractGoal` is of any mob: a class that registers one enters its row. (`UseItemGoal`'s two
  rows say which of the trader's drinks they are.)
- **It drinks** (`UseItemGoal`: `item_use.cpp` has what using is): a potion not to be seen when it is dark, milk when it is light and it is
  not seen - as a rule twice, as in vanilla: that an effect hides it shows at the end of the tick, and its goals look before that.
- **It goes to where it was sent** (`trader_sent`: `wander_target`), ten blocks at a time, and then stays about its home.
- **It leaves** when its `DespawnDelay` is over, of which no tick counts while it trades. Nought is for good. Its llamas ask it
  (`trader_stays`), and are after whoever hurts it (`TraderLlamaDefendWanderingTraderGoal`, `mob_llama.cpp`).

What brings it: `spawning.md`, "The custom spawners".

## A map among the offers

Vanilla looks for the structure where it draws. Here a worker does (the queue of `/locate`), so a set is drawn dry first, on a copy
of its random sequence: if that comes to a map whose place is not known, nothing is kept, the place is looked for, and the set is
drawn anew. It comes whole, by vanilla's numbers, some ticks late. Until then it is due (`offers_due`), and is saved as due.
How many maps are made is held as those of chests are (`MapThrottle`): by who trades or clicked, else by the dimension.

## Tests

`Trading.*`, `MerchantMenu.*` (`tests/unit/mobs/trader_test.cpp`): prices, the offer two stacks pay for, the tag and the bytes field by
field, a set that is drawn, the screen. `Gossips.*`, `Villager.*` (`mobs/villager_test.cpp`), `tests/integration/scenarios/villager.py`
(`-k villager_`), `compare.py mob_probe -k villager_own` (`mob_steps/villager.py`): the villager. `tests/integration/scenarios/trader.py` (`-k trader_`): a trade as a client is told of it, who may
trade and what ends it, the trader's own offers, a map that is waited for, its drinks, its way, its leaving, its llamas, the numbers in
`world.json` - and, `--slow`, one that comes by itself. On both servers: `compare.py mob_probe -k trader` (`tools/vanilla/mob_steps/trader.py`).
What a trader sells of its own is drawn by a sequence of the world's seed, and the probe's two worlds have not the same.

## Where this differs from vanilla

- A map among the offers comes some ticks late (above), and a click that waited for it is done only if the same is in the hand still.
- Offers that are replaced while their screen is open leave no result to take; vanilla goes on selling the one that showed.
- How often a client may choose among very many offers at once is held (`Game::may_work`): what is refused is made up for with the
  whole menu.
- What a villager has heard is told on and saved in the order it was heard in; vanilla's is a hash map's.
- Statistics and advancements of a trade are nobody's here.
