# SPDX-License-Identifier: GPL-3.0-or-later
"""dispense.hpp: what a dispenser does with an item (DispenseBehavior), and which items are shot as what (ProjectileItem).

`minecraft:dispense_behavior` is a registry of lists, data/minecraft/dispense_behavior/*.json: behaviours that are tried one after another until one
does something. An item names one of them by its component `dispense_behavior`, as a stack may (item/dispense_behavior.hpp); a dropper has one of its own.
A row a behaviour, and of each list where its rows are; a data pack's are read into the same (server/packs/read/dispense.cpp). What each does is
server/redstone/dispense_items.cpp's."""
from __future__ import annotations

import json

import gen_game
from mcgen import die

NO_SOUND = 0xFFFF
# FloatProvider: its kinds, and their fields in the order server/packs/float_provider.hpp keeps them.
DRAWN = {"constant": ("value",), "uniform": ("min_inclusive", "max_exclusive"), "clamped_normal": ("mean", "deviation", "min", "max"),
         "trapezoid": ("min", "max", "plateau")}
# ProjectileItem.asProjectile, by the kind of its item: what flies.
SHOT_AS = {"kArrow": "kArrow", "kSnowball": "kSnowball", "kEgg": "kEgg", "kSplashPotion": "kSplashPotion", "kLingeringPotion": "kLingeringPotion",
           "kExperienceBottle": "kExperienceBottle", "kFireworkRocket": "kRocket", "kWindCharge": "kWindCharge", "kFireCharge": "kFireCharge",
           "kTrident": "kTrident", "kIceBall": "kIceBall"}


def emit(hdr: str, data, game: dict, static_regs: dict, of: dict[str, list[str]], cfloat, cdouble) -> str:
    """`of`: the entries of the registries that a client is told of, by their folder, in the order of their numbers."""
    sounds = {n: e["protocol_id"] for n, e in static_regs["minecraft:sound_event"]["entries"].items()}
    types = {n: e["protocol_id"] for n, e in static_regs["minecraft:dispense_behavior_type"]["entries"].items()}
    items = {n: e["protocol_id"] for n, e in static_regs["minecraft:item"]["entries"].items()}
    transformers = {n: i for i, n in enumerate(of["block_transformer"])}

    def drawn(value, where: str) -> str:
        if isinstance(value, (int, float)):
            value = {"type": "minecraft:constant", "value": value}
        kind = value["type"].split(":", 1)[-1]
        if kind not in DRAWN or set(value) != {"type", *DRAWN[kind]}:
            die(f"{where}: a number drawn by {value}")
        return f"{{{list(DRAWN).index(kind)}, {{{', '.join(cfloat(float(value[f])) for f in DRAWN[kind])}}}}}"

    rows, lists = [], []
    for name in of["dispense_behavior"]:
        where = f"data/minecraft/dispense_behavior/{name.split(':', 1)[1]}.json"
        first = len(rows)
        for step in json.loads(data.zip.read(where)):
            kind = step["type"]
            fields = {"minecraft:shoot_projectile": {"offset", "scale", "uncertainty", "power", "sound"}, "minecraft:transform_block": {"transformer"}}.get(kind, set())
            if kind not in types or not set(step) - {"type", "sound"} <= fields or fields - {"sound"} - set(step):
                die(f"{where}: {step} - read DispenseBehaviorTypes, then gen_dispense")
            offset, sound = step.get("offset", [0.0, 0.0, 0.0]), step.get("sound")
            rows.append(f"    {{{types[kind]}, {sounds[sound['sound']] if sound else 'kNoSound'}, {transformers[step['transformer']] if 'transformer' in step else 0}, "
                        f"{cfloat(step.get('uncertainty', 0.0))}, {cfloat(step.get('power', 0.0))}, {{{', '.join(cdouble(v) for v in offset)}}}, "
                        f"{cdouble(step.get('scale', 0.0))}, {drawn(sound['volume'] if sound else 0.0, where)}, {drawn(sound['pitch'] if sound else 0.0, where)}}},  "
                        f"// {name.split(':', 1)[1]}: {kind.split(':', 1)[1]}\n")
        lists.append(f"    {{{first}, {len(rows) - first}}},  // {name.split(':', 1)[1]}\n")
    named = "".join(f'    "{n}",\n' for n in sorted(types, key=types.get))
    # ---- what flies: every item whose class is a ProjectileItem
    shots = []
    for name in sorted(items, key=items.get):
        kind, flies = gen_game.ported_item(game["items"][name]), "ProjectileItem" in game["items"][name]["interfaces"]
        if game["items"][name]["class"][0] in getattr(gen_game, "UNPORTED_ITEMS", ()):
            continue
        if flies != (kind in SHOT_AS):
            die(f"{name}: {'a ProjectileItem of no kind that flies here' if flies else 'no ProjectileItem any more'} (gen_dispense.SHOT_AS)")
        if flies:
            shots.append(f"    {{{items[name]}, Shot::{SHOT_AS[kind]}}},  // {name.split(':', 1)[1]}\n")
    return "".join([hdr, """
#include <string_view>

namespace proto::gen::dispense {

// minecraft:dispense_behavior_type, by number: what item::Dispense and its names (item/dispense_behavior.hpp) are held to.
inline constexpr std::string_view kTypeNames[""", str(len(types)), "] = {\n", named, """};
inline constexpr unsigned short kNoSound = """ + str(NO_SOUND) + """;
// FloatProvider, as server/packs/float_provider.hpp has it: its kind, and up to four numbers.
struct Drawn {
    unsigned char kind;
    float v[4];
};
// DispenseBehavior: its number in minecraft:dispense_behavior_type, and what the two that have fields say -
// ShootProjectileDispenseBehavior: `sound` (kNoSound: it says none, and is heard as a dispenser is), how hard and how wide, and
// where it leaves -, TransformBlockDispenseBehavior: its number in minecraft:block_transformer.
struct Behavior {
    unsigned char type;
    unsigned short sound, transformer;
    float uncertainty, power;
    double offset[3], scale;
    Drawn volume, pitch;
};
inline constexpr Behavior kBehaviors[""", str(len(rows)), "] = {\n", *rows, """};
// By minecraft:dispense_behavior: which of those one is.
struct List {
    unsigned short first, count;
};
inline constexpr List kLists[""", str(len(lists)), "] = {\n", *lists, """};

// ProjectileItem.asProjectile: the items that can be shot, in id order, and as what.
enum class Shot : unsigned char { """, ", ".join(dict.fromkeys(SHOT_AS.values())), """ };
struct ShotAs {
    unsigned short item;
    Shot what;
};
inline constexpr ShotAs kShots[""", str(len(shots)), "] = {\n", *shots, "};\n\n}  // namespace proto::gen::dispense\n"])
