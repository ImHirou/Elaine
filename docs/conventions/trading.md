# Trading

Who sells is an `AbstractVillager`: a villager, a wandering trader. What both have in common is one engine, and each class says
the rest of itself in one row. Everything was read from the 26.3 jar; the classes are held to it by digest
(`tools/mcgen/gen_trades.py`: `PORTED`).

| Where | What |
|---|---|
| `tools/mcgen/gen_trades.py` -> `gen/trades.hpp` | the registries `villager_trade` and `trade_set`, and who sells which: rows. What a trade does to what it gives are loot functions, compiled as the loot tables' are (`gen_mining.LootCompiler`). Anything it has no word for stops it |
| `src/item/trading.*` | `Cost`, `Offer`, `Offers` (ItemCost, MerchantOffer, MerchantOffers): prices, `offer_for`, their tag, their bytes in `merchant_offers`. No game |
| `src/server/items/trades.*` | `trades::add_offers`: a set drawn from (`addOffersFromTradeSet`, `VillagerTrade.getOffer`). No game: a `loot::Context` |
| `src/server/items/trade_stock.*` | The same of what data packs say ("Trades of packs"): `trades::Stock`, all trades and sets as they are written, and what is drawn from them. No game: a `LootContext` |
| `src/server/items/merchant_menu.cpp` | the screen: `Menu::Kind::kMerchant` (MerchantMenu, MerchantContainer, MerchantResultSlot) |
| `src/server/mobs/merchants.*` | `Merchant` (what one keeps, by entity slot: `Game::merchants_`), `MerchantClass` (what a class says of itself), and the functions of `Game` below |

## A class that sells

Its row in `kMerchants` (`merchants.cpp`, `MerchantClass`), each hook a method of `Game`, null for "nothing":

| Hook | Vanilla's | Must |
|---|---|---|
| `update_trades(row)` | `updateTrades`, down to its last `addOffersFromTradeSet` | call `add_offers(row, set)` for each set: `trades::set_of(profession, level)` (`kNoSet`: it sells nothing), `trades::wandering_set(i)` |
| `trades_updated(row)` | what `updateTrades` does behind that | - ; called once, when all those sets are in |
| `reward_trade_xp(row, offer)` | `rewardTradeXp` | levels and orbs. `offer` is a copy: `update_trades` may be called from here |
| `level(row)`, `xp(row)` | what `openTradingScreen` is given, `getVillagerXp` | null: 1, and 0 |

## What it calls

- **A click** (`mobInteract`): `offers_ready(pi, row, hand, talks)` first. False: a map has to be looked for and there is nothing to show
  yet - answer as if the screen had opened; the click is done again by itself (`interact_on`) when the offers are there, if it is one
  still (`merchant_asker`: in reach, no screen open, the same in the hand, not two hundred ticks ago). Of several who click the first
  has it. `talks`, of either answer: this is the click that counts as a talk (`TALKED_TO_VILLAGER`) - the one that waits does, there and
  then, and the one that is done again does not. True: go on with `offers_of(row)->empty()`, then `set_trading_player(row, pi)` and
  `open_trading_screen(pi, row)`, in that order.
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

- **It sells what its trade has for its level** (`update_trades`), two offers a level - or the one there is -, made as it is first asked for
  them: one that a tag makes a master of begins with the fifth level's alone. When it changes its trade they are gone
  (`Villagers::set_profession`). One with no trade, a nitwit and a child show nobody anything: they shake their head (`set_unhappy`).
- **It rises with the trade itself** (`reward_trade_xp`): what the offer says is its experience, and with 10, 70, 150 and 250 of it it is
  of the next level - one level a trade, whatever it has -, with that level's offers behind those it has and regeneration for ten seconds.
- **What it asks is of who looks** (`update_special_prices`): all it has heard of them times the offer's multiplier, floored, off the
  price; and a hero of a village, of whichever, is let off three tenths of it and a sixteenth more a level, one at the least. Set as
  its screen opens, as it comes to have more offers, as it restocks, as it is told something of anybody, and as it thinks otherwise of
  who trades - and left so when the screen shuts.
- **It restocks where it works**: `should_restock` is `WorkAtPoi`'s to ask and nobody else's, for it counts the day it is asked on; then
  `restock`. Twice a day, the second time two minutes after the first at the earliest, and only if something was bought. What was bought
  is asked for more (`Offer::update_demand`), what nobody bought less; and what it did not restock of a day is made up for on the next
  (`catch_up_demand`: at once, for a tag may say that a great many were missed). A set that waits for its map is told too
  (`Game::miss_due_offers`).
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
  not seen - twice, as in vanilla: that an effect hides it shows in the next tick, and its goals look in the one the drink is done in.
- **It goes to where it was sent** (`trader_sent`: `wander_target`), ten blocks at a time, and then stays about its home.
- **It leaves** when its `DespawnDelay` is over, of which no tick counts while it trades. Nought is for good. Its llamas ask it
  (`trader_stays`), and are after whoever hurts it (`TraderLlamaDefendWanderingTraderGoal`, `mob_llama.cpp`).

What brings it: `spawning.md`, "The custom spawners".

## A map among the offers

Vanilla looks for the structure where it draws. Here a worker does (the queue of `/locate`), so a set is drawn dry first, on a copy
of its random sequence: if that comes to a map whose place is not known, nothing is kept, the place is looked for, and the set is
drawn anew. It comes whole, by vanilla's numbers, some ticks late. Until then it is due (`offers_due`), and is saved as due.
How many maps are made is held as those of chests are (`MapThrottle`): by who trades or clicked, else by the dimension.

## Trades of packs

`villager_trade/` and `trade_set/` are read once, as the server starts (`packs/read/trades.cpp`), and only where a pack says something of either - then whole, the jar's with the packs', into a
`trades::Stock`. While there is none (`Library::trades` is null) what is sold are the generated rows, as ever. Which of the two it is `Game::draw_offers` asks, and nobody else: whoever sells, and what comes of an offer, knows nothing of it.

- **Whose a set is stays the jar's to say**: a profession has its five by their names, the wandering trader its three (`VillagerProfession.bootstrap`, `TradeSets`). So a pack changes what is sold by a file of one of those names, or by the tag that the
  jar's set names; a set of another name is read, held to its codec, and nobody's. `Merchant::Due`, `DueTrades` and `trades::set_of` go by the jar's numbers with packs too.
- **What a trade asks and does is a tree**, run by the evaluator of what is written (`mining-and-loot.md`), and both are held to each other: of the jar's files the tree draws the very offers the rows draw, and leaves the source where they leave it
  (`PackTrades.WhatIsDrawnIsWhatTheRowsDraw`). A new function that a trade of the jar's needs has its word in both.
- **It names nothing that a `/reload` reads.** Trades are read ahead of predicates, item modifiers, numbers, slot sources and loot tables, so a name of one is a mistake ("Registry does not exist"), wherever it stands in the trade; written out they
  are taken. And it is held against its context (`LootContextParamSets.VILLAGER_TRADE`: a place, the merchant, and that a price may rise): a function or a number that asks for a tool, a block or an attacker makes the
  file wrong. A **condition** that does is only never so (26.4): it is taken, and what hangs on it - the trade's modifier, a function's own work - is not looked at. What a new kind asks for is entered in `LootValidation` (`server/items/loot_validation.cpp`), which files
  and lines share, and where a name may stand in it in `HeldAgainst::names` (`packs/read/held.hpp`), as an enchantment's requirements have both.
- **What a tag holds is of the last reload** (`follow_tags`: `data-packs.md`): a set draws from what is in its tag then, a trade enchants by the tag as it is. So a trade that names tags keeps the bytes it was read from, and is read again where one of them is another; of a tag that
  is gone a set goes on drawing what was in it last, and what a trade asks of it nobody is (`proto::Tags::Use`; `LootReading::again`). And where no pack says anything of trades, but one changes a tag that the jar's name, all of the jar's are read. (Whoever has a new kind that is read once and names tags does it so: `LootReading::tags` says which it named.)
- **One that has its offers keeps them**, whatever packs there are later.
- **A map** is waited for as the rows' is ("A map among the offers"), one place after the other (`Game::Tables::sell`, `Merchant::places`), for whether the next is asked for goes by what came of the last; no map is made before all are known. The set's sequence is taken out once for both draws, or another dimension's merchant would draw in between. Sixteen places a set at the most, and
  what asks for more is as where there is no such place.
- **What it may cost**: a set has what one draw of the game's has (`kWorkOfTheGame`: one to two milliseconds), of which an offer costs sixteen units and what it asks and does what that costs anywhere. What is behind the end is not offered. That is also the end of a set that `allow_duplicates` and
  has an `amount` of two thousand million: some nineteen hundred offers. The dearest of the jar's takes less than an eighth of it.
- What a template cannot make (two swords) is not offered: vanilla offers it, and the client that is told of it is thrown out ("Empty ItemStack not allowed": seen). A stack of more than 99 that a modifier has made is one of 99.
- A set without a `random_sequence` is drawn by a number of the merchant's own, so that a set that waits for its map comes to the same offers when it is drawn again; in vanilla by the level's source.

## Tests

`Trading.*`, `MerchantMenu.*` (`tests/unit/mobs/trader_test.cpp`): prices, the offer two stacks pay for, the tag and the bytes field by
field, a set that is drawn, the screen. `tests/integration/scenarios/trader.py` (`-k trader_`): a trade as a client is told of it, who may
trade and what ends it, the trader's own offers, a map that is waited for, its drinks, its way, its leaving, its llamas, the numbers in
`world.json` - and, `--slow`, one that comes by itself. On both servers: `compare.py mob_probe -k trader` (`tools/vanilla/mob_steps/trader.py`).
What a trader sells of its own is drawn by a sequence of the world's seed, and the probe's two worlds have not the same.

Of packs: `PackTrades.*`, `PackTrade.*` (`tests/unit/packs/trades_test.cpp`: the oracle, what no file of the jar's says, what is no trade, other tags); `tests/integration/scenarios/trades.py` (`-k trades_`);
`compare.py records_probe -k pack_trades --pack tools/vanilla/packs/trades` (`record_steps/trades.py`): every profession at every level, with nothing in the pack that hangs on a draw.

Of a villager: `Gossips.*`, `Villager.*` (`tests/unit/mobs/villager_test.cpp`); `tests/integration/scenarios/villager.py` (`-k villager_`): what it
sells and for how much, its levels, restocking, what it hears and forgets, what it takes up, its young, its bed;
`compare.py mob_probe -k villager_own` (`tools/vanilla/mob_steps/villager.py`).
