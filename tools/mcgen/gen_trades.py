# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: what merchants sell (docs/conventions/trading.md) -> trades.hpp.

Trades are data in 26.3: the registry `villager_trade` (VillagerTrade: what one asks for and gives), `trade_set` (TradeSet: so
many out of the trades of a tag, drawn by a random sequence of the set's own), and who sells which: a profession's five levels
(VillagerProfession.tradeSetsByLevel) and the wandering trader's three. A row a trade, for server/items/trades.cpp.

What a trade does to what it gives (`given_item_modifier`) are loot functions, and are compiled as the loot tables' are
(gen_mining.LootCompiler, whose rows they join: gen::loot::kFuncs). Whatever else a trade says that the evaluator has no word for
stops the generator.
"""
from __future__ import annotations

import json

import gen_mining
import gen_mobs
from mcgen import die

_NPC, _TRADING = "net.minecraft.world.entity.npc.", "net.minecraft.world.item.trading."
# The classes src/item/trading.cpp, server/items/trades.cpp and server/mobs/merchants.cpp - and the menu, server/items/merchant_menu.cpp -
# are ports of to the jar: a digest a class.
PORTED = {
    _TRADING + "VillagerTrade": "f83e4e849026",
    _TRADING + "TradeCost": "8f0d0bbe2dc7",
    _TRADING + "TradeSet": "343215f2b4de",
    _TRADING + "ItemCost": "d71bd1e46384",
    _TRADING + "MerchantOffer": "d91433974d9f",
    _TRADING + "MerchantOffers": "80d4ee05b9b0",
    _TRADING + "Merchant": "adf167df4592",
    "net.minecraft.world.inventory.MerchantContainer": "f1217841e690",
    "net.minecraft.world.inventory.MerchantMenu": "2ad293b5bb57",
    "net.minecraft.world.inventory.MerchantResultSlot": "1e422b3fdd8f",
    _NPC + "villager.AbstractVillager": "d4e949efdf22",
    _NPC + "villager.VillagerProfession": "e002e4c7fc8e",      # (which sets a profession sells: its own five, by name)
}

TRADE = {"wants", "additional_wants", "gives", "max_uses", "xp", "reputation_discount", "merchant_predicate", "given_item_modifier",
         "double_trade_price_enchantments"}
SET = {"trades", "amount", "random_sequence", "allow_duplicates"}
LEVELS = 5          # VillagerData.MAX_VILLAGER_LEVEL
WANDERING = ["buying", "uncommon", "common"]     # WanderingTrader.updateTrades, in its order


def emit(hdr: str, version: str, loot: "gen_mining.LootCompiler", static_regs: dict, cfloat32) -> str:
    wrong = {cls: now for cls, want in PORTED.items() if (now := gen_mobs._digest(version, cls)) != want}
    if wrong:
        die("the merchants' classes are other than the port was written against - read them, change the files gen_trades.PORTED names, then it:\n" +
            "\n".join(f'    "{cls}": "{now}",' for cls, now in wrong.items()))
    vanilla, item_ids = loot.vanilla, loot.item_ids
    kinds = {n: e["protocol_id"] for n, e in static_regs["minecraft:villager_type"]["entries"].items()}
    professions = static_regs["minecraft:villager_profession"]["entries"]
    potions = static_regs["minecraft:potion"]["entries"]
    if len(kinds) > 8:
        die("gen_trades: more kinds of villager than a byte has bits (Trade::kinds)")

    def number(v, otherwise, lo: int, hi: int, where: str) -> int:
        v = otherwise if v is None else v
        if not isinstance(v, (int, float)) or v != int(v) or not lo <= v <= hi:
            die(f"{where}: {v}: a number from {lo} to {hi} is what server/items/trades.cpp reads")
        return int(v)

    def cost(c: dict | None, where: str) -> tuple[int, int, int]:
        """TradeCost: item, count, and the one component that is asked for so far - a potion's contents of a potion by its name."""
        if c is None:
            return 0, 0, gen_mining.NONE
        if set(c) - {"id", "count", "components"} or c["id"] not in item_ids:
            die(f"{where}: a cost of {c}")
        potion = gen_mining.NONE
        if "components" in c:
            contents = c["components"].get("minecraft:potion_contents", {})
            if set(c["components"]) != {"minecraft:potion_contents"} or set(contents) != {"potion"} or contents["potion"] not in potions:
                die(f"{where}: a cost of {c}: the components of a potion are what server/items/trades.cpp reads")
            potion = potions[contents["potion"]]["protocol_id"]
        return item_ids[c["id"]], number(c.get("count"), 1, 0, 99, where), potion

    def kinds_of(p: dict | None, where: str) -> int:
        """merchant_predicate: of which kinds of villager who sells it is, a bit each - 0: nobody asks."""
        if p is None:
            return 0
        spec = p.get("predicate", {}).get("minecraft:predicates", {}).get("minecraft:villager/variant")
        want = {"type": "minecraft:entity_properties", "entity": "this", "predicate": {"minecraft:predicates": {"minecraft:villager/variant": spec}}}
        if spec is None or p != want:
            die(f"{where}: a merchant_predicate that is not 'of these kinds': {p}")
        names = [spec] if isinstance(spec, str) else spec
        if any(n not in kinds for n in names):
            die(f"{where}: {names} are no kinds of villager")
        return sum(1 << kinds[n] for n in set(names))

    trades = vanilla.entries("villager_trade")
    ids = {name: i for i, name in enumerate(trades)}
    rows, doubles = [], None
    for name in trades:
        where = f"villager_trade {name}"
        t = json.loads(vanilla.zip.read(f"data/minecraft/villager_trade/{name.split(':', 1)[1]}.json"))
        if set(t) - TRADE:
            die(f"{where}: {sorted(set(t) - TRADE)}, which server/items/trades.cpp has no word for")
        gives = t["gives"]
        if set(gives) - {"id", "count"} or gives["id"] not in item_ids:
            die(f"{where}: gives {gives}")
        loot.block, loot.where, loot.nested = "", where, ()
        first, n = loot.func_list(t.get("given_item_modifier"))
        double = t.get("double_trade_price_enchantments")
        if double is not None:
            if doubles not in (None, double):
                die(f"{where}: doubles its price for {double}, another trade for {doubles}: one list is what trades.hpp has")
            doubles = double
        discount = t.get("reputation_discount", 0)
        if not isinstance(discount, (int, float)) or discount < 0:
            die(f"{where}: a reputation_discount of {discount}")
        a, b = cost(t["wants"], where), cost(t.get("additional_wants"), where)
        if b[2] != gen_mining.NONE or a[1] == 0 and double is None:
            die(f"{where}: a second cost with components, or a first of nothing: {t}")
        # (VillagerTrade.CODEC: max_uses is 4 where it is not said, xp 1)
        rows.append((a[0], b[0], item_ids[gives["id"]], a[2], first, a[1], b[1], number(gives.get("count"), 1, 1, 99, where), n,
                     kinds_of(t.get("merchant_predicate"), where), number(t.get("max_uses"), 4, 1, 255, where),
                     number(t.get("xp"), 1, 0, 255, where), "true" if double is not None else "false", cfloat32(float(discount))))
    # ---- the sets
    raw = vanilla.tags("villager_trade")
    refs, sets, set_of = [], [], {}
    for name in vanilla.entries("trade_set"):
        where = f"trade_set {name}"
        s = json.loads(vanilla.zip.read(f"data/minecraft/trade_set/{name.split(':', 1)[1]}.json"))
        if set(s) - SET or s.get("allow_duplicates", False):
            die(f"{where}: {s}: a set that draws a trade twice, or says something new (AbstractVillager.addOffersFromTradeSet)")
        members = gen_mining.flatten_ordered(raw, ids, s["trades"], where)
        set_of[name] = len(sets)
        sets.append((s["random_sequence"], len(refs), len(members), number(s["amount"], None, 1, 255, where)))
        refs.extend(members)
    # ---- whose they are: VillagerProfession.bootstrap gives each its own five, by name, or none (NONE, NITWIT)
    by_level = []
    for name in sorted(professions, key=lambda n: professions[n]["protocol_id"]):
        key = name.split(":", 1)[1]
        has = [f"minecraft:{key}/level_{lv}" in set_of for lv in range(1, LEVELS + 1)]
        if any(has) != all(has) or all(has) != (key not in ("none", "nitwit")):
            die(f"gen_trades: what a {key} sells by level is no longer its own five sets: read VillagerProfession.bootstrap")
        by_level.append([set_of[f"minecraft:{key}/level_{lv}"] + 1 if all(has) else 0 for lv in range(1, LEVELS + 1)])
    sold = {s for row in by_level for s in row} | {set_of[f"minecraft:wandering_trader/{n}"] + 1 for n in WANDERING}
    if sold - {0} != set(range(1, len(sets) + 1)):
        die("gen_trades: a trade set that nobody here sells")
    loot.where = "double_trade_price_enchantments"
    doubled = loot.enchantment_list(doubles)
    o = [hdr, """
#include <string_view>

// What merchants sell (tools/mcgen/gen_trades.py): the registries minecraft:villager_trade and minecraft:trade_set.
namespace proto::gen::trades {

// VillagerTrade. It asks for `a_count` of item `a` - with a potion's contents of potion `a_potion`, 0xFFFF: with nothing - and
// `b_count` of `b` (0: no second cost), and gives `gives_count` of `gives`, on which the `nfuncs` loot functions of
// loot::kRefs from `funcs` work. `kinds`: the kinds of villager that sell it, a bit each by villager_type (0: anybody).
// `doubles`: what an enchantment of loot::kLists[kDoubled] adds to the price it adds twice.
struct Trade {
    unsigned short a, b, gives, a_potion, funcs;
    unsigned char a_count, b_count, gives_count, nfuncs, kinds, max_uses, xp;
    bool doubles;
    float discount;  // reputation_discount: the offer's priceMultiplier
};
// TradeSet: `amount` of the `n` trades of kRefs from `first`, none of them twice, drawn by the world's sequence of that name.
struct Set {
    std::string_view sequence;
    unsigned short first;
    unsigned char n, amount;
};
"""]
    o.append(f"inline constexpr Trade kTrades[{len(rows)}] = {{\n")
    o.extend("    {" + ", ".join(map(str, r)) + "},\n" for r in rows)
    o.append(f"}};\ninline constexpr unsigned short kRefs[{len(refs)}] = {{\n")
    for k in range(0, len(refs), 24):
        o.append("    " + ", ".join(map(str, refs[k:k + 24])) + ",\n")
    o.append(f"}};\ninline constexpr Set kSets[{len(sets)}] = {{\n")
    o.extend(f'    {{"{seq}", {first}, {n}, {amount}}},\n' for seq, first, n, amount in sets)
    o.append(f"}};\ninline constexpr unsigned kLevels = {LEVELS};\n"
             "// VillagerProfession.getTrades(level), by profession and level - 1: a row of kSets and one, 0 for none.\n"
             f"inline constexpr unsigned char kOfProfession[{len(by_level)}][kLevels] = {{\n")
    o.extend("    {" + ", ".join(map(str, row)) + "},\n" for row in by_level)
    o.append("};\n// WanderingTrader.updateTrades: the three it has something of each of, in their order.\n"
             f"inline constexpr unsigned char kWanderingTrader[{len(WANDERING)}] = {{" +
             ", ".join(str(set_of[f"minecraft:wandering_trader/{n}"]) for n in WANDERING) + "};\n"
             f"inline constexpr unsigned short kDoubled = {doubled};\n\n}}  // namespace proto::gen::trades\n")
    if len(sets) > 254 or max(n for _, _, n, _ in sets) > 255:
        die("gen_trades: more sets, or more trades in one, than a byte counts")
    return "".join(o)
