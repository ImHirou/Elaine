# SPDX-License-Identifier: GPL-3.0-or-later
"""mcgen: what an enchantment does where its wearer goes - LOCATION_CHANGED and TICK, a part of combat.hpp.

LOCATION_CHANGED (EnchantmentHelper.runLocationChangedEffects) is run when whoever wears the stack has come to another block, has
come down from a fall, or has just put it on; TICK (tickEffects) with every tick of the wearer. As everywhere in gen_combat.py the
jar's own enchantments are a few shapes, and exactly those are read: frost walker's disk of ice (ReplaceDisk), soul speed's two
attributes that come and go together (AllOf.LocationBasedEffects of EnchantmentAttributeEffect), the wear of it (ChangeItemDamage),
what is seen of it (SpawnParticlesEffect) and heard (PlaySoundEffect) - each with the one requirement it has there, which is written
out here and is a case of src/server/entities/boots.cpp. Anything else stops the generator.
"""
from __future__ import annotations

import gen_tags
from mcgen import die
from gen_mining import OPERATIONS, level_value


def this(predicate: dict) -> dict:
    return {"type": "minecraft:entity_properties", "entity": "this", "predicate": predicate}


def all_of(*terms) -> dict:
    return {"type": "minecraft:all_of", "terms": list(terms)}


def flags(**named) -> dict:
    return {"minecraft:flags": named}


ON_FOOT = {"type": "minecraft:inverted", "term": this({"minecraft:vehicle": {}})}
# What the disk of ice takes the place of (Game::freezes_over): water that is a source, in a block that is nothing else, with air over
# it, where nobody who blocks building is.
ICED = {"type": "minecraft:all_of", "predicates": [
    {"type": "minecraft:matching_block_tag", "offset": [0, 1, 0], "tag": "minecraft:air"},
    {"type": "minecraft:matching_blocks", "blocks": "minecraft:water"},
    {"type": "minecraft:matching_fluids", "fluids": "minecraft:water", "state": {"source": "true"}},
    {"type": "minecraft:unobstructed"}]}
ACTIVE = "minecraft:enchantment_active_check"


def ice_disk(effect: dict, where: str, blocks: dict, game_events) -> tuple:
    """Of an effect that is a disk of ice under whoever stands on the ground and rides nothing, all but how wide it is: where from its
    feet, the block's state, the game event. Anything else has no code here (Game::lay_disk). `game_events`: numbers by name."""
    what, state = effect["effect"], effect["effect"].get("block_state", {})
    if set(effect) != {"effect", "requirements"} or set(what) != {
            "type", "block_state", "height", "offset", "predicate", "radius", "trigger_game_event"} or what["height"] != 1.0 or what[
            "predicate"] != ICED or effect["requirements"] != all_of(this(flags(is_on_ground=True)), ON_FOOT) or set(state) != {
            "id", "properties"} or state["id"] not in blocks:
        die(f"{where}: a disk the table has no columns for: {effect}")
    block = blocks[state["id"]]
    if {p["name"] for p in block["properties"]} != set(state["properties"]):
        die(f"{where}: {state} does not name every property")
    number = block["first_state"] + sum(p["values"].index(state["properties"][p["name"]]) * p["stride"] for p in block["properties"])
    if what["trigger_game_event"] not in game_events:
        die(f"{where}: the game event {what['trigger_game_event']}")
    return tuple(map(int, what["offset"])), number, game_events[what["trigger_game_event"]]


def rows(enchantments: list, effects_of, tags_of: dict, ids: dict, game: dict) -> dict:
    """The rows by table. `ids`: the registries' numbers (attribute, block, particle, sound, game_event)."""
    out: dict = {"disks": [], "quickens": [], "gives": [], "wears": [], "breathes": [], "sighs": []}
    ground: set = set()

    def soul(tag: str, where: str) -> dict:
        """movement_affected_by: the block that says how fast it goes is of this tag."""
        if not tag.startswith("#") or tag[1:] not in tags_of:
            die(f"{where}: {tag} is no block tag of the jar")
        ground.add(tag[1:])
        return {"minecraft:movement_affected_by": {"block": {"blocks": tag}}}

    def tag_in(req, where: str) -> str:
        """The one block tag a requirement names, wherever in it that is."""
        found = set()

        def walk(x) -> None:
            if isinstance(x, dict):
                for k, v in x.items():
                    if k == "blocks" and isinstance(v, str):
                        found.add(v)
                    walk(v)
            elif isinstance(x, list):
                for v in x:
                    walk(v)
        walk(req)
        if len(found) != 1:
            die(f"{where}: a requirement on {sorted(found)}, where the tables have one block tag: {req}")
        return found.pop()

    for eid, name in enumerate(enchantments):
        e = effects_of(name)
        changed = e.get("effects", {}).get("minecraft:location_changed", [])
        ticked = e.get("effects", {}).get("minecraft:tick", [])
        if (changed or ticked) and e["slots"] != ["feet"]:
            die(f"{name}: it acts where its wearer goes, and not from the feet: Game::walk_on asks no other slot")
        for effect in changed:
            where = f"{name}, location_changed"
            if set(effect) != {"effect", "requirements"}:
                die(f"{where}: {effect}")
            what, req = effect["effect"], effect["requirements"]
            if what["type"] == "minecraft:replace_disk":
                radius = what.get("radius", {})
                if not isinstance(radius, dict) or radius.get("type") != "minecraft:clamped" or set(radius) != {"type", "min", "max", "value"}:
                    die(f"{where}: a disk the table has no columns for: {effect}")
                offset, number, event = ice_disk(effect, where, game["blocks"], ids["game_event"])
                out["disks"].append((eid, level_value(radius["value"], where), float(radius["min"]), float(radius["max"]),
                                     offset, number, event, name))
            elif what["type"] == "minecraft:all_of":
                on = soul(tag_in(req, where), where)
                wanted = all_of(ON_FOOT, {"type": "minecraft:any_of", "terms": [
                    all_of({"type": ACTIVE, "active": True}, this(flags(is_flying=False)),
                           {"type": "minecraft:any_of", "terms": [this(on), this(flags(is_on_ground=False))]}),
                    all_of({"type": ACTIVE, "active": False}, this({**flags(is_flying=False), **on}))]})
                if req != wanted or set(what) != {"type", "effects"} or any(q[0] == eid for q in out["quickens"]):
                    die(f"{where}: attributes the table has no columns for: {effect}")
                first = len(out["gives"])
                for g in what["effects"]:
                    if set(g) != {"type", "amount", "attribute", "id", "operation"} or g["type"] != "minecraft:attribute" or g[
                            "attribute"] not in ids["attribute"] or g["operation"] not in OPERATIONS or ":" not in g["id"]:
                        die(f"{where}: an attribute effect the table has no columns for: {g}")
                    out["gives"].append((ids["attribute"][g["attribute"]], OPERATIONS.index(g["operation"]),
                                         level_value(g["amount"], where), g["id"]))
                out["quickens"].append((eid, first, len(what["effects"]), name))
            elif what["type"] == "minecraft:change_item_damage":
                on = soul(tag_in(req, where), where)
                chance = (req.get("terms") or [{}])[0].get("chance", {})
                wanted = all_of({"type": "minecraft:random_chance", "chance": chance}, this({**flags(is_on_ground=True), **on}))
                if req != wanted or set(what) != {"type", "amount"} or chance.get("type") != "minecraft:enchantment_level" or set(
                        chance) != {"type", "amount"}:
                    die(f"{where}: a wear the table has no columns for: {effect}")
                out["wears"].append((eid, level_value(chance["amount"], where), level_value(what["amount"], where), name))
            else:
                die(f"{where}: the effect {what['type']} - a row here and a case in src/server/entities/boots.cpp")
        for effect in ticked:
            where = f"{name}, tick"
            if set(effect) != {"effect", "requirements"}:
                die(f"{where}: {effect}")
            what, req = effect["effect"], effect["requirements"]
            on = soul(tag_in(req, where), where)
            # ...of one that goes along on the ground, every so many of its ticks - a sound of it at a chance besides.
            goes = req["terms"][1] if req.get("type") == "minecraft:all_of" and len(req["terms"]) == 2 else req
            p = goes.get("predicate", {})
            every, least = p.get("minecraft:periodic_tick"), p.get("minecraft:movement", {}).get("horizontal_speed", {}).get("min")
            if not isinstance(every, int) or not 0 < every < 256 or not isinstance(least, float):
                die(f"{where}: {req}")
            walks = this({**flags(is_flying=False, is_on_ground=True), "minecraft:movement": {"horizontal_speed": {"min": least}}, **on,
                          "minecraft:periodic_tick": every})
            if what["type"] == "minecraft:spawn_particles":
                particle, rises = what.get("particle", {}), what.get("vertical_velocity", {})
                if req != walks or set(what) != {"type", "horizontal_position", "horizontal_velocity", "particle", "speed",
                                                 "vertical_position", "vertical_velocity"} or set(particle) != {"type"} or particle[
                        "type"] not in ids["particle"] or what["horizontal_position"] != {"type": "in_bounding_box"} or set(what[
                            "horizontal_velocity"]) != {"movement_scale"} or set(rises) != {"base"} or set(what["vertical_position"]) != {
                            "type", "offset"} or what["vertical_position"]["type"] != "entity_position" or not all(isinstance(
                                x, (int, float)) for x in (what["speed"], rises["base"])):
                    die(f"{where}: particles the table has no columns for: {effect}")
                out["breathes"].append((eid, ids["particle"][particle["type"]], every, least, float(what["vertical_position"]["offset"]),
                                        float(what["horizontal_velocity"]["movement_scale"]), float(rises["base"]), float(what["speed"]),
                                        name))
            elif what["type"] == "minecraft:play_sound":
                chance = req["terms"][0].get("chance") if goes is not req else None
                pitch = what.get("pitch", {})
                if req != all_of({"type": "minecraft:random_chance", "chance": chance}, walks) or not isinstance(chance, float) or set(
                        what) != {"type", "pitch", "sound", "volume"} or not isinstance(what["volume"], float) or not isinstance(
                        pitch, dict) or pitch.get("type") != "minecraft:uniform" or set(pitch) != {
                        "type", "min_inclusive", "max_exclusive"} or what["sound"] not in ids["sound"]:
                    die(f"{where}: a sound the table has no columns for: {effect}")
                out["sighs"].append((eid, ids["sound"][what["sound"]], every, least, chance, what["volume"], float(pitch["min_inclusive"]),
                                     float(pitch["max_exclusive"]), name))
            else:
                die(f"{where}: the effect {what['type']} - a row here and a case in src/server/entities/boots.cpp")
    if len(ground) > 1:
        die(f"gen_boots: soul speed and what is like it ask for more than one tag, and the tables have one set of blocks: {ground}")
    if len(out["quickens"]) > 8:
        die("gen_boots: Game::Mover::quick is a bit a row")
    out["ground"] = sorted(gen_tags.tags.copy("combat::kQuickGround[0]", "block", ground.pop().split(":", 1)[1])) if ground else []
    return out


def emit(found: dict, lv, bits, table, cfloat32, block_words: int) -> str:
    """The text of them: with gen_combat's own words for a level, a set of blocks, a table."""
    def label(name: str) -> str:
        return name.split(":", 1)[1]
    o = ["""
// ---- what an enchantment of the boots does where its wearer goes (tools/mcgen/gen_boots.py, src/server/entities/boots.cpp)

// LOCATION_CHANGED: ReplaceDisk, of one that stands on the ground and rides nothing - `state` in the place of the water about its
// feet, as far as `radius` (within `least` and `most`), `offset` from the block it is in.
struct Disk {
    unsigned short enchantment;
    Level radius;
    float least, most;
    signed char offset[3];
    unsigned short state;
    unsigned char event;  // GameEvent, for each block of it
};
"""]
    o.append(gen_tags.tags.named("kIcedUnder", "block", "air", "What is over the water that a disk takes the place of (Game::freezes_over)."))
    o.append(table("Disk", "kDisks", [
        f"    {{{eid}, {lv(radius)}, {cfloat32(least)}, {cfloat32(most)}, {{{', '.join(map(str, offset))}}}, {state}, {event}}},  // {label(name)}\n"
        for eid, radius, least, most, offset, state, event, name in found["disks"]]))
    o.append("// ...the attribute modifiers kQuickenGives[first .. + count), which come where the block under it is of kQuickGround, stay\n"
             "// in the air, and go anywhere else (EnchantmentAttributeEffect: `id`, behind it a stroke and the slot's name).\n"
             "struct Quicken {\n    unsigned short enchantment;\n    unsigned char first, count;\n};\n"
             "struct QuickenGives {\n    unsigned char attribute, operation;\n    Level amount;\n    std::string_view id;\n};\n")
    o.append(table("Quicken", "kQuickens", [f"    {{{eid}, {first}, {count}}},  // {label(name)}\n"
                                            for eid, first, count, name in found["quickens"]]))
    o.append(table("QuickenGives", "kQuickenGives", [f"    {{{a}, {op}, {lv(amount)}, \"{ident}\"}},\n"
                                                     for a, op, amount, ident in found["gives"]]))
    o.append("// ...ChangeItemDamage: so much wear, at a chance, of one that stands on such a block.\n"
             "struct WalkWear {\n    unsigned short enchantment;\n    Level chance, amount;\n};\n")
    o.append(table("WalkWear", "kWalkWears", [f"    {{{eid}, {lv(chance)}, {lv(amount)}}},  // {label(name)}\n"
                                              for eid, chance, amount, name in found["wears"]]))
    o.append("// TICK: SpawnParticlesEffect and PlaySoundEffect, of one that goes along such a block on its feet, no slower than `speed_min`\n"
             "// blocks a second, with every `every`th tick of its life.\n"
             "struct WalkParticle {\n    unsigned short enchantment, particle;\n    unsigned char every;\n    double speed_min;\n"
             "    float up, movement_scale, rises, speed;\n};\n")
    o.append(table("WalkParticle", "kWalkParticles", [
        f"    {{{eid}, {particle}, {every}, {least!r}, {', '.join(cfloat32(x) for x in rest)}}},  // {label(name)}\n"
        for eid, particle, every, least, *rest, name in found["breathes"]]))
    o.append("struct WalkSound {\n    unsigned short enchantment, sound;\n    unsigned char every;\n    double speed_min;\n"
             "    float chance, volume, pitch_min, pitch_max;\n};\n")
    o.append(table("WalkSound", "kWalkSounds", [
        f"    {{{eid}, {sound}, {every}, {least!r}, {', '.join(cfloat32(x) for x in rest)}}},  // {label(name)}\n"
        for eid, sound, every, least, *rest, name in found["sighs"]]))
    o.append(f"inline constexpr unsigned long long kQuickGround[kBlockWords] = {bits(found['ground'], block_words)};\n")
    return "".join(o)
