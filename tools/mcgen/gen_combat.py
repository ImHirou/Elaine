# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: what a hit reads - of the stack that deals it and of the stacks its victim wears.

Emitted file:
  combat.hpp   By item, as rows of its own components: the attribute modifiers it gives whoever holds or wears
               it (ATTRIBUTE_MODIFIERS), what it is as a weapon (WEAPON, DAMAGE_TYPE, ATTACK_RANGE,
               KINETIC_WEAPON, PIERCING_WEAPON), how it blocks (BLOCKS_ATTACKS), and of its EQUIPPABLE what a
               hit and a right click ask. By enchantment: the effects a hit runs - DAMAGE, KNOCKBACK,
               SMASH_DAMAGE_PER_FALLEN_BLOCK, ARMOR_EFFECTIVENESS, DAMAGE_PROTECTION, DAMAGE_IMMUNITY,
               POST_ATTACK and POST_PIERCING_ATTACK - each as rows of the shape its effect has in the jar - and what
               boots do where their wearer goes, LOCATION_CHANGED and TICK (gen_boots.py).
               Include through src/item/combat.hpp.

An enchantment's effect is data in vanilla, and any JSON could stand there; the jar's own are a handful of
shapes, and this reads exactly those. An effect, a requirement or a field that is none of them stops the
generator: it wants a row here and a case in src/item/combat.cpp or src/server/entities/combat.cpp, written from its class
(net.minecraft.world.item.enchantment.effects). What is not run is left out by name (LEFT_OUT).

Inputs: reports/item_components (`mcgen.py reports`), the jar's enchantments and its item, entity type and
damage type tags.
"""
from __future__ import annotations

import json

import gen_boots
import gen_tags
from mcgen import die
from gen_mining import EQUIPMENT_SLOTS, LEVEL_VALUES, OPERATIONS, SLOT_GROUPS, level_value

# EnchantmentEffectComponents, in the order its class registers them: a bit each in kDoes.
COMPONENTS = ("damage_protection", "damage_immunity", "damage", "smash_damage_per_fallen_block", "knockback", "armor_effectiveness",
              "post_attack", "post_piercing_attack", "hit_block", "item_damage", "equipment_drops", "location_changed", "tick",
              "ammo_use", "projectile_piercing", "projectile_spawned", "projectile_spread", "projectile_count",
              "trident_return_acceleration", "fishing_time_reduction", "fishing_luck_bonus", "block_experience", "mob_experience",
              "repair_with_xp", "attributes", "crossbow_charge_time", "crossbow_charging_sounds", "trident_sound",
              "prevent_equipment_drop", "prevent_armor_change", "trident_spin_attack_strength")
# POST_ATTACK effects that are not run, by (enchantment, type of the effect), each with what it would take.
LEFT_OUT: dict[tuple[str, str], str] = {}
# What an enchantment does to what a weapon shoots, by the kinds that are read: a bow's (PROJECTILE_SPAWNED, AMMO_USE) and a
# crossbow's - each an AddValue with no requirement -, and what loads one; and a trident's, whether it comes back or takes its
# holder along. Another kind of any of them stops the generator.
SHOT_ADDS = {
    "minecraft:fishing_time_reduction": "kFishingTimes",    # lure: so many seconds sooner something comes to a rod's hook
    "minecraft:fishing_luck_bonus": "kFishingLuck",         # luck of the sea: so much more luck in what that is
    "minecraft:projectile_count": "kShotCounts",       # multishot: three for one
    "minecraft:projectile_spread": "kShotSpreads",     # ...ten degrees apart
    "minecraft:projectile_piercing": "kShotPierces",   # piercing: so many more are hit behind the first
    "minecraft:crossbow_charge_time": "kChargeTimes",  # quick charge: so many seconds fewer
    "minecraft:trident_return_acceleration": "kTridentReturns",     # loyalty: how hard it is drawn back
    "minecraft:trident_spin_attack_strength": "kTridentSpins",      # riptide: how hard its holder is thrown
}
SHOT_KINDS = {"minecraft:projectile_spawned", "minecraft:crossbow_charging_sounds", "minecraft:trident_sound", *SHOT_ADDS}
# Item's methods that a hit goes through, and the classes whose own are ported (src/server/entities/combat.cpp).
ITEM_COMBAT_HOOKS = ("hurtEnemy", "postHurtEnemy", "getAttackDamageBonus", "getItemDamageSource")
HOOKED_ITEMS = ("MaceItem",)
# Entity.isAttackable of the classes that have their own (read off the jar, 26.3): never - and AbstractArrow's,
# which is "the type is in #redirectable_projectile". What ServerGamePacketListenerImpl.handleAttack puts a
# client out for hitting: an ItemEntity, an ExperienceOrb, an arrow that is not attackable.
NOT_ATTACKABLE = ("ExperienceOrb", "FallingBlockEntity", "ItemEntity", "EyeOfEnder", "FireworkRocketEntity")
KICKS = ("ExperienceOrb", "ItemEntity")
TARGETS = ["attacker", "damaging_entity", "victim"]             # EnchantmentTarget, by ordinal
ENTITIES = {"this": "kVictim", "direct_attacker": "kDirect", "attacker": "kAttacker"}   # LootContext.EntityTarget
THUNDERING = {"type": "minecraft:weather_check", "thundering": True}                    # WeatherCheck, as channeling has it
NONE = 0xFF
NO_SOUND = 0xFFFF


def emit(hdr: str, vanilla, game: dict, static_regs: dict, components_of, flatten_tags, cfloat32,
         enchantments: list) -> str:
    def ids_of(registry: str) -> dict:
        return {n: e["protocol_id"] for n, e in static_regs[registry]["entries"].items()}
    item_ids, attribute_ids, entity_ids = ids_of("minecraft:item"), ids_of("minecraft:attribute"), ids_of("minecraft:entity_type")
    sounds, particles, block_ids = ids_of("minecraft:sound_event"), ids_of("minecraft:particle_type"), ids_of("minecraft:block")
    damage_ids = {n: i for i, n in enumerate(vanilla.entries("damage_type"))}
    damage_tags = sorted(flatten_tags(vanilla.tags("damage_type"), damage_ids, "minecraft:damage_type"))   # gen_damage's kTag* bits
    entity_tags, block_tags = vanilla.tags("entity_type"), vanilla.tags("block")
    tags = gen_tags.tags
    enchantment_ids = {name: i for i, name in enumerate(enchantments)}

    def sound(spec, where: str) -> int:
        if spec is None:
            return NO_SOUND
        if not isinstance(spec, str) or spec not in sounds:
            die(f"{where}: a sound that is no registered event: {spec}")
        return sounds[spec]

    def damage_tag(spec, where: str) -> int:
        """A HolderSet<DamageType> that is a tag: the bit gen_damage gives it."""
        if not isinstance(spec, str) or not spec.startswith("#") or spec[1:] not in damage_tags:
            die(f"{where}: {spec} is no damage type tag of the jar")
        return 1 << damage_tags.index(spec[1:])

    def fields(d: dict, known: set, where: str) -> None:
        if set(d) - known:
            die(f"{where}: fields the tables have no column for: {sorted(set(d) - known)}")

    # ---------------------------------------------------------------- items
    for name, it in game["items"].items():
        for h in ITEM_COMBAT_HOOKS:
            if it["hooks"].get(h, "Item") not in ("Item", *HOOKED_ITEMS):
                die(f"{name}: {it['hooks'][h]}.{h} answers for itself - read it, then server/entities/combat.cpp and HOOKED_ITEMS")
    ranges: list[tuple] = []
    kinetics: list[tuple] = []
    piercings: list[tuple] = []
    blocks: list[tuple] = []
    reductions: list[tuple] = []
    rows: list[tuple] = [((), 0, 0, NONE, NONE, NONE, NONE, NONE, 0.0, NO_SOUND, "nothing of all this")]
    row_of = [0] * len(item_ids)
    wearers: list[tuple] = []       # (an item, a tag of entity types, or with a count of `wearer_types`: those)
    wearer_types: list[int] = []

    def intern(table: list, row: tuple) -> int:
        if row not in table:
            table.append(row)
        if len(table) > NONE:
            die("more than 255 rows of one kind: widen gen::combat::Item")
        return table.index(row)

    def condition(c, where: str) -> tuple:
        if c is None:
            return (-1, 0.0, 0.0)
        fields(c, {"max_duration_ticks", "min_speed", "min_relative_speed"}, where)
        return (int(c["max_duration_ticks"]), float(c.get("min_speed", 0.0)), float(c.get("min_relative_speed", 0.0)))

    for name in sorted(item_ids, key=item_ids.get):
        c = components_of(name)
        own = []
        for m in c.get("minecraft:attribute_modifiers", []):
            # (`display`: how the tooltip shows it - the client's)
            fields(m, {"type", "id", "amount", "operation", "slot", "display"}, f"{name}, attribute_modifiers")
            if m["type"] not in attribute_ids or m["operation"] not in OPERATIONS or ":" not in m["id"]:
                die(f"{name}: an attribute modifier the table has no word for: {m}")
            group = m.get("slot", "any")
            if group not in SLOT_GROUPS:
                die(f"{name}: a slot group {group}")
            mask = sum(1 << EQUIPMENT_SLOTS.index(s) for s in SLOT_GROUPS[group])
            own.append((attribute_ids[m["type"]], OPERATIONS.index(m["operation"]), mask, float(m["amount"]), m["id"]))
        flags, wear, disables, shorn = [], 0, 0.0, NO_SOUND
        if (weapon := c.get("minecraft:weapon")) is not None:
            fields(weapon, {"item_damage_per_attack", "disable_blocking_for_seconds"}, f"{name}, weapon")
            flags.append("kWeapon")
            wear = weapon.get("item_damage_per_attack", 1)
            disables = float(weapon.get("disable_blocking_for_seconds", 0.0))
            if not 0 <= wear <= 255:
                die(f"{name}: item_damage_per_attack {wear}")
        damage_type = NONE
        if (dt := c.get("minecraft:damage_type")) is not None:
            if dt not in damage_ids:
                die(f"{name}: the damage type {dt}")
            damage_type = damage_ids[dt]
        reach = NONE
        if (r := c.get("minecraft:attack_range")) is not None:
            fields(r, {"min_reach", "max_reach", "min_creative_reach", "max_creative_reach", "hitbox_margin", "mob_factor"},
                   f"{name}, attack_range")
            reach = intern(ranges, (r.get("min_reach", 0.0), r.get("max_reach", 3.0), r.get("min_creative_reach", 0.0),
                                    r.get("max_creative_reach", 5.0), r.get("hitbox_margin", 0.3), r.get("mob_factor", 1.0)))
        kinetic = NONE
        if (k := c.get("minecraft:kinetic_weapon")) is not None:
            where = f"{name}, kinetic_weapon"
            fields(k, {"contact_cooldown_ticks", "delay_ticks", "dismount_conditions", "knockback_conditions",
                       "damage_conditions", "forward_movement", "damage_multiplier", "sound", "hit_sound"}, where)
            kinetic = intern(kinetics, (k.get("contact_cooldown_ticks", 10), k.get("delay_ticks", 0),
                                        condition(k.get("dismount_conditions"), where),
                                        condition(k.get("knockback_conditions"), where),
                                        condition(k.get("damage_conditions"), where), float(k.get("forward_movement", 0.0)),
                                        float(k.get("damage_multiplier", 1.0)), sound(k.get("sound"), where),
                                        sound(k.get("hit_sound"), where)))
        piercing = NONE
        if (p := c.get("minecraft:piercing_weapon")) is not None:
            where = f"{name}, piercing_weapon"
            fields(p, {"deals_knockback", "dismounts", "sound", "hit_sound"}, where)
            piercing = intern(piercings, (bool(p.get("deals_knockback", True)), bool(p.get("dismounts", False)),
                                          sound(p.get("sound"), where), sound(p.get("hit_sound"), where)))
        block = NONE
        if (b := c.get("minecraft:blocks_attacks")) is not None:
            where = f"{name}, blocks_attacks"
            fields(b, {"block_delay_seconds", "disable_cooldown_scale", "damage_reductions", "item_damage", "bypassed_by",
                       "block_sound", "disabled_sound"}, where)
            own_reductions = []
            # BlocksAttacks' default: one reduction, of everything, of any type, within 90 degrees.
            for r in b.get("damage_reductions", [{"base": 0.0, "factor": 1.0}]):
                fields(r, {"horizontal_blocking_angle", "base", "factor"}, where)     # (`type`: no item has one)
                own_reductions.append((float(r.get("horizontal_blocking_angle", 90.0)), float(r["base"]), float(r["factor"])))
            wear_by = b.get("item_damage", {"threshold": 1.0, "base": 0.0, "factor": 1.0})   # ItemDamageFunction.DEFAULT
            fields(wear_by, {"threshold", "base", "factor"}, where)
            first = len(reductions)
            reductions += own_reductions
            block = intern(blocks, (float(b.get("block_delay_seconds", 0.0)), float(b.get("disable_cooldown_scale", 1.0)),
                                    float(wear_by["threshold"]), float(wear_by["base"]), float(wear_by["factor"]),
                                    damage_tag(b["bypassed_by"], where) if "bypassed_by" in b else 0,
                                    sound(b.get("block_sound"), where), sound(b.get("disabled_sound"), where), first,
                                    len(own_reductions)))
        if "minecraft:glider" in c:
            flags.append("kGlider")
        if (e := c.get("minecraft:equippable")) is not None:
            # (slot, equip_sound and allowed_entities are ItemInfo's: equip_slot, equip_sound, kEquipRestricted)
            fields(e, {"slot", "equip_sound", "asset_id", "allowed_entities", "dispensable", "swappable", "damage_on_hurt",
                       "equip_on_interact", "can_be_sheared", "shearing_sound", "camera_overlay"}, f"{name}, equippable")
            if not e.get("swappable", True):
                flags.append("kNotSwappable")
            if e.get("damage_on_hurt", True):
                flags.append("kWearsWhenHurt")
            if e.get("equip_on_interact", False):
                flags.append("kPutOnOthers")
            if not e.get("dispensable", True):
                die(f"{name}: a dispenser puts it on nobody - item::dispensable says yes of every item's own")
            if (allowed := e.get("allowed_entities")) is not None:
                # Equippable.canBeEquippedBy: a tag, or some types - a saddle, a harness, a carpet, the armour of animals.
                if isinstance(allowed, str) and allowed.startswith("#"):
                    wearers.append((item_ids[name], tags.ref("entity_type", allowed.split(":", 1)[1]), 0, 0, name.split(":", 1)[1]))
                else:
                    who = [entity_ids[t] for t in ([allowed] if isinstance(allowed, str) else allowed)]
                    wearers.append((item_ids[name], "tag::EntityType{0}", len(wearer_types), len(who), name.split(":", 1)[1]))
                    wearer_types += who
            if e.get("can_be_sheared", False):
                flags.append("kShornOff")
                shorn = sound(e.get("shearing_sound", "minecraft:item.shears.snip"), f"{name}, equippable")   # (the codec's default)
        if not own and not flags and damage_type == reach == kinetic == piercing == block == NONE:
            continue
        row = (tuple(own), " | ".join(flags) or "0", wear, damage_type, reach, kinetic, piercing, block, disables, shorn,
               name.split(":", 1)[1])
        same = next((i for i, r in enumerate(rows) if r[:-1] == row[:-1]), None)
        if same is None:
            rows.append(row)
            same = len(rows) - 1
        row_of[item_ids[name]] = same
    wearers.sort()
    if not any(name == "saddle" for *_, name in wearers):
        die("no saddle among the items that say whom they fit: read Equippable.canBeEquippedBy again")
    if len(rows) > 255:
        die("more than 255 kinds of item in a fight: widen gen::combat::kItemOf")
    first_of, flat = [], []
    for row in rows:
        first_of.append(len(flat))
        flat += row[0]

    # ---------------------------------------------------------------- enchantments
    type_sets: list[tuple] = []
    type_set_names: list[str] = []
    type_words = (len(entity_ids) + 63) // 64

    def type_set(spec: str, where: str) -> int:
        """An EntityTypePredicate: `#tag` or one type."""
        if spec.startswith("#"):
            if spec[1:] not in entity_tags:
                die(f"{where}: {spec} is no entity type tag of the jar")
            if spec not in type_set_names:
                members = tuple(sorted(tags.copy(f"combat::kTypeSets[{len(type_sets)}][0]", "entity_type", spec.split(":", 1)[1])))
                type_sets.append(members)     # (another set may have the same members, until a data pack has its say)
                type_set_names.append(spec)
            return type_set_names.index(spec)
        elif spec in entity_ids:
            members = (entity_ids[spec],)
        else:
            die(f"{where}: {spec} is no entity type")
        if spec not in type_set_names:
            type_sets.append(members)
            type_set_names.append(spec)
        return type_set_names.index(spec)

    def who_is(req, where: str) -> tuple:
        """A requirement that is nothing, or `the entity of this role is of this type`: (role, set of types)."""
        if req is None:
            return ("kAnybody", 0)
        p = req.get("predicate", {})
        if req.get("type") != "minecraft:entity_properties" or set(req) != {"type", "entity", "predicate"} or set(p) != {
                "minecraft:entity_type"} or req["entity"] not in ENTITIES:
            die(f"{where}: a requirement that is not 'this entity is of that type': {req}")
        return (ENTITIES[req["entity"]], type_set(p["minecraft:entity_type"], where))

    def added(effect, where: str) -> tuple:
        """An EnchantmentValueEffect that is AddValue: the value a level adds."""
        if set(effect) != {"type", "value"} or effect["type"] != "minecraft:add":
            die(f"{where}: a value effect that is not `add`: {effect}")
        return level_value(effect["value"], where)

    def source_tags(req, where: str) -> tuple:
        """A requirement on the damage source's tags: (the bits it needs, the bits that bar it)."""
        p = (req or {}).get("predicate", {})
        if req is None or req.get("type") != "minecraft:damage_source_properties" or set(req) != {"type", "predicate"} or set(
                p) != {"tags"}:
            die(f"{where}: a requirement that is not 'the damage is of these tags': {req}")
        needs = bars = 0
        for t in p["tags"]:
            if set(t) != {"id", "expected"}:
                die(f"{where}: a tag predicate {t}")
            bit = damage_tag(t["id"], where)
            if t["expected"]:
                needs |= bit
            else:
                bars |= bit
        return needs, bars

    def strike(what: dict, where: str) -> tuple:
        """SummonEntityEffect of a bolt of lightning, then PlaySoundEffect: (sound, volume, pitch)."""
        bolt, noise = what["effects"] if what.get("type") == "minecraft:all_of" and len(what["effects"]) == 2 else ({}, {})
        if set(what) != {"type", "effects"} or bolt != {"type": "minecraft:summon_entity", "entity": "minecraft:lightning_bolt"} or set(
                noise) != {"type", "pitch", "sound", "volume"} or noise["type"] != "minecraft:play_sound" or not all(
                isinstance(noise[k], (int, float)) for k in ("pitch", "volume")):
            die(f"{where}: an effect the table has no columns for: {what}")
        return sound(noise["sound"], where), float(noise["volume"]), float(noise["pitch"])

    def effects_of(name: str) -> dict:
        return json.loads(vanilla.zip.read(f"data/minecraft/enchantment/{name.split(':', 1)[1]}.json"))

    does: list[int] = []
    slots, values = [], {"damage": [], "knockback": [], "smash_damage_per_fallen_block": [], "armor_effectiveness": []}
    protection, immunity, ignites, thorns, explodes, lunges, applies = [], [], [], [], [], [], []
    shot_ignites, ammo_uses = [], []
    shot_adds: dict[str, list] = {table_name: [] for table_name in SHOT_ADDS.values()}
    charge_sounds, trident_sounds = [], []
    strikes, block_strikes = [], []
    effect_ids = {n: e["protocol_id"] for n, e in static_regs["minecraft:mob_effect"]["entries"].items()}
    left_out = set()
    for name in enchantments:
        e = effects_of(name)
        eid = enchantment_ids[name]
        mask = 0
        for group in e["slots"]:
            if group not in SLOT_GROUPS:
                die(f"{name}: a slot group {group}")
            mask |= sum(1 << EQUIPMENT_SLOTS.index(s) for s in SLOT_GROUPS[group])
        slots.append(mask)
        effects = e.get("effects", {})
        for kind in effects:
            if kind.removeprefix("minecraft:") not in COMPONENTS:
                die(f"{name}: {kind} is none of EnchantmentEffectComponents")
        does.append(sum(1 << i for i, kind in enumerate(COMPONENTS) if f"minecraft:{kind}" in effects))
        for kind, rows_of in values.items():
            for effect in effects.get(f"minecraft:{kind}", []):
                where = f"{name}, {kind}"
                fields(effect, {"effect", "requirements"}, where)
                rows_of.append((eid, *who_is(effect.get("requirements"), where), added(effect["effect"], where), name))
        # What it does to what a weapon shoots. PROJECTILE_SPAWNED (EnchantmentHelper.onProjectileSpawned): Ignite,
        # of the projectile, for so long - whatever the hit (flame). AMMO_USE (processAmmoUse): how many of what
        # is shot are used up - a number set, where what is shot is some item (infinity: none of a plain arrow).
        for effect in effects.get("minecraft:projectile_spawned", []):
            where = f"{name}, projectile_spawned"
            what = effect.get("effect", {})
            if set(effect) != {"effect"} or set(what) != {"type", "duration"} or what["type"] != "minecraft:ignite":
                die(f"{where}: an effect the table has no columns for: {effect}")
            shot_ignites.append((eid, level_value(what["duration"], where), name))
        for effect in effects.get("minecraft:ammo_use", []):
            where = f"{name}, ammo_use"
            what, req = effect.get("effect", {}), effect.get("requirements", {})
            item = req.get("predicate", {}).get("items")
            if (set(effect) != {"effect", "requirements"} or set(what) != {"type", "value"} or what["type"] != "minecraft:set" or
                    set(req) != {"type", "predicate"} or req["type"] != "minecraft:match_tool" or set(req["predicate"]) != {"items"} or
                    not isinstance(item, str) or item not in item_ids):
                die(f"{where}: an effect the table has no columns for: {effect}")
            ammo_uses.append((eid, item_ids[item], level_value(what["value"], where), name))
        for kind, table_name in SHOT_ADDS.items():
            where = f"{name}, {kind}"
            # (crossbow_charge_time and trident_spin_attack_strength are one value effect and no list:
            # Enchantment.modifyUnfilteredValue.)
            given = effects.get(kind, [])
            for effect in [{"effect": given}] if isinstance(given, dict) else given:
                fields(effect, {"effect"}, where)
                shot_adds[table_name].append((eid, added(effect["effect"], where), name))
        # CROSSBOW_CHARGING_SOUNDS: by level, what is heard as it is drawn (CrossbowItem.ChargingSounds) - each may be missing.
        for i, by_level in enumerate(effects.get("minecraft:crossbow_charging_sounds", [])):
            where = f"{name}, crossbow_charging_sounds"
            fields(by_level, {"start", "mid", "end"}, where)
            charge_sounds.append((eid, i + 1, *(sound(by_level.get(k), where) for k in ("start", "mid", "end")), name))
        # TRIDENT_SOUND: by level, what is heard as a trident takes its holder along.
        for i, heard in enumerate(effects.get("minecraft:trident_sound", [])):
            trident_sounds.append((eid, i + 1, sound(heard, f"{name}, trident_sound"), name))
        for kind in effects:
            if kind.startswith(("minecraft:projectile_", "minecraft:crossbow_", "minecraft:trident_")) and kind not in SHOT_KINDS:
                die(f"{name}: {kind} - what an enchantment does to what is shot, and the tables have no word for it")
        for effect in effects.get("minecraft:damage_protection", []):
            where = f"{name}, damage_protection"
            fields(effect, {"effect", "requirements"}, where)
            protection.append((eid, *source_tags(effect.get("requirements"), where), added(effect["effect"], where), name))
        for effect in effects.get("minecraft:damage_immunity", []):
            where = f"{name}, damage_immunity"
            if set(effect) != {"effect", "requirements"} or effect["effect"] != {}:
                die(f"{where}: {effect}")
            immunity.append((eid, *source_tags(effect["requirements"], where), level_value(0.0, where), name))
        # HIT_BLOCK (EnchantmentHelper.onHitBlock): what lands in a block of some tag, under the open sky in a thunderstorm,
        # calls a bolt of lightning down there, and is heard - if it is of some type (channeling: a trident).
        for effect in effects.get("minecraft:hit_block", []):
            where = f"{name}, hit_block"
            fields(effect, {"effect", "requirements"}, where)
            terms = effect.get("requirements", {}).get("terms", [])
            tag = terms[2].get("predicate", {}).get("block", {}).get("blocks", "") if len(terms) == 3 else ""
            if effect["requirements"].get("type") != "minecraft:all_of" or len(terms) != 3 or terms[0] != THUNDERING or terms[2] != {
                    "type": "minecraft:location_check", "predicate": {"block": {"blocks": tag}, "can_see_sky": True}} or (
                    not tag.startswith("#") or tag[1:] not in block_tags):
                die(f"{where}: a requirement the table has no columns for: {effect}")
            who, types_of = who_is(terms[1], where)
            if who != "kVictim":
                die(f"{where}: it asks of {who} what the table asks of what hit: {effect}")
            block_strikes.append((eid, NONE, NONE, types_of, *strike(effect["effect"], where),
                                  sorted(tags.copy("combat::kStruckBlocks[0]", "block", tag.split(":", 1)[1])), name))
        for effect in effects.get("minecraft:post_attack", []):
            where = f"{name}, post_attack"
            fields(effect, {"effect", "requirements", "enchanted", "affected"}, where)
            if effect["enchanted"] not in TARGETS or effect["affected"] not in TARGETS:
                die(f"{where}: enchanted {effect['enchanted']}, affected {effect['affected']}")
            whose = (TARGETS.index(effect["enchanted"]), TARGETS.index(effect["affected"]))
            what, req = effect["effect"], effect.get("requirements")
            if (name, what["type"]) in LEFT_OUT:
                left_out.add((name, what["type"]))
            elif what["type"] == "minecraft:apply_mob_effect":
                # ApplyMobEffect: one of some effects, for a time and of a strength drawn between two values a
                # level - for a hit that is its dealer's own, on a victim of some type (bane of arthropods).
                fields(what, {"type", "to_apply", "min_duration", "max_duration", "min_amplifier", "max_amplifier"}, where)
                given = what["to_apply"]
                given = [given] if isinstance(given, str) else given
                terms = (req or {}).get("terms", [])
                if not isinstance(given, list) or not 1 <= len(given) <= 4 or any(g not in effect_ids for g in given) or (
                        req or {}).get("type") != "minecraft:all_of" or len(terms) != 2 or terms[1] != {
                        "type": "minecraft:damage_source_properties", "predicate": {"is_direct": True}}:
                    die(f"{where}: an apply_mob_effect the table has no columns for: {effect}")
                applies.append((eid, *whose, *who_is(terms[0], where), [effect_ids[g] for g in given],
                                level_value(what["min_duration"], where), level_value(what["max_duration"], where),
                                level_value(what["min_amplifier"], where), level_value(what["max_amplifier"], where), name))
            elif what["type"] == "minecraft:ignite":
                # Ignite, for a hit that is its dealer's own (DamageSource.isDirect).
                if set(what) != {"type", "duration"} or req != {"type": "minecraft:damage_source_properties",
                                                                "predicate": {"is_direct": True}}:
                    die(f"{where}: an ignite the table has no columns for: {effect}")
                ignites.append((eid, *whose, level_value(what["duration"], where), name))
            elif what["type"] == "minecraft:all_of" and [x["type"] for x in what["effects"]] == [
                    "minecraft:damage_entity", "minecraft:change_item_damage"]:
                # DamageEntity, then ChangeItemDamage, at a chance by level (thorns).
                hurt, wear_by = what["effects"]
                chance = (req or {}).get("chance", {})
                if set(hurt) != {"type", "damage_type", "min_damage", "max_damage"} or set(wear_by) != {"type", "amount"} or set(
                        req or {}) != {"type", "chance"} or req["type"] != "minecraft:random_chance" or set(chance) != {
                        "type", "amount"} or chance["type"] != "minecraft:enchantment_level" or hurt["damage_type"] not in damage_ids:
                    die(f"{where}: a damage_entity the table has no columns for: {effect}")
                thorns.append((eid, *whose, level_value(chance["amount"], where), level_value(hurt["min_damage"], where),
                               level_value(hurt["max_damage"], where), level_value(wear_by["amount"], where),
                               damage_ids[hurt["damage_type"]], name))
            elif what["type"] == "minecraft:all_of" and [x["type"] for x in what["effects"]] == [
                    "minecraft:summon_entity", "minecraft:play_sound"]:
                # A bolt of lightning on whom it hit, and what is heard of it (channeling): under the open sky in a
                # thunderstorm, by what is of some type - the trident that was thrown.
                terms = (req or {}).get("terms", [])
                if (req or {}).get("type") != "minecraft:all_of" or len(terms) != 3 or terms[0] != THUNDERING or terms[1] != {
                        "type": "minecraft:entity_properties", "entity": "this",
                        "predicate": {"minecraft:location": {"can_see_sky": True}}}:
                    die(f"{where}: a requirement the table has no columns for: {effect}")
                who, types_of = who_is(terms[2], where)
                if who != "kDirect":
                    die(f"{where}: it asks of {who} what the table asks of what hit: {effect}")
                strikes.append((eid, *whose, types_of, *strike(what, where), name))
            elif what["type"] == "minecraft:explode":
                # ExplodeEffect: a burst of wind where its dealer is, for one that came down on its victim.
                fields(what, {"type", "block_interaction", "immune_blocks", "knockback_multiplier", "large_particle",
                              "small_particle", "radius", "sound"}, where)
                kb = what.get("knockback_multiplier", {})
                p = (req or {}).get("predicate", {})
                if what["block_interaction"] != "trigger" or kb.get("type") != "minecraft:lookup" or set(kb) != {
                        "type", "values", "fallback"} or len(kb["values"]) != 3 or not isinstance(what["radius"], (int, float)) or (
                        req or {}).get("type") != "minecraft:entity_properties" or req.get("entity") != "direct_attacker" or set(
                        p) != {"minecraft:flags", "minecraft:movement"} or p["minecraft:flags"] != {"is_flying": False} or set(
                        p["minecraft:movement"]) != {"fall_distance"} or set(p["minecraft:movement"]["fall_distance"]) != {"min"}:
                    die(f"{where}: an explode the table has no columns for: {effect}")
                small, large = what["small_particle"], what["large_particle"]
                if set(small) != {"type"} or set(large) != {"type"} or small["type"] not in particles or large["type"] not in particles:
                    die(f"{where}: particles with options: {small}, {large}")
                immune = what.get("immune_blocks", "")
                if not immune.startswith("#") or immune[1:] not in block_tags:
                    die(f"{where}: immune_blocks {immune} is no block tag")
                explodes.append((eid, *whose, float(what["radius"]), tuple(map(float, kb["values"])),
                                 level_value(kb["fallback"], where), float(p["minecraft:movement"]["fall_distance"]["min"]),
                                 sound(what["sound"], where), particles[small["type"]], particles[large["type"]],
                                 sorted(tags.copy("combat::kBurstImmune[0]", "block", immune.split(":", 1)[1])), name))
            else:
                die(f"{where}: the effect {what['type']} - a row here and a case in src/server/entities/combat.cpp, or LEFT_OUT")
        for effect in effects.get("minecraft:post_piercing_attack", []):
            # Lunge: wear, exhaustion, a push the way its dealer looks, a sound - for one that is on its feet, out
            # of the water, and fed.
            where = f"{name}, post_piercing_attack"
            what, req = effect.get("effect", {}), effect.get("requirements", {})
            kinds = [x["type"] for x in what.get("effects", [])]
            if set(effect) != {"effect", "requirements"} or what.get("type") != "minecraft:all_of" or kinds != [
                    "minecraft:change_item_damage", "minecraft:apply_exhaustion", "minecraft:apply_impulse", "minecraft:play_sound"]:
                die(f"{where}: {effect}")
            wear_by, tires, impulse, noise = what["effects"]

            def of_this(predicate: dict) -> dict:
                return {"type": "minecraft:entity_properties", "entity": "this", "predicate": predicate}

            def no(term: dict) -> dict:
                return {"type": "minecraft:inverted", "term": term}
            player = "minecraft:type_specific/player"
            fed = req.get("terms", [{}] * 4)[3].get("terms", [{}] * 3)[2].get("predicate", {}).get(player, {}).get(
                "food", {}).get("level", {}).get("min")
            wanted = {"type": "minecraft:all_of", "terms": [
                no(of_this({"minecraft:vehicle": {}})),
                of_this({"minecraft:flags": {"is_fall_flying": False}}),
                of_this({"minecraft:flags": {"is_in_water": False}}),
                {"type": "minecraft:any_of", "terms": [
                    no(of_this({player: {}})),
                    of_this({player: {"gamemode": ["creative"]}}),
                    of_this({player: {"food": {"level": {"min": fed}}}})]}]}
            if req != wanted or not isinstance(fed, int) or set(impulse) != {"type", "coordinate_scale", "direction", "magnitude"} or set(
                    noise) != {"type", "pitch", "sound", "volume"} or not isinstance(noise["sound"], list) or len(noise[
                        "sound"]) != 3 or not isinstance(noise["pitch"], (int, float)) or not isinstance(noise["volume"], (int, float)):
                die(f"{where}: a lunge the table has no columns for: {effect}")
            lunges.append((eid, level_value(wear_by["amount"], where), level_value(tires["amount"], where),
                           level_value(impulse["magnitude"], where), tuple(map(float, impulse["direction"])),
                           tuple(map(float, impulse["coordinate_scale"])), tuple(sound(s, where) for s in noise["sound"]),
                           float(noise["volume"]), float(noise["pitch"]), fed, name))
    types = {t["name"]: t for t in game["entities"]["types"]}
    seen_classes = set()
    attackable = []
    for name in sorted(entity_ids, key=entity_ids.get):
        chain = types[name]["class"]
        seen_classes |= set(chain)
        arrow = "AbstractArrow" in chain
        flags = ["kIfRedirectable"] if arrow else (["kNotAttackable"] if set(chain) & set(NOT_ATTACKABLE) else []) + (
            ["kKicks"] if set(chain) & set(KICKS) else [])
        attackable.append((" | ".join(flags) or "0", name))
    if set(NOT_ATTACKABLE) - seen_classes or "AbstractArrow" not in seen_classes:
        die(f"gen_combat.NOT_ATTACKABLE names classes no entity type has: {sorted(set(NOT_ATTACKABLE) - seen_classes)}")
    if left_out != set(LEFT_OUT):
        die(f"gen_combat.LEFT_OUT names what is no effect of the jar: {sorted(set(LEFT_OUT) - left_out)}")
    if len(explodes) > 1:
        die("more than one explode effect: the immune blocks are one set (gen::combat::kBurstImmune)")
    if len(block_strikes) > 1:
        die("more than one hit_block effect: the blocks are one set (gen::combat::kStruckBlocks)")

    # ---------------------------------------------------------------- who is seen by whom
    # MobVisibility, of the items that have it: LivingEntity.getVisibilityPercent asks it of what lies in the slot its EQUIPPABLE names.
    visibilities = []
    for name in sorted(item_ids, key=item_ids.get):
        c = components_of(name)
        if (seen := c.get("minecraft:mob_visibility")) is None:
            continue
        fields(seen, {"targeting_entity_types", "visibility"}, f"{name}, mob_visibility")
        if c.get("minecraft:equippable", {}).get("slot") != "head":
            die(f"{name}: its mob_visibility is none of a head's: item::seen_over asks heads alone")
        whom = seen["targeting_entity_types"]
        if isinstance(whom, str) and whom.startswith("#"):
            members = tags.copy(f"combat::kVisibilities[{len(visibilities)}].of[0]", "entity_type", whom.split(":", 1)[1])
        else:
            members = [entity_ids[spec] for spec in ([whom] if isinstance(whom, str) else whom)]
        visibilities.append((item_ids[name], float(seen["visibility"]), sorted(members), name.split(":", 1)[1]))

    # ---------------------------------------------------------------- the file
    def lv(v: tuple) -> str:
        return f"{{{LEVEL_VALUES.index(v[0])}, {cfloat32(v[1])}, {cfloat32(v[2])}, {cfloat32(v[3])}, {cfloat32(v[4])}}}"

    def bits(members, words: int) -> str:
        out = [0] * words
        for i in members:
            out[i >> 6] |= 1 << (i & 63)
        return "{" + ", ".join(f"0x{w:X}ull" for w in out) + "}"

    def snd(i: int) -> str:
        return "kNoSound" if i == NO_SOUND else str(i)

    def none(i: int) -> str:
        return "kNone" if i == NONE else str(i)

    def table(kind: str, name: str, lines: list[str], comment: str = "") -> str:
        return (comment + f"inline constexpr {kind} {name}[{max(len(lines), 1)}] = {{\n" + "".join(lines) +
                f"}};\ninline constexpr unsigned {name}Count = {len(lines)};\n")

    o = [hdr, f"""
#include <string_view>

#include "tag_sets.hpp"

// What a hit reads of the stacks in it (tools/mcgen/gen_combat.py).
// Source: reports/item_components, the jar's enchantments and tags.
namespace proto::gen::combat {{

inline constexpr unsigned char kNone = {NONE};
inline constexpr unsigned short kNoSound = {NO_SOUND};

// LevelBasedValue, as gen::mining::LevelValue: {", ".join(f"{i} = {k}" for i, k in enumerate(LEVEL_VALUES))}.
struct Level {{
    unsigned char kind;
    float a, b, c, d;
}};

// ---- items

// An entry of ItemAttributeModifiers: who has the stack in one of `slots` (a bit an EquipmentSlot) has this
// modifier on `attribute`.
struct Modifier {{
    unsigned char attribute, operation;
    unsigned short slots;
    double amount;
    std::string_view id;
}};
inline constexpr Modifier kModifiers[{max(len(flat), 1)}] = {{
"""]
    for attribute, operation, mask, amount, ident in flat:
        o.append(f"    {{{attribute}, {operation}, 0x{mask:02X}, {amount!r}, \"{ident}\"}},\n")
    o.append("""};

// Item::flags
inline constexpr unsigned char kWeapon = 1;         // it has a WEAPON component: it wears by hitting
inline constexpr unsigned char kNotSwappable = 2;   // Equippable.swappable is false: a right click does not put it on
inline constexpr unsigned char kWearsWhenHurt = 4;  // Equippable.damageOnHurt: what hits its wearer wears it
inline constexpr unsigned char kGlider = 8;         // GLIDER: who wears it where it belongs can glide (an elytra)
inline constexpr unsigned char kPutOnOthers = 16;   // Equippable.equipOnInteract: a right click puts it on whom it is used on
inline constexpr unsigned char kShornOff = 32;      // Equippable.canBeSheared: shears take it off a mob

struct Item {
    unsigned short first_modifier;   // kModifiers[first_modifier .. + modifiers)
    unsigned char modifiers;
    unsigned char flags;
    unsigned char wear_per_attack;   // Weapon.itemDamagePerAttack
    unsigned char damage_type;       // DAMAGE_TYPE: what its hits are; kNone: its holder's
    unsigned char range;             // ATTACK_RANGE: a row of kRanges; kNone
    unsigned char kinetic;           // KINETIC_WEAPON: a row of kKinetics; kNone
    unsigned char piercing;          // PIERCING_WEAPON: a row of kPiercings; kNone
    unsigned char blocks;            // BLOCKS_ATTACKS: a row of kBlocks; kNone
    float disables_blocking;         // Weapon.disableBlockingForSeconds
    unsigned short shearing_sound;   // Equippable.shearingSound, of what is kShornOff; kNoSound
};
// [0]: an item with none of these components.
""")
    o.append(f"inline constexpr Item kItems[{len(rows)}] = {{\n")
    for i, (own, flags, wear, damage_type, reach, kinetic, piercing, block, disables, shorn, name) in enumerate(rows):
        o.append(f"    {{{first_of[i]}, {len(own)}, {flags}, {wear}, {none(damage_type)}, {none(reach)}, {none(kinetic)}, "
                 f"{none(piercing)}, {none(block)}, {cfloat32(disables)}, {shorn}}},  // {name}\n")
    o.append(f"}};\n// The row of an item's own components, by item id.\ninline constexpr unsigned char kItemOf[{len(row_of)}] = {{\n")
    for i in range(0, len(row_of), 32):
        o.append("    " + ", ".join(map(str, row_of[i:i + 32])) + ",\n")
    o.append("""};

// Equippable.canBeEquippedBy of the items that say whom they fit (world::item_flag::kEquipRestricted; every other fits everybody), by
// item id: the types of a tag - or, where there is a count, those from kWearerTypes[first] on.
struct Wearers {
    unsigned short item;
    tag::EntityType tag;
    unsigned char first, count;
};
inline constexpr Wearers kWearers[] = {
""" + "".join(f"    {{{item}, {tag}, {first}, {count}}},  // {name}\n" for item, tag, first, count, name in wearers) + f"""}};
inline constexpr unsigned short kWearerTypes[] = {{{', '.join(map(str, wearer_types))}}};
""")
    o.append("\n// AttackRange.\nstruct Range {\n    float min_reach, max_reach, min_creative_reach, max_creative_reach, "
             "hitbox_margin, mob_factor;\n};\n")
    o.append(table("Range", "kRanges", ["    {" + ", ".join(cfloat32(x) for x in r) + "},\n" for r in ranges]))
    o.append("\n// KineticWeapon.Condition: -1 ticks, there is none.\nstruct Condition {\n    int max_duration_ticks;\n"
             "    float min_speed, min_relative_speed;\n};\n// KineticWeapon.\nstruct Kinetic {\n"
             "    unsigned short contact_cooldown_ticks, delay_ticks;\n    Condition dismount, knockback, damage;\n"
             "    float forward_movement, damage_multiplier;\n    unsigned short sound, hit_sound;\n};\n")

    def cond(c: tuple) -> str:
        return f"{{{c[0]}, {cfloat32(c[1])}, {cfloat32(c[2])}}}"
    o.append(table("Kinetic", "kKinetics", [
        f"    {{{k[0]}, {k[1]}, {cond(k[2])}, {cond(k[3])}, {cond(k[4])}, {cfloat32(k[5])}, {cfloat32(k[6])}, {snd(k[7])}, "
        f"{snd(k[8])}}},\n" for k in kinetics]))
    o.append("\n// PiercingWeapon.\nstruct Piercing {\n    bool deals_knockback, dismounts;\n    unsigned short sound, hit_sound;\n};\n")
    o.append(table("Piercing", "kPiercings", [
        f"    {{{str(p[0]).lower()}, {str(p[1]).lower()}, {snd(p[2])}, {snd(p[3])}}},\n" for p in piercings]))
    o.append("\n// BlocksAttacks.DamageReduction, of any type of damage.\nstruct Reduction {\n"
             "    float horizontal_blocking_angle, base, factor;\n};\n")
    o.append(table("Reduction", "kReductions", ["    {" + ", ".join(cfloat32(x) for x in r) + "},\n" for r in reductions]))
    o.append("\n// BlocksAttacks: `bypassed_by` is a damage type tag's bit (gen::damage::kTag*), 0 for none; the wear is\n"
             "// its ItemDamageFunction.\nstruct Blocks {\n    float block_delay_seconds, disable_cooldown_scale;\n"
             "    float wear_threshold, wear_base, wear_factor;\n    unsigned long long bypassed_by;\n"
             "    unsigned short block_sound, disabled_sound;\n    unsigned char first_reduction, reductions;\n};\n")
    o.append(table("Blocks", "kBlocks", [
        f"    {{{cfloat32(b[0])}, {cfloat32(b[1])}, {cfloat32(b[2])}, {cfloat32(b[3])}, {cfloat32(b[4])}, 0x{b[5]:X}ull, "
        f"{snd(b[6])}, {snd(b[7])}, {b[8]}, {b[9]}}},\n" for b in blocks]))
    o.append("\n// What sweeps (Player.isSweepAttack).\n" + tags.named("kSwords", "item", "swords"))

    o.append(f"""
// ---- enchantments

// EnchantmentDefinition.slots, by enchantment: a bit an EquipmentSlot (Enchantment.matchingSlot).
inline constexpr unsigned short kSlots[{len(slots)}] = {{{', '.join(f'0x{m:02X}' for m in slots)}}};

// EnchantmentEffectComponents: what an enchantment may do. kDoes, by enchantment: a bit for each of them that it has.
enum Does : unsigned char {{{', '.join('kDoes' + ''.join(w.capitalize() for w in c.split('_')) for c in COMPONENTS)}}};
inline constexpr std::string_view kDoesNames[{len(COMPONENTS)}] = {{{', '.join(f'"{c}"' for c in COMPONENTS)}}};
inline constexpr unsigned kDoes[{len(does)}] = {{{', '.join(f'0x{m:X}' for m in does)}}};

// Sets of entity types, a bit a type: what a requirement asks an entity to be.
inline constexpr unsigned kTypeWords = {type_words};
inline constexpr unsigned long long kTypeSets[{max(len(type_sets), 1)}][kTypeWords] = {{
""")
    for members, label in zip(type_sets, type_set_names):
        o.append(f"    {bits(members, type_words)},  // {label}\n")
    o.append("};\n\n// MobVisibility of an item that is worn on the head: `of` these types see its wearer over `visibility` of the range.\n"
             "struct Visibility {\n    unsigned short item;\n    float visibility;\n    unsigned long long of[kTypeWords];\n};\n")
    o.append(table("Visibility", "kVisibilities", [f"    {{{i}, {cfloat32(v)}, {bits(of, type_words)}}},  // {n}\n" for i, v, of, n in visibilities]))
    o.append("""

// Whom a requirement asks about (LootContext.EntityTarget).
inline constexpr unsigned char kAnybody = 0;   // no requirement
inline constexpr unsigned char kVictim = 1;    // `this`
inline constexpr unsigned char kDirect = 2;    // `direct_attacker`: what hit - the attacker itself, or what it shot
inline constexpr unsigned char kAttacker = 3;  // `attacker`

// A ConditionalEffect<EnchantmentValueEffect> that is AddValue: `value` (by level) more, if the entity `who`
// is of a type in kTypeSets[types].
struct Value {
    unsigned short enchantment;
    unsigned char who, types;
    Level value;
};
""")
    comments = {"damage": "// DAMAGE (EnchantmentHelper.modifyDamage)\n", "knockback": "// KNOCKBACK (modifyKnockback)\n",
                "smash_damage_per_fallen_block": "// SMASH_DAMAGE_PER_FALLEN_BLOCK (modifyFallBasedDamage)\n",
                "armor_effectiveness": "// ARMOR_EFFECTIVENESS (modifyArmorEffectiveness)\n"}
    names_of = {"damage": "kDamage", "knockback": "kKnockback", "smash_damage_per_fallen_block": "kSmash",
                "armor_effectiveness": "kArmorEffectiveness"}
    for kind, rows_ in values.items():
        o.append(table("Value", names_of[kind], [f"    {{{eid}, {who}, {types}, {lv(v)}}},  // {name.split(':', 1)[1]}\n"
                                                 for eid, who, types, v, name in rows_], comments[kind]))
    o.append("\n// DAMAGE_PROTECTION and DAMAGE_IMMUNITY: for damage of a type with every tag of `needs` and none of `bars`\n"
             "// (gen::damage::kTag*).\nstruct Protection {\n    unsigned short enchantment;\n    unsigned long long needs, bars;\n"
             "    Level value;\n};\n")
    for label, rows_ in (("kProtection", protection), ("kImmunity", immunity)):
        o.append(table("Protection", label, [f"    {{{eid}, 0x{needs:X}ull, 0x{bars:X}ull, {lv(v)}}},  // {name.split(':', 1)[1]}\n"
                                             for eid, needs, bars, v, name in rows_]))
    o.append("\n// PROJECTILE_SPAWNED: Ignite - what the weapon shoots burns for `seconds` from the moment it is there.\n"
             "struct ShotIgnite {\n    unsigned short enchantment;\n    Level seconds;\n};\n")
    o.append(table("ShotIgnite", "kShotIgnites", [f"    {{{eid}, {lv(v)}}},  // {name.split(':', 1)[1]}\n"
                                                  for eid, v, name in shot_ignites]))
    o.append("// AMMO_USE: SetValue - of what is shot, where that is `item`, so many are used up a shot.\n"
             "struct AmmoUse {\n    unsigned short enchantment, item;\n    Level value;\n};\n")
    o.append(table("AmmoUse", "kAmmoUse", [f"    {{{eid}, {item}, {lv(v)}}},  // {name.split(':', 1)[1]}\n"
                                           for eid, item, v, name in ammo_uses]))
    o.append("\n// What an enchantment adds to a weapon that shoots, a level: how many are shot of one (PROJECTILE_COUNT), how many\n"
             "// degrees apart the outermost are from the middle (PROJECTILE_SPREAD), how many more an arrow hits behind the first\n"
             "// (PROJECTILE_PIERCING), how many seconds a crossbow takes to load (CROSSBOW_CHARGE_TIME); how hard a trident that\n"
             "// was thrown is drawn back (TRIDENT_RETURN_ACCELERATION), how hard it takes its holder along\n"
             "// (TRIDENT_SPIN_ATTACK_STRENGTH). And to a fishing rod: how many seconds sooner something is lured\n"
             "// (FISHING_TIME_REDUCTION), how much luck it has (FISHING_LUCK_BONUS).\n"
             "struct ShotAdd {\n    unsigned short enchantment;\n    Level value;\n};\n")
    for table_name, rows_ in shot_adds.items():
        o.append(table("ShotAdd", table_name, [f"    {{{eid}, {lv(v)}}},  // {name.split(':', 1)[1]}\n" for eid, v, name in rows_]))
    o.append("// CROSSBOW_CHARGING_SOUNDS: what is heard as a crossbow is loaded with that level of it, or a higher one that has no\n"
             "// row (kNoSound: nothing).\n"
             "struct ChargeSounds {\n    unsigned short enchantment;\n    unsigned char level;\n    unsigned short start, mid, end;\n};\n")
    o.append(table("ChargeSounds", "kChargeSounds", [f"    {{{eid}, {level}, {snd(a)}, {snd(b)}, {snd(c)}}},  // {name.split(':', 1)[1]}\n"
                                                     for eid, level, a, b, c, name in charge_sounds]))
    o.append("// TRIDENT_SOUND: what is heard of a trident with that level of it, or a higher one that has no row.\n"
             "struct TridentSound {\n    unsigned short enchantment;\n    unsigned char level;\n    unsigned short sound;\n};\n")
    o.append(table("TridentSound", "kTridentSounds", [f"    {{{eid}, {level}, {snd(a)}}},  // {name.split(':', 1)[1]}\n"
                                                      for eid, level, a, name in trident_sounds]))
    o.append("\n// POST_ATTACK. EnchantmentTarget: whose stack runs the effect (`enchanted`), and whom it is done to (`affected`).\n")
    o.extend(f"inline constexpr unsigned char kTarget{t.title().replace('_', '')} = {i};\n" for i, t in enumerate(TARGETS))
    o.append("// Ignite: set alight for `seconds`, by a hit that is its dealer's own (DamageSource.isDirect).\n"
             "struct Ignite {\n    unsigned short enchantment;\n    unsigned char enchanted, affected;\n    Level seconds;\n};\n")
    o.append(table("Ignite", "kIgnites", [f"    {{{eid}, {a}, {b}, {lv(v)}}},  // {name.split(':', 1)[1]}\n"
                                          for eid, a, b, v, name in ignites]))
    o.append("// ApplyMobEffect: one of `effects` (minecraft:mob_effect ids), for between `min_duration` and `max_duration`\n"
             "// seconds and of an amplifier between the two - by a hit that is its dealer's own, where the entity `who`\n"
             "// is of a type in kTypeSets[types].\n"
             "struct ApplyEffect {\n    unsigned short enchantment;\n    unsigned char enchanted, affected, who, types;\n"
             "    unsigned char effects[4];\n    unsigned char effect_count;\n"
             "    Level min_duration, max_duration, min_amplifier, max_amplifier;\n};\n")
    o.append(table("ApplyEffect", "kApplyEffects", [
        f"    {{{eid}, {a}, {b}, {who}, {types}, {{{', '.join(map(str, given))}}}, {len(given)}, {lv(d0)}, {lv(d1)}, {lv(a0)}, "
        f"{lv(a1)}}},  // {name.split(':', 1)[1]}\n" for eid, a, b, who, types, given, d0, d1, a0, a1, name in applies]))
    o.append("// DamageEntity, then ChangeItemDamage, at `chance`: hurt by between `min` and `max` of `damage_type`, and the\n"
             "// stack worn by `wear`.\nstruct Thorns {\n    unsigned short enchantment;\n    unsigned char enchanted, affected;\n"
             "    Level chance, min, max, wear;\n    unsigned char damage_type;\n};\n")
    o.append(table("Thorns", "kThorns", [f"    {{{eid}, {a}, {b}, {lv(chance)}, {lv(lo)}, {lv(hi)}, {lv(wear)}, {dt}}},  // "
                                         f"{name.split(':', 1)[1]}\n" for eid, a, b, chance, lo, hi, wear, dt, name in thorns]))
    o.append("// ExplodeEffect, of wind: where the affected is, for a dealer that fell `fall_min` and does not fly. It\n"
             "// throws by knockback[level - 1], by `knockback_else` past the third level, and triggers blocks.\n"
             "struct Explode {\n    unsigned short enchantment;\n    unsigned char enchanted, affected;\n    float radius;\n"
             "    float knockback[3];\n    Level knockback_else;\n    float fall_min;\n"
             "    unsigned short sound, small_particle, large_particle;\n};\n")
    o.append(table("Explode", "kExplodes", [
        f"    {{{eid}, {a}, {b}, {cfloat32(radius)}, {{{', '.join(cfloat32(x) for x in kb)}}}, {lv(other)}, {cfloat32(fall)}, "
        f"{s}, {small}, {large}}},  // {name.split(':', 1)[1]}\n"
        for eid, a, b, radius, kb, other, fall, s, small, large, _, name in explodes]))
    immune = explodes[0][10] if explodes else []
    block_words = (len(block_ids) + 63) // 64
    o.append(f"// ExplodeEffect.immuneBlocks, a bit a block: what such a burst does not reach through.\n"
             f"inline constexpr unsigned kBlockWords = {block_words};\n"
             f"inline constexpr unsigned long long kBurstImmune[kBlockWords] = {bits(immune, block_words)};\n")
    o.append("// SummonEntityEffect of a bolt of lightning, then PlaySoundEffect: in a thunderstorm and under the open sky, by what is\n"
             "// of a type in kTypeSets[types]. POST_ATTACK: on the affected, by what hit it; HIT_BLOCK (`enchanted`, `affected`:\n"
             "// nobody): where that landed, in a block of kStruckBlocks.\n"
             "struct Strike {\n    unsigned short enchantment;\n    unsigned char enchanted, affected, types;\n"
             "    unsigned short sound;\n    float volume, pitch;\n};\n")
    for label, rows_ in (("kStrikes", strikes), ("kBlockStrikes", [(*r[:7], r[8]) for r in block_strikes])):
        o.append(table("Strike", label, [
            f"    {{{eid}, {a}, {b}, {types_of}, {snd(s)}, {cfloat32(volume)}, {cfloat32(pitch)}}},  // {name.split(':', 1)[1]}\n"
            for eid, a, b, types_of, s, volume, pitch, name in rows_]))
    o.append(f"inline constexpr unsigned long long kStruckBlocks[kBlockWords] = "
             f"{bits(block_strikes[0][7] if block_strikes else [], block_words)};\n")
    o.append("\n// POST_PIERCING_ATTACK: the stack worn by `wear`, its holder tired by `exhaustion` and pushed by `magnitude`\n"
             "// along `direction` as it looks, each axis times `scale` - if it is on its feet, out of the water, and a\n"
             "// player only with `min_food` or what a creative one has.\n"
             "struct Lunge {\n    unsigned short enchantment;\n    Level wear, exhaustion, magnitude;\n    double direction[3], scale[3];\n"
             "    unsigned short sounds[3];\n    float volume, pitch;\n    int min_food;\n};\n")
    o.append(table("Lunge", "kLunges", [
        f"    {{{eid}, {lv(wear)}, {lv(tires)}, {lv(mag)}, {{{', '.join(map(repr, direction))}}}, {{{', '.join(map(repr, scale))}}}, "
        f"{{{', '.join(map(str, snds))}}}, {cfloat32(volume)}, {cfloat32(pitch)}, {fed}}},  // {name.split(':', 1)[1]}\n"
        for eid, wear, tires, mag, direction, scale, snds, volume, pitch, fed, name in lunges]))
    walked = gen_boots.rows(enchantments, effects_of, block_tags,
                            {"attribute": attribute_ids, "block": block_ids, "particle": particles, "sound": sounds,
                             "game_event": ids_of("minecraft:game_event")}, game)
    o.append(gen_boots.emit(walked, lv, bits, table, cfloat32, block_words))
    o.append("\n// ---- entity types\n\n// What a hit by hand finds of an entity type.\n"
             "inline constexpr unsigned char kNotAttackable = 1;  // Entity.isAttackable is false: a hit is no hit\n"
             "inline constexpr unsigned char kKicks = 2;          // handleAttack: who hits one is put out\n"
             "inline constexpr unsigned char kIfRedirectable = 4; // an arrow: neither where its type is in #redirectable_projectile, and else both\n"
             f"inline constexpr unsigned char kAttackable[{len(attackable)}] = {{\n")
    o.extend(f"    {flags},  // {name.split(':', 1)[1]}\n" for flags, name in attackable)
    o.append("};\n\n}  // namespace proto::gen::combat\n")
    return "".join(o)
