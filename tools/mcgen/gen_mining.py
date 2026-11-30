# SPDX-License-Identifier: GPL-3.0-or-later
"""Mining: what a block asks of whoever breaks it, and what a tool answers.

Emitted file:
  mining.hpp          by block: its destroy time (BlockBehaviour.Properties.destroyTime) and whether it drops only
                      to the right tool (requiresCorrectToolForDrops); the hook of its class that a player's
                      breaking runs, where the server has a word for it. By item: its default TOOL component as
                      rows - the rules in their order, each over a set of blocks (a tag or a list, flattened into
                      bits by block id). Include through src/item/tool.hpp.

Inputs: gamedata/states.json and blocks.json, items.json (`mcgen.py gamedata`), reports/item_components
(`mcgen.py reports`), the jar's block tags.
"""
from __future__ import annotations

from mcgen import die

# The methods of a block's class that only a player's breaking runs (ServerPlayerGameMode: attack and
# getDestroyProgress as it starts, playerWillDestroy, destroy and playerDestroy as it ends, spawnAfterBreak with the
# drops). A block that can be in the world by the server's own doing - a placeable one - and whose class overrides
# one of them is either here, with what the server does for it, or stops the generator: a block is not mined by
# half of its class. The blocks an imported or a generated world holds of other classes are mined by Block's own
# rules (docs/architecture.md, "Mining").
MINED_HOOKS = ("attack", "getDestroyProgress", "playerWillDestroy", "destroy", "playerDestroy", "spawnAfterBreak")
BLOCK_BASES = ("Block", "BlockBehaviour")
HOOK_KINDS = ["kNone", "kIce", "kInfested", "kExperience"]
MINING_HOOKS = {
    # TntBlock.playerWillDestroy primes an unstable TNT: block_kind::kTnt, in Game::player_will_destroy.
    ("playerWillDestroy", "TntBlock"): "kNone",
    # IceBlock.playerDestroy: water where the ice was, unless the tool keeps ice from melting.
    ("playerDestroy", "IceBlock"): "kIce",
    # InfestedBlock.spawnAfterBreak: a silverfish, unless the tool keeps it in.
    ("spawnAfterBreak", "InfestedBlock"): "kInfested",
    # DropExperienceBlock.spawnAfterBreak: experience orbs. There are none here: a gap with a name.
    ("spawnAfterBreak", "DropExperienceBlock"): "kExperience",
}
# Item classes that answer for themselves what the TOOL component answers for the rest.
#   DebugStickItem.canDestroyBlock: false, whoever holds it.
#   ShearsItem.mineBlock: wears on every block but fire, where Item.mineBlock asks for a destroy time.
ITEM_HOOKS = {("canDestroyBlock", "DebugStickItem"), ("mineBlock", "ShearsItem")}
ITEM_MINING_HOOKS = ("canDestroyBlock", "mineBlock", "getDestroySpeed", "isCorrectToolForDrops")


def _bits(members, words: int) -> str:
    out = [0] * words
    for i in members:
        out[i >> 6] |= 1 << (i & 63)
    return "{" + ", ".join(f"0x{w:X}ull" for w in out) + "}"


# Float.MAX_VALUE as the reports print it (what a sword does to bamboo): the nearest double is above the largest
# float, and the nearest float to the literal is that float again.
FLOAT_MAX = "3.4028235e+38"


def emit(hdr: str, vanilla, game: dict, static_regs: dict, components_of, placeable: set, flatten_tags, cfloat32) -> dict:
    block_ids = {n: e["protocol_id"] for n, e in static_regs["minecraft:block"]["entries"].items()}

    def lit(x: float) -> str:
        return FLOAT_MAX + "f" if repr(float(x)) == FLOAT_MAX else cfloat32(x)
    item_ids = {n: e["protocol_id"] for n, e in static_regs["minecraft:item"]["entries"].items()}
    names = sorted(block_ids, key=block_ids.get)
    words = (len(names) + 63) // 64
    cols = game["states"]["columns"]
    block_tags = flatten_tags(vanilla.tags("block"), block_ids, "minecraft:block")

    # ---- blocks
    times, tool_only, hooks = [], set(), []
    for name in names:
        gb = game["blocks"][name]
        states = range(gb["first_state"], gb["first_state"] + gb["state_count"])
        speeds = {cols["destroy_speed"][s] for s in states}
        needs = {cols["requires_correct_tool"][s] for s in states}
        if len(speeds) != 1 or len(needs) != 1 or speeds != {gb["settings"]["destroyTime"]}:
            die(f"{name}: its destroy time or its need of a tool is not one for the whole block: {speeds}, {needs}")
        times.append(speeds.pop())
        if needs.pop():
            tool_only.add(block_ids[name])
        own = {(h, gb["hooks"][h]) for h in MINED_HOOKS if gb["hooks"].get(h, "Block") not in BLOCK_BASES}
        kinds = {MINING_HOOKS[o] for o in own if o in MINING_HOOKS} - {"kNone"}
        if name in placeable and (own - set(MINING_HOOKS) or len(kinds) > 1):
            die(f"{name}: placeable, and a player's breaking it runs {sorted(own - set(MINING_HOOKS)) or sorted(own)} - port "
                "the hook (gen_mining.MINING_HOOKS, server/mining.cpp) or say what it would take")
        hooks.append(kinds.pop() if kinds and not own - set(MINING_HOOKS) else "kNone")

    # ---- tools
    for name, it in game["items"].items():
        for h in ITEM_MINING_HOOKS:
            if it["hooks"].get(h, "Item") != "Item" and (h, it["hooks"][h]) not in ITEM_HOOKS:
                die(f"{name}: {it['hooks'][h]}.{h} answers for itself - server/mining.cpp goes by the TOOL component")
    sets: list[tuple[int, ...]] = []
    set_names: list[str] = []

    def block_set(spec, where: str) -> int:
        """A HolderSet<Block> as the codec reads it: `#tag`, one name, or a list of names."""
        if isinstance(spec, str) and spec.startswith("#"):
            tag = spec[1:] if ":" in spec else "minecraft:" + spec[1:]
            if tag not in block_tags:
                die(f"{where}: #{tag} is no block tag of the jar")
            members, label = tuple(sorted(block_tags[tag])), spec
        else:
            listed = [spec] if isinstance(spec, str) else spec
            if any(n not in block_ids for n in listed):
                die(f"{where}: {listed} names a block that is none")
            members, label = tuple(sorted(block_ids[n] for n in listed)), ", ".join(n.split(":", 1)[1] for n in listed)
        if members not in sets:
            sets.append(members)
            set_names.append(label)
        return sets.index(members)

    fire = block_set("#minecraft:fire", "ShearsItem.mineBlock")
    tools: list[tuple] = [((), 1.0, 0, True, False, "no TOOL component")]
    tool_of = [0] * len(item_ids)
    for name in sorted(item_ids, key=item_ids.get):
        tool = components_of(name).get("minecraft:tool")
        if tool is None:
            continue
        if set(tool) - {"rules", "default_mining_speed", "damage_per_block", "can_destroy_blocks_in_creative"}:
            die(f"{name}: its TOOL component has fields the tables have no column for: {sorted(tool)}")
        own = []
        for rule in tool.get("rules", []):
            if set(rule) - {"blocks", "speed", "correct_for_drops"}:
                die(f"{name}: a tool rule with fields the tables have no column for: {sorted(rule)}")
            speed = rule.get("speed")
            if speed is not None and not speed > 0:
                die(f"{name}: a tool rule with a speed that is not positive")  # ExtraCodecs.POSITIVE_FLOAT
            correct = rule.get("correct_for_drops")
            own.append((block_set(rule["blocks"], name), -1 if correct is None else int(correct), speed))
        damage = tool.get("damage_per_block", 1)
        if not 0 <= damage <= 255:
            die(f"{name}: damage_per_block {damage}")
        wears_always = game["items"][name]["hooks"].get("mineBlock") == "ShearsItem"
        row = (tuple(own), tool.get("default_mining_speed", 1.0), damage, tool.get("can_destroy_blocks_in_creative", True),
               wears_always, name.split(":", 1)[1])
        same = next((i for i, t in enumerate(tools) if t[:5] == row[:5]), None)
        if same is None:
            tools.append(row)
            same = len(tools) - 1
        tool_of[item_ids[name]] = same
    if len(tools) > 255 or len(sets) > 255:
        die("more than 255 tools or sets of blocks: widen gen::mining")
    never = sorted(item_ids[n] for n, it in game["items"].items() if it["hooks"].get("canDestroyBlock") == "DebugStickItem")

    o = [hdr, """
// What mining goes by: a block's destroy time and need of a tool, an item's default TOOL component.
// Source: gamedata (mcgen gamedata), reports/item_components, the jar's block tags.
namespace proto::gen::mining {

"""]
    o.append(f"inline constexpr unsigned kBlocks = {len(names)};\ninline constexpr unsigned kBlockWords = {words};\n\n"
             "// BlockBehaviour.Properties.destroyTime, by block id; -1: nobody breaks it.\n"
             f"inline constexpr float kDestroyTime[kBlocks] = {{\n")
    for k in range(0, len(times), 12):
        o.append("    " + ", ".join(cfloat32(x) for x in times[k:k + 12]) + ",\n")
    o.append("};\n// requiresCorrectToolForDrops, a bit a block.\n"
             f"inline constexpr unsigned long long kRequiresTool[kBlockWords] = {_bits(tool_only, words)};\n\n"
             "// What a player's breaking a block runs of its class (gen_mining.MINING_HOOKS).\nnamespace hook {\n")
    for i, kind in enumerate(HOOK_KINDS):
        o.append(f"inline constexpr unsigned char {kind} = {i};\n")
    o.append("}  // namespace hook\ninline constexpr unsigned char kHook[kBlocks] = {\n")
    for k in range(0, len(hooks), 16):
        o.append("    " + ", ".join(f"hook::{h}" for h in hooks[k:k + 16]) + ",\n")
    o.append("};\n\n// The sets of blocks the rules of tools name, a bit a block.\n"
             f"inline constexpr unsigned long long kBlockSets[{len(sets)}][kBlockWords] = {{\n")
    for members, label in zip(sets, set_names):
        o.append(f"    {_bits(members, words)},  // {label}\n")
    o.append(f"}};\ninline constexpr unsigned kFireSet = {fire};  // #minecraft:fire: what shears do not wear on\n\n"
             "// Tool.Rule: `speed` 0 and `correct` -1 are a rule that does not say.\n"
             "struct Rule {\n    unsigned char set;\n    signed char correct;\n    float speed;\n};\n"
             "// Tool, and what the item's class adds: ShearsItem.mineBlock wears on anything but fire.\n"
             "struct Tool {\n    unsigned short first_rule;\n    unsigned char rules, damage_per_block;\n"
             "    bool destroys_in_creative, wears_on_any;\n    float default_speed;\n};\n")
    o.append(f"inline constexpr Rule kRules[{max(sum(len(t[0]) for t in tools), 1)}] = {{\n")
    firsts = []
    at = 0
    for t in tools:
        firsts.append(at)
        for s, correct, speed in t[0]:
            o.append(f"    {{{s}, {correct}, {lit(speed) if speed is not None else '0.0f'}}},  // {t[5]}: {set_names[s]}\n")
            at += 1
    o.append(f"}};\n// [0]: an item without the component.\ninline constexpr Tool kTools[{len(tools)}] = {{\n")
    for t, f in zip(tools, firsts):
        o.append(f"    {{{f}, {len(t[0])}, {t[2]}, {'true' if t[3] else 'false'}, {'true' if t[4] else 'false'}, "
                 f"{cfloat32(t[1])}}},  // {t[5]}\n")
    o.append(f"}};\n// The tool of an item's default components, by item id.\ninline constexpr unsigned char kToolOf[{len(tool_of)}] = {{\n")
    for k in range(0, len(tool_of), 32):
        o.append("    " + ", ".join(map(str, tool_of[k:k + 32])) + ",\n")
    o.append("};\n// Items whose class says no to Item.canDestroyBlock, whoever holds them (DebugStickItem).\n"
             f"inline constexpr unsigned short kNeverDestroys[{len(never)}] = {{{', '.join(map(str, never))}}};\n\n"
             "}  // namespace proto::gen::mining\n")
    return {"mining.hpp": "".join(o)}
