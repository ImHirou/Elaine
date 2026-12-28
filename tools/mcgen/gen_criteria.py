# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: what each criterion of an advancement asks (docs/conventions/records.md, "Triggers") -> criteria.hpp.

The `conditions` of every criterion of the jar's advancements, by its number (advancement_data.py), as rows for
server/records/conditions.hpp: a criterion is terms, a term is a condition and what of its trigger it is asked of (FIELDS: the
stack, who was killed, the player itself), and all of them have to hold. Names and tags are ids, a block with its properties is
the states it can be in, a component is the tag its codec reads.

What the jar's advancements ask is a small closed set of the predicates there are. TRIGGERS says which fields of a trigger its
function in server/records/criteria.cpp hands over, the methods of Compiler what can be asked of each: **whatever is not there
stops the generator, with its name** - so no criterion is ever taken to ask less than it says.

Beside the rows stand the ways a criterion is found by: its trigger's (kOfTrigger) - and, where that would be too many to walk or
too often, by what they ask for: an item (`inventory_changed`: kOfItem), a biome (`location`: kOfBiome), a recipe
(`recipe_unlocked`: kOfRecipe). A criterion is in one of them, or, by several items, in kOfItem more than once.

PORTED holds the classes criteria.cpp and conditions.hpp are ports of to the jar: a digest a class, or a digest of the methods that
were read of a large one.
"""
from __future__ import annotations

import hashlib
import re
import struct
import zipfile

import advancement_data
import mcgen
import worldgen
from mcgen import die, jar_for

NONE = 0xFFFF
INVENTORY, LOCATION, RECIPE = "inventory_changed", "location", "recipe_unlocked"

# What of a trigger a condition is asked of. Everything but the last few is what the trigger is called with; `held`: any stack of
# the inventory, `occupied`: how many of its slots have one.
FIELDS = ["player", "entity", "item", "blow", "damage", "state", "place", "number", "child", "parent", "partner", "to", "start",
          "distance", "victim", "weapon", "source", "effects", "recipe", "ingredient", "table", "cause", "lightning", "held", "occupied",
          # (...and what only a data pack asks of: the reader of those is server/records/asks.cpp)
          "rod", "hooked", "villager", "from", "levels", "durability", "delta", "duration", "full", "empty", "potion", "away"]

# A trigger -> the keys of its `conditions`: what each is asked of, and the method of Compiler that reads it. (`player` is every
# trigger's.) A key that is not here is one that no criterion had when criteria.cpp was written.
TRIGGERS = {
    "impossible": {},
    "player_killed_entity": {"entity": ("entity", "entity"), "killing_blow": ("blow", "damage_source")},
    "entity_killed_player": {},
    "enter_block": {"blocks": ("state", "state")},
    INVENTORY: {"items": ("held", "stacks"), "slots": ("occupied", "slots")},
    RECIPE: {"recipes": ("recipe", "recipe")},
    "player_hurt_entity": {"damage": ("damage", "damage")},
    "entity_hurt_player": {"damage": ("damage", "damage")},
    "enchanted_item": {},
    "filled_bucket": {"item": ("item", "item")},
    "brewed_potion": {},
    "construct_beacon": {"level": ("number", "number")},
    "used_ender_eye": {},
    "summoned_entity": {"entity": ("entity", "entity")},
    "bred_animals": {"child": ("child", "entity"), "parent": ("parent", "entity"), "partner": ("partner", "entity")},
    LOCATION: {},
    "slept_in_bed": {},
    "cured_zombie_villager": {},
    "villager_trade": {},
    "item_durability_changed": {"item": ("item", "item")},
    "levitation": {"distance": ("distance", "distance")},
    "changed_dimension": {"to": ("to", "dimension")},
    "tick": {},
    "tame_animal": {"entity": ("entity", "entity")},
    "placed_block": {"location": ("place", "place")},
    "consume_item": {"item": ("item", "item")},
    "effects_changed": {"effects": ("effects", "effects"), "source": ("source", "entity")},
    "used_totem": {"item": ("item", "item")},
    "nether_travel": {"distance": ("distance", "distance")},
    "fishing_rod_hooked": {"item": ("item", "item")},
    "channeled_lightning": {"victims": ("victim", "gone_ones")},
    "shot_crossbow": {"item": ("item", "item")},
    "spear_mobs": {"count": ("number", "at_least")},
    "killed_by_arrow": {"victims": ("victim", "gone_ones"), "unique_entity_types": ("number", "number"),
                        "fired_from_weapon": ("weapon", "item")},
    "hero_of_the_village": {},
    "voluntary_exile": {},
    "slide_down_block": {"blocks": ("state", "state")},
    "bee_nest_destroyed": {"blocks": ("state", "state"), "item": ("item", "item"), "num_bees_inside": ("number", "number")},
    "target_hit": {"signal_strength": ("number", "number"), "projectile": ("entity", "entity")},
    "item_used_on_block": {"location": ("place", "place")},
    "default_block_use": {},
    "any_block_use": {},
    "player_generates_container_loot": {"loot_tables": ("table", "loot_table")},
    "thrown_item_picked_up_by_entity": {"item": ("item", "item"), "entity": ("entity", "entity")},
    "thrown_item_picked_up_by_player": {"item": ("item", "item"), "entity": ("entity", "entity")},
    "player_interacted_with_entity": {"item": ("item", "item"), "entity": ("entity", "entity")},
    "player_sheared_equipment": {"item": ("item", "item"), "entity": ("entity", "entity")},
    "started_riding": {},
    "lightning_strike": {"lightning": ("lightning", "entity"), "bystander": ("entity", "entity")},
    "using_item": {"item": ("item", "item")},
    "fall_from_height": {"distance": ("distance", "distance"), "start_position": ("start", "start")},
    "ride_entity_in_lava": {"distance": ("distance", "distance"), "start_position": ("start", "start")},
    "kill_mob_near_sculk_catalyst": {},
    "allay_drop_item_on_block": {"location": ("place", "place")},
    "avoid_vibration": {},
    "recipe_crafted": {"recipes": ("recipe", "recipe"), "ingredients": ("ingredient", "stacks")},
    "crafter_recipe_crafted": {"recipes": ("recipe", "recipe"), "ingredients": ("ingredient", "stacks")},
    "fall_after_explosion": {"distance": ("distance", "distance"), "start_position": ("start", "start"), "cause": ("cause", "gone")},
}

# The conditions there are, each with what it costs to ask: the terms of a criterion are asked in that order, which nothing but
# time can tell (no predicate changes anything).
CONDS = {
    "All": 0, "Any": 0, "Not": 0,
    "Item": 0, "Number": 0, "Recipe": 0, "Dimension": 0, "Type": 0, "State": 0, "DamageTag": 0, "Blocked": 0, "Dealt": 0,
    "Baby": 1, "Variant": 1, "Height": 1, "Far": 1, "Fires": 1, "Table": 1, "Effects": 1,
    "Tool": 2, "Wears": 2, "Has": 2, "Enchanted": 2, "Is": 3,
    "Direct": 4, "Vehicle": 4, "Passenger": 5, "StandsOn": 5, "BlockAt": 5,
    "Biome": 6, "BiomeAt": 6, "SmokeAt": 7, "Structure": 8, "LooksAt": 9,
    # (...and those that only a data pack has: server/records/asks.cpp)
    "DamageType": 0, "IsDirect": 0, "Taken": 0, "Named": 1, "Cause": 4, "Done": 1, "Met": 1, "Beside": 10,
}
SLOTS = ["mainhand", "offhand", "feet", "legs", "chest", "head", "body", "saddle"]     # EquipmentSlot (gen.EQUIPMENT_SLOTS)
DIMENSIONS = ["minecraft:overworld", "minecraft:the_nether", "minecraft:the_end"]      # server::kDimensions
# An entity's component that a criterion asks for: of which type it is, and the registry its value is of.
VARIANTS = {"minecraft:cat/variant": ("cat", "cat_variant"), "minecraft:wolf/variant": ("wolf", "wolf_variant"),
            "minecraft:frog/variant": ("frog", "frog_variant")}
AXES = {"y": 0, "horizontal": 1, "absolute": 2}
AIR = {"minecraft:air", "minecraft:cave_air", "minecraft:void_air"}

# The classes that server/records/criteria.cpp (the triggers: `trigger` and TriggerInstance.matches) and conditions.hpp (the rest) are
# ports of: a digest a class, and with it of the classes inside it. `class:method,method`: of these methods alone, of a class that is
# too large to be read again for whatever changes in it.
_T, _P = "net.minecraft.advancements.triggers.", "net.minecraft.advancements.predicates."
_E, _C = _P + "entity.", "net.minecraft.core.component."
_L = "net.minecraft.world.level.storage.loot.predicates."
PORTED = {
    _T + "AnyBlockInteractionTrigger": "c55d96339227",
    _T + "BeeNestDestroyedTrigger": "76b04ad91b88",
    _T + "BredAnimalsTrigger": "cf7293c6eab9",
    _T + "BrewedPotionTrigger": "4b001c948b46",
    _T + "ChangeDimensionTrigger": "93a11037e7af",
    _T + "ChanneledLightningTrigger": "72b1bbfd2f5e",
    _T + "ConstructBeaconTrigger": "b20c0734ec87",
    _T + "ConsumeItemTrigger": "3298c7751148",
    _T + "CuredZombieVillagerTrigger": "bd9b357bbe66",
    _T + "DefaultBlockInteractionTrigger": "74061d5e5831",
    _T + "DistanceTrigger": "908b4fd3bb3b",
    _T + "EffectsChangedTrigger": "63e57875f413",
    _T + "EnchantedItemTrigger": "5975638c4051",
    _T + "EnterBlockTrigger": "7f12caca2b71",
    _T + "EntityHurtPlayerTrigger": "28038ea1c91d",
    _T + "FallAfterExplosionTrigger": "08dee9e9d1fa",
    _T + "FilledBucketTrigger": "f7080cca3214",
    _T + "FishingRodHookedTrigger": "4375523f6208",
    _T + "ImpossibleTrigger": "d8c34b5c4409",
    _T + "InventoryChangeTrigger": "7cb1e5b303d1",
    _T + "ItemDurabilityTrigger": "7e62f139949e",
    _T + "ItemUsedOnLocationTrigger": "71fe425ae985",
    _T + "KilledByArrowTrigger": "d59137a389f9",
    _T + "KilledTrigger": "0e005522a1b4",
    _T + "LevitationTrigger": "3252d518e97d",
    _T + "LightningStrikeTrigger": "111f9d762524",
    _T + "LootTableTrigger": "6c8f357668fe",
    _T + "PickedUpItemTrigger": "a77e236bef1e",
    _T + "PlayerHurtEntityTrigger": "dff2034f10cb",
    _T + "PlayerInteractTrigger": "5269f7730d1c",
    _T + "PlayerTrigger": "fb4343e7e3c6",
    _T + "RecipeCraftedTrigger": "4156180bdd38",
    _T + "RecipeUnlockedTrigger": "3c519125fa6a",
    _T + "ShotCrossbowTrigger": "7364c3434b3a",
    _T + "SimpleCriterionTrigger": "64a825963ac8",
    _T + "SlideDownBlockTrigger": "2a315c690532",
    _T + "SpearMobsTrigger": "2bab5b39c274",
    _T + "StartRidingTrigger": "661bd8e71dc1",
    _T + "SummonedEntityTrigger": "8e92492c9c25",
    _T + "TameAnimalTrigger": "3f0178909308",
    _T + "TargetBlockTrigger": "9aa6831a0ea0",
    _T + "TradeTrigger": "b91273a93873",
    _T + "UsedEnderEyeTrigger": "97bd182a2725",
    _T + "UsedTotemTrigger": "0f2d76fb95d2",
    _T + "UsingItemTrigger": "7d9398f75f1f",
    _P + "BlockPredicate": "5dfd465a5b35",
    _P + "DamagePredicate": "41b96d43ac71",
    _P + "DamageSourcePredicate": "cdc3a2cfd88a",
    _P + "DataComponentMatchers": "8eb5d452b56c",
    _P + "DistancePredicate": "d0e385a8e1de",
    _P + "EnchantmentPredicate": "11b8e88b2de0",
    _P + "ItemPredicate": "d44baf447ed7",
    _P + "LocationPredicate": "f5ea4c161979",
    _P + "MinMaxBounds": "c7b2390bda3d",
    _P + "MobEffectsPredicate": "c933a5564f2c",
    _P + "StatePropertiesPredicate": "7b1045e9987f",
    _P + "TagPredicate": "6c34f119f78a",
    _P + "SingleComponentItemPredicate": "441a278aa50f",
    _E + "DistanceToPlayerPredicate": "e63fdb140aaa",
    _E + "EntityEquipmentPredicate": "fb52f4e9f552",
    _E + "EntityExactDataComponentsPredicate": "138caa39583c",
    _E + "EntityFlagsPredicate": "31e22f1d175d",
    _E + "EntityLocationPredicate": "962e8e52ae08",
    _E + "EntityPredicate": "ce83ac0e7368",
    _E + "EntityTypePredicate": "928b06f22a13",
    _E + "LightningBoltPredicate": "64df7835e1af",
    _E + "PassengerPredicate": "b6b7de687617",
    _E + "PlayerPredicate": "be5f6248f717",
    _E + "SteppingOnPredicate": "6b0df84032e4",
    _E + "VehiclePredicate": "98ab747030d3",
    _C + "DataComponentExactPredicate": "66e08577048b",
    _C + "predicates.EnchantmentsPredicate": "c036363e9521",
    _C + "predicates.JukeboxPlayablePredicate": "94e1d2c87eed",
    _L + "AllOfCondition": "fb98437366dd",
    _L + "AnyOfCondition": "1a63c8b7c116",
    _L + "CompositeLootItemCondition": "76597fe20654",
    _L + "InvertedLootItemCondition": "05b2c9e4396f",
    _L + "LocationCheck": "bc2aa673600f",
    _L + "LootItemEntityPropertyCondition": "f8353afb105c",
    _L + "MatchBlock": "f7fd2b991fc4",
    _L + "MatchTool": "f54712b6a1c8",
    # what finds a stack in a menu (Menu::look, Criteria::look), and when a menu forgets what it saw
    "net.minecraft.server.level.ServerPlayer$2": "658df8822864",
    "net.minecraft.world.inventory.AbstractContainerMenu:addSlotListener,transferState,triggerSlotListeners": "afa0aff1d1ed",
    # who is looked at, what one stands on, where there is smoke (Criteria::World)
    "net.minecraft.world.entity.projectile.ProjectileUtil:getEntityHitResult": "fe9d240a374b",
    "net.minecraft.world.entity.LivingEntity:hasLineOfSight": "a1ffd5a151a2",
    "net.minecraft.world.entity.Entity:getOnPos": "4fd7ee48135f",
    "net.minecraft.world.level.block.CampfireBlock:isSmokeyPos": "30e200d9f434",
    # the order in which several that are met are awarded (vanilla_order)
    "net.minecraft.server.PlayerAdvancements$TriggerInstanceKey": "a686dd069271",
}


def digests(version: str, ported) -> dict[str, str]:
    """A digest of what javap prints of each class and of those nested in it, or of the methods that are named behind it (every one of
    that name) - of all of them in one run, for each starts a JVM."""
    with zipfile.ZipFile(jar_for(version, client=False)) as z:
        names = sorted(n[:-6].replace("/", ".") for n in z.namelist() if n.startswith("net/minecraft/") and n.endswith(".class"))
    of = {}
    for key in ported:
        cls, _, methods = key.partition(":")
        of[key] = [n for n in names if n == cls or not methods and n.startswith(cls + "$")]
        if cls not in of[key]:
            die(f"gen_criteria.PORTED: the jar has no {cls}")
    asked = [n for found in of.values() for n in found]
    printed = re.split(r"^Compiled from .*\n", mcgen.javap(version, asked), flags=re.M)[1:]
    if len(printed) != len(asked):
        die(f"gen_criteria: javap printed {len(printed)} classes of {len(asked)}")
    text = dict(zip(asked, printed))

    def read(key: str) -> str:
        cls, _, methods = key.partition(":")
        if not methods:
            return "".join(text[n] for n in of[key])
        members = text[cls].split("\n\n")          # (an empty line stands behind the code of each)
        out = []
        for name in methods.split(","):
            found = [m for m in members if re.search(rf"^  \S.*\b{name}\(.*;$", m, flags=re.M)]
            if not found:
                die(f"gen_criteria.PORTED: {cls} has no {name}")
            out += found
        return "\n\n".join(out)
    return {key: hashlib.sha256(re.sub(r"#\d+(,\s*\d+)?", "#", read(key)).encode()).hexdigest()[:12] for key in of}


def structures_asked(version: str) -> set[str]:
    """The structures a criterion asks whether somebody is in (LocationPredicate.structures: in a piece of one): a chunk keeps the
    boxes of these pieces for it (gen_structures.py: kSpawnBoxes)."""
    out: set[str] = set()

    def walk(v) -> None:
        if isinstance(v, list):
            for x in v:
                walk(x)
        elif isinstance(v, dict):
            for k, x in v.items():
                if k == "structures":
                    out.update([x] if isinstance(x, str) else x)
                else:
                    walk(x)
    for c in advancement_data.load(version).criteria:
        walk(c.conditions)
    if tags := [n for n in out if not n.startswith("minecraft:")]:
        die(f"gen_criteria: a criterion asks for the structures {tags}: read the tag here too")
    return {n.split(":", 1)[1] for n in out}


def java_hash(s: str) -> int:
    """String.hashCode"""
    h = 0
    units = s.encode("utf-16-le")
    for unit in struct.unpack(f"<{len(units) // 2}H", units):
        h = h * 31 + unit & 0xFFFFFFFF
    return h


class Rows(list):
    """Rows, each kept once."""

    def __init__(self):
        super().__init__()
        self.at: dict = {}

    def put(self, row) -> int:
        if row not in self.at:
            self.at[row] = len(self)
            self.append(row)
            if len(self) >= NONE:
                die("gen_criteria: more rows than 16 bits name")
        return self.at[row]


class Compiler:
    def __init__(self, version: str, data, static_regs: dict, synced: dict, blocks: dict, damage_tags: list[str], flatten_tags, nbt_of_json):
        self.data, self.static_regs, self.synced, self.blocks = data, static_regs, synced, blocks
        self.damage_tags, self.flatten_tags, self.nbt_of_json = damage_tags, flatten_tags, nbt_of_json
        self.recipes = advancement_data.recipe_numbers(version)
        self.structures = {"minecraft:" + s["name"]: i for i, s in enumerate(worldgen.load(version, "structures")["structures"])}
        with zipfile.ZipFile(jar_for(version, client=False)) as z:
            prefix = "data/minecraft/loot_table/"
            self.loot_tables = {"minecraft:" + n[len(prefix):-5] for n in z.namelist() if n.startswith(prefix) and n.endswith(".json")}
        self.conds, self.components, self.sets, self.ranges, self.tables = Rows(), Rows(), Rows(), Rows(), Rows()
        self.refs, self.terms, self.spans, self.tag_bytes = [], [], [], bytearray()
        self.runs: dict[tuple, int] = {}
        self.known: dict[str, tuple[dict, dict]] = {}
        self.where = ""

    # ---- small things
    def keys(self, obj, allowed: set, what: str) -> None:
        if not isinstance(obj, dict):
            die(f"{self.where}: {what} that is {obj!r}")
        if set(obj) - allowed:
            die(f"{self.where}: {what} with {sorted(set(obj) - allowed)}, which server/records/conditions.hpp has no word for")

    def cond(self, kind: str, n: int = 0, a: int = 0, b: int = 0) -> int:
        if kind not in CONDS or not 0 <= n <= 0xFF or not 0 <= a <= NONE or not 0 <= b <= NONE:
            die(f"{self.where}: a condition {kind} {n} {a} {b}")
        return self.conds.put((kind, n, a, b))

    def cost(self, cond: int) -> int:
        kind, n, a, _ = self.conds[cond]
        if kind in ("All", "Any"):
            return max(self.cost(c) for c in self.refs[a:a + n])
        if kind in ("Not", "Direct", "Wears", "Vehicle", "Passenger", "Tool"):
            return max(CONDS[kind], self.cost(a))
        return CONDS[kind]

    def together(self, kind: str, conds: list[int]) -> int:
        """All of them, or any."""
        if not conds:
            die(f"{self.where}: a predicate that asks nothing")
        if len(conds) == 1:
            return conds[0]
        conds = tuple(sorted(conds, key=self.cost))
        if conds not in self.runs:
            self.runs[conds] = len(self.refs)
            self.refs.extend(conds)
        return self.cond(kind, len(conds), self.runs[conds])

    def set_of(self, members) -> int:
        """Ids as runs of ids that follow one another: kSets."""
        spans: list[list[int]] = []
        for i in sorted(set(members)):
            if spans and spans[-1][1] + 1 == i:
                spans[-1][1] = i
            else:
                spans.append([i, i])
        if not spans or spans[-1][1] >= NONE:
            die(f"{self.where}: a set of nothing, or of what 16 bits do not name")
        key = tuple(tuple(s) for s in spans)
        if key not in self.runs:
            self.runs[key] = self.sets.put((len(self.spans), len(spans)))
            self.spans.extend(key)
        return self.runs[key]

    def range(self, v, square: bool = False) -> int:
        """MinMaxBounds: a number, or {min, max} of which either may be missing. `square`: its boundsSqr."""
        if isinstance(v, (int, float)) and not isinstance(v, bool):
            v = {"min": v, "max": v}
        self.keys(v, {"min", "max"}, "a range")
        if not v or not all(isinstance(x, (int, float)) and not isinstance(x, bool) for x in v.values()):
            die(f"{self.where}: a range {v}")
        lo, hi = float(v.get("min", float("-inf"))), float(v.get("max", float("inf")))
        if square and (min(v.values()) < 0):
            die(f"{self.where}: a distance below nothing: {v}")
        return self.ranges.put((lo * lo if square and "min" in v else lo, hi * hi if square and "max" in v else hi))

    def registry(self, name: str) -> tuple[dict, dict]:
        """The ids of a registry by name, and its tags with them."""
        if name not in self.known:
            key = f"minecraft:{name}"
            if key in self.static_regs:
                ids = {n: e["protocol_id"] for n, e in self.static_regs[key]["entries"].items()}
            elif name in self.synced:
                ids = self.synced[name]
            elif name == "worldgen/structure":
                ids = self.structures
            else:
                die(f"gen_criteria: no registry {name}")
            self.known[name] = (ids, self.flatten_tags(self.data.tags(name), ids, key))
        return self.known[name]

    def id_of(self, registry: str, name) -> int:
        ids, _ = self.registry(registry)
        if name not in ids:
            die(f"{self.where}: {name!r} is no {registry}")
        return ids[name]

    def holders(self, registry: str, spec) -> list[int]:
        """A HolderSet: "#tag", a name, or a list of names."""
        if isinstance(spec, str) and spec.startswith("#"):
            _, tags = self.registry(registry)
            if spec[1:] not in tags:
                die(f"{self.where}: {spec} is no tag of {registry}")
            return tags[spec[1:]]
        return [self.id_of(registry, n) for n in ([spec] if isinstance(spec, str) else spec)]

    # ---- what is asked of an entity: LootItemEntityPropertyCondition of the one it is about, and EntityPredicate
    def entity(self, c) -> int:
        self.keys(c, {"type", "terms", "term", "entity", "predicate"}, "a condition of an entity")
        kind = c.get("type")
        if kind in ("minecraft:all_of", "minecraft:any_of") and set(c) == {"type", "terms"}:
            return self.together("All" if kind.endswith("all_of") else "Any", [self.entity(t) for t in c["terms"]])
        if kind == "minecraft:inverted" and set(c) == {"type", "term"}:
            return self.cond("Not", a=self.entity(c["term"]))
        if kind == "minecraft:entity_properties" and set(c) == {"type", "entity", "predicate"} and c["entity"] == "this":
            return self.entity_predicate(c["predicate"])
        die(f"{self.where}: {c} is no condition of an entity that server/records/conditions.hpp knows")

    def entity_predicate(self, p) -> int:
        self.keys(p, {"minecraft:" + k for k in ("entity_type", "location", "stepping_on", "distance", "flags", "equipment", "vehicle",
                                                 "passenger", "components", "type_specific/player", "type_specific/lightning")},
                  "an entity predicate")
        out = []
        for key, v in p.items():
            what = key.split(":", 1)[1]
            if what == "entity_type":
                out.append(self.cond("Type", a=self.set_of(self.holders("entity_type", v))))
            elif what == "location":
                out += self.location(v)
            elif what == "stepping_on":     # SteppingOnPredicate: a LocationPredicate of the block under its feet
                self.keys(v, {"block"}, "what an entity steps on")
                out.append(self.cond("StandsOn", a=self.states(v["block"])))
            elif what == "distance":
                out.append(self.distance(v))
            elif what == "flags":
                self.keys(v, {"is_baby"}, "an entity's flags")
                if not isinstance(v.get("is_baby"), bool):
                    die(f"{self.where}: the flags {v}")
                out.append(self.cond("Baby", int(v["is_baby"])))
            elif what == "equipment":
                self.keys(v, set(SLOTS) - {"saddle"}, "an entity's equipment")
                out += [self.cond("Wears", SLOTS.index(slot), self.item(of)) for slot, of in v.items()]
            elif what in ("vehicle", "passenger"):
                out.append(self.cond(what.capitalize(), a=self.entity_predicate(v)))
            elif what == "components":
                self.keys(v, set(VARIANTS), "an entity's components")
                for component, value in v.items():
                    kind, registry = VARIANTS[component]
                    out.append(self.cond("Variant", a=self.id_of("entity_type", "minecraft:" + kind), b=self.id_of(registry, value)))
            elif what == "type_specific/player":
                self.keys(v, {"looking_at"}, "a player predicate")
                self.keys(v["looking_at"], {"minecraft:entity_type"}, "whom a player looks at")
                out.append(self.cond("LooksAt", a=self.set_of(self.holders("entity_type", v["looking_at"]["minecraft:entity_type"]))))
            else:                           # LightningBoltPredicate
                self.keys(v, {"blocks_set_on_fire"}, "a lightning bolt predicate")
                out.append(self.cond("Fires", a=self.range(v["blocks_set_on_fire"])))
        return self.together("All", out)

    def location(self, v) -> list[int]:
        """LocationPredicate, of where an entity is."""
        self.keys(v, {"position", "dimension", "biomes", "structures"}, "a location predicate of an entity")
        out = []
        if "position" in v:
            self.keys(v["position"], {"y"}, "a position")
            out.append(self.cond("Height", a=self.range(v["position"]["y"])))
        if "dimension" in v:
            out.append(self.dimension(v["dimension"]))
        if "biomes" in v:
            out.append(self.cond("Biome", a=self.set_of(self.holders("worldgen/biome", v["biomes"]))))
        if "structures" in v:
            out.append(self.cond("Structure", a=self.set_of(self.holders("worldgen/structure", v["structures"]))))
        return out

    def gone(self, c) -> int:
        """...of an entity that may be gone by the time it is asked about: of its type, and of nothing else."""
        cond = self.entity(c)
        if self.conds[cond][0] != "Type":
            die(f"{self.where}: {c} asks more than the type of one that may be gone (server/records/criteria.hpp)")
        return cond

    def gone_ones(self, v) -> list[int]:
        return [self.gone(c) for c in v]

    # ---- of a stack: ItemPredicate
    def item(self, p) -> int:
        self.keys(p, {"items", "components", "predicates"}, "an item predicate")
        out = []
        if "items" in p:
            out.append(self.cond("Item", a=self.set_of(self.holders("item", p["items"]))))
        for name, value in p.get("components", {}).items():     # DataComponentExactPredicate
            tag = self.nbt_of_json(value)
            at = self.tag_bytes.find(tag)
            if at < 0:
                at = len(self.tag_bytes)
                self.tag_bytes += tag
            out.append(self.cond("Is", a=self.components.put((self.id_of("data_component_type", name), at, len(tag)))))
        for kind, value in p.get("predicates", {}).items():     # DataComponentPredicate
            if kind == "minecraft:enchantments":
                for e in value:     # EnchantmentPredicate
                    self.keys(e, {"enchantments", "levels"}, "an enchantment predicate")
                    ids = self.holders("enchantment", e["enchantments"])
                    if len(ids) != 1:
                        die(f"{self.where}: any of several enchantments: {e}")
                    out.append(self.cond("Enchanted", a=ids[0], b=self.range(e.get("levels", {"min": 1}))))
            elif kind == "minecraft:jukebox_playable" and value == {}:      # JukeboxPlayablePredicate of any song: that it has one
                out.append(self.cond("Has", a=self.id_of("data_component_type", kind)))
            else:
                die(f"{self.where}: the component predicate {kind}: {value}")
        return self.together("All", out)

    def stacks(self, v) -> list[int]:
        return [self.item(p) for p in v]

    def slots(self, v) -> int:
        """InventoryChangeTrigger$TriggerInstance$Slots"""
        self.keys(v, {"occupied"}, "the slots of an inventory")
        return self.number(v["occupied"])

    # ---- of a hit: DamagePredicate, DamageSourcePredicate
    def damage(self, p) -> int:
        self.keys(p, {"type", "blocked", "dealt"}, "a damage predicate")
        out = []
        if "type" in p:
            out.append(self.damage_source(p["type"]))
        if "blocked" in p:
            out.append(self.cond("Blocked", int(bool(p["blocked"]))))
        if "dealt" in p:
            out.append(self.cond("Dealt", a=self.range(p["dealt"])))
        return self.together("All", out)

    def damage_source(self, p) -> int:
        self.keys(p, {"tags", "direct_entity"}, "a damage source predicate")
        out = []
        for t in p.get("tags", []):
            self.keys(t, {"id", "expected"}, "a tag predicate")
            if t["id"][1:] not in self.damage_tags or not isinstance(t["expected"], bool):
                die(f"{self.where}: {t} is no question for a damage type's tag")
            out.append(self.cond("DamageTag", int(t["expected"]), self.damage_tags.index(t["id"][1:])))
        if "direct_entity" in p:
            out.append(self.cond("Direct", a=self.entity_predicate(p["direct_entity"])))
        return self.together("All", out)

    # ---- of a block's place: what LootContextParamSets.ADVANCEMENT_LOCATION and BLOCK_USE have
    def place(self, c) -> int:
        self.keys(c, {"type", "terms", "blocks", "state", "predicate", "offsetX", "offsetY", "offsetZ"}, "a condition of a place")
        kind = c.get("type")
        if kind in ("minecraft:all_of", "minecraft:any_of") and set(c) == {"type", "terms"}:
            return self.together("All" if kind.endswith("all_of") else "Any", [self.place(t) for t in c["terms"]])
        if kind == "minecraft:match_block" and set(c) <= {"type", "blocks", "state"}:
            # MatchBlock asks BLOCK_STATE: each of these triggers puts the state there that is there as it is called.
            return self.cond("BlockAt", a=self.states({k: v for k, v in c.items() if k != "type"}), b=self.offset(c))
        if kind == "minecraft:match_tool" and set(c) == {"type", "predicate"}:
            return self.cond("Tool", a=self.item(c["predicate"]))
        if kind == "minecraft:location_check" and "predicate" in c and not set(c) & {"terms", "blocks", "state"}:
            p = c["predicate"]
            self.keys(p, {"block", "biomes", "smokey"}, "a location predicate of a block")
            if set(p) - {"block"} and any(c.get(k, 0) for k in ("offsetX", "offsetY", "offsetZ")):
                die(f"{self.where}: the biome or the smoke of another place: {c}")
            out = []
            if "block" in p:
                out.append(self.cond("BlockAt", a=self.states(p["block"]), b=self.offset(c)))
            if "biomes" in p:
                out.append(self.cond("BiomeAt", a=self.set_of(self.holders("worldgen/biome", p["biomes"]))))
            if "smokey" in p:
                out.append(self.cond("SmokeAt", int(bool(p["smokey"]))))
            return self.together("All", out)
        die(f"{self.where}: {c} is no condition of a place that server/records/conditions.hpp knows")

    def offset(self, c) -> int:
        """LocationCheck.offset, a nibble a coordinate and eight more."""
        at = [c.get(k, 0) for k in ("offsetX", "offsetY", "offsetZ")]
        if not all(isinstance(v, int) and -8 <= v < 8 for v in at):
            die(f"{self.where}: an offset of {at}")
        return sum(v + 8 << 4 * i for i, v in enumerate(at))

    def states(self, p) -> int:
        """BlockPredicate: the states of its blocks that have all its properties so. (What is not loaded is air to
        world::Dimension::block, and the predicate says no there: so none may ask for air.)"""
        self.keys(p, {"blocks", "state"}, "a block predicate")
        if "blocks" not in p:
            die(f"{self.where}: a block predicate of any block")
        names = {i: n for n, i in self.registry("block")[0].items()}
        wanted = p.get("state", {})
        if not all(isinstance(v, str) for v in wanted.values()):
            die(f"{self.where}: a range of a block's property: {wanted}")
        out = []
        for block in self.holders("block", p["blocks"]):
            if names[block] in AIR:
                die(f"{self.where}: a block predicate that asks for air")
            of = [s["id"] for s in self.blocks[names[block]]["states"]
                  if all(s.get("properties", {}).get(k) == v for k, v in wanted.items())]
            if not of:
                die(f"{self.where}: {names[block]} is never {wanted}")
            out += of
        return self.set_of(out)

    # ---- the rest: a state that is handed over, numbers, places, names
    def state(self, v) -> int:
        return self.cond("State", a=self.states(v))

    def number(self, v) -> int:
        return self.cond("Number", a=self.range(v))

    def at_least(self, v) -> int:
        """SpearMobsTrigger: "requiredCount < this.count.get()" is what says no."""
        return self.number({"min": v})

    def distance(self, v) -> int:
        """DistancePredicate, in one of its ways of measuring."""
        if not isinstance(v, dict) or len(v) != 1 or not set(v) <= set(AXES):
            die(f"{self.where}: a distance predicate {v}")
        axis, wanted = next(iter(v.items()))
        return self.cond("Far", AXES[axis], self.range(wanted, square=axis != "y"))

    def start(self, v) -> int:
        self.keys(v, {"position"}, "the location predicate of where it began")
        self.keys(v["position"], {"y"}, "a position")
        return self.cond("Height", a=self.range(v["position"]["y"]))

    def dimension(self, v) -> int:
        if v not in DIMENSIONS:
            die(f"{self.where}: {v} is no dimension of this server's")
        return self.cond("Dimension", DIMENSIONS.index(v))

    def effects(self, v) -> int:
        """MobEffectsPredicate: each of them, however strong and long."""
        if not v or any(of != {} for of in v.values()):
            die(f"{self.where}: effects that are asked more than whether they are there: {v}")
        ids = sorted(self.id_of("mob_effect", n) for n in v)
        if ids[-1] >= 64:
            die("gen_criteria: an effect past the 64th (conditions.hpp: a word of bits)")
        return self.cond("Effects", len(ids), self.set_of(ids))

    def recipe(self, v) -> int:
        if v not in self.recipes:       # (a HolderSet of recipes; the jar's are one each)
            die(f"{self.where}: {v} is no recipe")
        return self.cond("Recipe", a=self.recipes[v])

    def loot_table(self, v) -> int:
        if v not in self.loot_tables:
            die(f"{self.where}: {v} is no loot table")
        return self.cond("Table", a=self.tables.put(v))

    # ---- a criterion
    def criterion(self, c) -> list[tuple[str, int]]:
        """Its terms: (field, condition)."""
        trigger = c.trigger.split(":", 1)[1]
        if trigger not in TRIGGERS:
            die(f"{self.where}: no trigger {c.trigger} (gen_criteria.TRIGGERS)")
        asked, conditions = TRIGGERS[trigger], dict(c.conditions)
        if "blocks" in asked and "blocks" in conditions:        # (EnterBlockTrigger, ...: `state` stands beside its `blocks`)
            conditions["blocks"] = {k: conditions.pop(k) for k in ("blocks", "state") if k in conditions}
        self.keys(conditions, set(asked) | {"player"}, f"{c.trigger}")
        terms = []
        for key, v in conditions.items():
            field, how = ("player", "entity") if key == "player" else asked[key]
            got = getattr(self, how)(v)
            terms += [(field, cond) for cond in (got if isinstance(got, list) else [got])]
        return sorted(terms, key=lambda t: (self.cost(t[1]), t[0] == "player"))


def vanilla_order(advancements, criteria: list) -> dict[int, int]:
    """The order in which vanilla comes upon the criteria of one trigger, for a player who has met none of them: that of a HashMap
    of PlayerAdvancements$TriggerInstanceKey (the advancement's holder, whose hash is its id's, and the criterion's name), which
    is as large as it had to become for them, and stays so. Who comes back having met many has a smaller one, and may have the rest
    in another order: it is seen where one event meets several, in the order they are told in."""
    slots = 16
    while len(criteria) > slots * 3 // 4:
        slots *= 2
    buckets: dict[int, list[int]] = {}
    namespace = java_hash("minecraft")
    # (Two of one bucket come as they were put in: by the ids of their advancements, as the registry of these is filled -
    # ResourceManagerRegistryLoadTask: "entrySet().stream().sorted(Map.Entry.comparingByKey())" - and read, registerListeners.)
    for c in sorted(criteria, key=lambda c: advancements.all[c.advancement].id):
        path = advancements.all[c.advancement].id.split(":", 1)[1]
        h = ((namespace * 31 + java_hash(path)) * 31 + java_hash(c.name)) & 0xFFFFFFFF
        buckets.setdefault((h ^ h >> 16) & slots - 1, []).append(c.number)
    return {number: place for place, number in enumerate(n for b in sorted(buckets) for n in buckets[b])}


def _lists(of: dict[int, list[int]], n: int) -> tuple[list[int], list[int]]:
    """Lists by number as one array and where each begins in it."""
    first, flat = [], []
    for i in range(n):
        first.append(len(flat))
        flat += of.get(i, [])
    return first + [len(flat)], flat


def _table(name: str, kind: str, values: list, note: str, per: int = 24) -> str:
    rows = "".join("    " + ", ".join(map(str, values[i:i + per])) + ",\n" for i in range(0, len(values), per))
    return f"{note}inline constexpr {kind} {name}[{max(len(values), 1)}] = {{\n{rows}}};\n"


def emit(hdr: str, version: str, data, static_regs: dict, synced: dict, blocks: dict, damage_tags: list[str], flatten_tags, nbt_of_json,
         cdouble) -> str:
    if wrong := {cls: now for cls, now in digests(version, PORTED).items() if now != PORTED[cls]}:
        die("classes of the triggers are other than the port was written against - read them, change server/records/criteria.cpp or "
            "conditions.hpp, then gen_criteria.PORTED:\n" + "\n".join(f'    "{cls}": "{now}",' for cls, now in wrong.items()))
    advancements = advancement_data.load(version)
    triggers = {n.split(":", 1)[1]: e["protocol_id"] for n, e in static_regs["minecraft:trigger_type"]["entries"].items()}
    if set(triggers) != set(TRIGGERS):
        die(f"the triggers are not gen_criteria.TRIGGERS': {sorted(set(triggers) ^ set(TRIGGERS))}")
    c = Compiler(version, data, static_regs, synced, blocks, damage_tags, flatten_tags, nbt_of_json)

    rows: list[tuple] = []          # a criterion's: (first term, how many, its trigger)
    by_trigger: dict[str, list] = {t: [] for t in TRIGGERS}
    lists: dict[int, list[int]] = {}
    of_item: dict[int, list[int]] = {}
    of_biome: dict[int, list[int]] = {}
    of_recipe = [NONE] * len(c.recipes)
    entered: list[int] = []

    def members(cond: int) -> list[int]:
        first, n = c.sets[c.conds[cond][2]]
        return [i for lo, hi in c.spans[first:first + n] for i in range(lo, hi + 1)]

    for one in advancements.criteria:
        trigger = one.trigger.split(":", 1)[-1]
        c.where = f"advancement {advancements.all[one.advancement].id}, {one.name}"
        terms = c.criterion(one)
        kinds = [(field, c.conds[cond][0]) for field, cond in terms]
        by_trigger[trigger].append(one)
        # Where it is found by. A stack that is asked for alone is the one that changed, and one that is there: air is no item's.
        if trigger == INVENTORY and kinds == [("held", "Item")]:
            terms = [("item", terms[0][1])]
            for i in members(terms[0][1]):
                of_item.setdefault(i, []).append(one.number)
        elif trigger == INVENTORY and (sum(field == "held" for field, _ in terms) == 1 or {f for f, _ in terms} - {"held", "occupied"}):
            die(f"{c.where}: {kinds} is asked of an inventory: criteria.cpp goes by the item of one stack alone, and for more knows "
                "several of them, and how many slots have any")
        elif trigger == LOCATION and kinds == [("player", "Biome")]:
            for i in members(terms[0][1]):
                of_biome.setdefault(i, []).append(one.number)
        elif trigger == RECIPE:
            number = c.conds[terms[0][1]][2] if kinds == [("recipe", "Recipe")] else NONE
            if number == NONE or of_recipe[number] != NONE:
                die(f"{c.where}: a recipe's criterion that asks {kinds}, or a second of one recipe")
            of_recipe[number] = one.number
        elif trigger != "impossible":
            lists.setdefault(triggers[trigger], []).append(one.number)
        if trigger == "enter_block":
            if [f for f, _ in kinds] != ["state"]:
                die(f"{c.where}: enter_block that asks {kinds}: criteria.cpp asks all of them by the state first")
            entered += members(terms[0][1])
        rows.append((len(c.terms), len(terms), triggers[trigger]))
        c.terms += terms
    if len(c.terms) >= NONE or 0 in of_item:
        die("gen_criteria: more terms than 16 bits name, or an item criterion of air")
    order: dict[int, int] = {}
    for of in by_trigger.values():
        order.update(vanilla_order(advancements, of))
    entered_set = c.set_of(entered)

    items, biomes = len(static_regs["minecraft:item"]["entries"]), len(synced["worldgen/biome"])
    whole = len(lists.get(triggers[INVENTORY], []))
    # The most that one event can meet: of a trigger that is walked, all of it; of a stack, its item's and those that ask for more.
    most = max(max(len(v) for v in lists.values()), max(len(v) for v in of_item.values()) + whole,
               max(len(v) for v in of_biome.values()) + len(lists.get(triggers[LOCATION], [])))
    camel = lambda s: "".join(p.capitalize() for p in s.split("_"))
    o = [hdr, f"""
// What each criterion of the jar's advancements asks, by its number (tools/mcgen/advancement_data.py), and what a criterion is
// found by (tools/mcgen/gen_criteria.py; docs/conventions/records.md, "Triggers"). Included by server/records/conditions.hpp.
#include <string_view>

namespace proto::gen::criteria {{

inline constexpr unsigned kCount = {len(rows)};
inline constexpr unsigned short kNone = 0xFFFF;
inline constexpr unsigned kMost = {most};  // the most of them that one event can meet
inline constexpr unsigned kMostTerms = {max(n for _, n, _ in rows)};  // the most terms that one has

// What of its trigger a condition is asked of.
namespace field {{
""", "".join(f"inline constexpr unsigned char k{camel(f)} = {i};\n" for i, f in enumerate(FIELDS)), "}  // namespace field\n", """
// A condition. kAll, kAny: `n` of kRefs from `a`. kNot: `a`.
//   of an entity   kType: its type is of set `a`. kBaby: it is young, or not, as `n` says - of what lives; anything else is as
//                  asked. kVariant: it is an `a` (entity type), of variant `b`. kHeight: its y is in range `a`. kDimension: `n`.
//                  kFar: how far the player is from it - `n` 0: up or down, 1: aside, 2: in all, of which it is the square - is
//                  in range `a`. kBiome, kStructure: it is in one of set `a`. kStandsOn: on a block of set `a` (states).
//                  kWears: what is in its equipment slot `n` is as condition `a` says. kVehicle: what it sits on is;
//                  kPassenger: who sits on it, one of them. kLooksAt: it looks at one whose type is of set `a`. kFires: how
//                  many fires a bolt of lightning has lit is in range `a`.
//   of a stack     kItem: its item is of set `a`. kEnchanted: it has enchantment `a`, at a level in range `b`. kHas: component
//                  `a`. kIs: kComponents[`a`], and exactly that.
//   of a hit       kDamageTag: its type has tag bit `a`, or not, as `n` says. kDirect: what hit is as condition `a` says.
//                  kBlocked: `n`. kDealt: in range `a`.
//   of a place     kBlockAt: the block `b` off (a nibble a coordinate, x lowest, and eight more) is of set `a` (states).
//                  kBiomeAt: its biome is of set `a`. kSmokeAt: there is smoke, or not, as `n` says. kTool: what it was done
//                  with is as condition `a` says.
//   of the rest    kState: a block's state, of set `a`. kNumber: in range `a`. kEffects: the player has all `n` of set `a`.
//                  kRecipe: recipe `a`. kTable: kTables[`a`].
//   What the jar has none of and a data pack may (server/records/asks.cpp), whose rows are of these same kinds:
//                  kFar with `n` 3 and 4: along x, along z. kDamageType: the type of what hit is of set `a`, or not, as `n` says.
//                  kIsDirect: whoever is behind the hit dealt it, or not, as `n` says. kTaken: what came of it is in range `a`.
//                  kCause: who is behind it is as condition `a` says. kNamed: the recipe or the table is called names[`a`].
//                  kDone: of a player, who has made advancement `a`, or not, as `n` says. kMet: ...met criterion `a`, or not.
//                  kBeside: what no row can say, the `a`th of its sort: asked of what its codec made of it.
namespace cond {
""", "".join(f"inline constexpr unsigned char k{k} = {i};\n" for i, k in enumerate(CONDS)),
         "// What each costs to ask: the terms of a criterion are asked the cheapest first.\n"
         f"inline constexpr unsigned char kCost[{len(CONDS)}] = {{{', '.join(map(str, CONDS.values()))}}};\n", """}  // namespace cond
struct Cond {
    unsigned char kind, n;
    unsigned short a, b;
};
// A set of ids: kSpans[first .. first + n), each from `lo` to `hi`, in their order. A range: both ends belong to it, and there may
// be none (-inf, inf). A component, with the tag that its codec reads the value of: `len` of kTagBytes from `at`.
struct Set {
    unsigned short first, n;
};
struct Span {
    unsigned short lo, hi;
};
struct Range {
    double min, max;
};
struct Component {
    unsigned short type, at, len;
};
struct Term {
    unsigned char field;
    unsigned short cond;
};
// A criterion: its terms, all of which have to hold, the cheapest first; its trigger (minecraft:trigger_type); and its place in the
// order vanilla comes upon the criteria of that trigger, for a player who has met none of them. `asks`: it is found by an item, a
// biome or a recipe and has more to be asked than that (none of the jar's).
struct Criterion {
    unsigned first;
    unsigned short order, terms;
    unsigned char trigger, asks = 0;
};
"""]

    inf = lambda v: ("-" if v < 0 else "") + "__builtin_inf()" if v in (float("inf"), float("-inf")) else cdouble(v)
    o.append(_table("kConds", "Cond", [f"{{cond::k{k}, {n}, {a}, {b}}}" for k, n, a, b in c.conds], "", 6))
    o.append(_table("kRefs", "unsigned short", c.refs, ""))
    o.append(_table("kSets", "Set", [f"{{{a}, {n}}}" for a, n in c.sets], "", 16))
    o.append(_table("kSpans", "Span", [f"{{{lo}, {hi}}}" for lo, hi in c.spans], "", 12))
    o.append(_table("kRanges", "Range", [f"{{{inf(lo)}, {inf(hi)}}}" for lo, hi in c.ranges], "", 4))
    o.append(_table("kComponents", "Component", [f"{{{t}, {at}, {n}}}" for t, at, n in c.components], "", 8))
    o.append(_table("kTagBytes", "unsigned char", list(c.tag_bytes), ""))
    o.append(_table("kTables", "std::string_view", [f'"{t}"' for t in c.tables], "", 3))
    o.append(_table("kTerms", "Term", [f"{{field::k{camel(f)}, {cond}}}" for f, cond in c.terms], "", 6))
    o.append(_table("kCriteria", "Criterion", [f"{{{first}, {order[i]}, {n}, {t}}}" for i, (first, n, t) in enumerate(rows)], "", 8))
    first, flat = _lists(lists, len(triggers))
    o.append(_table("kTriggerFirst", "unsigned", first,
                    "// ---- what a criterion is found by\n"
                    "// Its trigger: kOfTrigger[kTriggerFirst[t] .. kTriggerFirst[t + 1]) - but for those that are found by the item, the biome or\n"
                    "// the recipe they ask for, and by nothing else.\n"))
    o.append(_table("kOfTrigger", "unsigned short", flat, ""))
    first, flat = _lists(of_item, items)
    o.append(_table("kItemFirst", "unsigned", first, "// inventory_changed, of one stack: the item (one that is of a tag has each of its).\n"))
    o.append(_table("kOfItem", "unsigned short", flat, ""))
    first, flat = _lists(of_biome, biomes)
    o.append(_table("kBiomeFirst", "unsigned", first, "// location, of a biome.\n"))
    o.append(_table("kOfBiome", "unsigned short", flat, ""))
    o.append(_table("kOfRecipe", "unsigned short", of_recipe, "// recipe_unlocked: a recipe, by its number, has one at most (kNone).\n"))
    o.append(f"// The states that any criterion of enter_block asks for (kSets): a player is in blocks every tick, and mostly in others.\n"
             f"inline constexpr unsigned kEntered = {entered_set};\n\n}}  // namespace proto::gen::criteria\n")
    return "".join(o)
